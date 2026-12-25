/* WinRT Windows.UI.Input.GestureRecognizer: its settings and events. Gestures are not recognized yet.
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
#include "weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

enum gesture_event
{
    EVENT_TAPPED,
    EVENT_RIGHT_TAPPED,
    EVENT_HOLDING,
    EVENT_DRAGGING,
    EVENT_MANIPULATION_STARTED,
    EVENT_MANIPULATION_UPDATED,
    EVENT_MANIPULATION_INERTIA_STARTING,
    EVENT_MANIPULATION_COMPLETED,
    EVENT_CROSS_SLIDING,
    EVENT_COUNT
};

struct recognizer
{
    IGestureRecognizer IGestureRecognizer_iface;
    IGestureRecognizer2 IGestureRecognizer2_iface;
    IMouseWheelParameters IMouseWheelParameters_iface;
    struct weak_reference_source weak_reference_source;

    CRITICAL_SECTION cs;
    struct list handlers[EVENT_COUNT];

    GestureSettings settings;
    boolean feedback;
    boolean manipulation_exact;
    boolean auto_inertia;
    boolean cross_slide_horizontally;
    boolean cross_slide_exact;
    Point pivot_center;
    FLOAT pivot_radius;
    FLOAT translation_deceleration;
    FLOAT rotation_deceleration;
    FLOAT expansion_deceleration;
    FLOAT translation_displacement;
    FLOAT rotation_angle;
    FLOAT expansion;
    CrossSlideThresholds thresholds;
    UINT32 tap_min;
    UINT32 tap_max;
    UINT32 hold_min;
    UINT32 hold_max;
    UINT32 translation_min;
    UINT32 translation_max;
    FLOAT hold_radius;
    TimeSpan hold_delay;

    /* of the wheel */
    Point char_translation, page_translation;
    FLOAT delta_scale, delta_rotation;
};

static int warned;

static HRESULT add_handler( struct recognizer *impl, enum gesture_event event, IUnknown *handler, EventRegistrationToken *token )
{
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    return ui_handler_add( &impl->handlers[event], &impl->cs, handler, token );
}

static inline struct recognizer *impl_from_IGestureRecognizer( IGestureRecognizer *iface )
{
    return CONTAINING_RECORD( iface, struct recognizer, IGestureRecognizer_iface );
}

static HRESULT WINAPI recognizer_QueryInterface( IGestureRecognizer *iface, REFIID iid, void **out )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IGestureRecognizer ))
        *out = &impl->IGestureRecognizer_iface;
    else if (IsEqualGUID( iid, &IID_IGestureRecognizer2 ))
        *out = &impl->IGestureRecognizer2_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI recognizer_AddRef( IGestureRecognizer *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IGestureRecognizer( iface )->weak_reference_source );
}

static ULONG WINAPI recognizer_Release( IGestureRecognizer *iface )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        unsigned int i;

        for (i = 0; i < EVENT_COUNT; i++) ui_handler_clear( &impl->handlers[i] );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI recognizer_GetIids( IGestureRecognizer *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI recognizer_GetRuntimeClassName( IGestureRecognizer *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.GestureRecognizer";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI recognizer_GetTrustLevel( IGestureRecognizer *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_GestureSettings( IGestureRecognizer *iface, GestureSettings *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->settings;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_GestureSettings( IGestureRecognizer *iface, GestureSettings value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->settings = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_IsInertial( IGestureRecognizer *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_IsActive( IGestureRecognizer *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_ShowGestureFeedback( IGestureRecognizer *iface, boolean *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->feedback;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_ShowGestureFeedback( IGestureRecognizer *iface, boolean value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->feedback = !!value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_PivotCenter( IGestureRecognizer *iface, Point *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pivot_center;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_PivotCenter( IGestureRecognizer *iface, Point value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value (%f,%f).\n", iface, value.X, value.Y );
    impl->pivot_center = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_PivotRadius( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pivot_radius;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_PivotRadius( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->pivot_radius = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaTranslationDeceleration( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->translation_deceleration;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaTranslationDeceleration( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->translation_deceleration = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaRotationDeceleration( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->rotation_deceleration;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaRotationDeceleration( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->rotation_deceleration = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaExpansionDeceleration( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->expansion_deceleration;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaExpansionDeceleration( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->expansion_deceleration = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaTranslationDisplacement( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->translation_displacement;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaTranslationDisplacement( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->translation_displacement = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaRotationAngle( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->rotation_angle;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaRotationAngle( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->rotation_angle = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_InertiaExpansion( IGestureRecognizer *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->expansion;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_InertiaExpansion( IGestureRecognizer *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->expansion = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_ManipulationExact( IGestureRecognizer *iface, boolean *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->manipulation_exact;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_ManipulationExact( IGestureRecognizer *iface, boolean value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->manipulation_exact = !!value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_CrossSlideThresholds( IGestureRecognizer *iface, CrossSlideThresholds *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->thresholds;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_CrossSlideThresholds( IGestureRecognizer *iface, CrossSlideThresholds value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p.\n", iface );
    impl->thresholds = value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_CrossSlideHorizontally( IGestureRecognizer *iface, boolean *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->cross_slide_horizontally;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_CrossSlideHorizontally( IGestureRecognizer *iface, boolean value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->cross_slide_horizontally = !!value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_CrossSlideExact( IGestureRecognizer *iface, boolean *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->cross_slide_exact;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_CrossSlideExact( IGestureRecognizer *iface, boolean value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->cross_slide_exact = !!value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_AutoProcessInertia( IGestureRecognizer *iface, boolean *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->auto_inertia;
    return S_OK;
}

static HRESULT WINAPI recognizer_put_AutoProcessInertia( IGestureRecognizer *iface, boolean value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->auto_inertia = !!value;
    return S_OK;
}

static HRESULT WINAPI recognizer_get_MouseWheelParameters( IGestureRecognizer *iface, IMouseWheelParameters **value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMouseWheelParameters_AddRef( (*value = &impl->IMouseWheelParameters_iface) );
    return S_OK;
}

static HRESULT WINAPI recognizer_CanBeDoubleTap( IGestureRecognizer *iface, IPointerPoint *value, boolean *result )
{
    FIXME( "iface %p, value %p, result %p stub!\n", iface, value, result );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI recognizer_ProcessDownEvent( IGestureRecognizer *iface, IPointerPoint *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!warned++) FIXME( "gestures are not recognized yet.\n" );
    return S_OK;
}

static HRESULT WINAPI recognizer_ProcessMoveEvents( IGestureRecognizer *iface, IVector_PointerPoint *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!warned++) FIXME( "gestures are not recognized yet.\n" );
    return S_OK;
}

static HRESULT WINAPI recognizer_ProcessUpEvent( IGestureRecognizer *iface, IPointerPoint *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!warned++) FIXME( "gestures are not recognized yet.\n" );
    return S_OK;
}

static HRESULT WINAPI recognizer_ProcessMouseWheelEvent( IGestureRecognizer *iface,
                                                         IPointerPoint *value, boolean is_shift_key_down, boolean is_control_key_down )
{
    TRACE( "iface %p, value %p, is_shift_key_down %d, is_control_key_down %d.\n", iface, value, is_shift_key_down, is_control_key_down );
    if (!warned++) FIXME( "gestures are not recognized yet.\n" );
    return S_OK;
}

static HRESULT WINAPI recognizer_ProcessInertia( IGestureRecognizer *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static HRESULT WINAPI recognizer_CompleteGesture( IGestureRecognizer *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static HRESULT WINAPI recognizer_add_Tapped( IGestureRecognizer *iface,
                                             ITypedEventHandler_GestureRecognizer_TappedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_TAPPED, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_Tapped( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_TAPPED], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_RightTapped( IGestureRecognizer *iface,
                                                  ITypedEventHandler_GestureRecognizer_RightTappedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_RIGHT_TAPPED, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_RightTapped( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_RIGHT_TAPPED], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_Holding( IGestureRecognizer *iface,
                                              ITypedEventHandler_GestureRecognizer_HoldingEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_HOLDING, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_Holding( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_HOLDING], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_Dragging( IGestureRecognizer *iface,
                                               ITypedEventHandler_GestureRecognizer_DraggingEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_DRAGGING, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_Dragging( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_DRAGGING], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_ManipulationStarted( IGestureRecognizer *iface,
                                                          ITypedEventHandler_GestureRecognizer_ManipulationStartedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_MANIPULATION_STARTED, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_ManipulationStarted( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_MANIPULATION_STARTED], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_ManipulationUpdated( IGestureRecognizer *iface,
                                                          ITypedEventHandler_GestureRecognizer_ManipulationUpdatedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_MANIPULATION_UPDATED, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_ManipulationUpdated( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_MANIPULATION_UPDATED], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_ManipulationInertiaStarting( IGestureRecognizer *iface,
                                                                  ITypedEventHandler_GestureRecognizer_ManipulationInertiaStartingEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_MANIPULATION_INERTIA_STARTING, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_ManipulationInertiaStarting( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_MANIPULATION_INERTIA_STARTING], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_ManipulationCompleted( IGestureRecognizer *iface,
                                                            ITypedEventHandler_GestureRecognizer_ManipulationCompletedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_MANIPULATION_COMPLETED, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_ManipulationCompleted( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_MANIPULATION_COMPLETED], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static HRESULT WINAPI recognizer_add_CrossSliding( IGestureRecognizer *iface,
                                                   ITypedEventHandler_GestureRecognizer_CrossSlidingEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return add_handler( impl_from_IGestureRecognizer( iface ), EVENT_CROSS_SLIDING, (IUnknown *)handler, token );
}

static HRESULT WINAPI recognizer_remove_CrossSliding( IGestureRecognizer *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &impl_from_IGestureRecognizer( iface )->handlers[EVENT_CROSS_SLIDING], &impl_from_IGestureRecognizer( iface )->cs, token );
}

static const IGestureRecognizerVtbl recognizer_vtbl =
{
    recognizer_QueryInterface,
    recognizer_AddRef,
    recognizer_Release,
    recognizer_GetIids,
    recognizer_GetRuntimeClassName,
    recognizer_GetTrustLevel,
    recognizer_get_GestureSettings,
    recognizer_put_GestureSettings,
    recognizer_get_IsInertial,
    recognizer_get_IsActive,
    recognizer_get_ShowGestureFeedback,
    recognizer_put_ShowGestureFeedback,
    recognizer_get_PivotCenter,
    recognizer_put_PivotCenter,
    recognizer_get_PivotRadius,
    recognizer_put_PivotRadius,
    recognizer_get_InertiaTranslationDeceleration,
    recognizer_put_InertiaTranslationDeceleration,
    recognizer_get_InertiaRotationDeceleration,
    recognizer_put_InertiaRotationDeceleration,
    recognizer_get_InertiaExpansionDeceleration,
    recognizer_put_InertiaExpansionDeceleration,
    recognizer_get_InertiaTranslationDisplacement,
    recognizer_put_InertiaTranslationDisplacement,
    recognizer_get_InertiaRotationAngle,
    recognizer_put_InertiaRotationAngle,
    recognizer_get_InertiaExpansion,
    recognizer_put_InertiaExpansion,
    recognizer_get_ManipulationExact,
    recognizer_put_ManipulationExact,
    recognizer_get_CrossSlideThresholds,
    recognizer_put_CrossSlideThresholds,
    recognizer_get_CrossSlideHorizontally,
    recognizer_put_CrossSlideHorizontally,
    recognizer_get_CrossSlideExact,
    recognizer_put_CrossSlideExact,
    recognizer_get_AutoProcessInertia,
    recognizer_put_AutoProcessInertia,
    recognizer_get_MouseWheelParameters,
    recognizer_CanBeDoubleTap,
    recognizer_ProcessDownEvent,
    recognizer_ProcessMoveEvents,
    recognizer_ProcessUpEvent,
    recognizer_ProcessMouseWheelEvent,
    recognizer_ProcessInertia,
    recognizer_CompleteGesture,
    recognizer_add_Tapped,
    recognizer_remove_Tapped,
    recognizer_add_RightTapped,
    recognizer_remove_RightTapped,
    recognizer_add_Holding,
    recognizer_remove_Holding,
    recognizer_add_Dragging,
    recognizer_remove_Dragging,
    recognizer_add_ManipulationStarted,
    recognizer_remove_ManipulationStarted,
    recognizer_add_ManipulationUpdated,
    recognizer_remove_ManipulationUpdated,
    recognizer_add_ManipulationInertiaStarting,
    recognizer_remove_ManipulationInertiaStarting,
    recognizer_add_ManipulationCompleted,
    recognizer_remove_ManipulationCompleted,
    recognizer_add_CrossSliding,
    recognizer_remove_CrossSliding,
};

DEFINE_IINSPECTABLE( recognizer2, IGestureRecognizer2, struct recognizer, IGestureRecognizer_iface )

static HRESULT WINAPI recognizer2_get_TapMinContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->tap_min;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_TapMinContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->tap_min = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_TapMaxContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->tap_max;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_TapMaxContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->tap_max = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_HoldMinContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->hold_min;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_HoldMinContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->hold_min = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_HoldMaxContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->hold_max;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_HoldMaxContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->hold_max = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_HoldRadius( IGestureRecognizer2 *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->hold_radius;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_HoldRadius( IGestureRecognizer2 *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->hold_radius = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_HoldStartDelay( IGestureRecognizer2 *iface, TimeSpan *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->hold_delay;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_HoldStartDelay( IGestureRecognizer2 *iface, TimeSpan value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %I64d.\n", iface, value.Duration );
    impl->hold_delay = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_TranslationMinContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->translation_min;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_TranslationMinContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->translation_min = value;
    return S_OK;
}

static HRESULT WINAPI recognizer2_get_TranslationMaxContactCount( IGestureRecognizer2 *iface, UINT32 *value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->translation_max;
    return S_OK;
}

static HRESULT WINAPI recognizer2_put_TranslationMaxContactCount( IGestureRecognizer2 *iface, UINT32 value )
{
    struct recognizer *impl = impl_from_IGestureRecognizer2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    impl->translation_max = value;
    return S_OK;
}

static const IGestureRecognizer2Vtbl recognizer2_vtbl =
{
    recognizer2_QueryInterface,
    recognizer2_AddRef,
    recognizer2_Release,
    recognizer2_GetIids,
    recognizer2_GetRuntimeClassName,
    recognizer2_GetTrustLevel,
    recognizer2_get_TapMinContactCount,
    recognizer2_put_TapMinContactCount,
    recognizer2_get_TapMaxContactCount,
    recognizer2_put_TapMaxContactCount,
    recognizer2_get_HoldMinContactCount,
    recognizer2_put_HoldMinContactCount,
    recognizer2_get_HoldMaxContactCount,
    recognizer2_put_HoldMaxContactCount,
    recognizer2_get_HoldRadius,
    recognizer2_put_HoldRadius,
    recognizer2_get_HoldStartDelay,
    recognizer2_put_HoldStartDelay,
    recognizer2_get_TranslationMinContactCount,
    recognizer2_put_TranslationMinContactCount,
    recognizer2_get_TranslationMaxContactCount,
    recognizer2_put_TranslationMaxContactCount,
};

/* an object of its own for the program, that lives as long as the recognizer */
static inline struct recognizer *impl_from_IMouseWheelParameters( IMouseWheelParameters *iface )
{
    return CONTAINING_RECORD( iface, struct recognizer, IMouseWheelParameters_iface );
}

static HRESULT WINAPI wheel_QueryInterface( IMouseWheelParameters *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMouseWheelParameters ))
    {
        IMouseWheelParameters_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI wheel_AddRef( IMouseWheelParameters *iface )
{
    return IGestureRecognizer_AddRef( &impl_from_IMouseWheelParameters( iface )->IGestureRecognizer_iface );
}

static ULONG WINAPI wheel_Release( IMouseWheelParameters *iface )
{
    return IGestureRecognizer_Release( &impl_from_IMouseWheelParameters( iface )->IGestureRecognizer_iface );
}

static HRESULT WINAPI wheel_GetIids( IMouseWheelParameters *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI wheel_GetRuntimeClassName( IMouseWheelParameters *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.MouseWheelParameters";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI wheel_GetTrustLevel( IMouseWheelParameters *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI wheel_get_CharTranslation( IMouseWheelParameters *iface, Point *value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->char_translation;
    return S_OK;
}

static HRESULT WINAPI wheel_put_CharTranslation( IMouseWheelParameters *iface, Point value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value (%f,%f).\n", iface, value.X, value.Y );
    impl->char_translation = value;
    return S_OK;
}

static HRESULT WINAPI wheel_get_DeltaScale( IMouseWheelParameters *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->delta_scale;
    return S_OK;
}

static HRESULT WINAPI wheel_put_DeltaScale( IMouseWheelParameters *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->delta_scale = value;
    return S_OK;
}

static HRESULT WINAPI wheel_get_DeltaRotationAngle( IMouseWheelParameters *iface, FLOAT *value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->delta_rotation;
    return S_OK;
}

static HRESULT WINAPI wheel_put_DeltaRotationAngle( IMouseWheelParameters *iface, FLOAT value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    impl->delta_rotation = value;
    return S_OK;
}

static HRESULT WINAPI wheel_get_PageTranslation( IMouseWheelParameters *iface, Point *value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->page_translation;
    return S_OK;
}

static HRESULT WINAPI wheel_put_PageTranslation( IMouseWheelParameters *iface, Point value )
{
    struct recognizer *impl = impl_from_IMouseWheelParameters( iface );

    TRACE( "iface %p, value (%f,%f).\n", iface, value.X, value.Y );
    impl->page_translation = value;
    return S_OK;
}

static const IMouseWheelParametersVtbl wheel_vtbl =
{
    wheel_QueryInterface,
    wheel_AddRef,
    wheel_Release,
    wheel_GetIids,
    wheel_GetRuntimeClassName,
    wheel_GetTrustLevel,
    wheel_get_CharTranslation,
    wheel_put_CharTranslation,
    wheel_get_DeltaScale,
    wheel_put_DeltaScale,
    wheel_get_DeltaRotationAngle,
    wheel_put_DeltaRotationAngle,
    wheel_get_PageTranslation,
    wheel_put_PageTranslation,
};

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.GestureRecognizer";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct recognizer *impl;
    unsigned int i;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IGestureRecognizer_iface.lpVtbl = &recognizer_vtbl;
    impl->IGestureRecognizer2_iface.lpVtbl = &recognizer2_vtbl;
    impl->IMouseWheelParameters_iface.lpVtbl = &wheel_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IGestureRecognizer_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": recognizer.cs");
    for (i = 0; i < EVENT_COUNT; i++) list_init( &impl->handlers[i] );
    impl->feedback = TRUE;
    impl->auto_inertia = TRUE;
    impl->char_translation.X = impl->char_translation.Y = 16.0f;
    impl->page_translation.X = impl->page_translation.Y = 16.0f;
    impl->delta_scale = 1.1f;
    impl->delta_rotation = 15.0f;
    *instance = (IInspectable *)&impl->IGestureRecognizer_iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static IActivationFactory gesture_recognizer = { &factory_vtbl };
IActivationFactory *gesture_recognizer_factory = &gesture_recognizer;

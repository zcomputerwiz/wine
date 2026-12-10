/* WinRT Windows.UI.Input.Inking.InkStrokeContainer Implementation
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

/* A stroke container keeps the strokes it is given. Nothing makes strokes yet (no ink input, no stroke builder), so a
 * container is empty in practice; selection by line, moving, the clipboard, saving and loading are not implemented. */

struct container
{
    IInkStrokeContainer IInkStrokeContainer_iface;
    IInkStrokeContainer2 IInkStrokeContainer2_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IInkStroke **strokes;
    UINT32 count;
    UINT32 capacity;
};

static inline struct container *impl_from_IInkStrokeContainer( IInkStrokeContainer *iface )
{
    return CONTAINING_RECORD( iface, struct container, IInkStrokeContainer_iface );
}

static HRESULT WINAPI container_QueryInterface( IInkStrokeContainer *iface, REFIID iid, void **out )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IInkStrokeContainer ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeContainer_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStrokeContainer2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeContainer2_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI container_AddRef( IInkStrokeContainer *iface )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    return InterlockedIncrement( &impl->ref );
}

static void release_strokes( struct container *impl )
{
    while (impl->count) IInkStroke_Release( impl->strokes[--impl->count] );
}

static ULONG WINAPI container_Release( IInkStrokeContainer *iface )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        release_strokes( impl );
        free( impl->strokes );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI container_GetIids( IInkStrokeContainer *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_GetRuntimeClassName( IInkStrokeContainer *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkStrokeContainer";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI container_GetTrustLevel( IInkStrokeContainer *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static void union_rect( Rect *out, const Rect *rect, BOOL *empty )
{
    FLOAT right, bottom;

    if (*empty)
    {
        *out = *rect;
        *empty = FALSE;
        return;
    }
    right = max( out->X + out->Width, rect->X + rect->Width );
    bottom = max( out->Y + out->Height, rect->Y + rect->Height );
    out->X = min( out->X, rect->X );
    out->Y = min( out->Y, rect->Y );
    out->Width = right - out->X;
    out->Height = bottom - out->Y;
}

static HRESULT WINAPI container_get_BoundingRect( IInkStrokeContainer *iface, Rect *value )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    BOOL empty = TRUE;
    Rect rect;
    UINT32 i;

    TRACE( "iface %p, value %p.\n", iface, value );

    memset( value, 0, sizeof(*value) );
    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++)
        if (SUCCEEDED(IInkStroke_get_BoundingRect( impl->strokes[i], &rect ))) union_rect( value, &rect, &empty );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT add_stroke( struct container *impl, IInkStroke *stroke )
{
    IInkStroke **strokes;
    UINT32 capacity;

    if (impl->count == impl->capacity)
    {
        capacity = max( 8, impl->capacity * 2 );
        if (!(strokes = realloc( impl->strokes, capacity * sizeof(*strokes) ))) return E_OUTOFMEMORY;
        impl->strokes = strokes;
        impl->capacity = capacity;
    }
    IInkStroke_AddRef( (impl->strokes[impl->count++] = stroke) );
    return S_OK;
}

static HRESULT WINAPI container_AddStroke( IInkStrokeContainer *iface, IInkStroke *stroke )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    HRESULT hr;

    TRACE( "iface %p, stroke %p.\n", iface, stroke );

    if (!stroke) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = add_stroke( impl, stroke );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI container_DeleteSelected( IInkStrokeContainer *iface, Rect *invalidated_rect )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    boolean selected;
    BOOL empty = TRUE;
    UINT32 i, kept;
    Rect rect;

    TRACE( "iface %p, invalidated_rect %p.\n", iface, invalidated_rect );

    memset( invalidated_rect, 0, sizeof(*invalidated_rect) );
    EnterCriticalSection( &impl->cs );
    for (i = kept = 0; i < impl->count; i++)
    {
        if (SUCCEEDED(IInkStroke_get_Selected( impl->strokes[i], &selected )) && selected)
        {
            if (SUCCEEDED(IInkStroke_get_BoundingRect( impl->strokes[i], &rect ))) union_rect( invalidated_rect, &rect, &empty );
            IInkStroke_Release( impl->strokes[i] );
        }
        else impl->strokes[kept++] = impl->strokes[i];
    }
    impl->count = kept;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI container_MoveSelected( IInkStrokeContainer *iface, Point translation, Rect *invalidated_rectangle )
{
    FIXME( "iface %p, translation (%f, %f), invalidated_rectangle %p stub!\n", iface, translation.X, translation.Y, invalidated_rectangle );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_SelectWithPolyLine( IInkStrokeContainer *iface, IIterable_Point *polyline, Rect *invalidated_rectangle )
{
    FIXME( "iface %p, polyline %p, invalidated_rectangle %p stub!\n", iface, polyline, invalidated_rectangle );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_SelectWithLine( IInkStrokeContainer *iface, Point from, Point to, Rect *invalidated_rectangle )
{
    FIXME( "iface %p, from (%f, %f), to (%f, %f), invalidated_rectangle %p stub!\n", iface, from.X, from.Y, to.X, to.Y,
           invalidated_rectangle );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_CopySelectedToClipboard( IInkStrokeContainer *iface )
{
    FIXME( "iface %p stub!\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_PasteFromClipboard( IInkStrokeContainer *iface, Point position, Rect *invalidated_rectangle )
{
    FIXME( "iface %p, position (%f, %f), invalidated_rectangle %p stub!\n", iface, position.X, position.Y, invalidated_rectangle );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_CanPasteFromClipboard( IInkStrokeContainer *iface, boolean *can_paste )
{
    FIXME( "iface %p, can_paste %p semi-stub!\n", iface, can_paste );
    *can_paste = FALSE;
    return S_OK;
}

static HRESULT WINAPI container_LoadAsync( IInkStrokeContainer *iface, IInputStream *input_stream,
                                           IAsyncActionWithProgress_UINT64 **load_action )
{
    FIXME( "iface %p, input_stream %p, load_action %p stub!\n", iface, input_stream, load_action );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_SaveAsync( IInkStrokeContainer *iface, IOutputStream *output_stream,
                                           IAsyncOperationWithProgress_UINT32_UINT32 **output_stream_operation )
{
    FIXME( "iface %p, output_stream %p, output_stream_operation %p stub!\n", iface, output_stream, output_stream_operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_UpdateRecognitionResults( IInkStrokeContainer *iface,
                                                          IVectorView_InkRecognitionResult *recognition_results )
{
    FIXME( "iface %p, recognition_results %p stub!\n", iface, recognition_results );
    return E_NOTIMPL;
}

static HRESULT WINAPI container_GetStrokes( IInkStrokeContainer *iface, IVectorView_InkStroke **stroke_view )
{
    struct container *impl = impl_from_IInkStrokeContainer( iface );
    HRESULT hr;

    TRACE( "iface %p, stroke_view %p.\n", iface, stroke_view );

    EnterCriticalSection( &impl->cs );
    hr = vector_view_create( &stroke_vector_iids, (IInspectable **)impl->strokes, impl->count, (void **)stroke_view );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI container_GetRecognitionResults( IInkStrokeContainer *iface,
                                                       IVectorView_InkRecognitionResult **recognition_results )
{
    TRACE( "iface %p, recognition_results %p.\n", iface, recognition_results );
    return vector_view_create( &recognition_vector_iids, NULL, 0, (void **)recognition_results );
}

static const struct IInkStrokeContainerVtbl container_vtbl =
{
    container_QueryInterface,
    container_AddRef,
    container_Release,
    /* IInspectable methods */
    container_GetIids,
    container_GetRuntimeClassName,
    container_GetTrustLevel,
    /* IInkStrokeContainer methods */
    container_get_BoundingRect,
    container_AddStroke,
    container_DeleteSelected,
    container_MoveSelected,
    container_SelectWithPolyLine,
    container_SelectWithLine,
    container_CopySelectedToClipboard,
    container_PasteFromClipboard,
    container_CanPasteFromClipboard,
    container_LoadAsync,
    container_SaveAsync,
    container_UpdateRecognitionResults,
    container_GetStrokes,
    container_GetRecognitionResults,
};

DEFINE_IINSPECTABLE( container2, IInkStrokeContainer2, struct container, IInkStrokeContainer_iface )

static HRESULT WINAPI container2_AddStrokes( IInkStrokeContainer2 *iface, IIterable_InkStroke *strokes )
{
    struct container *impl = impl_from_IInkStrokeContainer2( iface );
    IIterator_InkStroke *iterator;
    boolean has_current;
    IInkStroke *stroke;
    HRESULT hr;

    TRACE( "iface %p, strokes %p.\n", iface, strokes );

    if (!strokes) return E_POINTER;
    if (FAILED(hr = IIterable_InkStroke_First( strokes, &iterator ))) return hr;
    EnterCriticalSection( &impl->cs );
    hr = IIterator_InkStroke_get_HasCurrent( iterator, &has_current );
    while (SUCCEEDED(hr) && has_current)
    {
        if (FAILED(hr = IIterator_InkStroke_get_Current( iterator, &stroke ))) break;
        hr = stroke ? add_stroke( impl, stroke ) : E_INVALIDARG;
        if (stroke) IInkStroke_Release( stroke );
        if (SUCCEEDED(hr)) hr = IIterator_InkStroke_MoveNext( iterator, &has_current );
    }
    LeaveCriticalSection( &impl->cs );
    IIterator_InkStroke_Release( iterator );
    return hr;
}

static HRESULT WINAPI container2_Clear( IInkStrokeContainer2 *iface )
{
    struct container *impl = impl_from_IInkStrokeContainer2( iface );

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    release_strokes( impl );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IInkStrokeContainer2Vtbl container2_vtbl =
{
    container2_QueryInterface,
    container2_AddRef,
    container2_Release,
    /* IInspectable methods */
    container2_GetIids,
    container2_GetRuntimeClassName,
    container2_GetTrustLevel,
    /* IInkStrokeContainer2 methods */
    container2_AddStrokes,
    container2_Clear,
};

HRESULT stroke_container_create( IInkStrokeContainer **out )
{
    struct container *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkStrokeContainer_iface.lpVtbl = &container_vtbl;
    impl->IInkStrokeContainer2_iface.lpVtbl = &container2_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": container.cs");

    *out = &impl->IInkStrokeContainer_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

/* the class factory */

struct factory
{
    IActivationFactory IActivationFactory_iface;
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
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IInspectable_AddRef( (*out = &impl->IActivationFactory_iface) );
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
    return stroke_container_create( (IInkStrokeContainer **)instance );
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

static struct factory factory =
{
    {&factory_vtbl},
    1,
};

IActivationFactory *stroke_container_factory = &factory.IActivationFactory_iface;

/* Windows.UI.Composition: visuals, their children and clips
 *
 * Copyright 2026-2027 WineExplorer contributors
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

#include <math.h>

#include "composition_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/* A visual here is one of dcomp's: that one has its place, opacity, clip and children. What a sprite's brush shows is on a visual
 * of its own below the children, because the size of a picture is not that of what is on it. */
struct visual
{
    struct comp_object obj;
    ISpriteVisual ISpriteVisual_iface;
    IContainerVisual IContainerVisual_iface;
    IVisual IVisual_iface;
    IVisual2 IVisual2_iface;
    enum visual_type type;

    struct list entry;                  /* in the parent's children */
    struct list children;               /* from the bottom to the top, references */
    int child_count;
    struct visual *parent;              /* no reference: a parent lets its children go before it ends */
    BOOL is_root;                       /* of a target */

    struct comp_brush *brush;           /* a reference, or NULL */
    ICompositionBrush *other_brush;     /* one that is not ours, not shown; a reference */
    struct inset_clip *clip;            /* a reference, or NULL */
    ICompositionClip *other_clip;       /* likewise */

    IDCompositionVisual3 *dcomp_visual;
    IDCompositionVisual2 *dcomp_content;
    BOOL children_changed;

    Vector2 anchor_point, size, relative_size;
    Vector3 center_point, offset, rotation_axis, scale, relative_offset;
    Quaternion orientation;
    Matrix4x4 transform;
    CompositionBackfaceVisibility backface_visibility;
    CompositionBorderMode border_mode;
    CompositionCompositeMode composite_mode;
    IVisual *parent_for_transform;
    boolean is_visible;
    FLOAT opacity, rotation_angle;
};

struct inset_clip
{
    struct comp_object obj;
    IInsetClip IInsetClip_iface;
    ICompositionClip ICompositionClip_iface;
    FLOAT left, top, right, bottom;
};

D2D_MATRIX_3X2_F matrix_scale_rotate( float scale_x, float scale_y, float angle, float center_x, float center_y )
{
    float s = sinf( angle ), c = cosf( angle );
    D2D_MATRIX_3X2_F m = matrix_make( scale_x, 0.0f, 0.0f, scale_y, -center_x * scale_x, -center_y * scale_y );

    return matrix_multiply( m, matrix_make( c, s, -s, c, center_x, center_y ) );
}

/*
 * InsetClip
 */

DEFINE_COMP_INTERFACE( inset_clip, IInsetClip, struct inset_clip )
DEFINE_COMP_PROPERTY( inset_clip, IInsetClip, struct inset_clip, BottomInset, FLOAT, bottom )
DEFINE_COMP_PROPERTY( inset_clip, IInsetClip, struct inset_clip, LeftInset, FLOAT, left )
DEFINE_COMP_PROPERTY( inset_clip, IInsetClip, struct inset_clip, RightInset, FLOAT, right )
DEFINE_COMP_PROPERTY( inset_clip, IInsetClip, struct inset_clip, TopInset, FLOAT, top )

static const IInsetClipVtbl inset_clip_vtbl =
{
    COMP_INTERFACE_METHODS( inset_clip ),
    inset_clip_get_BottomInset, inset_clip_put_BottomInset,
    inset_clip_get_LeftInset, inset_clip_put_LeftInset,
    inset_clip_get_RightInset, inset_clip_put_RightInset,
    inset_clip_get_TopInset, inset_clip_put_TopInset,
};

DEFINE_COMP_INTERFACE( clip, ICompositionClip, struct inset_clip )

static const ICompositionClipVtbl clip_vtbl =
{
    COMP_INTERFACE_METHODS( clip ),
};

static void *inset_clip_query( struct comp_object *object, REFIID iid )
{
    struct inset_clip *impl = CONTAINING_RECORD( object, struct inset_clip, obj );

    if (IsEqualGUID( iid, &IID_IInsetClip )) return &impl->IInsetClip_iface;
    if (IsEqualGUID( iid, &IID_ICompositionClip )) return &impl->ICompositionClip_iface;
    return NULL;
}

static const struct comp_class inset_clip_class = { L"Windows.UI.Composition.InsetClip", inset_clip_query };

HRESULT inset_clip_create( struct compositor *compositor, FLOAT left, FLOAT top, FLOAT right, FLOAT bottom, IInsetClip **out )
{
    struct inset_clip *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, &inset_clip_class, (void **)&impl ))) return hr;
    impl->IInsetClip_iface.lpVtbl = &inset_clip_vtbl;
    impl->ICompositionClip_iface.lpVtbl = &clip_vtbl;
    impl->left = left;
    impl->top = top;
    impl->right = right;
    impl->bottom = bottom;
    *out = &impl->IInsetClip_iface;
    return S_OK;
}

static struct inset_clip *clip_from_iface( ICompositionClip *iface, struct compositor *compositor )
{
    struct inset_clip *impl;

    if (!iface || iface->lpVtbl != &clip_vtbl) return NULL;
    impl = impl_from_ICompositionClip( iface );
    return impl->obj.compositor == compositor ? impl : NULL;
}

/*
 * the tree, under the compositor's lock
 */

static void visual_detach( struct visual *child )
{
    struct visual *parent = child->parent;

    /* at once: a visual of dcomp has one parent, and this one may get another before the next turn */
    if (parent->dcomp_visual && child->dcomp_visual)
        IDCompositionVisual3_RemoveVisual( parent->dcomp_visual, (IDCompositionVisual *)child->dcomp_visual );
    list_remove( &child->entry );
    parent->child_count--;
    child->parent = NULL;
    compositor_changed( parent->obj.compositor );
}

BOOL visual_set_root( struct visual *visual, BOOL root )
{
    if (root && (visual->parent || visual->is_root)) return FALSE;
    visual->is_root = root;
    return TRUE;
}

static void visual_get_size( const struct visual *visual, Vector2 parent, Vector2 *size )
{
    size->X = visual->size.X + visual->relative_size.X * parent.X;
    size->Y = visual->size.Y + visual->relative_size.Y * parent.Y;
}

static BOOL is_identity( const Matrix4x4 *m )
{
    static const Matrix4x4 identity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    return !memcmp( m, &identity, sizeof(identity) );
}

static void visual_sync_place( struct visual *visual, Vector2 parent, Vector2 size )
{
    static const D2D_MATRIX_3X2_F identity = { { { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f } } };
    IDCompositionVisual3 *dcomp = visual->dcomp_visual;
    D2D_MATRIX_3X2_F m = identity;
    float angle = visual->rotation_angle;

    if (visual->rotation_axis.X || visual->rotation_axis.Y || visual->orientation.X || visual->orientation.Y)
        FIXME( "visual %p: a rotation out of the plane is not shown\n", visual );
    else
    {
        if (visual->rotation_axis.Z < 0.0f) angle = -angle;
        angle += 2.0f * atan2f( visual->orientation.Z, visual->orientation.W );
    }
    /* the order is that of Uno's Visual */
    if (!is_identity( &visual->transform ))
        m = matrix_make( visual->transform.M11, visual->transform.M12, visual->transform.M21, visual->transform.M22,
                         visual->transform.M41, visual->transform.M42 );
    if (angle || visual->scale.X != 1.0f || visual->scale.Y != 1.0f)
        m = matrix_multiply( m, matrix_scale_rotate( visual->scale.X, visual->scale.Y, angle, visual->center_point.X, visual->center_point.Y ) );

    IDCompositionVisual3_SetTransform( dcomp, &m );
    IDCompositionVisual3_SetOffsetX( dcomp, visual->offset.X + visual->relative_offset.X * parent.X - visual->anchor_point.X * size.X );
    IDCompositionVisual3_SetOffsetY( dcomp, visual->offset.Y + visual->relative_offset.Y * parent.Y - visual->anchor_point.Y * size.Y );
    IDCompositionVisual3_SetOpacity( dcomp, max( 0.0f, min( visual->opacity, 1.0f ) ) );
    IDCompositionVisual3_SetVisible( dcomp, visual->is_visible );

    if (visual->clip)
    {
        D2D_RECT_F rect;

        rect.left = visual->clip->left;
        rect.top = visual->clip->top;
        rect.right = max( rect.left, size.X - visual->clip->right );
        rect.bottom = max( rect.top, size.Y - visual->clip->bottom );
        IDCompositionVisual3_SetClip( dcomp, &rect );
    }
    else IDCompositionVisual3_SetClip_1( dcomp, NULL );
}

static HRESULT visual_sync_content( struct visual *visual, Vector2 size )
{
    IDCompositionVisual2 *dcomp = visual->dcomp_content;
    struct brush_content content = { 0 };
    HRESULT hr;

    if (!visual->brush || size.X <= 0.0f || size.Y <= 0.0f || !visual->brush->get_content( visual->brush, size, &content ))
    {
        if (dcomp) IDCompositionVisual2_SetContent( dcomp, NULL );
        return S_OK;
    }
    if (!dcomp)
    {
        if (FAILED(hr = IDCompositionDesktopDevice_CreateVisual( visual->obj.compositor->dcomp_device, &dcomp ))) return hr;
        visual->dcomp_content = dcomp;
        visual->children_changed = TRUE;
    }
    IDCompositionVisual2_SetTransform( dcomp, &content.matrix );
    IDCompositionVisual2_SetBitmapInterpolationMode( dcomp, content.nearest ? DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                                                            : DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR );
    if (content.clipped) IDCompositionVisual2_SetClip( dcomp, &content.clip );
    else IDCompositionVisual2_SetClip_1( dcomp, NULL );
    return IDCompositionVisual2_SetContent( dcomp, content.content );
}

/* Gives dcomp what this visual and those below it are now; a visual gets its counterpart when it is first shown. */
HRESULT visual_sync( struct visual *visual, Vector2 parent_size, IDCompositionVisual **out )
{
    IDCompositionVisual *dcomp_child;
    struct visual *child;
    Vector2 size;
    HRESULT hr;

    if (!visual->dcomp_visual)
    {
        IDCompositionVisual2 *dcomp;

        if (FAILED(hr = IDCompositionDesktopDevice_CreateVisual( visual->obj.compositor->dcomp_device, &dcomp ))) return hr;
        hr = IDCompositionVisual2_QueryInterface( dcomp, &IID_IDCompositionVisual3, (void **)&visual->dcomp_visual );
        IDCompositionVisual2_Release( dcomp );
        if (FAILED(hr)) return hr;
        visual->children_changed = TRUE;
    }

    visual_get_size( visual, parent_size, &size );
    visual_sync_place( visual, parent_size, size );
    if (FAILED(hr = visual_sync_content( visual, size ))) return hr;

    if (visual->children_changed)
    {
        IDCompositionVisual3_RemoveAllVisuals( visual->dcomp_visual );
        if (visual->dcomp_content)
            IDCompositionVisual3_AddVisual( visual->dcomp_visual, (IDCompositionVisual *)visual->dcomp_content, TRUE, NULL );
    }
    LIST_FOR_EACH_ENTRY( child, &visual->children, struct visual, entry )
    {
        if (FAILED(hr = visual_sync( child, size, &dcomp_child ))) return hr;
        /* above, without a neighbour: on top of those that are there */
        if (visual->children_changed
                && FAILED(hr = IDCompositionVisual3_AddVisual( visual->dcomp_visual, dcomp_child, TRUE, NULL )))
            return hr;
    }
    visual->children_changed = FALSE;
    *out = (IDCompositionVisual *)visual->dcomp_visual;
    return S_OK;
}

/*
 * ISpriteVisual
 */

DEFINE_COMP_INTERFACE( sprite, ISpriteVisual, struct visual )

static HRESULT WINAPI sprite_get_Brush( ISpriteVisual *iface, ICompositionBrush **value )
{
    struct visual *impl = impl_from_ISpriteVisual( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    *value = impl->brush ? &impl->brush->ICompositionBrush_iface : impl->other_brush;
    if (*value) ICompositionBrush_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_put_Brush( ISpriteVisual *iface, ICompositionBrush *value )
{
    struct visual *impl = impl_from_ISpriteVisual( iface );
    struct comp_brush *brush = brush_from_iface( value, impl->obj.compositor ), *old_brush;
    ICompositionBrush *old_other;

    TRACE( "iface %p, value %p\n", iface, value );

    if (value && !brush) FIXME( "brush %p is not shown: another kind, or of another compositor\n", value );
    /* it may be another compositor's: its AddRef and Release run outside the lock */
    if (value) ICompositionBrush_AddRef( value );
    EnterCriticalSection( &impl->obj.compositor->cs );
    old_brush = impl->brush;
    old_other = impl->other_brush;
    impl->brush = brush;
    impl->other_brush = brush ? NULL : value;
    compositor_changed( impl->obj.compositor );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    if (old_brush) comp_object_release( &old_brush->obj );
    if (old_other) ICompositionBrush_Release( old_other );
    return S_OK;
}

static const ISpriteVisualVtbl sprite_vtbl =
{
    COMP_INTERFACE_METHODS( sprite ),
    sprite_get_Brush, sprite_put_Brush,
};

/*
 * IContainerVisual and its IVisualCollection
 */

struct visual_collection
{
    struct comp_object obj;
    IVisualCollection IVisualCollection_iface;
    struct visual *visual;              /* a reference */
};

static const IVisualVtbl visual_vtbl;
static inline struct visual *impl_from_IVisual( IVisual *iface );

DEFINE_COMP_INTERFACE( collection, IVisualCollection, struct visual_collection )

static HRESULT WINAPI collection_get_Count( IVisualCollection *iface, INT32 *value )
{
    struct visual_collection *impl = impl_from_IVisualCollection( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    *value = impl->visual->child_count;
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

/* The child goes above or below its new sibling, without one to the top or the bottom. */
static HRESULT collection_insert( IVisualCollection *iface, IVisual *child_iface, IVisual *sibling_iface, BOOL above )
{
    struct visual *parent = impl_from_IVisualCollection( iface )->visual, *child, *sibling = NULL, *cur;
    struct compositor *compositor = parent->obj.compositor;
    HRESULT hr = S_OK;

    TRACE( "iface %p, child %p, sibling %p, above %d\n", iface, child_iface, sibling_iface, above );

    if (!child_iface || child_iface->lpVtbl != &visual_vtbl) return E_INVALIDARG;
    if (sibling_iface && sibling_iface->lpVtbl != &visual_vtbl) return E_INVALIDARG;
    child = impl_from_IVisual( child_iface );
    if (sibling_iface) sibling = impl_from_IVisual( sibling_iface );
    if (child->obj.compositor != compositor) return E_ACCESSDENIED;

    EnterCriticalSection( &compositor->cs );
    for (cur = parent; cur && cur != child; cur = cur->parent) ;
    if (cur || child->parent || child->is_root || (sibling && sibling->parent != parent)) hr = E_INVALIDARG;
    else
    {
        if (!sibling && above) list_add_tail( &parent->children, &child->entry );
        else if (!sibling) list_add_head( &parent->children, &child->entry );
        else if (above) list_add_after( &sibling->entry, &child->entry );
        else list_add_before( &sibling->entry, &child->entry );
        child->parent = parent;
        comp_object_addref( &child->obj );
        parent->child_count++;
        parent->children_changed = TRUE;
        compositor_changed( compositor );
    }
    LeaveCriticalSection( &compositor->cs );
    return hr;
}

static HRESULT WINAPI collection_InsertAbove( IVisualCollection *iface, IVisual *child, IVisual *sibling )
{
    return sibling ? collection_insert( iface, child, sibling, TRUE ) : E_INVALIDARG;
}

static HRESULT WINAPI collection_InsertAtBottom( IVisualCollection *iface, IVisual *child )
{
    return collection_insert( iface, child, NULL, FALSE );
}

static HRESULT WINAPI collection_InsertAtTop( IVisualCollection *iface, IVisual *child )
{
    return collection_insert( iface, child, NULL, TRUE );
}

static HRESULT WINAPI collection_InsertBelow( IVisualCollection *iface, IVisual *child, IVisual *sibling )
{
    return sibling ? collection_insert( iface, child, sibling, FALSE ) : E_INVALIDARG;
}

static HRESULT WINAPI collection_Remove( IVisualCollection *iface, IVisual *child_iface )
{
    struct visual *parent = impl_from_IVisualCollection( iface )->visual, *child;
    BOOL found;

    TRACE( "iface %p, child %p\n", iface, child_iface );

    if (!child_iface || child_iface->lpVtbl != &visual_vtbl) return E_INVALIDARG;
    child = impl_from_IVisual( child_iface );
    EnterCriticalSection( &parent->obj.compositor->cs );
    if ((found = child->parent == parent)) visual_detach( child );
    LeaveCriticalSection( &parent->obj.compositor->cs );
    if (!found) return E_INVALIDARG;
    comp_object_release( &child->obj );
    return S_OK;
}

static void visual_remove_children( struct visual *visual )
{
    struct compositor *compositor = visual->obj.compositor;
    struct visual *child;

    for (;;)
    {
        EnterCriticalSection( &compositor->cs );
        child = list_empty( &visual->children ) ? NULL : LIST_ENTRY( list_head( &visual->children ), struct visual, entry );
        if (child) visual_detach( child );
        LeaveCriticalSection( &compositor->cs );
        if (!child) break;
        comp_object_release( &child->obj );
    }
}

static HRESULT WINAPI collection_RemoveAll( IVisualCollection *iface )
{
    TRACE( "iface %p\n", iface );
    visual_remove_children( impl_from_IVisualCollection( iface )->visual );
    return S_OK;
}

static const IVisualCollectionVtbl collection_vtbl =
{
    COMP_INTERFACE_METHODS( collection ),
    collection_get_Count,
    collection_InsertAbove, collection_InsertAtBottom, collection_InsertAtTop, collection_InsertBelow,
    collection_Remove, collection_RemoveAll,
};

static void *collection_query( struct comp_object *object, REFIID iid )
{
    struct visual_collection *impl = CONTAINING_RECORD( object, struct visual_collection, obj );

    return IsEqualGUID( iid, &IID_IVisualCollection ) ? &impl->IVisualCollection_iface : NULL;
}

static void collection_destroy( struct comp_object *object )
{
    comp_object_release( &CONTAINING_RECORD( object, struct visual_collection, obj )->visual->obj );
}

static const struct comp_class collection_class =
{
    L"Windows.UI.Composition.VisualCollection", collection_query, collection_destroy,
};

DEFINE_COMP_INTERFACE( container, IContainerVisual, struct visual )

static HRESULT WINAPI container_get_Children( IContainerVisual *iface, IVisualCollection **value )
{
    struct visual *visual = impl_from_IContainerVisual( iface );
    struct visual_collection *impl;
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = comp_object_create( sizeof(*impl), visual->obj.compositor, &collection_class, (void **)&impl ))) return hr;
    impl->IVisualCollection_iface.lpVtbl = &collection_vtbl;
    impl->visual = visual;
    comp_object_addref( &visual->obj );
    *value = &impl->IVisualCollection_iface;
    return S_OK;
}

static const IContainerVisualVtbl container_vtbl =
{
    COMP_INTERFACE_METHODS( container ),
    container_get_Children,
};

/*
 * IVisual and IVisual2
 */

DEFINE_COMP_INTERFACE( visual, IVisual, struct visual )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, AnchorPoint, Vector2, anchor_point )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, BackfaceVisibility, CompositionBackfaceVisibility, backface_visibility )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, BorderMode, CompositionBorderMode, border_mode )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, CenterPoint, Vector3, center_point )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, CompositeMode, CompositionCompositeMode, composite_mode )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, IsVisible, boolean, is_visible )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, Offset, Vector3, offset )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, Opacity, FLOAT, opacity )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, Orientation, Quaternion, orientation )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, RotationAngle, FLOAT, rotation_angle )
DEFINE_COMP_DEGREES( visual, IVisual )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, RotationAxis, Vector3, rotation_axis )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, Scale, Vector3, scale )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, Size, Vector2, size )
DEFINE_COMP_PROPERTY( visual, IVisual, struct visual, TransformMatrix, Matrix4x4, transform )

static HRESULT WINAPI visual_get_Clip( IVisual *iface, ICompositionClip **value )
{
    struct visual *impl = impl_from_IVisual( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    *value = impl->clip ? &impl->clip->ICompositionClip_iface : impl->other_clip;
    if (*value) ICompositionClip_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI visual_put_Clip( IVisual *iface, ICompositionClip *value )
{
    struct visual *impl = impl_from_IVisual( iface );
    struct inset_clip *clip = clip_from_iface( value, impl->obj.compositor ), *old_clip;
    ICompositionClip *old_other;

    TRACE( "iface %p, value %p\n", iface, value );

    if (value && !clip) FIXME( "clip %p is kept but not applied\n", value );
    if (value) ICompositionClip_AddRef( value );
    EnterCriticalSection( &impl->obj.compositor->cs );
    old_clip = impl->clip;
    old_other = impl->other_clip;
    impl->clip = clip;
    impl->other_clip = clip ? NULL : value;
    compositor_changed( impl->obj.compositor );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    if (old_clip) comp_object_release( &old_clip->obj );
    if (old_other) ICompositionClip_Release( old_other );
    return S_OK;
}

static HRESULT WINAPI visual_get_Parent( IVisual *iface, IContainerVisual **value )
{
    struct visual *impl = impl_from_IVisual( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    if ((*value = impl->parent ? &impl->parent->IContainerVisual_iface : NULL)) IContainerVisual_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static const IVisualVtbl visual_vtbl =
{
    COMP_INTERFACE_METHODS( visual ),
    visual_get_AnchorPoint, visual_put_AnchorPoint,
    visual_get_BackfaceVisibility, visual_put_BackfaceVisibility,
    visual_get_BorderMode, visual_put_BorderMode,
    visual_get_CenterPoint, visual_put_CenterPoint,
    visual_get_Clip, visual_put_Clip,
    visual_get_CompositeMode, visual_put_CompositeMode,
    visual_get_IsVisible, visual_put_IsVisible,
    visual_get_Offset, visual_put_Offset,
    visual_get_Opacity, visual_put_Opacity,
    visual_get_Orientation, visual_put_Orientation,
    visual_get_Parent,
    visual_get_RotationAngle, visual_put_RotationAngle,
    visual_get_RotationAngleInDegrees, visual_put_RotationAngleInDegrees,
    visual_get_RotationAxis, visual_put_RotationAxis,
    visual_get_Scale, visual_put_Scale,
    visual_get_Size, visual_put_Size,
    visual_get_TransformMatrix, visual_put_TransformMatrix,
};

DEFINE_COMP_INTERFACE( visual2, IVisual2, struct visual )
DEFINE_COMP_PROPERTY( visual2, IVisual2, struct visual, RelativeOffsetAdjustment, Vector3, relative_offset )
DEFINE_COMP_PROPERTY( visual2, IVisual2, struct visual, RelativeSizeAdjustment, Vector2, relative_size )

static HRESULT WINAPI visual2_get_ParentForTransform( IVisual2 *iface, IVisual **value )
{
    struct visual *impl = impl_from_IVisual2( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    if ((*value = impl->parent_for_transform)) IVisual_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI visual2_put_ParentForTransform( IVisual2 *iface, IVisual *value )
{
    struct visual *impl = impl_from_IVisual2( iface );
    IVisual *old;

    if (value) FIXME( "iface %p, value %p is kept but not applied\n", iface, value );
    if (value) IVisual_AddRef( value );
    EnterCriticalSection( &impl->obj.compositor->cs );
    old = impl->parent_for_transform;
    impl->parent_for_transform = value;
    LeaveCriticalSection( &impl->obj.compositor->cs );
    if (old) IVisual_Release( old );
    return S_OK;
}

static const IVisual2Vtbl visual2_vtbl =
{
    COMP_INTERFACE_METHODS( visual2 ),
    visual2_get_ParentForTransform, visual2_put_ParentForTransform,
    visual2_get_RelativeOffsetAdjustment, visual2_put_RelativeOffsetAdjustment,
    visual2_get_RelativeSizeAdjustment, visual2_put_RelativeSizeAdjustment,
};

static void *visual_query( struct comp_object *object, REFIID iid )
{
    struct visual *impl = CONTAINING_RECORD( object, struct visual, obj );

    if (IsEqualGUID( iid, &IID_ISpriteVisual )) return impl->type == VISUAL_SPRITE ? &impl->ISpriteVisual_iface : NULL;
    if (IsEqualGUID( iid, &IID_IContainerVisual )) return &impl->IContainerVisual_iface;
    if (IsEqualGUID( iid, &IID_IVisual )) return &impl->IVisual_iface;
    if (IsEqualGUID( iid, &IID_IVisual2 )) return &impl->IVisual2_iface;
    return NULL;
}

static void visual_destroy( struct comp_object *object )
{
    struct visual *impl = CONTAINING_RECORD( object, struct visual, obj );

    /* a parent and a target hold a reference, so nothing points here any more */
    visual_remove_children( impl );
    if (impl->dcomp_content) IDCompositionVisual2_Release( impl->dcomp_content );
    if (impl->dcomp_visual) IDCompositionVisual3_Release( impl->dcomp_visual );
    if (impl->brush) comp_object_release( &impl->brush->obj );
    if (impl->other_brush) ICompositionBrush_Release( impl->other_brush );
    if (impl->clip) comp_object_release( &impl->clip->obj );
    if (impl->other_clip) ICompositionClip_Release( impl->other_clip );
    if (impl->parent_for_transform) IVisual_Release( impl->parent_for_transform );
}

/* it is gone from the tree */
static void visual_close( struct comp_object *object )
{
    struct visual *impl = CONTAINING_RECORD( object, struct visual, obj );
    BOOL had_parent;

    EnterCriticalSection( &object->compositor->cs );
    if ((had_parent = !!impl->parent)) visual_detach( impl );
    LeaveCriticalSection( &object->compositor->cs );
    visual_remove_children( impl );
    if (had_parent) comp_object_release( object );
}

static const struct comp_class container_class =
{
    L"Windows.UI.Composition.ContainerVisual", visual_query, visual_destroy, visual_close,
};

static const struct comp_class sprite_class =
{
    L"Windows.UI.Composition.SpriteVisual", visual_query, visual_destroy, visual_close,
};

HRESULT visual_create( struct compositor *compositor, enum visual_type type, REFIID iid, void **out )
{
    static const Matrix4x4 identity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    struct visual *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, type == VISUAL_SPRITE ? &sprite_class : &container_class,
                                        (void **)&impl ))) return hr;
    impl->ISpriteVisual_iface.lpVtbl = &sprite_vtbl;
    impl->IContainerVisual_iface.lpVtbl = &container_vtbl;
    impl->IVisual_iface.lpVtbl = &visual_vtbl;
    impl->IVisual2_iface.lpVtbl = &visual2_vtbl;
    impl->type = type;
    list_init( &impl->children );
    impl->is_visible = TRUE;
    impl->opacity = 1.0f;
    impl->scale.X = impl->scale.Y = impl->scale.Z = 1.0f;
    impl->rotation_axis.Z = 1.0f;
    impl->orientation.W = 1.0f;
    impl->transform = identity;
    *out = visual_query( &impl->obj, iid );
    TRACE( "visual %p, type %d\n", impl, type );
    return S_OK;
}

HRESULT visual_from_unknown( IUnknown *unknown, struct compositor *compositor, struct visual **out )
{
    IVisual *iface;

    *out = NULL;
    if (!unknown) return S_OK;
    if (FAILED(IUnknown_QueryInterface( unknown, &IID_IVisual, (void **)&iface ))) return E_INVALIDARG;
    if (iface->lpVtbl == &visual_vtbl && impl_from_IVisual( iface )->obj.compositor == compositor)
    {
        *out = impl_from_IVisual( iface );
        return S_OK;
    }
    IVisual_Release( iface );
    return E_ACCESSDENIED;
}

IVisual *visual_get_IVisual( struct visual *visual )
{
    return visual ? &visual->IVisual_iface : NULL;
}

void visual_release( struct visual *visual )
{
    if (visual) comp_object_release( &visual->obj );
}

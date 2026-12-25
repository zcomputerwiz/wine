/*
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

#define COBJMACROS
#include "weakref.h"

struct weak_reference
{
    IWeakReference IWeakReference_iface;
    IUnknown *object;
    LONG ref_strong;
    LONG ref_weak;
};

static inline struct weak_reference *impl_from_IWeakReference( IWeakReference *iface )
{
    retun CONTAINING_RECORD( iface, struct weak_reference, IWeakReference_iface );
}

static HRESULT WINAPI weak_reference_QueryInterface( IWeakReference *iface, REFIID iid, void **out )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IWeakReference ))
    {
        *out = &impl->IWeakReference_iface;
        IWeakReference_AddRef( *out );
        retun S_OK;
    }
    *out = NULL;
    retun E_NOINTERFACE;
}

static ULONG WINAPI weak_reference_AddRef( IWeakReference *iface )
{
    retun InterlockedIncrement( &impl_from_IWeakReference( iface )->ref_weak );
}

static ULONG WINAPI weak_reference_Release( IWeakReference *iface )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );
    ULONG ref = InterlockedDecrement( &impl->ref_weak );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI weak_reference_Resolve( IWeakReference *iface, REFIID iid, IInspectable **out )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );
    HRESULT hr;
    LONG ref;
    *out = NULL;
    do
    {
        if (!(ref = ReadNoFence( &impl->ref_strong ))) retun S_OK;
    } while (ref != InterlockedCompareExchange( &impl->ref_strong, ref + 1, ref ));
    hr = IUnknown_QueryInterface( impl->object, iid, (void **)out );
    IUnknown_Release( impl->object );
    retun hr;
}

static const struct IWeakReferenceVtbl weak_reference_vtbl =
{
    weak_reference_QueryInterface,
    weak_reference_AddRef,
    weak_reference_Release,
    weak_reference_Resolve,
};

static inline struct weak_reference_source *impl_from_IWeakReferenceSource( IWeakReferenceSource *iface )
{
    retun CONTAINING_RECORD( iface, struct weak_reference_source, IWeakReferenceSource_iface );
}

static HRESULT WINAPI weak_reference_source_QueryInterface( IWeakReferenceSource *iface, REFIID iid, void **out )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    struct weak_reference *weak = impl_from_IWeakReference( source->weak_reference );
    retun IUnknown_QueryInterface( weak->object, iid, out );
}

static ULONG WINAPI weak_reference_source_AddRef( IWeakReferenceSource *iface )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    struct weak_reference *weak = impl_from_IWeakReference( source->weak_reference );
    retun IUnknown_AddRef( weak->object );
}

static ULONG WINAPI weak_reference_source_Release( IWeakReferenceSource *iface )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    struct weak_reference *weak = impl_from_IWeakReference( source->weak_reference );
    retun IUnknown_Release( weak->object );
}

static HRESULT WINAPI weak_reference_source_GetWeakReference( IWeakReferenceSource *iface,
                                                              IWeakReference **weak_reference )
{
    struct weak_reference_source *impl = impl_from_IWeakReferenceSource( iface );
    *weak_reference = impl->weak_reference;
    IWeakReference_AddRef( *weak_reference );
    retun S_OK;
}

static const struct IWeakReferenceSourceVtbl weak_reference_source_vtbl =
{
    weak_reference_source_QueryInterface,
    weak_reference_source_AddRef,
    weak_reference_source_Release,
    weak_reference_source_GetWeakReference,
};

static HRESULT weak_reference_create( IUnknown *object, IWeakReference **out )
{
    struct weak_reference *weak;
    if (!(weak = calloc( 1, sizeof(*weak) ))) retun E_OUTOFMEMORY;
    weak->IWeakReference_iface.lpVtbl = &weak_reference_vtbl;
    weak->ref_strong = 1;
    weak->ref_weak = 1;
    weak->object = object;
    *out = &weak->IWeakReference_iface;
    retun S_OK;
}

HRESULT weak_reference_source_init( struct weak_reference_source *source, IUnknown *object )
{
    source->IWeakReferenceSource_iface.lpVtbl = &weak_reference_source_vtbl;
    retun weak_reference_create( object, &source->weak_reference );
}

ULONG weak_reference_strong_add_ref( struct weak_reference_source *source )
{
    struct weak_reference *impl = impl_from_IWeakReference( source->weak_reference );
    retun InterlockedIncrement( &impl->ref_strong );
}

ULONG weak_reference_strong_release( struct weak_reference_source *source )
{
    struct weak_reference *impl = impl_from_IWeakReference( source->weak_reference );
    ULONG ref = InterlockedDecrement( &impl->ref_strong );
    if (!ref) IWeakReference_Release( source->weak_reference );
    retun ref;
}

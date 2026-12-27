/* WinRT weak reference helpers
 *
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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

#ifndef __WINE_WEAKREF_H
#define __WINE_WEAKREF_H

#include <stdlib.h>
#include "weakreference.h"

struct weak_reference_source
{
    IWeakReferenceSource IWeakReferenceSource_iface;
    IWeakReference *weak_reference;
};

struct weak_reference
{
    IWeakReference IWeakReference_iface;
    IUnknown *object;
    LONG ref_strong;
    LONG ref_weak;
};

static inline struct weak_reference *impl_from_IWeakReference( IWeakReference *iface )
{
    return CONTAINING_RECORD( iface, struct weak_reference, IWeakReference_iface );
}

static inline ULONG WINAPI weak_reference_AddRef( IWeakReference *iface )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );

    return InterlockedIncrement( &impl->ref_weak );
}

static inline HRESULT WINAPI weak_reference_QueryInterface( IWeakReference *iface, REFIID iid, void **out )
{
    static const GUID weak_reference_iid = {0x00000037, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &weak_reference_iid ))
    {
        *out = iface;
        weak_reference_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static inline ULONG WINAPI weak_reference_Release( IWeakReference *iface )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );
    ULONG ref = InterlockedDecrement( &impl->ref_weak );

    if (!ref)
        free( impl );
    return ref;
}

static inline HRESULT WINAPI weak_reference_Resolve( IWeakReference *iface, REFIID iid, IInspectable **out )
{
    struct weak_reference *impl = impl_from_IWeakReference( iface );
    HRESULT hr;
    LONG ref;

    *out = NULL;
    do
    {
        if (!(ref = ReadNoFence( &impl->ref_strong )))
            return S_OK;
    } while (ref != InterlockedCompareExchange( &impl->ref_strong, ref + 1, ref ));

    hr = impl->object->lpVtbl->QueryInterface( impl->object, iid, (void **)out );
    impl->object->lpVtbl->Release( impl->object );
    return hr;
}

static inline struct weak_reference_source *impl_from_IWeakReferenceSource( IWeakReferenceSource *iface )
{
    return CONTAINING_RECORD( iface, struct weak_reference_source, IWeakReferenceSource_iface );
}

static inline HRESULT WINAPI weak_reference_source_QueryInterface( IWeakReferenceSource *iface, REFIID iid, void **out )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    IUnknown *object = impl_from_IWeakReference( source->weak_reference )->object;

    return object->lpVtbl->QueryInterface( object, iid, out );
}

static inline ULONG WINAPI weak_reference_source_AddRef( IWeakReferenceSource *iface )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    IUnknown *object = impl_from_IWeakReference( source->weak_reference )->object;

    return object->lpVtbl->AddRef( object );
}

static inline ULONG WINAPI weak_reference_source_Release( IWeakReferenceSource *iface )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );
    IUnknown *object = impl_from_IWeakReference( source->weak_reference )->object;

    return object->lpVtbl->Release( object );
}

static inline HRESULT WINAPI weak_reference_source_GetWeakReference( IWeakReferenceSource *iface, IWeakReference **out )
{
    struct weak_reference_source *source = impl_from_IWeakReferenceSource( iface );

    *out = source->weak_reference;
    weak_reference_AddRef( *out );
    return S_OK;
}

static inline HRESULT weak_reference_source_init( struct weak_reference_source *source, IUnknown *object )
{
    static const IWeakReferenceVtbl weak_reference_vtbl =
    {
        weak_reference_QueryInterface,
        weak_reference_AddRef,
        weak_reference_Release,
        weak_reference_Resolve,
    };
    static const IWeakReferenceSourceVtbl weak_reference_source_vtbl =
    {
        weak_reference_source_QueryInterface,
        weak_reference_source_AddRef,
        weak_reference_source_Release,
        weak_reference_source_GetWeakReference,
    };
    struct weak_reference *weak_reference;

    if (!(weak_reference = malloc( sizeof(*weak_reference) )))
        return E_OUTOFMEMORY;

    weak_reference->IWeakReference_iface.lpVtbl = &weak_reference_vtbl;
    weak_reference->ref_strong = 1;
    weak_reference->ref_weak = 1;
    weak_reference->object = object;
    source->IWeakReferenceSource_iface.lpVtbl = &weak_reference_source_vtbl;
    source->weak_reference = &weak_reference->IWeakReference_iface;
    return S_OK;
}

static inline ULONG weak_reference_strong_add_ref( struct weak_reference_source *source )
{
    struct weak_reference *impl = impl_from_IWeakReference( source->weak_reference );

    return InterlockedIncrement( &impl->ref_strong );
}

/* When this returns 0 the count may be gone already: nothing the object's destructor calls may take or release a reference to the
 * object. A class whose members do so (an aggregated map) has to refuse them once it is being destroyed. */
static inline ULONG weak_reference_strong_release( struct weak_reference_source *source )
{
    struct weak_reference *impl = impl_from_IWeakReference( source->weak_reference );
    ULONG ref = InterlockedDecrement( &impl->ref_strong );

    if (!ref)
        weak_reference_Release( &impl->IWeakReference_iface );
    return ref;
}

#endif /* __WINE_WEAKREF_H */

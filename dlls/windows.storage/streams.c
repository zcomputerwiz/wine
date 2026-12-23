/* WinRT Windows.Storage.Streams Implementation
 *
 * Copyright (C) 2025 Mohamad Al-Jaf
 * Copyright 2026 Conor McCarthy for CodeWeavers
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

#include <assert.h>
#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

/*
 * RandomAccessStreamReference.CreateFromStream: OpenReadAsync gives the stream back, at its start, with a content
 * type (the stream's own if it has one). The stream is shared, not copied: readers of one reference take turns.
 */

struct typed_stream
{
    IRandomAccessStreamWithContentType IRandomAccessStreamWithContentType_iface;
    IRandomAccessStream IRandomAccessStream_iface;
    IContentTypeProvider IContentTypeProvider_iface;
    LONG ref;

    IRandomAccessStream *stream;
    HSTRING content_type;
};

static inline struct typed_stream *typed_stream_from_IRandomAccessStream( IRandomAccessStream *iface )
{
    return CONTAINING_RECORD( iface, struct typed_stream, IRandomAccessStream_iface );
}

static HRESULT WINAPI typed_stream_QueryInterface( IRandomAccessStream *iface, REFIID iid, void **out )
{
    struct typed_stream *impl = typed_stream_from_IRandomAccessStream( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IRandomAccessStreamWithContentType ))
        *out = &impl->IRandomAccessStreamWithContentType_iface;
    else if (IsEqualGUID( iid, &IID_IRandomAccessStream ))
        *out = &impl->IRandomAccessStream_iface;
    else if (IsEqualGUID( iid, &IID_IContentTypeProvider ))
        *out = &impl->IContentTypeProvider_iface;
    else /* IInputStream, IOutputStream, IClosable: the stream's own */
        return IRandomAccessStream_QueryInterface( impl->stream, iid, out );

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI typed_stream_AddRef( IRandomAccessStream *iface )
{
    struct typed_stream *impl = typed_stream_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI typed_stream_Release( IRandomAccessStream *iface )
{
    struct typed_stream *impl = typed_stream_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IRandomAccessStream_Release( impl->stream );
        WindowsDeleteString( impl->content_type );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI typed_stream_GetIids( IRandomAccessStream *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI typed_stream_GetRuntimeClassName( IRandomAccessStream *iface, HSTRING *class_name )
{
    struct typed_stream *impl = typed_stream_from_IRandomAccessStream( iface );
    return IRandomAccessStream_GetRuntimeClassName( impl->stream, class_name );
}

static HRESULT WINAPI typed_stream_GetTrustLevel( IRandomAccessStream *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI typed_stream_get_Size( IRandomAccessStream *iface, UINT64 *value )
{
    return IRandomAccessStream_get_Size( typed_stream_from_IRandomAccessStream( iface )->stream, value );
}

static HRESULT WINAPI typed_stream_put_Size( IRandomAccessStream *iface, UINT64 value )
{
    return IRandomAccessStream_put_Size( typed_stream_from_IRandomAccessStream( iface )->stream, value );
}

static HRESULT WINAPI typed_stream_GetInputStreamAt( IRandomAccessStream *iface, UINT64 position, IInputStream **stream )
{
    return IRandomAccessStream_GetInputStreamAt( typed_stream_from_IRandomAccessStream( iface )->stream, position, stream );
}

static HRESULT WINAPI typed_stream_GetOutputStreamAt( IRandomAccessStream *iface, UINT64 position, IOutputStream **stream )
{
    return IRandomAccessStream_GetOutputStreamAt( typed_stream_from_IRandomAccessStream( iface )->stream, position, stream );
}

static HRESULT WINAPI typed_stream_get_Position( IRandomAccessStream *iface, UINT64 *value )
{
    return IRandomAccessStream_get_Position( typed_stream_from_IRandomAccessStream( iface )->stream, value );
}

static HRESULT WINAPI typed_stream_Seek( IRandomAccessStream *iface, UINT64 position )
{
    return IRandomAccessStream_Seek( typed_stream_from_IRandomAccessStream( iface )->stream, position );
}

static HRESULT WINAPI typed_stream_CloneStream( IRandomAccessStream *iface, IRandomAccessStream **stream )
{
    return IRandomAccessStream_CloneStream( typed_stream_from_IRandomAccessStream( iface )->stream, stream );
}

static HRESULT WINAPI typed_stream_get_CanRead( IRandomAccessStream *iface, boolean *value )
{
    return IRandomAccessStream_get_CanRead( typed_stream_from_IRandomAccessStream( iface )->stream, value );
}

static HRESULT WINAPI typed_stream_get_CanWrite( IRandomAccessStream *iface, boolean *value )
{
    return IRandomAccessStream_get_CanWrite( typed_stream_from_IRandomAccessStream( iface )->stream, value );
}

static const struct IRandomAccessStreamVtbl typed_stream_vtbl =
{
    typed_stream_QueryInterface,
    typed_stream_AddRef,
    typed_stream_Release,
    /* IInspectable methods */
    typed_stream_GetIids,
    typed_stream_GetRuntimeClassName,
    typed_stream_GetTrustLevel,
    /* IRandomAccessStream methods */
    typed_stream_get_Size,
    typed_stream_put_Size,
    typed_stream_GetInputStreamAt,
    typed_stream_GetOutputStreamAt,
    typed_stream_get_Position,
    typed_stream_Seek,
    typed_stream_CloneStream,
    typed_stream_get_CanRead,
    typed_stream_get_CanWrite,
};

DEFINE_IINSPECTABLE( typed_stream_typed, IRandomAccessStreamWithContentType, struct typed_stream, IRandomAccessStream_iface )

static const struct IRandomAccessStreamWithContentTypeVtbl typed_stream_typed_vtbl =
{
    typed_stream_typed_QueryInterface,
    typed_stream_typed_AddRef,
    typed_stream_typed_Release,
    /* IInspectable methods */
    typed_stream_typed_GetIids,
    typed_stream_typed_GetRuntimeClassName,
    typed_stream_typed_GetTrustLevel,
};

DEFINE_IINSPECTABLE( typed_stream_content_type, IContentTypeProvider, struct typed_stream, IRandomAccessStream_iface )

static HRESULT WINAPI typed_stream_content_type_get_ContentType( IContentTypeProvider *iface, HSTRING *value )
{
    struct typed_stream *impl = impl_from_IContentTypeProvider( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl->content_type, value );
}

static const struct IContentTypeProviderVtbl typed_stream_content_type_vtbl =
{
    typed_stream_content_type_QueryInterface,
    typed_stream_content_type_AddRef,
    typed_stream_content_type_Release,
    /* IInspectable methods */
    typed_stream_content_type_GetIids,
    typed_stream_content_type_GetRuntimeClassName,
    typed_stream_content_type_GetTrustLevel,
    /* IContentTypeProvider methods */
    typed_stream_content_type_get_ContentType,
};

struct stream_reference
{
    IRandomAccessStreamReference IRandomAccessStreamReference_iface;
    LONG ref;
    IRandomAccessStream *stream;
};

static inline struct stream_reference *stream_reference_from_IRandomAccessStreamReference( IRandomAccessStreamReference *iface )
{
    return CONTAINING_RECORD( iface, struct stream_reference, IRandomAccessStreamReference_iface );
}

static HRESULT WINAPI stream_reference_QueryInterface( IRandomAccessStreamReference *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IRandomAccessStreamReference ))
    {
        IRandomAccessStreamReference_AddRef( (*out = iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI stream_reference_AddRef( IRandomAccessStreamReference *iface )
{
    struct stream_reference *impl = stream_reference_from_IRandomAccessStreamReference( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI stream_reference_Release( IRandomAccessStreamReference *iface )
{
    struct stream_reference *impl = stream_reference_from_IRandomAccessStreamReference( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IRandomAccessStream_Release( impl->stream );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI stream_reference_GetIids( IRandomAccessStreamReference *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI stream_reference_GetRuntimeClassName( IRandomAccessStreamReference *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.Streams.RandomAccessStreamReference";

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI stream_reference_GetTrustLevel( IRandomAccessStreamReference *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT stream_reference_open( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct stream_reference *reference = stream_reference_from_IRandomAccessStreamReference( (IRandomAccessStreamReference *)invoker );
    IContentTypeProvider *provider;
    struct typed_stream *impl;
    HRESULT hr;

    if (SUCCEEDED( IRandomAccessStream_QueryInterface( reference->stream, &IID_IRandomAccessStreamWithContentType,
                                                       (void **)&result->punkVal ) ))
    {
        result->vt = VT_UNKNOWN;
        return IRandomAccessStream_Seek( reference->stream, 0 );
    }

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IRandomAccessStreamWithContentType_iface.lpVtbl = &typed_stream_typed_vtbl;
    impl->IRandomAccessStream_iface.lpVtbl = &typed_stream_vtbl;
    impl->IContentTypeProvider_iface.lpVtbl = &typed_stream_content_type_vtbl;
    impl->ref = 1;
    IRandomAccessStream_AddRef( (impl->stream = reference->stream) );
    if (SUCCEEDED( IRandomAccessStream_QueryInterface( reference->stream, &IID_IContentTypeProvider, (void **)&provider ) ))
    {
        IContentTypeProvider_get_ContentType( provider, &impl->content_type );
        IContentTypeProvider_Release( provider );
    }
    if (FAILED(hr = IRandomAccessStream_Seek( reference->stream, 0 )))
    {
        IRandomAccessStream_Release( &impl->IRandomAccessStream_iface );
        return hr;
    }

    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&impl->IRandomAccessStreamWithContentType_iface;
    return S_OK;
}

static HRESULT WINAPI stream_reference_OpenReadAsync( IRandomAccessStreamReference *iface,
        IAsyncOperation_IRandomAccessStreamWithContentType **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    return async_operation_typed_stream_create( (IUnknown *)iface, NULL, stream_reference_open, operation );
}

static const struct IRandomAccessStreamReferenceVtbl stream_reference_vtbl =
{
    stream_reference_QueryInterface,
    stream_reference_AddRef,
    stream_reference_Release,
    /* IInspectable methods */
    stream_reference_GetIids,
    stream_reference_GetRuntimeClassName,
    stream_reference_GetTrustLevel,
    /* IRandomAccessStreamReference methods */
    stream_reference_OpenReadAsync,
};

struct random_access_stream_reference_statics
{
    IActivationFactory IActivationFactory_iface;
    IRandomAccessStreamReferenceStatics IRandomAccessStreamReferenceStatics_iface;
    LONG ref;
};

static inline struct random_access_stream_reference_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct random_access_stream_reference_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct random_access_stream_reference_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IRandomAccessStreamReferenceStatics ))
    {
        *out = &impl->IRandomAccessStreamReferenceStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct random_access_stream_reference_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct random_access_stream_reference_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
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
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return S_OK;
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

DEFINE_IINSPECTABLE( random_access_stream_reference_statics, IRandomAccessStreamReferenceStatics, struct random_access_stream_reference_statics, IActivationFactory_iface )

static HRESULT WINAPI random_access_stream_reference_statics_CreateFromFile( IRandomAccessStreamReferenceStatics *iface, IStorageFile *file,
                                                                             IRandomAccessStreamReference **stream_reference )
{
    FIXME( "iface %p, file %p, stream_reference %p stub!\n", iface, file, stream_reference );
    return E_NOTIMPL;
}

static HRESULT WINAPI random_access_stream_reference_statics_CreateFromUri( IRandomAccessStreamReferenceStatics *iface, IUriRuntimeClass *uri,
                                                                            IRandomAccessStreamReference **stream_reference )
{
    FIXME( "iface %p, uri %p, stream_reference %p stub!\n", iface, uri, stream_reference );
    return E_NOTIMPL;
}

static HRESULT WINAPI random_access_stream_reference_statics_CreateFromStream( IRandomAccessStreamReferenceStatics *iface, IRandomAccessStream *stream,
                                                                               IRandomAccessStreamReference **stream_reference )
{
    struct stream_reference *impl;

    TRACE( "iface %p, stream %p, stream_reference %p.\n", iface, stream, stream_reference );

    *stream_reference = NULL;

    if (!stream) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IRandomAccessStreamReference_iface.lpVtbl = &stream_reference_vtbl;
    impl->ref = 1;
    IRandomAccessStream_AddRef( (impl->stream = stream) );
    *stream_reference = &impl->IRandomAccessStreamReference_iface;
    return S_OK;
}

static const struct IRandomAccessStreamReferenceStaticsVtbl random_access_stream_reference_statics_vtbl =
{
    random_access_stream_reference_statics_QueryInterface,
    random_access_stream_reference_statics_AddRef,
    random_access_stream_reference_statics_Release,
    /* IInspectable methods */
    random_access_stream_reference_statics_GetIids,
    random_access_stream_reference_statics_GetRuntimeClassName,
    random_access_stream_reference_statics_GetTrustLevel,
    /* IRandomAccessStreamReferenceStatics methods */
    random_access_stream_reference_statics_CreateFromFile,
    random_access_stream_reference_statics_CreateFromUri,
    random_access_stream_reference_statics_CreateFromStream,
};

static struct random_access_stream_reference_statics random_access_stream_reference_statics =
{
    {&factory_vtbl},
    {&random_access_stream_reference_statics_vtbl},
    0,
};

IActivationFactory *random_access_stream_reference_factory = &random_access_stream_reference_statics.IActivationFactory_iface;

/*
 * InMemoryRandomAccessStream
 */

struct memory_stream_data
{
    LONG ref;
    SRWLOCK lock; /* protects buffer, capacity, size */
    BYTE *buffer;
    size_t capacity;
    size_t size;
};

struct memory_stream
{
    IRandomAccessStream IRandomAccessStream_iface;
    IInputStream IInputStream_iface;
    IOutputStream IOutputStream_iface;
    IClosable IClosable_iface;
    LONG ref;

    SRWLOCK lock; /* protects data and pos */
    struct memory_stream_data *data; /* NULL when closed */
    UINT64 pos;
};

static void memory_stream_data_release( struct memory_stream_data *data )
{
    if (InterlockedDecrement( &data->ref )) return;
    free( data->buffer );
    free( data );
}

static struct memory_stream_data *memory_stream_get_data( struct memory_stream *impl )
{
    struct memory_stream_data *data;

    AcquireSRWLockShared( &impl->lock );
    if ((data = impl->data)) InterlockedIncrement( &data->ref );
    ReleaseSRWLockShared( &impl->lock );
    return data;
}

static BOOL memory_stream_is_closed( struct memory_stream *impl )
{
    BOOL closed;

    AcquireSRWLockShared( &impl->lock );
    closed = !impl->data;
    ReleaseSRWLockShared( &impl->lock );
    return closed;
}

static void memory_stream_read( struct memory_stream *impl, struct memory_stream_data *stream_data,
                                IBuffer *buffer, UINT32 count )
{
    IBufferByteAccess *access;
    BYTE *data;

    IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    IBufferByteAccess_Buffer( access, &data );
    IBufferByteAccess_Release( access );

    AcquireSRWLockShared( &stream_data->lock );
    AcquireSRWLockExclusive( &impl->lock );
    count = (stream_data->size > impl->pos) ? (UINT32)min( (UINT64)count, stream_data->size - impl->pos ) : 0;
    if (count)
    {
        memcpy( data, &stream_data->buffer[impl->pos], count );
        impl->pos += count;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    ReleaseSRWLockShared( &stream_data->lock );

    IBuffer_put_Length( buffer, count );
}

static HRESULT memory_stream_require_capacity( struct memory_stream_data *data, size_t capacity )
{
    BYTE *new_buffer;

    if (capacity <= data->capacity)
        return S_OK;

    capacity = max( capacity, data->capacity + data->capacity / 2u );
    capacity = max( capacity, 0x1000 );
    new_buffer = realloc( data->buffer, capacity );

    if (!new_buffer)
        return HRESULT_FROM_WIN32( ERROR_DISK_FULL );

    /* Zero memory for security and to silence address sanitisers */
    memset( &new_buffer[data->capacity], 0, capacity - data->capacity );
    data->capacity = capacity;
    data->buffer = new_buffer;

    return S_OK;
}

static HRESULT memory_stream_create_at( struct memory_stream_data *data, UINT64 position,
                                        struct memory_stream **out );

static inline struct memory_stream *impl_from_IRandomAccessStream( IRandomAccessStream *iface )
{
    return CONTAINING_RECORD( iface, struct memory_stream, IRandomAccessStream_iface );
}

static HRESULT WINAPI memory_stream_random_access_QueryInterface( IRandomAccessStream *iface, REFIID iid, void **out )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown )
            || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IRandomAccessStream ))
    {
        *out = iface;
    }
    else if (IsEqualGUID( iid, &IID_IInputStream ))
    {
        *out = &impl->IInputStream_iface;
    }
    else if (IsEqualGUID( iid, &IID_IOutputStream ))
    {
        *out = &impl->IOutputStream_iface;
    }
    else if (IsEqualGUID( iid, &IID_IClosable ))
    {
        *out = &impl->IClosable_iface;
    }
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ));
        *out = NULL;
        return E_NOINTERFACE;
    }

    IRandomAccessStream_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI memory_stream_random_access_AddRef( IRandomAccessStream *iface )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI memory_stream_random_access_Release( IRandomAccessStream *iface )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->data) memory_stream_data_release( impl->data );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI memory_stream_random_access_GetIids( IRandomAccessStream *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_random_access_GetRuntimeClassName( IRandomAccessStream *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_random_access_GetTrustLevel( IRandomAccessStream *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_random_access_get_Size( IRandomAccessStream *iface, UINT64 *value )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    struct memory_stream_data *data;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(data = memory_stream_get_data( impl )))
    {
        *value = 0;
        return RO_E_CLOSED;
    }

    AcquireSRWLockShared( &data->lock );
    *value = data->size;
    ReleaseSRWLockShared( &data->lock );
    memory_stream_data_release( data );
    return S_OK;
}

static HRESULT WINAPI memory_stream_random_access_put_Size( IRandomAccessStream *iface, UINT64 value )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    struct memory_stream_data *data;
    HRESULT hr;

    TRACE( "iface %p, value %I64u.\n", iface, value );

    if (!(data = memory_stream_get_data( impl )))
        return RO_E_CLOSED;

    if (value > ~(size_t)0)
    {
        memory_stream_data_release( data );
        return HRESULT_FROM_WIN32( ERROR_DISK_FULL );
    }

    /* Native truncates the size to 32 bits, which is not replicated here if size_t is 64 bits. */
    AcquireSRWLockExclusive( &data->lock );
    if (SUCCEEDED(hr = memory_stream_require_capacity( data, (size_t)value )))
        data->size = (size_t)value;
    ReleaseSRWLockExclusive( &data->lock );
    memory_stream_data_release( data );
    return hr;
}

static HRESULT memory_stream_at( struct memory_stream *impl, UINT64 position, struct memory_stream **out )
{
    struct memory_stream_data *data;
    HRESULT hr;

    *out = NULL;
    if (!(data = memory_stream_get_data( impl ))) return RO_E_CLOSED;
    if (FAILED(hr = memory_stream_create_at( data, position, out ))) memory_stream_data_release( data );
    return hr;
}

static HRESULT WINAPI memory_stream_random_access_GetInputStreamAt( IRandomAccessStream *iface, UINT64 position,
        IInputStream **stream )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface ), *other;
    HRESULT hr;

    TRACE( "iface %p, position %I64u, stream %p.\n", iface, position, stream );

    if (!stream) return E_POINTER;
    *stream = NULL;
    if (SUCCEEDED(hr = memory_stream_at( impl, position, &other ))) *stream = &other->IInputStream_iface;
    return hr;
}

static HRESULT WINAPI memory_stream_random_access_GetOutputStreamAt( IRandomAccessStream *iface, UINT64 position,
        IOutputStream **stream )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface ), *other;
    HRESULT hr;

    TRACE( "iface %p, position %I64u, stream %p.\n", iface, position, stream );

    if (!stream) return E_POINTER;
    *stream = NULL;
    if (SUCCEEDED(hr = memory_stream_at( impl, position, &other ))) *stream = &other->IOutputStream_iface;
    return hr;
}

static HRESULT WINAPI memory_stream_random_access_get_Position( IRandomAccessStream *iface, UINT64 *value )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    AcquireSRWLockShared( &impl->lock );
    *value = impl->pos;
    hr = impl->data ? S_OK : RO_E_CLOSED;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI memory_stream_random_access_Seek( IRandomAccessStream *iface, UINT64 position )
{
    struct memory_stream *impl = impl_from_IRandomAccessStream( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, position %I64u.\n", iface, position );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->data) impl->pos = position;
    else hr = RO_E_CLOSED;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI memory_stream_random_access_CloneStream( IRandomAccessStream *iface, IRandomAccessStream **stream )
{
    FIXME( "iface %p, stream %p stub!\n", iface, stream );

    *stream = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_random_access_get_CanRead( IRandomAccessStream *iface, BOOLEAN *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    *value = TRUE;
    return S_OK;
}

static HRESULT WINAPI memory_stream_random_access_get_CanWrite( IRandomAccessStream *iface, BOOLEAN *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    *value = TRUE;
    return S_OK;
}

static const struct IRandomAccessStreamVtbl memory_stream_random_access_vtbl =
{
    /* IUnknown methods */
    memory_stream_random_access_QueryInterface,
    memory_stream_random_access_AddRef,
    memory_stream_random_access_Release,
    /* IInspectable methods */
    memory_stream_random_access_GetIids,
    memory_stream_random_access_GetRuntimeClassName,
    memory_stream_random_access_GetTrustLevel,
    /* IRandomAccessStream methods */
    memory_stream_random_access_get_Size,
    memory_stream_random_access_put_Size,
    memory_stream_random_access_GetInputStreamAt,
    memory_stream_random_access_GetOutputStreamAt,
    memory_stream_random_access_get_Position,
    memory_stream_random_access_Seek,
    memory_stream_random_access_CloneStream,
    memory_stream_random_access_get_CanRead,
    memory_stream_random_access_get_CanWrite,
};

DEFINE_IINSPECTABLE( memory_stream_closable, IClosable, struct memory_stream, IRandomAccessStream_iface )

static HRESULT WINAPI memory_stream_closable_Close( IClosable *iface )
{
    struct memory_stream *impl = CONTAINING_RECORD( iface, struct memory_stream, IClosable_iface );
    struct memory_stream_data *data;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    data = impl->data;
    impl->data = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    if (data) memory_stream_data_release( data );
    return S_OK;
}

static const struct IClosableVtbl memory_stream_closable_vtbl =
{
    /* IUnknown methods */
    memory_stream_closable_QueryInterface,
    memory_stream_closable_AddRef,
    memory_stream_closable_Release,
    /* IInspectable methods */
    memory_stream_closable_GetIids,
    memory_stream_closable_GetRuntimeClassName,
    memory_stream_closable_GetTrustLevel,
    /* IClosable methods */
    memory_stream_closable_Close,
};

struct read_async_params
{
    IUnknown IUnknown_iface;
    LONG ref;

    IBuffer *buffer;
    UINT32 count;
};

static void read_async_params_destroy( struct read_async_params *params )
{
    IBuffer_Release( params->buffer );
}

DEFINE_ASYNC_PARAMS( read_async_params )

static inline struct memory_stream *impl_from_IInputStream( IInputStream *iface )
{
    return CONTAINING_RECORD( iface, struct memory_stream, IInputStream_iface );
}

static HRESULT WINAPI memory_stream_input_QueryInterface( IInputStream *iface, REFIID iid, void **out )
{
    struct memory_stream *impl = impl_from_IInputStream( iface );
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    return IRandomAccessStream_QueryInterface( &impl->IRandomAccessStream_iface, iid, out );
}

static ULONG WINAPI memory_stream_input_AddRef( IInputStream *iface )
{
    struct memory_stream *impl = impl_from_IInputStream( iface );
    TRACE( "iface %p.\n", iface );
    return IRandomAccessStream_AddRef( &impl->IRandomAccessStream_iface );
}

static ULONG WINAPI memory_stream_input_Release( IInputStream *iface )
{
    struct memory_stream *impl = impl_from_IInputStream( iface );
    TRACE( "iface %p.\n", iface );
    return IRandomAccessStream_Release( &impl->IRandomAccessStream_iface );
}

static HRESULT WINAPI memory_stream_input_GetIids( IInputStream *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_input_GetRuntimeClassName( IInputStream *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_input_GetTrustLevel( IInputStream *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT memory_stream_input_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct memory_stream *impl = impl_from_IInputStream( (IInputStream *)invoker );
    struct read_async_params *params = read_async_params_from_IUnknown( param );
    struct memory_stream_data *data;
    UINT32 capacity;
    HRESULT hr;

    assert( !called_async );

    if (FAILED(hr = IBuffer_get_Capacity( params->buffer, &capacity )))
        return hr;

    if (capacity < params->count)
        return E_INVALIDARG;

    if (!(data = memory_stream_get_data( impl )))
        return RO_E_CLOSED;

    memory_stream_read( impl, data, params->buffer, params->count );
    memory_stream_data_release( data );
    result->vt = VT_UNKNOWN;
    IBuffer_AddRef( params->buffer );
    result->punkVal = (IUnknown *)params->buffer;

    return S_OK;
}

static HRESULT WINAPI memory_stream_input_ReadAsync( IInputStream *iface, IBuffer *buffer, UINT32 count,
        InputStreamOptions options, IAsyncOperationWithProgress_IBuffer_UINT32 **operation )
{
    struct memory_stream *impl = impl_from_IInputStream( iface );
    struct read_async_params *params;

    TRACE( "iface %p, buffer %p, count %u, options %d, operation %p.\n", iface, buffer, count, options, operation );

    *operation = NULL;

    if (!buffer)
        return E_POINTER;

    if (memory_stream_is_closed( impl ))
        return RO_E_CLOSED;

    if (!(params = read_async_params_alloc()))
        return E_OUTOFMEMORY;

    IBuffer_AddRef( buffer );
    params->buffer = buffer;
    params->count = count;
    async_operation_buffer_uint32_create( (IUnknown *)iface, &params->IUnknown_iface, memory_stream_input_async, operation );

    IUnknown_Release( &params->IUnknown_iface );

    return S_OK;
}

static const struct IInputStreamVtbl memory_stream_input_vtbl =
{
    /* IUnknown methods */
    memory_stream_input_QueryInterface,
    memory_stream_input_AddRef,
    memory_stream_input_Release,
    /* IInspectable methods */
    memory_stream_input_GetIids,
    memory_stream_input_GetRuntimeClassName,
    memory_stream_input_GetTrustLevel,
    /* IInputStream methods */
    memory_stream_input_ReadAsync
};

static inline struct memory_stream *impl_from_IOutputStream( IOutputStream *iface )
{
    return CONTAINING_RECORD( iface, struct memory_stream, IOutputStream_iface );
}

static HRESULT WINAPI memory_stream_output_QueryInterface( IOutputStream *iface, REFIID iid, void **out )
{
    struct memory_stream *impl = impl_from_IOutputStream( iface );
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    return IRandomAccessStream_QueryInterface( &impl->IRandomAccessStream_iface, iid, out );
}

static ULONG WINAPI memory_stream_output_AddRef( IOutputStream *iface )
{
    struct memory_stream *impl = impl_from_IOutputStream( iface );
    TRACE( "iface %p.\n", iface );
    return IRandomAccessStream_AddRef( &impl->IRandomAccessStream_iface );
}

static ULONG WINAPI memory_stream_output_Release( IOutputStream *iface )
{
    struct memory_stream *impl = impl_from_IOutputStream( iface );
    TRACE( "iface %p.\n", iface );
    return IRandomAccessStream_Release( &impl->IRandomAccessStream_iface );
}

static HRESULT WINAPI memory_stream_output_GetIids( IOutputStream *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_output_GetRuntimeClassName( IOutputStream *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_stream_output_GetTrustLevel( IOutputStream *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT memory_stream_output_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct memory_stream *impl = impl_from_IOutputStream( (IOutputStream *)invoker );
    struct memory_stream_data *stream_data;
    IBuffer *buffer = (IBuffer *)param;
    IBufferByteAccess *access;
    UINT64 capacity;
    UINT32 length;
    HRESULT hr;
    BYTE *data;

    assert( !called_async );

    IBuffer_get_Length( buffer, &length );

    if (!length)
        return S_OK;

    if (!(stream_data = memory_stream_get_data( impl )))
        return RO_E_CLOSED;

    IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    IBufferByteAccess_Buffer( access, &data );
    IBufferByteAccess_Release( access );

    AcquireSRWLockExclusive( &stream_data->lock );
    AcquireSRWLockExclusive( &impl->lock );
    capacity = impl->pos + length;
    if (capacity < impl->pos || capacity > ~(size_t)0)
        hr = HRESULT_FROM_WIN32( ERROR_DISK_FULL );
    else if (SUCCEEDED(hr = memory_stream_require_capacity( stream_data, (size_t)capacity )))
    {
        memcpy( &stream_data->buffer[impl->pos], data, length );
        impl->pos = capacity;
        stream_data->size = max( stream_data->size, (size_t)capacity );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    ReleaseSRWLockExclusive( &stream_data->lock );
    memory_stream_data_release( stream_data );

    if (FAILED(hr))
        return hr;

    result->vt = VT_UI4;
    result->ulVal = length;

    return S_OK;
}

static HRESULT WINAPI memory_stream_output_WriteAsync( IOutputStream *iface, IBuffer *buffer,
        IAsyncOperationWithProgress_UINT32_UINT32 **operation )
{
    struct memory_stream *impl = impl_from_IOutputStream( iface );

    TRACE( "iface %p, buffer %p, operation %p.\n", iface, buffer, operation );

    *operation = NULL;

    if (!buffer)
        return E_POINTER;

    if (memory_stream_is_closed( impl ))
        return RO_E_CLOSED;

    return async_operation_uint32_uint32_create( (IUnknown *)iface, (IUnknown *)buffer, memory_stream_output_async, operation );
}

/* the data is in memory already: a flush completes at once with TRUE */
static HRESULT memory_stream_output_flush( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    result->vt = VT_UI1;
    result->bVal = TRUE;
    return S_OK;
}

static HRESULT WINAPI memory_stream_output_FlushAsync( IOutputStream *iface, IAsyncOperation_boolean **operation )
{
    struct memory_stream *impl = impl_from_IOutputStream( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;

    if (memory_stream_is_closed( impl ))
        return RO_E_CLOSED;

    return async_operation_boolean_create( (IUnknown *)iface, NULL, memory_stream_output_flush, operation );
}

static const struct IOutputStreamVtbl memory_stream_output_vtbl =
{
    /* IUnknown methods */
    memory_stream_output_QueryInterface,
    memory_stream_output_AddRef,
    memory_stream_output_Release,
    /* IInspectable methods */
    memory_stream_output_GetIids,
    memory_stream_output_GetRuntimeClassName,
    memory_stream_output_GetTrustLevel,
    /* IOutputStream methods */
    memory_stream_output_WriteAsync,
    memory_stream_output_FlushAsync,
};

static HRESULT memory_stream_create_at( struct memory_stream_data *data, UINT64 position,
                                        struct memory_stream **out )
{
    struct memory_stream *impl;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        *out = NULL;
        return E_OUTOFMEMORY;
    }

    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    impl->data = data;
    impl->pos = position;
    impl->IRandomAccessStream_iface.lpVtbl = &memory_stream_random_access_vtbl;
    impl->IInputStream_iface.lpVtbl = &memory_stream_input_vtbl;
    impl->IOutputStream_iface.lpVtbl = &memory_stream_output_vtbl;
    impl->IClosable_iface.lpVtbl = &memory_stream_closable_vtbl;

    *out = impl;
    return S_OK;
}

static HRESULT memory_stream_create( IRandomAccessStream **out )
{
    struct memory_stream_data *data;
    struct memory_stream *impl;
    HRESULT hr;

    TRACE( "out %p.\n", out );

    *out = NULL;

    if (!(data = calloc( 1, sizeof(*data) )))
        return E_OUTOFMEMORY;

    data->ref = 1;
    InitializeSRWLock( &data->lock );

    if (FAILED(hr = memory_stream_create_at( data, 0, &impl )))
    {
        memory_stream_data_release( data );
        return hr;
    }

    *out = &impl->IRandomAccessStream_iface;
    return S_OK;
}

struct memory_stream_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct memory_stream_factory *impl_memory_stream_factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct memory_stream_factory, IActivationFactory_iface );
}

static HRESULT STDMETHODCALLTYPE memory_stream_activation_factory_QueryInterface( IActivationFactory *iface, REFIID iid,
        void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown )
            || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IAgileObject )
            || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IUnknown_AddRef( iface );
        *out = iface;
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE memory_stream_activation_factory_AddRef( IActivationFactory *iface )
{
    struct memory_stream_factory *impl = impl_memory_stream_factory_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG STDMETHODCALLTYPE memory_stream_activation_factory_Release( IActivationFactory *iface )
{
    struct memory_stream_factory *impl = impl_memory_stream_factory_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT STDMETHODCALLTYPE memory_stream_activation_factory_GetIids( IActivationFactory *iface, ULONG *iid_count,
        IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE memory_stream_activation_factory_GetRuntimeClassName( IActivationFactory *iface,
        HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE memory_stream_activation_factory_GetTrustLevel( IActivationFactory *iface,
        TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE memory_stream_activation_factory_ActivateInstance( IActivationFactory *iface,
        IInspectable **instance )
{
    IRandomAccessStream *out;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;

    if (SUCCEEDED(hr = memory_stream_create( &out )))
    {
        hr = IRandomAccessStream_QueryInterface( out, &IID_IInspectable, (void **)instance );
        IRandomAccessStream_Release( out );
        if (SUCCEEDED(hr))
            TRACE( "created InMemoryRandomAccessStream %p.\n", *instance );
    }

    return hr;
}

static const struct IActivationFactoryVtbl memory_stream_activation_factory_vtbl =
{
    memory_stream_activation_factory_QueryInterface,
    memory_stream_activation_factory_AddRef,
    memory_stream_activation_factory_Release,
    /* IInspectable methods */
    memory_stream_activation_factory_GetIids,
    memory_stream_activation_factory_GetRuntimeClassName,
    memory_stream_activation_factory_GetTrustLevel,
    /* IActivationFactory methods */
    memory_stream_activation_factory_ActivateInstance,
};

struct memory_stream_factory memory_stream_factory =
{
    {&memory_stream_activation_factory_vtbl},
    1
};

IActivationFactory *memory_stream_activation_factory = &memory_stream_factory.IActivationFactory_iface;

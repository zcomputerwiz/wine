/*
 * WinRT Windows.Web.Http.Filters.HttpBaseProtocolFilter
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The filter an HttpClient is made with. Its settings are kept and read back with the defaults Windows has (redirects,
 * UI, decompression and the proxy on, 6 connections per server, HTTP/2, the default cache and cookie behaviour, no
 * credentials and no user); sending a request is not implemented (as for HttpClient), and neither are the cookie
 * manager and the list of ignorable certificate errors.
 */

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* HttpCacheControl: the cache behaviours of one filter */

struct cache_control
{
    struct simple_object base;
    LONG read_behavior;
    LONG write_behavior;
};

DEFINE_SIMPLE_IINSPECTABLE( cache_control, IHttpCacheControl )

static HRESULT WINAPI cache_control_get_ReadBehavior( IHttpCacheControl *iface, HttpCacheReadBehavior *value )
{
    *value = ((struct cache_control *)iface)->read_behavior;
    return S_OK;
}

static HRESULT WINAPI cache_control_put_ReadBehavior( IHttpCacheControl *iface, HttpCacheReadBehavior value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    ((struct cache_control *)iface)->read_behavior = value;
    return S_OK;
}

static HRESULT WINAPI cache_control_get_WriteBehavior( IHttpCacheControl *iface, HttpCacheWriteBehavior *value )
{
    *value = ((struct cache_control *)iface)->write_behavior;
    return S_OK;
}

static HRESULT WINAPI cache_control_put_WriteBehavior( IHttpCacheControl *iface, HttpCacheWriteBehavior value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    ((struct cache_control *)iface)->write_behavior = value;
    return S_OK;
}

static const IHttpCacheControlVtbl cache_control_vtbl =
{
    cache_control_QueryInterface,
    cache_control_AddRef,
    cache_control_Release,
    /* IInspectable methods */
    cache_control_GetIids,
    cache_control_GetRuntimeClassName,
    cache_control_GetTrustLevel,
    /* IHttpCacheControl methods */
    cache_control_get_ReadBehavior,
    cache_control_put_ReadBehavior,
    cache_control_get_WriteBehavior,
    cache_control_put_WriteBehavior,
};

/* HttpBaseProtocolFilter */

struct http_filter
{
    IHttpBaseProtocolFilter IHttpBaseProtocolFilter_iface;
    IHttpBaseProtocolFilter2 IHttpBaseProtocolFilter2_iface;
    IHttpBaseProtocolFilter3 IHttpBaseProtocolFilter3_iface;
    IHttpBaseProtocolFilter4 IHttpBaseProtocolFilter4_iface;
    IHttpBaseProtocolFilter5 IHttpBaseProtocolFilter5_iface;
    IHttpFilter IHttpFilter_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_reference_source;

    LONG allow_auto_redirect;
    LONG allow_ui;
    LONG automatic_decompression;
    LONG use_proxy;
    LONG max_connections;
    LONG max_version;
    LONG cookie_usage;
    IHttpCacheControl *cache_control;
    IInspectable *client_certificate;
    IInspectable *proxy_credential;
    IInspectable *server_credential;
    LONG next_token;
};

static inline struct http_filter *impl_from_IHttpBaseProtocolFilter( IHttpBaseProtocolFilter *iface )
{
    return CONTAINING_RECORD( iface, struct http_filter, IHttpBaseProtocolFilter_iface );
}

static HRESULT WINAPI filter_QueryInterface( IHttpBaseProtocolFilter *iface, REFIID iid, void **out )
{
    struct http_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter ))
        *out = &impl->IHttpBaseProtocolFilter_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter2 ))
        *out = &impl->IHttpBaseProtocolFilter2_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter3 ))
        *out = &impl->IHttpBaseProtocolFilter3_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter4 ))
        *out = &impl->IHttpBaseProtocolFilter4_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter5 ))
        *out = &impl->IHttpBaseProtocolFilter5_iface;
    else if (IsEqualGUID( iid, &IID_IHttpFilter ))
        *out = &impl->IHttpFilter_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IHttpBaseProtocolFilter_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI filter_AddRef( IHttpBaseProtocolFilter *iface )
{
    struct http_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI filter_Release( IHttpBaseProtocolFilter *iface )
{
    struct http_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IHttpCacheControl_Release( impl->cache_control );
        if (impl->client_certificate) IInspectable_Release( impl->client_certificate );
        if (impl->proxy_credential) IInspectable_Release( impl->proxy_credential );
        if (impl->server_credential) IInspectable_Release( impl->server_credential );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI filter_GetIids( IHttpBaseProtocolFilter *iface, ULONG *count, IID **iids )
{
    static const IID *const list[] = {&IID_IHttpBaseProtocolFilter, &IID_IHttpBaseProtocolFilter2,
                                      &IID_IHttpBaseProtocolFilter3, &IID_IHttpBaseProtocolFilter4,
                                      &IID_IHttpBaseProtocolFilter5, &IID_IHttpFilter, &IID_IClosable};
    unsigned int i;

    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );

    if (!(*iids = CoTaskMemAlloc( sizeof(list) / sizeof(*list) * sizeof(IID) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(list); i++) (*iids)[i] = *list[i];
    *count = ARRAY_SIZE(list);
    return S_OK;
}

static HRESULT WINAPI filter_GetRuntimeClassName( IHttpBaseProtocolFilter *iface, HSTRING *name )
{
    return create_name( L"Windows.Web.Http.Filters.HttpBaseProtocolFilter", name );
}

static HRESULT WINAPI filter_GetTrustLevel( IHttpBaseProtocolFilter *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT get_object( IInspectable **field, IInspectable **value )
{
    /* the setters swap the pointer; a reader racing a setter can see the old object, as with a plain field */
    if ((*value = *field)) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT set_object( IInspectable **field, IInspectable *value )
{
    IInspectable *old;

    if (value) IInspectable_AddRef( value );
    if ((old = InterlockedExchangePointer( (void **)field, value ))) IInspectable_Release( old );
    return S_OK;
}

#define BOOL_PROPERTY( name, field )                                                                             \
    static HRESULT WINAPI filter_get_##name( IHttpBaseProtocolFilter *iface, boolean *value )                     \
    {                                                                                                            \
        *value = !!impl_from_IHttpBaseProtocolFilter( iface )->field;                                            \
        return S_OK;                                                                                             \
    }                                                                                                            \
    static HRESULT WINAPI filter_put_##name( IHttpBaseProtocolFilter *iface, boolean value )                      \
    {                                                                                                            \
        TRACE( "iface %p, value %d.\n", iface, value );                                                          \
        impl_from_IHttpBaseProtocolFilter( iface )->field = !!value;                                             \
        return S_OK;                                                                                             \
    }

BOOL_PROPERTY( AllowAutoRedirect, allow_auto_redirect )
BOOL_PROPERTY( AllowUI, allow_ui )
BOOL_PROPERTY( AutomaticDecompression, automatic_decompression )
BOOL_PROPERTY( UseProxy, use_proxy )

static HRESULT WINAPI filter_get_CacheControl( IHttpBaseProtocolFilter *iface, IHttpCacheControl **value )
{
    struct http_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IHttpCacheControl_AddRef( (*value = impl->cache_control) );
    return S_OK;
}

static HRESULT WINAPI filter_get_CookieManager( IHttpBaseProtocolFilter *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p: the cookie manager is not implemented.\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_get_ClientCertificate( IHttpBaseProtocolFilter *iface, IInspectable **value )
{
    return get_object( &impl_from_IHttpBaseProtocolFilter( iface )->client_certificate, value );
}

static HRESULT WINAPI filter_put_ClientCertificate( IHttpBaseProtocolFilter *iface, IInspectable *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return set_object( &impl_from_IHttpBaseProtocolFilter( iface )->client_certificate, value );
}

static HRESULT WINAPI filter_get_IgnorableServerCertificateErrors( IHttpBaseProtocolFilter *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p: the ignorable certificate errors are not implemented.\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_get_MaxConnectionsPerServer( IHttpBaseProtocolFilter *iface, UINT32 *value )
{
    *value = impl_from_IHttpBaseProtocolFilter( iface )->max_connections;
    return S_OK;
}

static HRESULT WINAPI filter_put_MaxConnectionsPerServer( IHttpBaseProtocolFilter *iface, UINT32 value )
{
    TRACE( "iface %p, value %u.\n", iface, value );
    if (!value) return E_INVALIDARG;
    impl_from_IHttpBaseProtocolFilter( iface )->max_connections = value;
    return S_OK;
}

static HRESULT WINAPI filter_get_ProxyCredential( IHttpBaseProtocolFilter *iface, IInspectable **value )
{
    return get_object( &impl_from_IHttpBaseProtocolFilter( iface )->proxy_credential, value );
}

static HRESULT WINAPI filter_put_ProxyCredential( IHttpBaseProtocolFilter *iface, IInspectable *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return set_object( &impl_from_IHttpBaseProtocolFilter( iface )->proxy_credential, value );
}

static HRESULT WINAPI filter_get_ServerCredential( IHttpBaseProtocolFilter *iface, IInspectable **value )
{
    return get_object( &impl_from_IHttpBaseProtocolFilter( iface )->server_credential, value );
}

static HRESULT WINAPI filter_put_ServerCredential( IHttpBaseProtocolFilter *iface, IInspectable *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return set_object( &impl_from_IHttpBaseProtocolFilter( iface )->server_credential, value );
}

static const IHttpBaseProtocolFilterVtbl filter_vtbl =
{
    filter_QueryInterface,
    filter_AddRef,
    filter_Release,
    /* IInspectable methods */
    filter_GetIids,
    filter_GetRuntimeClassName,
    filter_GetTrustLevel,
    /* IHttpBaseProtocolFilter methods */
    filter_get_AllowAutoRedirect,
    filter_put_AllowAutoRedirect,
    filter_get_AllowUI,
    filter_put_AllowUI,
    filter_get_AutomaticDecompression,
    filter_put_AutomaticDecompression,
    filter_get_CacheControl,
    filter_get_CookieManager,
    filter_get_ClientCertificate,
    filter_put_ClientCertificate,
    filter_get_IgnorableServerCertificateErrors,
    filter_get_MaxConnectionsPerServer,
    filter_put_MaxConnectionsPerServer,
    filter_get_ProxyCredential,
    filter_put_ProxyCredential,
    filter_get_ServerCredential,
    filter_put_ServerCredential,
    filter_get_UseProxy,
    filter_put_UseProxy,
};

DEFINE_IINSPECTABLE( filter2, IHttpBaseProtocolFilter2, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI filter2_get_MaxVersion( IHttpBaseProtocolFilter2 *iface, HttpVersion *value )
{
    *value = impl_from_IHttpBaseProtocolFilter2( iface )->max_version;
    return S_OK;
}

static HRESULT WINAPI filter2_put_MaxVersion( IHttpBaseProtocolFilter2 *iface, HttpVersion value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IHttpBaseProtocolFilter2( iface )->max_version = value;
    return S_OK;
}

static const IHttpBaseProtocolFilter2Vtbl filter2_vtbl =
{
    filter2_QueryInterface,
    filter2_AddRef,
    filter2_Release,
    /* IInspectable methods */
    filter2_GetIids,
    filter2_GetRuntimeClassName,
    filter2_GetTrustLevel,
    /* IHttpBaseProtocolFilter2 methods */
    filter2_get_MaxVersion,
    filter2_put_MaxVersion,
};

DEFINE_IINSPECTABLE( filter3, IHttpBaseProtocolFilter3, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI filter3_get_CookieUsageBehavior( IHttpBaseProtocolFilter3 *iface, HttpCookieUsageBehavior *value )
{
    *value = impl_from_IHttpBaseProtocolFilter3( iface )->cookie_usage;
    return S_OK;
}

static HRESULT WINAPI filter3_put_CookieUsageBehavior( IHttpBaseProtocolFilter3 *iface, HttpCookieUsageBehavior value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IHttpBaseProtocolFilter3( iface )->cookie_usage = value;
    return S_OK;
}

static const IHttpBaseProtocolFilter3Vtbl filter3_vtbl =
{
    filter3_QueryInterface,
    filter3_AddRef,
    filter3_Release,
    /* IInspectable methods */
    filter3_GetIids,
    filter3_GetRuntimeClassName,
    filter3_GetTrustLevel,
    /* IHttpBaseProtocolFilter3 methods */
    filter3_get_CookieUsageBehavior,
    filter3_put_CookieUsageBehavior,
};

DEFINE_IINSPECTABLE( filter4, IHttpBaseProtocolFilter4, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI filter4_add_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *iface, IInspectable *handler,
                                                                   EventRegistrationToken *token )
{
    struct http_filter *impl = impl_from_IHttpBaseProtocolFilter4( iface );

    /* no request is sent, so the event never fires */
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    if (!handler) return E_INVALIDARG;
    token->value = InterlockedIncrement( &impl->next_token );
    return S_OK;
}

static HRESULT WINAPI filter4_remove_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *iface,
                                                                      EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return S_OK;
}

static HRESULT WINAPI filter4_ClearAuthenticationCache( IHttpBaseProtocolFilter4 *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static const IHttpBaseProtocolFilter4Vtbl filter4_vtbl =
{
    filter4_QueryInterface,
    filter4_AddRef,
    filter4_Release,
    /* IInspectable methods */
    filter4_GetIids,
    filter4_GetRuntimeClassName,
    filter4_GetTrustLevel,
    /* IHttpBaseProtocolFilter4 methods */
    filter4_add_ServerCustomValidationRequested,
    filter4_remove_ServerCustomValidationRequested,
    filter4_ClearAuthenticationCache,
};

DEFINE_IINSPECTABLE( filter5, IHttpBaseProtocolFilter5, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI filter5_get_User( IHttpBaseProtocolFilter5 *iface, IInspectable **value )
{
    /* a filter made with the default constructor is for no particular user */
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static const IHttpBaseProtocolFilter5Vtbl filter5_vtbl =
{
    filter5_QueryInterface,
    filter5_AddRef,
    filter5_Release,
    /* IInspectable methods */
    filter5_GetIids,
    filter5_GetRuntimeClassName,
    filter5_GetTrustLevel,
    /* IHttpBaseProtocolFilter5 methods */
    filter5_get_User,
};

DEFINE_IINSPECTABLE( http_filter, IHttpFilter, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI http_filter_SendRequestAsync( IHttpFilter *iface, IInspectable *request, IInspectable **operation )
{
    FIXME( "iface %p, request %p: sending requests is not implemented.\n", iface, request );
    *operation = NULL;
    return E_NOTIMPL;
}

static const IHttpFilterVtbl http_filter_vtbl =
{
    http_filter_QueryInterface,
    http_filter_AddRef,
    http_filter_Release,
    /* IInspectable methods */
    http_filter_GetIids,
    http_filter_GetRuntimeClassName,
    http_filter_GetTrustLevel,
    /* IHttpFilter methods */
    http_filter_SendRequestAsync,
};

DEFINE_IINSPECTABLE( filter_closable, IClosable, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI filter_closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static const IClosableVtbl filter_closable_vtbl =
{
    filter_closable_QueryInterface,
    filter_closable_AddRef,
    filter_closable_Release,
    /* IInspectable methods */
    filter_closable_GetIids,
    filter_closable_GetRuntimeClassName,
    filter_closable_GetTrustLevel,
    /* IClosable methods */
    filter_closable_Close,
};

static HRESULT filter_create( IInspectable **out )
{
    struct simple_object *cache;
    struct http_filter *impl;
    HRESULT hr;

    if (FAILED(hr = simple_object_create( sizeof(struct cache_control), &cache_control_vtbl, &IID_IHttpCacheControl,
                                          L"Windows.Web.Http.Filters.HttpCacheControl", NULL, &cache ))) return hr;
    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IInspectable_Release( (IInspectable *)cache );
        return E_OUTOFMEMORY;
    }
    impl->IHttpBaseProtocolFilter_iface.lpVtbl = &filter_vtbl;
    impl->IHttpBaseProtocolFilter2_iface.lpVtbl = &filter2_vtbl;
    impl->IHttpBaseProtocolFilter3_iface.lpVtbl = &filter3_vtbl;
    impl->IHttpBaseProtocolFilter4_iface.lpVtbl = &filter4_vtbl;
    impl->IHttpBaseProtocolFilter5_iface.lpVtbl = &filter5_vtbl;
    impl->IHttpFilter_iface.lpVtbl = &http_filter_vtbl;
    impl->IClosable_iface.lpVtbl = &filter_closable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IHttpBaseProtocolFilter_iface )))
    {
        IInspectable_Release( (IInspectable *)cache );
        free( impl );
        return hr;
    }
    impl->allow_auto_redirect = impl->allow_ui = impl->automatic_decompression = impl->use_proxy = TRUE;
    impl->max_connections = 6;
    impl->max_version = HttpVersion_Http20;
    impl->cookie_usage = HttpCookieUsageBehavior_Default;
    impl->cache_control = (IHttpCacheControl *)cache;

    TRACE( "created %p.\n", impl );
    *out = (IInspectable *)&impl->IHttpBaseProtocolFilter_iface;
    return S_OK;
}

static struct static_factory http_filter_static_factory =
{
    {&static_factory_vtbl}, 1, L"Windows.Web.Http.Filters.HttpBaseProtocolFilter", filter_create, 0,
};

IActivationFactory *http_filter_factory = &http_filter_static_factory.IActivationFactory_iface;

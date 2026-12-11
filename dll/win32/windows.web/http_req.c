/* WinRT Windows.Web.Http: HttpRequestMessage and HttpResponseMessage
 *
 * Copyright (C) 2026 Tomas Srnka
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

#include "http.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/*
 * HttpRequestMessage and HttpResponseMessage. The properties Properties and TransportInformation of the request,
 * and the typed header properties, are not implemented (FIXME + E_NOTIMPL). Behaviour chosen where the documentation
 * is silent (not measured on Windows): a request created without a method has the method GET and no URI; Close
 * releases the content and the URI.
 */

/* ---- HttpRequestMessage ---- */

struct http_request
{
    IHttpRequestMessage IHttpRequestMessage_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    IHttpMethod *method;
    IUriRuntimeClass *uri;
    struct http_headers *headers;
    IInspectable *headers_iface;
    IHttpContent *content;
};

static inline struct http_request *impl_from_IHttpRequestMessage( IHttpRequestMessage *iface )
{
    return CONTAINING_RECORD( iface, struct http_request, IHttpRequestMessage_iface );
}

static HRESULT WINAPI request_QueryInterface( IHttpRequestMessage *iface, REFIID iid, void **out )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpRequestMessage ))
        *out = &impl->IHttpRequestMessage_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI request_AddRef( IHttpRequestMessage *iface )
{
    return InterlockedIncrement( &impl_from_IHttpRequestMessage( iface )->ref );
}

static ULONG WINAPI request_Release( IHttpRequestMessage *iface )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->method) IHttpMethod_Release( impl->method );
        if (impl->uri) IUriRuntimeClass_Release( impl->uri );
        if (impl->content) IHttpContent_Release( impl->content );
        IInspectable_Release( impl->headers_iface );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI request_GetIids( IHttpRequestMessage *iface, ULONG *iid_count, IID **iids )
{
    IID list[3] = { IID_IHttpRequestMessage, IID_IClosable, IID_IStringable };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI request_GetRuntimeClassName( IHttpRequestMessage *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpRequestMessage", class_name );
}

static HRESULT WINAPI request_GetTrustLevel( IHttpRequestMessage *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI request_get_Content( IHttpRequestMessage *iface, IHttpContent **value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->content;
    if (*value) IHttpContent_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI request_put_Content( IHttpRequestMessage *iface, IHttpContent *value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );
    IHttpContent *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IHttpContent_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->content;
    impl->content = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IHttpContent_Release( old );
    return S_OK;
}

static HRESULT WINAPI request_get_Headers( IHttpRequestMessage *iface, IHttpRequestHeaderCollection **value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = (IHttpRequestHeaderCollection *)impl->headers_iface;
    IInspectable_AddRef( impl->headers_iface );
    return S_OK;
}

static HRESULT WINAPI request_get_Method( IHttpRequestMessage *iface, IHttpMethod **value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->method;
    if (*value) IHttpMethod_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI request_put_Method( IHttpRequestMessage *iface, IHttpMethod *value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );
    IHttpMethod *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    IHttpMethod_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->method;
    impl->method = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IHttpMethod_Release( old );
    return S_OK;
}

static HRESULT WINAPI request_get_Properties( IHttpRequestMessage *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p: Properties is not implemented.\n", iface, value );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI request_get_RequestUri( IHttpRequestMessage *iface, IUriRuntimeClass **value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->uri;
    if (*value) IUriRuntimeClass_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI request_put_RequestUri( IHttpRequestMessage *iface, IUriRuntimeClass *value )
{
    struct http_request *impl = impl_from_IHttpRequestMessage( iface );
    IUriRuntimeClass *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IUriRuntimeClass_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->uri;
    impl->uri = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IUriRuntimeClass_Release( old );
    return S_OK;
}

static HRESULT WINAPI request_get_TransportInformation( IHttpRequestMessage *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p: TransportInformation is not implemented.\n", iface, value );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

static const IHttpRequestMessageVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    /* IInspectable methods */
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    /* IHttpRequestMessage methods */
    request_get_Content,
    request_put_Content,
    request_get_Headers,
    request_get_Method,
    request_put_Method,
    request_get_Properties,
    request_get_RequestUri,
    request_put_RequestUri,
    request_get_TransportInformation,
};

DEFINE_IINSPECTABLE_N( request_closable, IClosable, struct http_request, IHttpRequestMessage_iface )

static HRESULT WINAPI request_closable_Close( IClosable *iface )
{
    struct http_request *impl = CONTAINING_RECORD( iface, struct http_request, IClosable_iface );
    IHttpContent *content;
    IUriRuntimeClass *uri;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    content = impl->content;
    uri = impl->uri;
    impl->content = NULL;
    impl->uri = NULL;
    LeaveCriticalSection( &impl->cs );
    if (content) IHttpContent_Release( content );
    if (uri) IUriRuntimeClass_Release( uri );
    return S_OK;
}

static const IClosableVtbl request_closable_vtbl =
{
    request_closable_QueryInterface,
    request_closable_AddRef,
    request_closable_Release,
    request_closable_GetIids,
    request_closable_GetRuntimeClassName,
    request_closable_GetTrustLevel,
    request_closable_Close,
};

DEFINE_IINSPECTABLE_N( request_str, IStringable, struct http_request, IHttpRequestMessage_iface )

static HRESULT WINAPI request_str_ToString( IStringable *iface, HSTRING *value )
{
    struct http_request *impl = CONTAINING_RECORD( iface, struct http_request, IStringable_iface );
    WCHAR *method = NULL;
    HSTRING uri = NULL, method_str = NULL;
    struct strbuf buf = {0};
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->method) IHttpMethod_get_Method( impl->method, &method_str );
    if (impl->uri) IUriRuntimeClass_get_AbsoluteUri( impl->uri, &uri );
    LeaveCriticalSection( &impl->cs );

    /* "Method: GET, RequestUri: 'http://...'" */
    hr = strbuf_append( &buf, L"Method: ", 8 );
    if (SUCCEEDED( hr ) && method_str) hr = strbuf_append( &buf, WindowsGetStringRawBuffer( method_str, NULL ),
                                                           WindowsGetStringLen( method_str ) );
    if (SUCCEEDED( hr )) hr = strbuf_append( &buf, L", RequestUri: '", 15 );
    if (SUCCEEDED( hr ) && uri) hr = strbuf_append( &buf, WindowsGetStringRawBuffer( uri, NULL ),
                                                    WindowsGetStringLen( uri ) );
    if (SUCCEEDED( hr )) hr = strbuf_append_char( &buf, '\'' );
    if (SUCCEEDED( hr )) hr = strbuf_to_hstring( &buf, value );
    strbuf_free( &buf );
    WindowsDeleteString( uri );
    WindowsDeleteString( method_str );
    free( method );
    return hr;
}

static const IStringableVtbl request_str_vtbl =
{
    request_str_QueryInterface,
    request_str_AddRef,
    request_str_Release,
    request_str_GetIids,
    request_str_GetRuntimeClassName,
    request_str_GetTrustLevel,
    request_str_ToString,
};

static HRESULT request_new( IHttpMethod *method, IUriRuntimeClass *uri, IInspectable **out )
{
    struct http_request *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpRequestMessage_iface.lpVtbl = &request_vtbl;
    impl->IClosable_iface.lpVtbl = &request_closable_vtbl;
    impl->IStringable_iface.lpVtbl = &request_str_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (FAILED(hr = http_headers_create( HEADERS_REQUEST, &impl->headers, &impl->headers_iface )))
    {
        DeleteCriticalSection( &impl->cs );
        free( impl );
        return hr;
    }
    if (method) { impl->method = method; IHttpMethod_AddRef( method ); }
    else if (FAILED(hr = http_method_create( L"GET", 3, (IInspectable **)&impl->method )))
    {
        IHttpRequestMessage_Release( &impl->IHttpRequestMessage_iface );
        return hr;
    }
    if (uri) { impl->uri = uri; IUriRuntimeClass_AddRef( uri ); }
    *out = (IInspectable *)&impl->IHttpRequestMessage_iface;
    return S_OK;
}

struct http_request *http_request_from( IInspectable *obj )
{
    IHttpRequestMessage *msg = (IHttpRequestMessage *)obj;

    if (!msg || msg->lpVtbl != &request_vtbl) return NULL;
    return impl_from_IHttpRequestMessage( msg );
}

/* a copy of everything a send needs; *headers is borrowed (valid while REQ is alive); the caller releases *content and *uri, and free()s *method */
HRESULT http_request_get( struct http_request *req, WCHAR **method, IUriRuntimeClass **uri,
                          struct http_headers **headers, IHttpContent **content )
{
    EnterCriticalSection( &req->cs );
    *method = method_text_of( req->method );
    *uri = req->uri;
    if (*uri) IUriRuntimeClass_AddRef( *uri );
    *content = req->content;
    if (*content) IHttpContent_AddRef( *content );
    LeaveCriticalSection( &req->cs );
    *headers = req->headers;
    return *method ? S_OK : E_INVALIDARG;
}

/* the factory */

struct request_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpRequestMessageFactory IHttpRequestMessageFactory_iface;
    LONG ref;
};

static inline struct request_factory *impl_from_request_af( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct request_factory, IActivationFactory_iface );
}

static HRESULT WINAPI rfactory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct request_factory *impl = impl_from_request_af( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IHttpRequestMessageFactory ))
        *out = &impl->IHttpRequestMessageFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI rfactory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_request_af( iface )->ref );
}

static ULONG WINAPI rfactory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_request_af( iface )->ref );
}

static HRESULT WINAPI rfactory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2] = { IID_IActivationFactory, IID_IHttpRequestMessageFactory };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI rfactory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpRequestMessage", class_name );
}

static HRESULT WINAPI rfactory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI rfactory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return request_new( NULL, NULL, instance );
}

static const IActivationFactoryVtbl rfactory_vtbl =
{
    rfactory_QueryInterface,
    rfactory_AddRef,
    rfactory_Release,
    rfactory_GetIids,
    rfactory_GetRuntimeClassName,
    rfactory_GetTrustLevel,
    rfactory_ActivateInstance,
};

DEFINE_IINSPECTABLE_N( rcreate, IHttpRequestMessageFactory, struct request_factory, IActivationFactory_iface )

static HRESULT WINAPI rcreate_Create( IHttpRequestMessageFactory *iface, IHttpMethod *method, IUriRuntimeClass *uri,
                                      IInspectable **value )
{
    TRACE( "iface %p, method %p, uri %p, value %p.\n", iface, method, uri, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!method) return E_INVALIDARG;
    return request_new( method, uri, value );
}

static const IHttpRequestMessageFactoryVtbl rcreate_vtbl =
{
    rcreate_QueryInterface,
    rcreate_AddRef,
    rcreate_Release,
    rcreate_GetIids,
    rcreate_GetRuntimeClassName,
    rcreate_GetTrustLevel,
    (void *)rcreate_Create,
};

static struct request_factory request_factory =
{
    {&rfactory_vtbl},
    {&rcreate_vtbl},
    1,
};

IActivationFactory *http_request_factory_iface = &request_factory.IActivationFactory_iface;

/* ---- HttpResponseMessage ---- */

struct http_response
{
    IHttpResponseMessage IHttpResponseMessage_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    INT32 status;
    WCHAR *reason;
    struct http_headers *headers;
    IInspectable *headers_iface;
    IHttpContent *content;
    IHttpRequestMessage *request;
    INT32 source;
    INT32 version;
};

static inline struct http_response *impl_from_IHttpResponseMessage( IHttpResponseMessage *iface )
{
    return CONTAINING_RECORD( iface, struct http_response, IHttpResponseMessage_iface );
}

static HRESULT WINAPI response_QueryInterface( IHttpResponseMessage *iface, REFIID iid, void **out )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpResponseMessage ))
        *out = &impl->IHttpResponseMessage_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI response_AddRef( IHttpResponseMessage *iface )
{
    return InterlockedIncrement( &impl_from_IHttpResponseMessage( iface )->ref );
}

static ULONG WINAPI response_Release( IHttpResponseMessage *iface )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->content) IHttpContent_Release( impl->content );
        if (impl->request) IHttpRequestMessage_Release( impl->request );
        IInspectable_Release( impl->headers_iface );
        free( impl->reason );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI response_GetIids( IHttpResponseMessage *iface, ULONG *iid_count, IID **iids )
{
    IID list[3] = { IID_IHttpResponseMessage, IID_IClosable, IID_IStringable };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI response_GetRuntimeClassName( IHttpResponseMessage *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpResponseMessage", class_name );
}

static HRESULT WINAPI response_GetTrustLevel( IHttpResponseMessage *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI response_get_Content( IHttpResponseMessage *iface, IHttpContent **value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->content;
    if (*value) IHttpContent_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI response_put_Content( IHttpResponseMessage *iface, IHttpContent *value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );
    IHttpContent *old;

    if (value) IHttpContent_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->content;
    impl->content = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IHttpContent_Release( old );
    return S_OK;
}

static HRESULT WINAPI response_get_Headers( IHttpResponseMessage *iface, IHttpResponseHeaderCollection **value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = (IHttpResponseHeaderCollection *)impl->headers_iface;
    IInspectable_AddRef( impl->headers_iface );
    return S_OK;
}

static HRESULT WINAPI response_get_IsSuccessStatusCode( IHttpResponseMessage *iface, boolean *value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    if (!value) return E_POINTER;
    *value = impl->status >= 200 && impl->status <= 299;
    return S_OK;
}

static HRESULT WINAPI response_get_ReasonPhrase( IHttpResponseMessage *iface, HSTRING *value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = WindowsCreateString( impl->reason, wcslen( impl->reason ), value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI response_put_ReasonPhrase( IHttpResponseMessage *iface, HSTRING value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );
    UINT32 len;
    const WCHAR *raw;
    WCHAR *copy, *old;

    raw = value ? WindowsGetStringRawBuffer( value, &len ) : L"";
    if (!value) len = 0;
    if (len > 1024) return E_BOUNDS;
    if (!(copy = malloc( (len + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( copy, raw, len * sizeof(WCHAR) );
    copy[len] = 0;
    EnterCriticalSection( &impl->cs );
    old = impl->reason;
    impl->reason = copy;
    LeaveCriticalSection( &impl->cs );
    free( old );
    return S_OK;
}

static HRESULT WINAPI response_get_RequestMessage( IHttpResponseMessage *iface, IHttpRequestMessage **value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->request;
    if (*value) IHttpRequestMessage_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI response_put_RequestMessage( IHttpResponseMessage *iface, IHttpRequestMessage *value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );
    IHttpRequestMessage *old;

    if (value) IHttpRequestMessage_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->request;
    impl->request = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IHttpRequestMessage_Release( old );
    return S_OK;
}

static HRESULT WINAPI response_get_Source( IHttpResponseMessage *iface, HttpResponseMessageSource *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IHttpResponseMessage( iface )->source;
    return S_OK;
}

static HRESULT WINAPI response_put_Source( IHttpResponseMessage *iface, HttpResponseMessageSource value )
{
    impl_from_IHttpResponseMessage( iface )->source = value;
    return S_OK;
}

static HRESULT WINAPI response_get_StatusCode( IHttpResponseMessage *iface, HttpStatusCode *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IHttpResponseMessage( iface )->status;
    return S_OK;
}

static HRESULT WINAPI response_put_StatusCode( IHttpResponseMessage *iface, HttpStatusCode value )
{
    impl_from_IHttpResponseMessage( iface )->status = value;
    return S_OK;
}

static HRESULT WINAPI response_get_Version( IHttpResponseMessage *iface, HttpVersion *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IHttpResponseMessage( iface )->version;
    return S_OK;
}

static HRESULT WINAPI response_put_Version( IHttpResponseMessage *iface, HttpVersion value )
{
    impl_from_IHttpResponseMessage( iface )->version = value;
    return S_OK;
}

static HRESULT WINAPI response_EnsureSuccessStatusCode( IHttpResponseMessage *iface, IHttpResponseMessage **value )
{
    struct http_response *impl = impl_from_IHttpResponseMessage( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (impl->status < 200 || impl->status > 299) return (HRESULT)(0x80190000 | (impl->status & 0xffff));
    *value = iface;
    IHttpResponseMessage_AddRef( iface );
    return S_OK;
}

static const IHttpResponseMessageVtbl response_vtbl =
{
    response_QueryInterface,
    response_AddRef,
    response_Release,
    /* IInspectable methods */
    response_GetIids,
    response_GetRuntimeClassName,
    response_GetTrustLevel,
    /* IHttpResponseMessage methods */
    response_get_Content,
    response_put_Content,
    response_get_Headers,
    response_get_IsSuccessStatusCode,
    response_get_ReasonPhrase,
    response_put_ReasonPhrase,
    response_get_RequestMessage,
    response_put_RequestMessage,
    response_get_Source,
    response_put_Source,
    response_get_StatusCode,
    response_put_StatusCode,
    response_get_Version,
    response_put_Version,
    response_EnsureSuccessStatusCode,
};

DEFINE_IINSPECTABLE_N( response_closable, IClosable, struct http_response, IHttpResponseMessage_iface )

static HRESULT WINAPI response_closable_Close( IClosable *iface )
{
    struct http_response *impl = CONTAINING_RECORD( iface, struct http_response, IClosable_iface );
    IHttpContent *content;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    content = impl->content;
    impl->content = NULL;
    LeaveCriticalSection( &impl->cs );
    if (content) IHttpContent_Release( content );
    return S_OK;
}

static const IClosableVtbl response_closable_vtbl =
{
    response_closable_QueryInterface,
    response_closable_AddRef,
    response_closable_Release,
    response_closable_GetIids,
    response_closable_GetRuntimeClassName,
    response_closable_GetTrustLevel,
    response_closable_Close,
};

DEFINE_IINSPECTABLE_N( response_str, IStringable, struct http_response, IHttpResponseMessage_iface )

static HRESULT WINAPI response_str_ToString( IStringable *iface, HSTRING *value )
{
    struct http_response *impl = CONTAINING_RECORD( iface, struct http_response, IStringable_iface );
    WCHAR text[1200];

    if (!value) return E_POINTER;
    swprintf( text, ARRAY_SIZE(text), L"StatusCode: %d, ReasonPhrase: '%ls'", impl->status, impl->reason );
    return WindowsCreateString( text, wcslen( text ), value );
}

static const IStringableVtbl response_str_vtbl =
{
    response_str_QueryInterface,
    response_str_AddRef,
    response_str_Release,
    response_str_GetIids,
    response_str_GetRuntimeClassName,
    response_str_GetTrustLevel,
    response_str_ToString,
};

BOOL http_response_unused( IInspectable *response, IHttpContent *content )
{
    struct http_response *impl = CONTAINING_RECORD( (IHttpResponseMessage *)response, struct http_response,
                                                    IHttpResponseMessage_iface );

    return InterlockedCompareExchange( &impl->ref, 0, 0 ) == 1 && impl->content == content;
}

/* headers and content move into the response (the caller's references are consumed) */
HRESULT http_response_create( int status, const WCHAR *reason, struct http_headers *headers, IInspectable *headers_iface,
                              IHttpContent *content, IInspectable *request, IInspectable **out )
{
    struct http_response *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpResponseMessage_iface.lpVtbl = &response_vtbl;
    impl->IClosable_iface.lpVtbl = &response_closable_vtbl;
    impl->IStringable_iface.lpVtbl = &response_str_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->status = status;
    impl->source = HttpResponseMessageSource_Network;
    impl->version = HttpVersion_Http11;
    impl->headers = headers;
    impl->headers_iface = headers_iface;
    impl->content = content;
    if (request) { impl->request = (IHttpRequestMessage *)request; IHttpRequestMessage_AddRef( impl->request ); }
    if (!(impl->reason = wcsdup( reason ? reason : L"" )))
    {
        IHttpResponseMessage_Release( &impl->IHttpResponseMessage_iface );
        return E_OUTOFMEMORY;
    }
    *out = (IInspectable *)&impl->IHttpResponseMessage_iface;
    return S_OK;
}

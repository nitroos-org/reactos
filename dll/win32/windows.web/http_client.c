/* WinRT Windows.Web.Http.HttpClient: the client object and its WinHTTP transport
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
#include <zlib.h>
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

static const GUID IID_IWeakReferenceSource_ = { 0x00000038, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID IID_IWeakReference_ = { 0x00000037, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

/*
 * HttpClient over WinHTTP. A request is described (method, URL, header lines, body bytes) on the calling thread and
 * performed on a thread pool thread, which completes the operation. Security properties: WinHTTP's defaults are used
 * throughout and nothing weakens them: the server certificate of an https request is validated by WinHTTP (no option
 * that turns checks off is offered or set), redirects follow WinHTTP's default policy, no credentials are sent
 * unless the caller put an Authorization header on the request, the Authorization and Cookie headers of the caller
 * are dropped when a redirect leaves the origin (scheme, host, port) of the request (VERIFY ON ORACLE: what Windows
 * does there is not measured), and every length the server controls is bounded:
 * a header section of HTTP_MAX_HEADER_BYTES, HTTP_MAX_HEADERS lines, and a body of at most HTTP_MAX_BODY_BYTES
 * (larger fails the operation with ERROR_FILE_TOO_LARGE).
 *
 * The whole body is read before the operation completes, also for HttpCompletionOption::ResponseHeadersRead (the
 * option is accepted and treated as ResponseContentRead). GetInputStreamAsync is not implemented (IInputStream has
 * no implementation in this DLL). Progress is not reported. The request messages of
 * HttpClient.SendRequestAsync give their content only if the content is an object of this DLL (HttpStringContent).
 *
 * Behaviour chosen where the documentation is silent (not measured on Windows):
 *  - GetStringAsync and GetBufferAsync fail with 0x80190000 + the status code when the status is not 2xx.
 *  - Close marks the client closed; later requests and DefaultRequestHeaders fail with RO_E_CLOSED. A request in
 *    flight is not cancelled (measured on Windows: its operation stays Started); the last one closes the session.
 *  - The default headers of the client are sent with every request; a header of the request of the same name replaces
 *    the default value.
 *  - A response header whose name starts with "Content-", or is Allow, Expires or Last-Modified, belongs to the
 *    content headers of the response; the others to the response headers.
 *  - A WinHTTP failure is reported as HRESULT_FROM_WIN32 of its error code; a body shorter than the announced
 *    Content-Length is ERROR_WINHTTP_CONNECTION_ERROR.
 */

/* The shared block of the weak references of one client: the client sets TARGET to NULL (under LOCK) when its last
 * strong reference goes; Resolve takes a strong reference only if the count is not zero (under LOCK), so a client
 * cannot be resurrected. */
struct weak_block
{
    LONG ref;
    CRITICAL_SECTION lock;
    struct http_client *target;
};

struct http_client
{
    IHttpClient IHttpClient_iface;
    IHttpClient2 IHttpClient2_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    struct weak_source weak_source_iface;
    LONG ref;
    struct weak_block *weak;        /* created by the first GetWeakReference, guarded by cs */
    IUnknown *marshaler;            /* free-threaded marshaler, aggregated: the object is agile */
    HSTRING privacy;                /* DefaultPrivacyAnnotation */
    CRITICAL_SECTION cs;
    BOOL closed;
    HINTERNET session;
    struct http_headers *default_headers;
    IInspectable *default_headers_iface;
    struct send_ctx **active;       /* requests in flight: the last one closes the session of a closed client */
    UINT32 active_count, active_cap;
};

struct send_ctx
{
    IHttpClient *client;
    HINTERNET session;
    WCHAR *method;
    WCHAR *url;
    WCHAR *header_block;        /* "Name: value\r\n" lines, or NULL */
    BYTE *body;
    SIZE_T body_len;
    IHttpContent *body_content; /* a content whose bytes are still arriving: the worker waits for them, then copies */
    IInspectable *request;
    struct http_client *owner;  /* the client (kept alive by client_ref) */
    struct http_async *op;
    int result;                 /* 0 response, 1 string, 2 buffer */
    BOOL ensure_success;
    BOOL headers_read;          /* ResponseHeadersRead: the operation completes at the headers, the body follows */
    BOOL decode;                /* Accept-Encoding was added by the client: gzip and deflate bodies are decoded */
};

static void weak_block_release( struct weak_block *block );

static inline struct http_client *impl_from_IHttpClient( IHttpClient *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, IHttpClient_iface );
}

static HRESULT WINAPI client_QueryInterface( IHttpClient *iface, REFIID iid, void **out )
{
    struct http_client *impl = impl_from_IHttpClient( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpClient ))
        *out = &impl->IHttpClient_iface;
    else if (IsEqualGUID( iid, &IID_IHttpClient2 ))
        *out = &impl->IHttpClient2_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource_ ))
        *out = &impl->weak_source_iface;
    else if (IsEqualGUID( iid, &IID_IMarshal ))
        return IUnknown_QueryInterface( impl->marshaler, iid, out );
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI client_AddRef( IHttpClient *iface )
{
    return InterlockedIncrement( &impl_from_IHttpClient( iface )->ref );
}

static ULONG WINAPI client_Release( IHttpClient *iface )
{
    struct http_client *impl = impl_from_IHttpClient( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->weak)
        {
            /* no new strong reference can be taken from now on (Resolve checks the count under the lock) */
            EnterCriticalSection( &impl->weak->lock );
            impl->weak->target = NULL;
            LeaveCriticalSection( &impl->weak->lock );
            weak_block_release( impl->weak );
        }
        if (impl->marshaler) IUnknown_Release( impl->marshaler );
        WindowsDeleteString( impl->privacy );
        if (impl->session) WinHttpCloseHandle( impl->session );
        free( impl->active );
        IInspectable_Release( impl->default_headers_iface );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI client_GetIids( IHttpClient *iface, ULONG *iid_count, IID **iids )
{
    /* the order Windows 10 reports (measured) */
    IID list[5] = { IID_IHttpClient, IID_IWeakReferenceSource_, IID_IHttpClient2, IID_IStringable, IID_IClosable };

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI client_GetRuntimeClassName( IHttpClient *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Web.Http.HttpClient", class_name );
}

static HRESULT WINAPI client_GetTrustLevel( IHttpClient *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static void send_ctx_free( struct send_ctx *ctx )
{
    if (ctx->client) IHttpClient_Release( ctx->client );
    if (ctx->request) IInspectable_Release( ctx->request );
    if (ctx->body_content) IHttpContent_Release( ctx->body_content );
    free( ctx->method );
    free( ctx->url );
    free( ctx->header_block );
    free( ctx->body );
    free( ctx );
}

/* appends the lines of HEADERS to the block; names already in the block (case-insensitive) are skipped */
static HRESULT block_add_headers( struct strbuf *block, struct http_headers *headers, struct http_headers *seen )
{
    struct http_header_copy *lines;
    UINT32 i, count;
    HRESULT hr;

    /* the collections are shared with the caller, who may change them on another thread: work on a copy */
    if (FAILED(hr = http_headers_copy( headers, &lines, &count ))) return hr;
    for (i = 0; SUCCEEDED( hr ) && i < count; i++)
    {
        const WCHAR *name = lines[i].name, *value = lines[i].value;
        WCHAR *dup;

        if (seen && (dup = http_headers_find( seen, name )))
        {
            free( dup );
            continue;
        }
        hr = strbuf_append( block, name, wcslen( name ) );
        if (SUCCEEDED( hr )) hr = strbuf_append( block, L": ", 2 );
        if (SUCCEEDED( hr )) hr = strbuf_append( block, value, wcslen( value ) );
        if (SUCCEEDED( hr )) hr = strbuf_append( block, L"\r\n", 2 );
    }
    http_headers_free_copy( lines, count );
    return hr;
}

/* Starts a request: METHOD on URI with an optional request message (its headers and content win over the client's
 * defaults) and an optional CONTENT (when there is no request message). */
static HRESULT client_start( struct http_client *client, const WCHAR *method, IUriRuntimeClass *uri,
                             struct http_request *request, IHttpContent *content, enum http_async_kind kind,
                             int result, IInspectable *request_obj, IInspectable **operation )
{
    struct http_headers *own_headers = NULL, *content_headers = NULL;
    struct strbuf block = {0};
    struct send_ctx *ctx;
    HSTRING absolute = NULL;
    IUriRuntimeClass *req_uri = NULL;
    IHttpContent *req_content = NULL;
    WCHAR *req_method = NULL;
    HRESULT hr;

    *operation = NULL;
    if (!(ctx = calloc( 1, sizeof(*ctx) ))) return E_OUTOFMEMORY;
    ctx->headers_read = (result & 0x100) != 0;
    result &= 0xff;
    ctx->result = result;
    ctx->ensure_success = result != 0;

    EnterCriticalSection( &client->cs );
    if (client->closed)
    {
        LeaveCriticalSection( &client->cs );
        free( ctx );
        return RO_E_CLOSED_HR;
    }
    if (!client->session &&
        !(client->session = WinHttpOpen( NULL, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, 0 )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        LeaveCriticalSection( &client->cs );
        free( ctx );
        return hr;
    }
    ctx->session = client->session;
    LeaveCriticalSection( &client->cs );

    if (request)
    {
        if (FAILED(hr = http_request_get( request, &req_method, &req_uri, &own_headers, &req_content ))) goto done;
        method = req_method;
        uri = req_uri;
        content = req_content;
        ctx->request = request_obj;
        IInspectable_AddRef( request_obj );
    }

    if (!uri) { hr = E_POINTER; goto done; }
    if (FAILED(hr = IUriRuntimeClass_get_AbsoluteUri( uri, &absolute ))) goto done;
    {
        /* a scheme that is not http or https is refused at the call (measured on Windows 10 for ftp: 0x8000000E) */
        const WCHAR *u = WindowsGetStringRawBuffer( absolute, NULL );

        if (_wcsnicmp( u, L"http://", 7 ) && _wcsnicmp( u, L"https://", 8 )) { hr = E_ILLEGAL_METHOD_CALL_HR; goto done; }
    }
    if (WindowsGetStringLen( absolute ) > HTTP_MAX_URL_CHARS) { hr = E_BOUNDS; goto done; }
    if (!(ctx->url = wcsdup( WindowsGetStringRawBuffer( absolute, NULL ) ))) { hr = E_OUTOFMEMORY; goto done; }
    if (!(ctx->method = wcsdup( method ))) { hr = E_OUTOFMEMORY; goto done; }

    if (content)
    {
        struct http_content *ours = http_content_from( content );
        const BYTE *bytes;
        SIZE_T len;

        if (!ours)
        {
            FIXME( "content %p is not an object of this DLL: not implemented.\n", content );
            hr = E_NOTIMPL;
            goto done;
        }
        if (http_content_pending( ours ))
        {
            /* the content of a response completed at its headers, whose body is still arriving: its bytes are not
             * final, so they are not read here; the worker waits for them */
            IHttpContent_AddRef( content );
            ctx->body_content = content;
        }
        else
        {
            bytes = http_content_bytes( ours, &len );
            if (len && !(ctx->body = malloc( len ))) { hr = E_OUTOFMEMORY; goto done; }
            if (len) memcpy( ctx->body, bytes, len );
            ctx->body_len = len;
        }
        content_headers = http_content_headers( ours );
    }

    /* header lines: the content's, then the request's, then the client's defaults (the first of a name wins) */
    /* Accept-Encoding comes first, as on Windows 10 (the response is decoded: see http_client_send), unless the
     * caller sets one of its own; then the client's defaults, then the request's lines (measured wire order on
     * Windows 10: Accept-Encoding, default headers, request headers, Host, Connection; no User-Agent) */
    {
        struct http_headers *seen = own_headers ? own_headers : content_headers;
        WCHAR *ae = NULL;
        BOOL has_ae = FALSE;
        struct http_headers *sets[3] = { content_headers, own_headers, client->default_headers };
        int k;

        for (k = 0; k < 3; k++)
            if (sets[k] && (ae = http_headers_find( sets[k], L"Accept-Encoding" ))) { has_ae = TRUE; free( ae ); }
        if (!has_ae)
        {
            ctx->decode = TRUE;
            if (FAILED(hr = strbuf_append( &block, L"Accept-Encoding: gzip, deflate\r\n", 32 ))) goto done;
        }
        if (content_headers && FAILED(hr = block_add_headers( &block, content_headers, NULL ))) goto done;
        if (FAILED(hr = block_add_headers( &block, client->default_headers, seen ))) goto done;
        if (own_headers && FAILED(hr = block_add_headers( &block, own_headers, content_headers ))) goto done;
    }
    if (block.len && !(ctx->header_block = wcsdup( block.str ))) { hr = E_OUTOFMEMORY; goto done; }

    IHttpClient_AddRef( &client->IHttpClient_iface );
    ctx->client = &client->IHttpClient_iface;
    ctx->owner = client;
    hr = http_async_create( kind, http_client_send, ctx, operation );
    if (SUCCEEDED( hr )) ctx = NULL;   /* the thread owns it now */

done:
    strbuf_free( &block );
    WindowsDeleteString( absolute );
    if (req_uri) IUriRuntimeClass_Release( req_uri );
    if (req_content) IHttpContent_Release( req_content );
    free( req_method );
    if (ctx) send_ctx_free( ctx );
    return hr;
}

static HRESULT start_simple( IHttpClient *iface, const WCHAR *method, IUriRuntimeClass *uri, IHttpContent *content,
                             enum http_async_kind kind, int result, IInspectable **operation )
{
    if (!operation) return E_POINTER;
    return client_start( impl_from_IHttpClient( iface ), method, uri, NULL, content, kind, result, NULL,
                         operation );
}

static HRESULT WINAPI client_DeleteAsync( IHttpClient *iface, IUriRuntimeClass *uri, IInspectable **operation )
{
    TRACE( "iface %p, uri %p, operation %p.\n", iface, uri, operation );
    return start_simple( iface, L"DELETE", uri, NULL, ASYNC_RESPONSE, 0, operation );
}

static HRESULT WINAPI client_GetAsync( IHttpClient *iface, IUriRuntimeClass *uri, IInspectable **operation )
{
    TRACE( "iface %p, uri %p, operation %p.\n", iface, uri, operation );
    return start_simple( iface, L"GET", uri, NULL, ASYNC_RESPONSE, 0, operation );
}

static HRESULT WINAPI client_GetWithOptionAsync( IHttpClient *iface, IUriRuntimeClass *uri,
                                                 HttpCompletionOption option, IInspectable **operation )
{
    TRACE( "iface %p, uri %p, option %d, operation %p.\n", iface, uri, option, operation );
    return start_simple( iface, L"GET", uri, NULL, ASYNC_RESPONSE, option == HttpCompletionOption_ResponseHeadersRead ? 0x100 : 0,
                         operation );
}

static HRESULT WINAPI client_GetBufferAsync( IHttpClient *iface, IUriRuntimeClass *uri, IInspectable **operation )
{
    TRACE( "iface %p, uri %p, operation %p.\n", iface, uri, operation );
    return start_simple( iface, L"GET", uri, NULL, ASYNC_BUFFER_P, 2, operation );
}

static HRESULT WINAPI client_GetInputStreamAsync( IHttpClient *iface, IUriRuntimeClass *uri, IInspectable **operation )
{
    FIXME( "iface %p, uri %p, operation %p: IInputStream is not implemented.\n", iface, uri, operation );
    if (operation) *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI client_GetStringAsync( IHttpClient *iface, IUriRuntimeClass *uri, IInspectable **operation )
{
    TRACE( "iface %p, uri %p, operation %p.\n", iface, uri, operation );
    return start_simple( iface, L"GET", uri, NULL, ASYNC_STRING_P, 1, operation );
}

static HRESULT WINAPI client_PostAsync( IHttpClient *iface, IUriRuntimeClass *uri, IHttpContent *content,
                                        IInspectable **operation )
{
    TRACE( "iface %p, uri %p, content %p, operation %p.\n", iface, uri, content, operation );
    return start_simple( iface, L"POST", uri, content, ASYNC_RESPONSE, 0, operation );
}

static HRESULT WINAPI client_PutAsync( IHttpClient *iface, IUriRuntimeClass *uri, IHttpContent *content,
                                       IInspectable **operation )
{
    TRACE( "iface %p, uri %p, content %p, operation %p.\n", iface, uri, content, operation );
    return start_simple( iface, L"PUT", uri, content, ASYNC_RESPONSE, 0, operation );
}

static HRESULT send_request( IHttpClient *iface, IInspectable *request_obj, int flags, IInspectable **operation )
{
    struct http_request *request;

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!request_obj) return E_INVALIDARG;
    if (!(request = http_request_from( request_obj )))
    {
        FIXME( "request %p is not an object of this DLL: not implemented.\n", request_obj );
        return E_NOTIMPL;
    }
    return client_start( impl_from_IHttpClient( iface ), NULL, NULL, request, NULL, ASYNC_RESPONSE, flags,
                         request_obj, operation );
}

static HRESULT WINAPI client_SendRequestAsync( IHttpClient *iface, IInspectable *request, IInspectable **operation )
{
    TRACE( "iface %p, request %p, operation %p.\n", iface, request, operation );
    return send_request( iface, request, 0, operation );
}

static HRESULT WINAPI client_SendRequestWithOptionAsync( IHttpClient *iface, IInspectable *request,
                                                         HttpCompletionOption option, IInspectable **operation )
{
    TRACE( "iface %p, request %p, option %d, operation %p.\n", iface, request, option, operation );
    return send_request( iface, request, option == HttpCompletionOption_ResponseHeadersRead ? 0x100 : 0, operation );
}

static HRESULT WINAPI client_get_DefaultRequestHeaders( IHttpClient *iface, IHttpRequestHeaderCollection **value )
{
    struct http_client *impl = impl_from_IHttpClient( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->closed)
    {
        LeaveCriticalSection( &impl->cs );
        *value = NULL;
        return RO_E_CLOSED_HR;
    }
    LeaveCriticalSection( &impl->cs );
    *value = (IHttpRequestHeaderCollection *)impl->default_headers_iface;
    IInspectable_AddRef( impl->default_headers_iface );
    return S_OK;
}

static const IHttpClientVtbl client_vtbl =
{
    client_QueryInterface,
    client_AddRef,
    client_Release,
    /* IInspectable methods */
    client_GetIids,
    client_GetRuntimeClassName,
    client_GetTrustLevel,
    /* IHttpClient methods */
    (void *)client_DeleteAsync,
    (void *)client_GetAsync,
    (void *)client_GetWithOptionAsync,
    (void *)client_GetBufferAsync,
    (void *)client_GetInputStreamAsync,
    (void *)client_GetStringAsync,
    (void *)client_PostAsync,
    (void *)client_PutAsync,
    (void *)client_SendRequestAsync,
    (void *)client_SendRequestWithOptionAsync,
    client_get_DefaultRequestHeaders,
};

DEFINE_IINSPECTABLE_N( closable, IClosable, struct http_client, IHttpClient_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct http_client *impl = CONTAINING_RECORD( iface, struct http_client, IClosable_iface );
    HINTERNET session = NULL;   /* stays NULL while a request is in flight: the last worker closes the session */

    TRACE( "iface %p.\n", iface );

    /* closing twice is harmless. The requests in flight are not touched (measured on Windows: the operation stays
     * Started after the client was closed); the last of them closes the session */
    EnterCriticalSection( &impl->cs );
    impl->closed = TRUE;
    /* the session stays open while a request is in flight (its worker still uses the handle, and a closed handle
     * value can be handed out again); the last worker closes it in client_unregister */
    if (!impl->active_count)
    {
        session = impl->session;
        impl->session = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (session) WinHttpCloseHandle( session );
    return S_OK;
}

static const IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    /* IInspectable methods */
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    /* IClosable methods */
    closable_Close,
};

DEFINE_IINSPECTABLE_N( stringable, IStringable, struct http_client, IHttpClient_iface )

/* "Filter: <class of the filter>, DefaultRequestHeaders:\n<headers>": measured on Windows 10 for a new client (the
 * filter is HttpBaseProtocolFilter, the empty headers "{\n}"); a client made with a filter still prints the default
 * filter here, because filters are not implemented. */
static HRESULT WINAPI stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_client *impl = CONTAINING_RECORD( iface, struct http_client, IStringable_iface );
    static const WCHAR head[] = L"Filter: Windows.Web.Http.Filters.HttpBaseProtocolFilter, DefaultRequestHeaders:\n";
    IStringable *hs = NULL;
    HSTRING text = NULL;
    struct strbuf buf = {0};
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    hr = strbuf_append( &buf, head, ARRAY_SIZE(head) - 1 );
    if (SUCCEEDED( hr ) && SUCCEEDED( IInspectable_QueryInterface( impl->default_headers_iface, &IID_IStringable, (void **)&hs ) ))
    {
        if (SUCCEEDED( IStringable_ToString( hs, &text ) ))
        {
            UINT32 len;
            const WCHAR *raw = WindowsGetStringRawBuffer( text, &len );

            hr = strbuf_append( &buf, raw, len );
        }
        WindowsDeleteString( text );
        IStringable_Release( hs );
    }
    if (SUCCEEDED( hr )) hr = strbuf_to_hstring( &buf, value );
    strbuf_free( &buf );
    return hr;
}

static const IStringableVtbl stringable_vtbl =
{
    stringable_QueryInterface,
    stringable_AddRef,
    stringable_Release,
    /* IInspectable methods */
    stringable_GetIids,
    stringable_GetRuntimeClassName,
    stringable_GetTrustLevel,
    /* IStringable methods */
    stringable_ToString,
};

/* ---- IWeakReferenceSource / IWeakReference ---- */

static void weak_block_release( struct weak_block *block )
{
    if (InterlockedDecrement( &block->ref )) return;
    DeleteCriticalSection( &block->lock );
    free( block );
}

struct weak_ref
{
    struct weak_reference iface;
    LONG ref;
    struct weak_block *block;
};

static HRESULT WINAPI wref_QueryInterface( void *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IWeakReference_ ))
    {
        *out = iface;
        InterlockedIncrement( &((struct weak_ref *)iface)->ref );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI wref_AddRef( void *iface )
{
    return InterlockedIncrement( &((struct weak_ref *)iface)->ref );
}

static ULONG WINAPI wref_Release( void *iface )
{
    struct weak_ref *impl = iface;
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        weak_block_release( impl->block );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI wref_Resolve( void *iface, REFIID iid, IInspectable **out )
{
    struct weak_ref *impl = iface;
    struct http_client *client = NULL;
    HRESULT hr = S_OK;
    LONG ref;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &impl->block->lock );
    if ((client = impl->block->target))
    {
        /* take a strong reference only while one exists */
        do
        {
            ref = client->ref;
        } while (ref && InterlockedCompareExchange( &client->ref, ref + 1, ref ) != ref);
        if (!ref) client = NULL;
    }
    LeaveCriticalSection( &impl->block->lock );
    if (client)
    {
        hr = IHttpClient_QueryInterface( &client->IHttpClient_iface, iid, (void **)out );
        IHttpClient_Release( &client->IHttpClient_iface );
    }
    return hr;
}

static const struct weak_reference_vtbl wref_vtbl = { wref_QueryInterface, wref_AddRef, wref_Release, wref_Resolve };

static inline struct http_client *impl_from_weak_source( void *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, weak_source_iface );
}

static HRESULT WINAPI wsrc_QueryInterface( void *iface, REFIID iid, void **out )
{
    return client_QueryInterface( &impl_from_weak_source( iface )->IHttpClient_iface, iid, out );
}

static ULONG WINAPI wsrc_AddRef( void *iface )
{
    return client_AddRef( &impl_from_weak_source( iface )->IHttpClient_iface );
}

static ULONG WINAPI wsrc_Release( void *iface )
{
    return client_Release( &impl_from_weak_source( iface )->IHttpClient_iface );
}

static HRESULT WINAPI wsrc_GetWeakReference( void *iface, struct weak_reference **out )
{
    struct http_client *client = impl_from_weak_source( iface );
    struct weak_ref *ref;

    TRACE( "iface %p, out %p.\n", iface, out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(ref = calloc( 1, sizeof(*ref) ))) return E_OUTOFMEMORY;
    EnterCriticalSection( &client->cs );
    if (!client->weak)
    {
        struct weak_block *block = calloc( 1, sizeof(*block) );

        if (block)
        {
            block->ref = 1;     /* the client's */
            block->target = client;
            InitializeCriticalSectionEx( &block->lock, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
            client->weak = block;
        }
    }
    if (client->weak)
    {
        InterlockedIncrement( &client->weak->ref );
        ref->block = client->weak;
    }
    LeaveCriticalSection( &client->cs );
    if (!ref->block)
    {
        free( ref );
        return E_OUTOFMEMORY;
    }
    ref->iface.lpVtbl = &wref_vtbl;
    ref->ref = 1;
    *out = &ref->iface;
    return S_OK;
}

static const struct weak_source_vtbl wsrc_vtbl = { wsrc_QueryInterface, wsrc_AddRef, wsrc_Release, wsrc_GetWeakReference };

/* ---- IHttpClient2: the Try* operations are not implemented (HttpRequestResult and the other result classes are not);
 * DefaultPrivacyAnnotation is stored. ---- */

static inline struct http_client *impl_from_IHttpClient2( IHttpClient2 *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, IHttpClient2_iface );
}

static HRESULT WINAPI client2_QueryInterface( IHttpClient2 *iface, REFIID iid, void **out )
{
    return client_QueryInterface( &impl_from_IHttpClient2( iface )->IHttpClient_iface, iid, out );
}

static ULONG WINAPI client2_AddRef( IHttpClient2 *iface )
{
    return client_AddRef( &impl_from_IHttpClient2( iface )->IHttpClient_iface );
}

static ULONG WINAPI client2_Release( IHttpClient2 *iface )
{
    return client_Release( &impl_from_IHttpClient2( iface )->IHttpClient_iface );
}

static HRESULT WINAPI client2_GetIids( IHttpClient2 *iface, ULONG *iid_count, IID **iids )
{
    return client_GetIids( &impl_from_IHttpClient2( iface )->IHttpClient_iface, iid_count, iids );
}

static HRESULT WINAPI client2_GetRuntimeClassName( IHttpClient2 *iface, HSTRING *class_name )
{
    return client_GetRuntimeClassName( &impl_from_IHttpClient2( iface )->IHttpClient_iface, class_name );
}

static HRESULT WINAPI client2_GetTrustLevel( IHttpClient2 *iface, TrustLevel *trust_level )
{
    return client_GetTrustLevel( &impl_from_IHttpClient2( iface )->IHttpClient_iface, trust_level );
}

#define TRY_STUB( name, ... )                                                                           \
    static HRESULT WINAPI client2_##name( IHttpClient2 *iface, __VA_ARGS__, IInspectable **operation )  \
    {                                                                                                   \
        FIXME( "iface %p, operation %p: " #name " is not implemented.\n", iface, operation );          \
        if (operation) *operation = NULL;                                                               \
        return E_NOTIMPL;                                                                               \
    }
TRY_STUB( TryDeleteAsync, IUriRuntimeClass *uri )
TRY_STUB( TryGetAsync, IUriRuntimeClass *uri )
TRY_STUB( TryGetAsync2, IUriRuntimeClass *uri, HttpCompletionOption option )
TRY_STUB( TryGetBufferAsync, IUriRuntimeClass *uri )
TRY_STUB( TryGetInputStreamAsync, IUriRuntimeClass *uri )
TRY_STUB( TryGetStringAsync, IUriRuntimeClass *uri )
TRY_STUB( TryPostAsync, IUriRuntimeClass *uri, IHttpContent *content )
TRY_STUB( TryPutAsync, IUriRuntimeClass *uri, IHttpContent *content )
TRY_STUB( TrySendRequestAsync, IInspectable *request )
TRY_STUB( TrySendRequestAsync2, IInspectable *request, HttpCompletionOption option )

static HRESULT WINAPI client2_get_DefaultPrivacyAnnotation( IHttpClient2 *iface, HSTRING *value )
{
    struct http_client *impl = impl_from_IHttpClient2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = WindowsDuplicateString( impl->privacy, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI client2_put_DefaultPrivacyAnnotation( IHttpClient2 *iface, HSTRING value )
{
    struct http_client *impl = impl_from_IHttpClient2( iface );
    HSTRING copy = NULL, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->privacy;
    impl->privacy = copy;
    LeaveCriticalSection( &impl->cs );
    WindowsDeleteString( old );
    return S_OK;
}

static const IHttpClient2Vtbl client2_vtbl =
{
    client2_QueryInterface,
    client2_AddRef,
    client2_Release,
    /* IInspectable methods */
    client2_GetIids,
    client2_GetRuntimeClassName,
    client2_GetTrustLevel,
    /* IHttpClient2 methods */
    (void *)client2_TryDeleteAsync,
    (void *)client2_TryGetAsync,
    (void *)client2_TryGetAsync2,
    (void *)client2_TryGetBufferAsync,
    (void *)client2_TryGetInputStreamAsync,
    (void *)client2_TryGetStringAsync,
    (void *)client2_TryPostAsync,
    (void *)client2_TryPutAsync,
    (void *)client2_TrySendRequestAsync,
    (void *)client2_TrySendRequestAsync2,
    client2_get_DefaultPrivacyAnnotation,
    client2_put_DefaultPrivacyAnnotation,
};

static HRESULT http_client_create( IInspectable **out )
{
    struct http_client *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpClient_iface.lpVtbl = &client_vtbl;
    impl->IHttpClient2_iface.lpVtbl = &client2_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->IStringable_iface.lpVtbl = &stringable_vtbl;
    impl->weak_source_iface.lpVtbl = &wsrc_vtbl;
    impl->ref = 1;
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IHttpClient_iface, &impl->marshaler )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (FAILED(hr = http_headers_create( HEADERS_REQUEST, &impl->default_headers, &impl->default_headers_iface )))
    {
        DeleteCriticalSection( &impl->cs );
        free( impl );
        return hr;
    }
    *out = (IInspectable *)&impl->IHttpClient_iface;
    return S_OK;
}

/* ---- the transport ---- */

static HRESULT winhttp_error( void )
{
    DWORD err = GetLastError();

    return err ? HRESULT_FROM_WIN32( err ) : E_FAIL;
}

static BOOL is_content_header( const WCHAR *name )
{
    return !_wcsnicmp( name, L"Content-", 8 ) || !_wcsicmp( name, L"Allow" ) || !_wcsicmp( name, L"Expires" ) ||
           !_wcsicmp( name, L"Last-Modified" );
}

static WCHAR *wcschr_n( WCHAR *p, WCHAR *end )
{
    for (; p < end; p++) if (*p == ':') return p;
    return NULL;
}

/* Decodes a gzip or deflate body (the zlib wrapper or a bare deflate stream) of at most HTTP_MAX_BODY_BYTES decoded. */
static HRESULT inflate_body( const BYTE *in, SIZE_T in_len, BYTE **out, SIZE_T *out_len )
{
    int pass;

    for (pass = 0; pass < 2; pass++)
    {
        z_stream z = {0};
        BYTE *buf = NULL;
        SIZE_T cap = 0, len = 0;
        int ret;

        /* pass 0: gzip or zlib header (detected); pass 1: a bare deflate stream, which some servers send */
        if (inflateInit2( &z, pass ? -15 : 15 + 32 ) != Z_OK) return E_OUTOFMEMORY;
        z.next_in = (Bytef *)in;
        z.avail_in = (uInt)in_len;
        do
        {
            if (len == cap)
            {
                BYTE *grown;

                cap = cap ? cap * 2 : 65536;
                if (cap > HTTP_MAX_BODY_BYTES) { ret = Z_MEM_ERROR; break; }
                if (!(grown = realloc( buf, cap ))) { ret = Z_MEM_ERROR; break; }
                buf = grown;
            }
            z.next_out = buf + len;
            z.avail_out = (uInt)(cap - len);
            ret = inflate( &z, Z_NO_FLUSH );
            len = cap - z.avail_out;
        } while (ret == Z_OK && len <= HTTP_MAX_BODY_BYTES);
        inflateEnd( &z );
        if (ret == Z_STREAM_END)
        {
            *out = buf;
            *out_len = len;
            return S_OK;
        }
        free( buf );
        if (ret == Z_MEM_ERROR) return HRESULT_FROM_WIN32( ERROR_FILE_TOO_LARGE );
    }
    return HRESULT_FROM_WIN32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE );
}

/* splits the raw header text of a response into the two collections */
static HRESULT parse_response_headers( WCHAR *raw, struct http_headers *response, struct http_headers *content,
                                       BOOL skip_encoding )
{
    WCHAR *line = raw, *next;
    HRESULT hr = S_OK;
    SIZE_T lines = 0;

    /* the first line is the status line */
    if ((next = wcsstr( line, L"\r\n" ))) line = next + 2; else return S_OK;

    while (*line && SUCCEEDED( hr ) && lines++ < 4 * HTTP_MAX_HEADERS)
    {
        WCHAR *colon, *value;
        SIZE_T name_len;

        if (!(next = wcsstr( line, L"\r\n" ))) next = line + wcslen( line );
        if ((colon = wcschr_n( line, next )) && colon > line)
        {
            name_len = colon - line;
            value = colon + 1;
            while (value < next && (*value == ' ' || *value == '\t')) value++;
            if (name_len <= HTTP_MAX_HEADER_NAME && (SIZE_T)(next - value) <= HTTP_MAX_HEADER_VALUE)
            {
                WCHAR name[HTTP_MAX_HEADER_NAME + 1];

                memcpy( name, line, name_len * sizeof(WCHAR) );
                name[name_len] = 0;
                /* a body that is decoded here no longer has the encoding the server named (measured on Windows 10) */
                if (skip_encoding && !_wcsicmp( name, L"Content-Encoding" )) goto next_line;
                hr = http_headers_append( is_content_header( name ) ? content : response, name, name_len, value,
                                          next - value );
                /* a collection that is full ignores the rest: the response is still delivered */
                if (hr == E_BOUNDS) hr = S_OK;
            }
        }
    next_line:
        line = *next ? next + 2 : next;
    }
    return hr;
}

/* The origin (scheme, host, port) of the URL a request is at: WinHTTP follows redirects itself, and the server picks
 * where the request goes next. */
struct redirect_state
{
    INTERNET_SCHEME scheme;
    INTERNET_PORT port;
    WCHAR *host;
};

/* A redirect to another origin does not take the credential headers of the caller (Authorization, Cookie) along;
 * a redirect within the origin keeps them. Called by WinHTTP on the worker thread before the next request is sent. */
static void CALLBACK redirect_callback( HINTERNET request, DWORD_PTR context, DWORD status, void *info, DWORD len )
{
    struct redirect_state *state = (struct redirect_state *)context;
    const WCHAR *location = info;
    URL_COMPONENTS uc = {0};
    WCHAR *host;

    if (status != WINHTTP_CALLBACK_STATUS_REDIRECT || !state || !location) return;
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = uc.dwHostNameLength = (DWORD)-1;
    /* a location that is not an absolute URL stays on this origin (WinHTTP resolves it against the current host) */
    if (!WinHttpCrackUrl( location, 0, 0, &uc ) || !uc.dwHostNameLength) return;
    if (uc.nScheme == state->scheme && uc.nPort == state->port && state->host &&
        uc.dwHostNameLength == wcslen( state->host ) && !_wcsnicmp( uc.lpszHostName, state->host, uc.dwHostNameLength ))
        return;

    TRACE( "redirect to another origin: %s\n", debugstr_w( location ) );
    WinHttpAddRequestHeaders( request, L"Authorization:", (DWORD)-1, WINHTTP_ADDREQ_FLAG_REPLACE );
    WinHttpAddRequestHeaders( request, L"Cookie:", (DWORD)-1, WINHTTP_ADDREQ_FLAG_REPLACE );
    if ((host = malloc( (uc.dwHostNameLength + 1) * sizeof(WCHAR) )))
    {
        memcpy( host, uc.lpszHostName, uc.dwHostNameLength * sizeof(WCHAR) );
        host[uc.dwHostNameLength] = 0;
        free( state->host );
        state->host = host;
        state->scheme = uc.nScheme;
        state->port = uc.nPort;
    }
}

/* requests in flight are known to their client so that the last one can close the session of a closed client */
static BOOL client_register( struct send_ctx *ctx )
{
    struct http_client *client = ctx->owner;
    BOOL ok = FALSE;

    EnterCriticalSection( &client->cs );
    if (!client->closed)
    {
        if (client->active_count == client->active_cap)
        {
            UINT32 cap = client->active_cap ? client->active_cap * 2 : 8;
            struct send_ctx **p = realloc( client->active, cap * sizeof(*p) );

            if (p) { client->active = p; client->active_cap = cap; }
        }
        if (client->active_count < client->active_cap)
        {
            client->active[client->active_count++] = ctx;
            ok = TRUE;
        }
    }
    LeaveCriticalSection( &client->cs );
    return ok;
}

static void client_unregister( struct send_ctx *ctx )
{
    struct http_client *client = ctx->owner;
    HINTERNET session = NULL;
    UINT32 i;

    EnterCriticalSection( &client->cs );
    for (i = 0; i < client->active_count; i++)
    {
        if (client->active[i] != ctx) continue;
        client->active[i] = client->active[--client->active_count];
        break;
    }
    if (client->closed && !client->active_count)
    {
        session = client->session;
        client->session = NULL;
    }
    LeaveCriticalSection( &client->cs );
    if (session) WinHttpCloseHandle( session );
}

/* The body of a response completed at its headers is still read for whoever holds the content. The operation holds
 * the response as its result and the response holds the content, and the worker holds the operation until it returns,
 * so the content's own count never falls to the worker's alone while the response is there: the body is abandoned
 * when the caller holds neither the operation nor the response nor the content. Checked in that order: once the
 * operation is the worker's alone nobody can take the response from it again, and once the response is the
 * operation's alone nobody can take the content from it again. */
static BOOL body_abandoned( struct http_async *op, IInspectable *response, IHttpContent *pending )
{
    struct http_content *content = http_content_from( pending );

    if (http_content_refs( content ) == 1) return TRUE;
    return http_async_unused( op ) && http_response_unused( response, pending ) && http_content_refs( content ) == 2;
}

/* the content headers of the response, but the Content-Type that the content was made with, go into the content */
static void copy_content_headers( IHttpContent *c, struct http_headers *content_headers )
{
    struct http_headers *dst = http_content_headers( http_content_from( c ) );
    struct http_header_copy *lines;
    UINT32 i, count;

    if (SUCCEEDED( http_headers_copy( content_headers, &lines, &count ) ))
    {
        for (i = 0; i < count; i++)
            if (_wcsicmp( lines[i].name, L"Content-Type" ))
                http_headers_append( dst, lines[i].name, wcslen( lines[i].name ), lines[i].value,
                                     wcslen( lines[i].value ) );
        http_headers_free_copy( lines, count );
    }
}

void http_client_send( struct http_async *op, void *param )
{
    struct send_ctx *ctx = param;
    HINTERNET connect = NULL, request = NULL;
    struct http_headers *resp_headers = NULL, *content_headers = NULL;
    IInspectable *resp_headers_iface = NULL, *response = NULL;
    IHttpContent *content = NULL;
    URL_COMPONENTS uc = {0};
    WCHAR *host = NULL, *object = NULL, *raw_headers = NULL;
    BYTE *body = NULL;
    SIZE_T body_len = 0, body_cap = 0;
    DWORD status = 0, size, avail, got;
    WCHAR reason[256] = L"";
    HRESULT hr = S_OK;
    HSTRING text = NULL;
    BOOL registered = FALSE, decode_body = FALSE, early = FALSE;
    IHttpContent *pending = NULL;   /* the content of an operation completed at its headers: we fill it */
    IInspectable *early_response = NULL;   /* its response, kept alive by the operation (not counted here) */
    struct redirect_state redirect = {0};

    ctx->op = op;
    if (!client_register( ctx )) { hr = RO_E_CLOSED_HR; goto done; }
    registered = TRUE;
    if (http_async_is_cancelled( op )) goto done;

    if (ctx->body_content)
    {
        struct http_content *src = http_content_from( ctx->body_content );
        const BYTE *bytes;
        SIZE_T len;

        /* the body of the request is the content of another response that is still arriving */
        if (FAILED(hr = http_content_wait( src, op ))) goto finish;
        bytes = http_content_bytes( src, &len );
        if (len && !(ctx->body = malloc( len ))) { hr = E_OUTOFMEMORY; goto finish; }
        if (len) memcpy( ctx->body, bytes, len );
        ctx->body_len = len;
    }

    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl( ctx->url, 0, 0, &uc )) { hr = winhttp_error(); goto finish; }
    if (!uc.dwHostNameLength) { hr = E_INVALIDARG; goto finish; }
    if (!(host = malloc( (uc.dwHostNameLength + 1) * sizeof(WCHAR) ))) { hr = E_OUTOFMEMORY; goto finish; }
    memcpy( host, uc.lpszHostName, uc.dwHostNameLength * sizeof(WCHAR) );
    host[uc.dwHostNameLength] = 0;
    if (!(object = malloc( (uc.dwUrlPathLength + uc.dwExtraInfoLength + 2) * sizeof(WCHAR) )))
    {
        hr = E_OUTOFMEMORY;
        goto finish;
    }
    if (uc.dwUrlPathLength) memcpy( object, uc.lpszUrlPath, uc.dwUrlPathLength * sizeof(WCHAR) );
    else object[0] = '/';
    if (uc.dwExtraInfoLength)
        memcpy( object + (uc.dwUrlPathLength ? uc.dwUrlPathLength : 1), uc.lpszExtraInfo,
                uc.dwExtraInfoLength * sizeof(WCHAR) );
    object[(uc.dwUrlPathLength ? uc.dwUrlPathLength : 1) + uc.dwExtraInfoLength] = 0;
    redirect.scheme = uc.nScheme;
    redirect.port = uc.nPort;
    redirect.host = wcsdup( host );

    http_async_progress( op, HttpProgressStage_DetectingProxy, 0 );
    if (!(connect = WinHttpConnect( ctx->session, host, uc.nPort, 0 ))) { hr = winhttp_error(); goto finish; }
    http_async_progress( op, HttpProgressStage_ConnectingToServer, 0 );
    if (!(request = WinHttpOpenRequest( connect, ctx->method, object, NULL, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 )))
    {
        hr = winhttp_error();
        goto finish;
    }
    http_async_set_request( op, request );
    if (http_async_is_cancelled( op )) goto done;
    WinHttpSetStatusCallback( request, redirect_callback, WINHTTP_CALLBACK_FLAG_REDIRECT, 0 );

    if (ctx->header_block &&
        !WinHttpAddRequestHeaders( request, ctx->header_block, (DWORD)-1,
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE ))
    {
        hr = winhttp_error();
        goto finish;
    }

    http_async_progress( op, HttpProgressStage_SendingHeaders, 0 );
    if (!WinHttpSendRequest( request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, ctx->body ? ctx->body : WINHTTP_NO_REQUEST_DATA,
                             (DWORD)ctx->body_len, (DWORD)ctx->body_len, (DWORD_PTR)&redirect ))
    {
        hr = winhttp_error();
        goto finish;
    }
    http_async_progress( op, HttpProgressStage_WaitingForResponse, 0 );
    if (!WinHttpReceiveResponse( request, NULL ))
    {
        hr = winhttp_error();
        goto finish;
    }
    http_async_progress( op, HttpProgressStage_ReceivingHeaders, 0 );

    size = sizeof(status);
    if (!WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                              &status, &size, WINHTTP_NO_HEADER_INDEX ))
    {
        hr = winhttp_error();
        goto finish;
    }
    size = sizeof(reason);
    if (!WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_TEXT, WINHTTP_HEADER_NAME_BY_INDEX, reason, &size,
                              WINHTTP_NO_HEADER_INDEX ))
        reason[0] = 0;

    /* the raw header text, bounded */
    size = 0;
    WinHttpQueryHeaders( request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &size,
                         WINHTTP_NO_HEADER_INDEX );
    if (size && size <= HTTP_MAX_HEADER_BYTES)
    {
        if (!(raw_headers = malloc( size + sizeof(WCHAR) ))) { hr = E_OUTOFMEMORY; goto finish; }
        if (!WinHttpQueryHeaders( request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw_headers,
                                  &size, WINHTTP_NO_HEADER_INDEX ))
            raw_headers[0] = 0;
        raw_headers[size / sizeof(WCHAR)] = 0;
    }

    if (FAILED(hr = http_headers_create( HEADERS_RESPONSE, &resp_headers, &resp_headers_iface ))) goto finish;
    if (FAILED(hr = http_headers_create( HEADERS_CONTENT, &content_headers, NULL ))) goto finish;
    /* the body is decoded when Accept-Encoding was ours and the server answered gzip or deflate */
    if (ctx->decode)
    {
        WCHAR enc[32] = L"";

        size = sizeof(enc) - sizeof(WCHAR);
        if (WinHttpQueryHeaders( request, WINHTTP_QUERY_CONTENT_ENCODING, WINHTTP_HEADER_NAME_BY_INDEX, enc, &size,
                                 WINHTTP_NO_HEADER_INDEX ) &&
            (!_wcsicmp( enc, L"gzip" ) || !_wcsicmp( enc, L"x-gzip" ) || !_wcsicmp( enc, L"deflate" )))
            decode_body = TRUE;
    }
    if (raw_headers && FAILED(hr = parse_response_headers( raw_headers, resp_headers, content_headers, decode_body )))
        goto finish;

    /* ResponseHeadersRead: the operation completes now with a response whose content gets its bytes below */
    if (ctx->headers_read && ctx->result == 0)
    {
        WCHAR *type = http_headers_find( content_headers, L"Content-Type" );
        IHttpContent *c;

        hr = http_content_create_pending( type, &c );
        free( type );
        if (FAILED( hr )) goto finish;
        copy_content_headers( c, content_headers );
        IHttpContent_AddRef( c );
        pending = c;
        content = c;
        if (SUCCEEDED(hr = http_response_create( status, reason, resp_headers, resp_headers_iface, content, ctx->request,
                                                 &response )))
        {
            resp_headers = NULL; resp_headers_iface = NULL; content = NULL;   /* the response owns them */
            /* the request handle becomes ours before the operation completes, so that a Cancel can no longer close
             * it (closed here once, after the body). NULL: a Cancel came first and closed it; the operation stays
             * Canceled and the response goes (http_async_complete below drops it) */
            if (!http_async_take_request( op ))
            {
                request = NULL;
                goto done;
            }
            early = TRUE;
            early_response = response;
            http_async_complete( op, S_OK, response, NULL, 0 );
            response = NULL;
            /* a Cancel that came between taking the request and completing left the operation Canceled and the
             * response was dropped: nobody can reach the content any more. Otherwise the operation holds the response
             * (its result) as long as this worker holds the operation. */
            if (http_async_is_cancelled( op ))
            {
                early_response = NULL;
                hr = E_ABORT;
                goto done;
            }
        }
        else
        {
            resp_headers = NULL; resp_headers_iface = NULL; content = NULL;
            goto finish;
        }
    }

    /* the body: read to the end, up to the bound */
    http_async_progress( op, HttpProgressStage_ReceivingContent, 0 );
    for (;;)
    {
        if (early ? body_abandoned( op, early_response, pending ) : http_async_is_cancelled( op ))
        {
            if (early) hr = E_ABORT;
            goto done;
        }
        avail = 0;
        if (!WinHttpQueryDataAvailable( request, &avail )) { hr = winhttp_error(); goto finish; }
        if (!avail) break;
        if (body_len + avail > HTTP_MAX_BODY_BYTES) { hr = HRESULT_FROM_WIN32( ERROR_FILE_TOO_LARGE ); goto finish; }
        if (body_len + avail > body_cap)
        {
            SIZE_T cap = body_cap ? body_cap * 2 : 16384;
            BYTE *new_body;

            while (cap < body_len + avail) cap *= 2;
            if (cap > HTTP_MAX_BODY_BYTES) cap = HTTP_MAX_BODY_BYTES;
            if (!(new_body = realloc( body, cap ))) { hr = E_OUTOFMEMORY; goto finish; }
            body = new_body;
            body_cap = cap;
        }
        if (!WinHttpReadData( request, body + body_len, avail, &got )) { hr = winhttp_error(); goto finish; }
        if (!got) break;
        body_len += got;
    }

    /* a body shorter than the Content-Length the server announced is a truncated response (the peer closed): it fails
     * rather than complete with a cut body. Not for HEAD, 1xx, 204 and 304, which carry no body. */
    if (wcscmp( ctx->method, L"HEAD" ) && status >= 200 && status != 204 && status != 304)
    {
        DWORD announced = 0;

        size = sizeof(announced);
        if (WinHttpQueryHeaders( request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &announced, &size, WINHTTP_NO_HEADER_INDEX ) &&
            body_len < announced)
        {
            hr = HRESULT_FROM_WIN32( ERROR_WINHTTP_CONNECTION_ERROR );
            goto finish;
        }
    }

    /* the bytes received, reported twice as Windows 10 does (the end of the content, then the end of the response) */
    http_async_progress( op, HttpProgressStage_ReceivingContent, body_len );
    http_async_progress( op, HttpProgressStage_ReceivingContent, body_len );

    if (decode_body && body_len)
    {
        BYTE *plain = NULL;
        SIZE_T plain_len = 0;

        if (FAILED(hr = inflate_body( body, body_len, &plain, &plain_len ))) goto finish;
        free( body );
        body = plain;
        body_len = plain_len;
    }
    if (early)
    {
        hr = S_OK;
        goto finish;
    }

    /* the content: an object whose headers are the content headers of the response */
    {
        IHttpContent *c;
        WCHAR *type = http_headers_find( content_headers, L"Content-Type" );

        if (FAILED(hr = http_content_create( body, body_len, type, &c ))) { free( type ); goto finish; }
        free( type );
        content = c;
        copy_content_headers( c, content_headers );
    }

    if (ctx->ensure_success && (status < 200 || status > 299))
    {
        hr = (HRESULT)(0x80190000 | (status & 0xffff));
        goto finish;
    }

    if (ctx->result == 1)
    {
        hr = http_content_text( http_content_from( content ), &text );
        goto finish;
    }
    if (ctx->result == 2)
    {
        hr = http_buffer_create( body, body_len, &response );
        goto finish;
    }

    hr = http_response_create( status, reason, resp_headers, resp_headers_iface, content, ctx->request, &response );
    resp_headers = NULL; resp_headers_iface = NULL; content = NULL;   /* the response owns them, also on failure */

finish:
done:
    {
        void *req = http_async_take_request( op );

        if (req) WinHttpCloseHandle( req );   /* NULL: Cancel closed it, or it was taken at the headers */
        else if (early) WinHttpCloseHandle( request );   /* taken before the operation completed at the headers */
    }
    if (early)
    {
        /* the body (or the error that ended it) goes to the content; the operation completed at the headers */
        http_content_finish( http_content_from( pending ), hr, body, body_len );
        body = NULL;
        IHttpContent_Release( pending );
        pending = NULL;
    }
    if (pending) IHttpContent_Release( pending );   /* the response could not be made: nothing waits for it */
    free( body );
    free( host );
    free( redirect.host );
    free( object );
    free( raw_headers );
    if (content) IHttpContent_Release( content );
    if (resp_headers_iface) IInspectable_Release( resp_headers_iface );
    if (content_headers) http_headers_release( content_headers );
    if (connect) WinHttpCloseHandle( connect );
    if (!early) http_async_complete( op, hr, response, text, 0 );
    if (registered) client_unregister( ctx );
    send_ctx_free( ctx );
}

/* ---- the factory ---- */

struct client_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpClientFactory IHttpClientFactory_iface;
    LONG ref;
};

static inline struct client_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct client_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IHttpClientFactory ))
    {
        *out = &impl->IHttpClientFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IActivationFactory;
    list[1] = IID_IHttpClientFactory;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Web.Http.HttpClient", class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return http_client_create( instance );
}

static const IActivationFactoryVtbl factory_vtbl =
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

DEFINE_IINSPECTABLE_N( client_factory, IHttpClientFactory, struct client_factory, IActivationFactory_iface )

static HRESULT WINAPI client_factory_Create( IHttpClientFactory *iface, IInspectable *filter, IInspectable **instance )
{
    FIXME( "iface %p, filter %p: a filter is not implemented, creating a plain client.\n", iface, filter );
    return http_client_create( instance );
}

static const IHttpClientFactoryVtbl client_factory_vtbl =
{
    client_factory_QueryInterface,
    client_factory_AddRef,
    client_factory_Release,
    /* IInspectable methods */
    client_factory_GetIids,
    client_factory_GetRuntimeClassName,
    client_factory_GetTrustLevel,
    /* IHttpClientFactory methods */
    (void *)client_factory_Create,
};

static struct client_factory http_client_factory =
{
    {&factory_vtbl},
    {&client_factory_vtbl},
    1,
};

IActivationFactory *http_client_factory_iface = &http_client_factory.IActivationFactory_iface;

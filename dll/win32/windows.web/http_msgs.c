/* WinRT Windows.Web.Http: HttpMethod, HttpRequestMessage, HttpResponseMessage and the content objects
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
 * The message and content objects of Windows.Web.Http. A content object holds its bytes in memory: HttpStringContent
 * (created from a string) and the content of a response (a buffer of what the server sent) are the same object with
 * different class names. ReadAsBufferAsync and ReadAsStringAsync work; reading the content as an input stream and
 * writing it to a stream are not implemented (they return E_NOTIMPL after a FIXME): IInputStream and IOutputStream
 * have no implementation in this DLL yet.
 *
 * Behaviour chosen where the documentation is silent (not measured on Windows):
 *  - HttpStringContent: UTF-8 unless an encoding is given; Content-Type is "<media type>; charset=<encoding>" with
 *    "text/plain" when no media type is given; the byte order mark is not written.
 *  - ReadAsStringAsync decodes with the charset of the Content-Type header (utf-8 when absent or not known; utf-16,
 *    utf-16le, utf-16be, iso-8859-1 and us-ascii are known), an UTF-8 byte order mark is skipped, bytes that are not
 *    UTF-8 fail with ERROR_NO_UNICODE_TRANSLATION (measured on Windows 10).
 *  - HttpMethod: the text is kept as given (no case change); an empty text, text longer than 256 characters (Windows
 *    10 accepts 65; its limit is not measured) or text with
 *    a character that is not a token character is E_INVALIDARG.
 *  - EnsureSuccessStatusCode fails with 0x80190000 + the status code (the HTTP_E_STATUS_* range of winerror.h).
 */

static const GUID IID_IHttpContent_ = { 0x6b14a441, 0xfba7, 0x4bd2, { 0xaf, 0x0a, 0x83, 0x9d, 0xe7, 0xc2, 0x95, 0xda } };

/* ---- HttpMethod ---- */

struct http_method
{
    IHttpMethod IHttpMethod_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *name;
};

static inline struct http_method *impl_from_IHttpMethod( IHttpMethod *iface )
{
    return CONTAINING_RECORD( iface, struct http_method, IHttpMethod_iface );
}

static HRESULT WINAPI method_QueryInterface( IHttpMethod *iface, REFIID iid, void **out )
{
    struct http_method *impl = impl_from_IHttpMethod( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpMethod ))
        *out = &impl->IHttpMethod_iface;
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

static ULONG WINAPI method_AddRef( IHttpMethod *iface )
{
    return InterlockedIncrement( &impl_from_IHttpMethod( iface )->ref );
}

static ULONG WINAPI method_Release( IHttpMethod *iface )
{
    struct http_method *impl = impl_from_IHttpMethod( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl->name );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI method_GetIids( IHttpMethod *iface, ULONG *iid_count, IID **iids )
{
    IID list[2] = { IID_IHttpMethod, IID_IStringable };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI method_GetRuntimeClassName( IHttpMethod *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpMethod", class_name );
}

static HRESULT WINAPI method_GetTrustLevel( IHttpMethod *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI method_get_Method( IHttpMethod *iface, HSTRING *value )
{
    struct http_method *impl = impl_from_IHttpMethod( iface );

    if (!value) return E_POINTER;
    return WindowsCreateString( impl->name, wcslen( impl->name ), value );
}

static const IHttpMethodVtbl method_vtbl =
{
    method_QueryInterface,
    method_AddRef,
    method_Release,
    /* IInspectable methods */
    method_GetIids,
    method_GetRuntimeClassName,
    method_GetTrustLevel,
    /* IHttpMethod methods */
    method_get_Method,
};

DEFINE_IINSPECTABLE_N( method_str, IStringable, struct http_method, IHttpMethod_iface )

static HRESULT WINAPI method_str_ToString( IStringable *iface, HSTRING *value )
{
    struct http_method *impl = CONTAINING_RECORD( iface, struct http_method, IStringable_iface );

    if (!value) return E_POINTER;
    return WindowsCreateString( impl->name, wcslen( impl->name ), value );
}

static const IStringableVtbl method_str_vtbl =
{
    method_str_QueryInterface,
    method_str_AddRef,
    method_str_Release,
    /* IInspectable methods */
    method_str_GetIids,
    method_str_GetRuntimeClassName,
    method_str_GetTrustLevel,
    /* IStringable methods */
    method_str_ToString,
};

static BOOL is_token( const WCHAR *text, UINT32 len )
{
    UINT32 i;

    if (!len || len > 256) return FALSE;
    for (i = 0; i < len; i++)
    {
        WCHAR c = text[i];

        if (c <= 0x20 || c >= 0x7f || wcschr( L"()<>@,;:\\\"/[]?={}", c )) return FALSE;
    }
    return TRUE;
}

HRESULT http_method_create( const WCHAR *name, UINT32 len, IInspectable **out )
{
    struct http_method *impl;

    *out = NULL;
    if (!is_token( name, len )) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->name = malloc( (len + 1) * sizeof(WCHAR) )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    memcpy( impl->name, name, len * sizeof(WCHAR) );
    impl->name[len] = 0;
    impl->IHttpMethod_iface.lpVtbl = &method_vtbl;
    impl->IStringable_iface.lpVtbl = &method_str_vtbl;
    impl->ref = 1;
    *out = (IInspectable *)&impl->IHttpMethod_iface;
    return S_OK;
}

static BOOL method_is_ours( IHttpMethod *method )
{
    return method && method->lpVtbl == &method_vtbl;
}

/* a copy of the method text; free() */
WCHAR *method_text_of( IHttpMethod *method )
{
    return method_is_ours( method ) ? wcsdup( impl_from_IHttpMethod( method )->name ) : NULL;
}

struct method_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpMethodFactory IHttpMethodFactory_iface;
    IHttpMethodStatics IHttpMethodStatics_iface;
    LONG ref;
};

static inline struct method_factory *impl_from_method_af( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct method_factory, IActivationFactory_iface );
}

static HRESULT WINAPI mfactory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct method_factory *impl = impl_from_method_af( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IHttpMethodFactory ))
        *out = &impl->IHttpMethodFactory_iface;
    else if (IsEqualGUID( iid, &IID_IHttpMethodStatics ))
        *out = &impl->IHttpMethodStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI mfactory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_method_af( iface )->ref );
}

static ULONG WINAPI mfactory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_method_af( iface )->ref );
}

static HRESULT WINAPI mfactory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[3] = { IID_IActivationFactory, IID_IHttpMethodFactory, IID_IHttpMethodStatics };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI mfactory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpMethod", class_name );
}

static HRESULT WINAPI mfactory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI mfactory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    /* HttpMethod has no default constructor */
    if (instance) *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl mfactory_vtbl =
{
    mfactory_QueryInterface,
    mfactory_AddRef,
    mfactory_Release,
    mfactory_GetIids,
    mfactory_GetRuntimeClassName,
    mfactory_GetTrustLevel,
    mfactory_ActivateInstance,
};

DEFINE_IINSPECTABLE_N( mcreate, IHttpMethodFactory, struct method_factory, IActivationFactory_iface )

static HRESULT WINAPI mcreate_Create( IHttpMethodFactory *iface, HSTRING method, IHttpMethod **value )
{
    const WCHAR *raw;
    UINT32 len;

    TRACE( "iface %p, method %s, value %p.\n", iface, debugstr_hstring( method ), value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!method) return E_INVALIDARG;
    raw = WindowsGetStringRawBuffer( method, &len );
    return http_method_create( raw, len, (IInspectable **)value );
}

static const IHttpMethodFactoryVtbl mcreate_vtbl =
{
    mcreate_QueryInterface,
    mcreate_AddRef,
    mcreate_Release,
    mcreate_GetIids,
    mcreate_GetRuntimeClassName,
    mcreate_GetTrustLevel,
    mcreate_Create,
};

DEFINE_IINSPECTABLE_N( mstatics, IHttpMethodStatics, struct method_factory, IActivationFactory_iface )

#define STATIC_METHOD( fn, text )                                                                \
    static HRESULT WINAPI mstatics_##fn( IHttpMethodStatics *iface, IHttpMethod **value )        \
    {                                                                                            \
        TRACE( "iface %p, value %p.\n", iface, value );                                          \
        if (!value) return E_POINTER;                                                            \
        return http_method_create( text, wcslen( text ), (IInspectable **)value );               \
    }

STATIC_METHOD( get_Delete, L"DELETE" )
STATIC_METHOD( get_Get, L"GET" )
STATIC_METHOD( get_Head, L"HEAD" )
STATIC_METHOD( get_Options, L"OPTIONS" )
STATIC_METHOD( get_Patch, L"PATCH" )
STATIC_METHOD( get_Post, L"POST" )
STATIC_METHOD( get_Put, L"PUT" )

static const IHttpMethodStaticsVtbl mstatics_vtbl =
{
    mstatics_QueryInterface,
    mstatics_AddRef,
    mstatics_Release,
    mstatics_GetIids,
    mstatics_GetRuntimeClassName,
    mstatics_GetTrustLevel,
    mstatics_get_Delete,
    mstatics_get_Get,
    mstatics_get_Head,
    mstatics_get_Options,
    mstatics_get_Patch,
    mstatics_get_Post,
    mstatics_get_Put,
};

static struct method_factory method_factory =
{
    {&mfactory_vtbl},
    {&mcreate_vtbl},
    {&mstatics_vtbl},
    1,
};

IActivationFactory *http_method_factory_iface = &method_factory.IActivationFactory_iface;

/* ---- content ---- */

struct http_content
{
    IHttpContent IHttpContent_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    const WCHAR *class_name;
    BYTE *bytes;
    SIZE_T len;
    struct http_headers *headers;
    IInspectable *headers_iface;
    HANDLE ready;               /* NULL, or set once bytes and body_hr are final (a pending content) */
    HRESULT body_hr;
};

static inline struct http_content *impl_from_IHttpContent( IHttpContent *iface )
{
    return CONTAINING_RECORD( iface, struct http_content, IHttpContent_iface );
}

static HRESULT WINAPI content_QueryInterface( IHttpContent *iface, REFIID iid, void **out )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpContent_ ))
        *out = &impl->IHttpContent_iface;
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

static ULONG WINAPI content_AddRef( IHttpContent *iface )
{
    return InterlockedIncrement( &impl_from_IHttpContent( iface )->ref );
}

static ULONG WINAPI content_Release( IHttpContent *iface )
{
    struct http_content *impl = impl_from_IHttpContent( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IInspectable_Release( impl->headers_iface );
        if (impl->ready) CloseHandle( impl->ready );
        free( impl->bytes );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI content_GetIids( IHttpContent *iface, ULONG *iid_count, IID **iids )
{
    IID list[3] = { IID_IHttpContent_, IID_IClosable, IID_IStringable };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI content_GetRuntimeClassName( IHttpContent *iface, HSTRING *class_name )
{
    return json_get_class_name( impl_from_IHttpContent( iface )->class_name, class_name );
}

static HRESULT WINAPI content_GetTrustLevel( IHttpContent *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI content_get_Headers( IHttpContent *iface, IHttpContentHeaderCollection **value )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = (IHttpContentHeaderCollection *)impl->headers_iface;
    IInspectable_AddRef( impl->headers_iface );
    return S_OK;
}

static HRESULT decode_text( struct http_content *content, HSTRING *out );

/* the content of a response that was completed at its headers: the readers wait for the body on a work item */
enum read_what { READ_ALL, READ_BUFFER, READ_STRING };
struct read_ctx { struct http_content *content; enum read_what what; };

static BOOL content_is_ready( struct http_content *impl )
{
    return !impl->ready || WaitForSingleObject( impl->ready, 0 ) == WAIT_OBJECT_0;
}

static void content_complete_read( struct http_async *op, struct http_content *impl, enum read_what what )
{
    IInspectable *buffer = NULL;
    HSTRING str = NULL;
    HRESULT hr = impl->ready ? impl->body_hr : S_OK;

    if (SUCCEEDED( hr ))
    {
        if (what == READ_BUFFER) hr = http_buffer_create( impl->bytes, impl->len, &buffer );
        else if (what == READ_STRING) hr = decode_text( impl, &str );
    }
    http_async_complete( op, hr, buffer, str, what == READ_ALL ? impl->len : 0 );
}

static void content_read_work( struct http_async *op, void *param )
{
    struct read_ctx *ctx = param;

    WaitForSingleObject( ctx->content->ready, INFINITE );
    content_complete_read( op, ctx->content, ctx->what );
    IHttpContent_Release( &ctx->content->IHttpContent_iface );
    free( ctx );
}

static HRESULT content_start_read( struct http_content *impl, enum http_async_kind kind, enum read_what what,
                                   IInspectable **operation )
{
    HRESULT hr;

    if (!content_is_ready( impl ))
    {
        struct read_ctx *ctx;

        if (!(ctx = malloc( sizeof(*ctx) ))) return E_OUTOFMEMORY;
        ctx->content = impl;
        ctx->what = what;
        IHttpContent_AddRef( &impl->IHttpContent_iface );
        if (FAILED(hr = http_async_create( kind, content_read_work, ctx, operation )))
        {
            IHttpContent_Release( &impl->IHttpContent_iface );
            free( ctx );
        }
        return hr;
    }
    /* the bytes are in memory: the operation is finished at once */
    if (FAILED(hr = http_async_create( kind, NULL, NULL, operation ))) return hr;
    content_complete_read( http_async_from( *operation ), impl, what );
    return S_OK;
}

static HRESULT WINAPI content_BufferAllAsync( IHttpContent *iface, IInspectable **operation )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    return content_start_read( impl, ASYNC_UINT64, READ_ALL, operation );
}

static HRESULT WINAPI content_ReadAsBufferAsync( IHttpContent *iface, IInspectable **operation )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    return content_start_read( impl, ASYNC_BUFFER, READ_BUFFER, operation );
}

static HRESULT WINAPI content_ReadAsInputStreamAsync( IHttpContent *iface, IInspectable **operation )
{
    FIXME( "iface %p, operation %p: IInputStream is not implemented.\n", iface, operation );
    if (operation) *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT decode_text( struct http_content *content, HSTRING *out )
{
    WCHAR *charset, *text = NULL;
    const BYTE *bytes = content->bytes;
    SIZE_T len = content->len;
    int n = 0;
    HRESULT hr;
    enum { UTF8, UTF16LE, UTF16BE, LATIN1 } enc = UTF8;

    if ((charset = http_headers_find( content->headers, L"Content-Type" )))
    {
        WCHAR *p = wcsstr( charset, L"charset=" );

        if (p)
        {
            p += 8;
            if (*p == '"') p++;
            if (!_wcsnicmp( p, L"utf-16le", 8 ) || !_wcsnicmp( p, L"utf-16", 6 ) || !_wcsnicmp( p, L"unicode", 7 ))
                enc = UTF16LE;
            if (!_wcsnicmp( p, L"utf-16be", 8 )) enc = UTF16BE;
            if (!_wcsnicmp( p, L"iso-8859-1", 10 ) || !_wcsnicmp( p, L"us-ascii", 8 ) || !_wcsnicmp( p, L"latin1", 6 ))
                enc = LATIN1;
        }
        free( charset );
    }

    if (enc == UTF8)
    {
        if (len >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) { bytes += 3; len -= 3; }
        if (len > INT_MAX) return E_OUTOFMEMORY;
        /* bytes that are not UTF-8 are an error, not replacement characters (measured on Windows 10) */
        if (len)
        {
            n = MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)len, NULL, 0 );
            if (!n) return HRESULT_FROM_WIN32( ERROR_NO_UNICODE_TRANSLATION );
        }
        if (!(text = malloc( (n + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        if (n) MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)len, text, n );
    }
    else if (enc == LATIN1)
    {
        SIZE_T i;

        if (len > INT_MAX) return E_OUTOFMEMORY;
        n = (int)len;
        if (!(text = malloc( (n + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        for (i = 0; i < len; i++) text[i] = bytes[i];
    }
    else
    {
        SIZE_T i;

        if (len / 2 > INT_MAX) return E_OUTOFMEMORY;
        n = (int)(len / 2);
        if (!(text = malloc( (n + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        for (i = 0; i < (SIZE_T)n; i++)
            text[i] = enc == UTF16LE ? bytes[2 * i] | (bytes[2 * i + 1] << 8) : (bytes[2 * i] << 8) | bytes[2 * i + 1];
    }
    text[n] = 0;
    hr = WindowsCreateString( text, n, out );
    free( text );
    return hr;
}

HRESULT http_content_text( struct http_content *content, HSTRING *out )
{
    return decode_text( content, out );
}

static HRESULT WINAPI content_ReadAsStringAsync( IHttpContent *iface, IInspectable **operation )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    return content_start_read( impl, ASYNC_STRING, READ_STRING, operation );
}

static HRESULT WINAPI content_TryComputeLength( IHttpContent *iface, UINT64 *length, boolean *succeeded )
{
    struct http_content *impl = impl_from_IHttpContent( iface );

    if (!length || !succeeded) return E_POINTER;
    /* the length of a body that is still arriving is not measured on Windows: this waits for the end of it */
    if (impl->ready) WaitForSingleObject( impl->ready, INFINITE );
    *length = impl->len;
    *succeeded = !impl->ready || SUCCEEDED( impl->body_hr );
    return S_OK;
}

static HRESULT WINAPI content_WriteToStreamAsync( IHttpContent *iface, IOutputStream *stream, IInspectable **operation )
{
    FIXME( "iface %p, stream %p, operation %p: IOutputStream is not implemented.\n", iface, stream, operation );
    if (operation) *operation = NULL;
    return E_NOTIMPL;
}

static const IHttpContentVtbl content_vtbl =
{
    content_QueryInterface,
    content_AddRef,
    content_Release,
    /* IInspectable methods */
    content_GetIids,
    content_GetRuntimeClassName,
    content_GetTrustLevel,
    /* IHttpContent methods */
    content_get_Headers,
    (void *)content_BufferAllAsync,
    (void *)content_ReadAsBufferAsync,
    (void *)content_ReadAsInputStreamAsync,
    (void *)content_ReadAsStringAsync,
    content_TryComputeLength,
    (void *)content_WriteToStreamAsync,
};

DEFINE_IINSPECTABLE_N( content_closable, IClosable, struct http_content, IHttpContent_iface )

static HRESULT WINAPI content_closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static const IClosableVtbl content_closable_vtbl =
{
    content_closable_QueryInterface,
    content_closable_AddRef,
    content_closable_Release,
    content_closable_GetIids,
    content_closable_GetRuntimeClassName,
    content_closable_GetTrustLevel,
    content_closable_Close,
};

DEFINE_IINSPECTABLE_N( content_str, IStringable, struct http_content, IHttpContent_iface )

static HRESULT WINAPI content_str_ToString( IStringable *iface, HSTRING *value )
{
    struct http_content *impl = CONTAINING_RECORD( iface, struct http_content, IStringable_iface );

    if (!value) return E_POINTER;
    /* the bytes of a body that is still arriving are not final: this waits for the end of it, as TryComputeLength */
    if (impl->ready)
    {
        HRESULT hr;

        WaitForSingleObject( impl->ready, INFINITE );
        if (FAILED(hr = impl->body_hr)) return hr;
    }
    return decode_text( impl, value );
}

static const IStringableVtbl content_str_vtbl =
{
    content_str_QueryInterface,
    content_str_AddRef,
    content_str_Release,
    content_str_GetIids,
    content_str_GetRuntimeClassName,
    content_str_GetTrustLevel,
    content_str_ToString,
};

static HRESULT content_new( const WCHAR *class_name, BYTE *bytes, SIZE_T len, const WCHAR *content_type,
                            struct http_content **out )
{
    struct http_content *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        free( bytes );
        return E_OUTOFMEMORY;
    }
    impl->IHttpContent_iface.lpVtbl = &content_vtbl;
    impl->IClosable_iface.lpVtbl = &content_closable_vtbl;
    impl->IStringable_iface.lpVtbl = &content_str_vtbl;
    impl->ref = 1;
    impl->class_name = class_name;
    impl->bytes = bytes;
    impl->len = len;
    if (FAILED(hr = http_headers_create( HEADERS_CONTENT, &impl->headers, &impl->headers_iface )))
    {
        free( bytes );
        free( impl );
        return hr;
    }
    if (content_type && FAILED(hr = http_headers_append( impl->headers, L"Content-Type", 12, content_type,
                                                          wcslen( content_type ) )))
    {
        IHttpContent_Release( &impl->IHttpContent_iface );
        return hr;
    }
    *out = impl;
    return S_OK;
}

HRESULT http_content_create( const BYTE *bytes, SIZE_T len, const WCHAR *content_type, IHttpContent **out )
{
    struct http_content *impl;
    BYTE *copy = NULL;
    HRESULT hr;

    *out = NULL;
    if (len > HTTP_MAX_BODY_BYTES) return E_OUTOFMEMORY;
    if (!(copy = malloc( len ? len : 1 ))) return E_OUTOFMEMORY;
    if (len) memcpy( copy, bytes, len );
    if (FAILED(hr = content_new( L"Windows.Web.Http.HttpBufferContent", copy, len, content_type, &impl ))) return hr;
    *out = &impl->IHttpContent_iface;
    return S_OK;
}

HRESULT http_content_create_pending( const WCHAR *content_type, IHttpContent **out )
{
    struct http_content *impl;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = content_new( L"Windows.Web.Http.HttpBufferContent", NULL, 0, content_type, &impl ))) return hr;
    if (!(impl->ready = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        IHttpContent_Release( &impl->IHttpContent_iface );
        return hr;
    }
    *out = &impl->IHttpContent_iface;
    return S_OK;
}

void http_content_finish( struct http_content *content, HRESULT hr, BYTE *bytes, SIZE_T len )
{
    free( content->bytes );
    content->bytes = bytes;
    content->len = len;
    content->body_hr = hr;
    if (content->ready) SetEvent( content->ready );
}

BOOL http_content_pending( struct http_content *content )
{
    return !content_is_ready( content );
}

HRESULT http_content_wait( struct http_content *content, struct http_async *op )
{
    if (!content->ready) return S_OK;
    while (WaitForSingleObject( content->ready, 100 ) == WAIT_TIMEOUT)
        if (op && http_async_is_cancelled( op )) return E_ABORT;
    return content->body_hr;
}

BOOL http_content_unused( struct http_content *content )
{
    return InterlockedCompareExchange( &content->ref, 1, 1 ) == 1;
}

struct http_content *http_content_from( IHttpContent *content )
{
    if (!content || content->lpVtbl != &content_vtbl) return NULL;
    return impl_from_IHttpContent( content );
}

const BYTE *http_content_bytes( struct http_content *content, SIZE_T *len )
{
    *len = content->len;
    return content->bytes;
}

struct http_headers *http_content_headers( struct http_content *content )
{
    return content->headers;
}

HRESULT http_content_create_string( HSTRING text, UINT32 encoding, const WCHAR *media_type, IInspectable **out )
{
    static const WCHAR *charsets[] = { L"UTF-8", L"UTF-16LE", L"UTF-16BE" };
    struct http_content *impl;
    WCHAR content_type[256];
    const WCHAR *raw;
    UINT32 chars, i;
    BYTE *bytes;
    SIZE_T len;
    HRESULT hr;

    *out = NULL;
    if (encoding > 2) return E_INVALIDARG;
    raw = text ? WindowsGetStringRawBuffer( text, &chars ) : L"";
    if (!text) chars = 0;
    if (chars > HTTP_MAX_BODY_BYTES / 4) return E_OUTOFMEMORY;

    if (encoding == 0)
    {
        int n = chars ? WideCharToMultiByte( CP_UTF8, 0, raw, chars, NULL, 0, NULL, NULL ) : 0;

        len = n;
        if (!(bytes = malloc( len ? len : 1 ))) return E_OUTOFMEMORY;
        if (n) WideCharToMultiByte( CP_UTF8, 0, raw, chars, (char *)bytes, n, NULL, NULL );
    }
    else
    {
        len = (SIZE_T)chars * 2;
        if (!(bytes = malloc( len ? len : 1 ))) return E_OUTOFMEMORY;
        for (i = 0; i < chars; i++)
        {
            bytes[2 * i] = encoding == 1 ? raw[i] & 0xff : raw[i] >> 8;
            bytes[2 * i + 1] = encoding == 1 ? raw[i] >> 8 : raw[i] & 0xff;
        }
    }

    if (media_type && !*media_type) media_type = NULL;
    if (media_type && wcslen( media_type ) > 128) { free( bytes ); return E_INVALIDARG; }
    /* the media type becomes the Content-Type line of the request: a CR or LF would end that line and start another
     * header of the caller's choosing (WinHTTP splits added headers at each of them) */
    if (media_type && wcspbrk( media_type, L"\r\n" )) { free( bytes ); return E_INVALIDARG; }
    swprintf( content_type, ARRAY_SIZE(content_type), L"%ls; charset=%ls", media_type ? media_type : L"text/plain",
              charsets[encoding] );
    if (FAILED(hr = content_new( L"Windows.Web.Http.HttpStringContent", bytes, len, content_type, &impl ))) return hr;
    *out = (IInspectable *)&impl->IHttpContent_iface;
    return S_OK;
}

/* the factory of HttpStringContent */

struct string_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpStringContentFactory IHttpStringContentFactory_iface;
    LONG ref;
};

static inline struct string_factory *impl_from_string_af( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct string_factory, IActivationFactory_iface );
}

static HRESULT WINAPI sfactory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct string_factory *impl = impl_from_string_af( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IHttpStringContentFactory ))
        *out = &impl->IHttpStringContentFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI sfactory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_string_af( iface )->ref );
}

static ULONG WINAPI sfactory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_string_af( iface )->ref );
}

static HRESULT WINAPI sfactory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2] = { IID_IActivationFactory, IID_IHttpStringContentFactory };
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI sfactory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Web.Http.HttpStringContent", class_name );
}

static HRESULT WINAPI sfactory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI sfactory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    /* HttpStringContent has no default constructor */
    if (instance) *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl sfactory_vtbl =
{
    sfactory_QueryInterface,
    sfactory_AddRef,
    sfactory_Release,
    sfactory_GetIids,
    sfactory_GetRuntimeClassName,
    sfactory_GetTrustLevel,
    sfactory_ActivateInstance,
};

DEFINE_IINSPECTABLE_N( screate, IHttpStringContentFactory, struct string_factory, IActivationFactory_iface )

static HRESULT WINAPI screate_CreateFromString( IHttpStringContentFactory *iface, HSTRING content,
                                                IInspectable **value )
{
    TRACE( "iface %p, content %s, value %p.\n", iface, debugstr_hstring( content ), value );

    if (!value) return E_POINTER;
    return http_content_create_string( content, 0, NULL, value );
}

static HRESULT WINAPI screate_CreateFromStringWithEncoding( IHttpStringContentFactory *iface, HSTRING content,
                                                            UnicodeEncoding encoding, IInspectable **value )
{
    TRACE( "iface %p, content %s, encoding %d, value %p.\n", iface, debugstr_hstring( content ), encoding, value );

    if (!value) return E_POINTER;
    return http_content_create_string( content, encoding, NULL, value );
}

static HRESULT WINAPI screate_CreateFromStringWithEncodingAndMediaType( IHttpStringContentFactory *iface,
        HSTRING content, UnicodeEncoding encoding, HSTRING media_type, IInspectable **value )
{
    const WCHAR *media = media_type ? WindowsGetStringRawBuffer( media_type, NULL ) : NULL;

    TRACE( "iface %p, content %s, encoding %d, media_type %s, value %p.\n", iface, debugstr_hstring( content ),
           encoding, debugstr_hstring( media_type ), value );

    if (!value) return E_POINTER;
    return http_content_create_string( content, encoding, media, value );
}

static const IHttpStringContentFactoryVtbl screate_vtbl =
{
    screate_QueryInterface,
    screate_AddRef,
    screate_Release,
    screate_GetIids,
    screate_GetRuntimeClassName,
    screate_GetTrustLevel,
    (void *)screate_CreateFromString,
    (void *)screate_CreateFromStringWithEncoding,
    (void *)screate_CreateFromStringWithEncodingAndMediaType,
};

static struct string_factory string_factory =
{
    {&sfactory_vtbl},
    {&screate_vtbl},
    1,
};

IActivationFactory *http_string_content_factory_iface = &string_factory.IActivationFactory_iface;

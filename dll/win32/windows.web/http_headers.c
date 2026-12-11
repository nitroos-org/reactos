/* WinRT Windows.Web.Http.Headers: the header collections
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
 * HttpRequestHeaderCollection, HttpContentHeaderCollection and HttpResponseHeaderCollection share one object: a list
 * of (name, value) lines. The collection answers its typed interface (only Append and TryAppendWithoutValidation
 * work: the typed properties return E_NOTIMPL with a FIXME naming the call), IMap<HSTRING, HSTRING> (without
 * GetView), IIterable and IStringable. Names compare case-insensitively; appending an existing name adds ", value"
 * to its value. Names must be tokens and values must not hold CR, LF or NUL (E_INVALIDARG; TryAppendWithoutValidation
 * reports FALSE): a request header is text of one line, and this keeps a value from carrying another header into the
 * message. Windows may accept more with TryAppendWithoutValidation: VERIFY ON ORACLE. The bounds: at most
 * HTTP_MAX_HEADERS lines, names of at most HTTP_MAX_HEADER_NAME and values of at most HTTP_MAX_HEADER_VALUE characters, HTTP_MAX_HEADER_BYTES of text in all; more is refused with E_BOUNDS.
 * ToString: "{\n", one "Name: value\n" per line, "}". The empty collection ("{\n}") is measured on Windows 10; the
 * layout of the lines is not (VERIFY ON ORACLE). Where the documentation is silent this behaviour is chosen.
 */

DEFINE_GUID( IID_IHttpRequestHeaderCollection_, 0xaf40329b, 0xb544, 0x469b, 0x86, 0xb9, 0xac, 0x3d, 0x46, 0x6f, 0xea, 0x36 );

struct header_line
{
    WCHAR *name;
    WCHAR *value;
};

struct typed_iface { const void **lpVtbl; };

struct http_headers
{
    struct typed_iface typed_iface;
    IMap_HSTRING_HSTRING IMap_iface;
    IIterable_IKeyValuePair_HSTRING_HSTRING IIterable_iface;
    IStringable IStringable_iface;
    LONG ref;
    enum http_headers_kind kind;
    CRITICAL_SECTION cs;
    struct header_line lines[HTTP_MAX_HEADERS];
    UINT32 count;
    SIZE_T bytes;
};

static inline struct http_headers *impl_from_typed( void *iface )
{
    return CONTAINING_RECORD( iface, struct http_headers, typed_iface );
}

static const WCHAR *kind_names[] = { L"Windows.Web.Http.Headers.HttpRequestHeaderCollection",
                                     L"Windows.Web.Http.Headers.HttpContentHeaderCollection",
                                     L"Windows.Web.Http.Headers.HttpResponseHeaderCollection" };
static const GUID *typed_iids[] = { &IID_IHttpRequestHeaderCollection, &IID_IHttpContentHeaderCollection,
                                    &IID_IHttpResponseHeaderCollection };

static void headers_clear_locked( struct http_headers *headers )
{
    UINT32 i;

    for (i = 0; i < headers->count; i++)
    {
        free( headers->lines[i].name );
        free( headers->lines[i].value );
    }
    headers->count = 0;
    headers->bytes = 0;
}

static HRESULT WINAPI headers_QueryInterface( void *iface, REFIID iid, void **out )
{
    struct http_headers *impl = impl_from_typed( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, typed_iids[impl->kind] ))
        *out = &impl->typed_iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_HSTRING ))
        *out = &impl->IMap_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING ))
        *out = &impl->IIterable_iface;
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

static ULONG WINAPI headers_AddRef( void *iface )
{
    return InterlockedIncrement( &impl_from_typed( iface )->ref );
}

static ULONG WINAPI headers_Release( void *iface )
{
    struct http_headers *impl = impl_from_typed( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        headers_clear_locked( impl );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI headers_GetIids( void *iface, ULONG *iid_count, IID **iids )
{
    struct http_headers *impl = impl_from_typed( iface );
    IID list[4];

    list[0] = *typed_iids[impl->kind];
    list[1] = IID_IMap_HSTRING_HSTRING;
    list[2] = IID_IIterable_IKeyValuePair_HSTRING_HSTRING;
    list[3] = IID_IStringable;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI headers_GetRuntimeClassName( void *iface, HSTRING *class_name )
{
    return json_get_class_name( kind_names[impl_from_typed( iface )->kind], class_name );
}

static HRESULT WINAPI headers_GetTrustLevel( void *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI headers_stub( void *iface, void *arg )
{
    FIXME( "iface %p, arg %p: a typed header property is not implemented.\n", iface, arg );
    return E_NOTIMPL;
}

/* index of the line called NAME, or -1 */
static int find_line_locked( struct http_headers *headers, const WCHAR *name, UINT32 len )
{
    UINT32 i;

    for (i = 0; i < headers->count; i++)
    {
        const WCHAR *n = headers->lines[i].name;

        if (wcslen( n ) == len && !_wcsnicmp( n, name, len )) return i;
    }
    return -1;
}

static HRESULT headers_set_locked( struct http_headers *headers, const WCHAR *name, UINT32 name_len,
                                   const WCHAR *value, UINT32 value_len, BOOL join )
{
    WCHAR *new_name = NULL, *new_value;
    int idx;

    if (!name_len || name_len > HTTP_MAX_HEADER_NAME || value_len > HTTP_MAX_HEADER_VALUE) return E_BOUNDS;
    idx = find_line_locked( headers, name, name_len );
    if (idx >= 0 && join)
    {
        SIZE_T old_len = wcslen( headers->lines[idx].value );
        SIZE_T total = old_len + 2 + value_len;

        if (total > HTTP_MAX_HEADER_VALUE || headers->bytes + (2 + value_len) * sizeof(WCHAR) > HTTP_MAX_HEADER_BYTES)
            return E_BOUNDS;
        if (!(new_value = realloc( headers->lines[idx].value, (total + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        wcscpy( new_value + old_len, L", " );
        memcpy( new_value + old_len + 2, value, value_len * sizeof(WCHAR) );
        new_value[total] = 0;
        headers->lines[idx].value = new_value;
        headers->bytes += (2 + value_len) * sizeof(WCHAR);
        return S_OK;
    }

    if (idx < 0)
    {
        if (headers->count >= HTTP_MAX_HEADERS) return E_BOUNDS;
        if (headers->bytes + (SIZE_T)(name_len + value_len) * sizeof(WCHAR) > HTTP_MAX_HEADER_BYTES) return E_BOUNDS;
        if (!(new_name = malloc( (name_len + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        memcpy( new_name, name, name_len * sizeof(WCHAR) );
        new_name[name_len] = 0;
    }
    if (!(new_value = malloc( (value_len + 1) * sizeof(WCHAR) )))
    {
        free( new_name );
        return E_OUTOFMEMORY;
    }
    memcpy( new_value, value, value_len * sizeof(WCHAR) );
    new_value[value_len] = 0;

    if (idx >= 0)
    {
        headers->bytes -= wcslen( headers->lines[idx].value ) * sizeof(WCHAR);
        free( headers->lines[idx].value );
        headers->lines[idx].value = new_value;
        headers->bytes += (SIZE_T)value_len * sizeof(WCHAR);
        return S_OK;
    }
    headers->lines[headers->count].name = new_name;
    headers->lines[headers->count].value = new_value;
    headers->count++;
    headers->bytes += (SIZE_T)(name_len + value_len) * sizeof(WCHAR);
    return S_OK;
}

/* A header that a caller sets is refused when it could not be one line of a request: a name that is not a token and a
 * value with a CR, LF or NUL would let the text of one header carry another header (or a request) into the message. */
static BOOL header_text_valid( const WCHAR *name, UINT32 name_len, const WCHAR *value, UINT32 value_len )
{
    UINT32 i;

    if (!name_len) return FALSE;
    for (i = 0; i < name_len; i++)
    {
        WCHAR c = name[i];
        if (c <= 0x20 || c >= 0x7f || wcschr( L"()<>@,;:\\\"/[]?={}", c )) return FALSE;
    }
    for (i = 0; i < value_len; i++)
        if (value[i] == '\r' || value[i] == '\n' || !value[i]) return FALSE;
    return TRUE;
}

HRESULT http_headers_append( struct http_headers *headers, const WCHAR *name, UINT32 name_len,
                             const WCHAR *value, UINT32 value_len )
{
    HRESULT hr;

    EnterCriticalSection( &headers->cs );
    hr = headers_set_locked( headers, name, name_len, value, value_len, TRUE );
    LeaveCriticalSection( &headers->cs );
    return hr;
}

static HRESULT WINAPI headers_Append( void *iface, HSTRING name, HSTRING value )
{
    struct http_headers *impl = impl_from_typed( iface );
    UINT32 name_len, value_len;
    const WCHAR *n, *v;

    TRACE( "iface %p, name %s, value %s.\n", iface, debugstr_hstring( name ), debugstr_hstring( value ) );

    n = WindowsGetStringRawBuffer( name, &name_len );   /* an empty string is a NULL HSTRING */
    v = WindowsGetStringRawBuffer( value, &value_len );
    if (!header_text_valid( n, name_len, v, value_len )) return E_INVALIDARG;
    return http_headers_append( impl, n, name_len, v, value_len );
}

static HRESULT WINAPI headers_TryAppendWithoutValidation( void *iface, HSTRING name, HSTRING value, boolean *succeeded )
{
    HRESULT hr;

    if (!succeeded) return E_POINTER;
    hr = headers_Append( iface, name, value );
    *succeeded = SUCCEEDED( hr );
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

#define S headers_stub
static const void *request_vtbl[] =
{
    headers_QueryInterface, headers_AddRef, headers_Release, headers_GetIids, headers_GetRuntimeClassName,
    headers_GetTrustLevel,
    /* 27 properties */
    S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S,
    headers_Append, headers_TryAppendWithoutValidation,
};
static const void *content_vtbl[] =
{
    headers_QueryInterface, headers_AddRef, headers_Release, headers_GetIids, headers_GetRuntimeClassName,
    headers_GetTrustLevel,
    /* 18 properties */
    S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S, S,
    headers_Append, headers_TryAppendWithoutValidation,
};
static const void *response_vtbl[] =
{
    headers_QueryInterface, headers_AddRef, headers_Release, headers_GetIids, headers_GetRuntimeClassName,
    headers_GetTrustLevel,
    /* 14 properties */
    S, S, S, S, S, S, S, S, S, S, S, S, S, S,
    headers_Append, headers_TryAppendWithoutValidation,
};
#undef S

/* ---- IMap<HSTRING, HSTRING> ---- */

static inline struct http_headers *impl_from_IMap( IMap_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct http_headers, IMap_iface );
}

static HRESULT WINAPI map_QueryInterface( IMap_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    return headers_QueryInterface( &impl_from_IMap( iface )->typed_iface, iid, out );
}

static ULONG WINAPI map_AddRef( IMap_HSTRING_HSTRING *iface )
{
    return headers_AddRef( &impl_from_IMap( iface )->typed_iface );
}

static ULONG WINAPI map_Release( IMap_HSTRING_HSTRING *iface )
{
    return headers_Release( &impl_from_IMap( iface )->typed_iface );
}

static HRESULT WINAPI map_GetIids( IMap_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return headers_GetIids( &impl_from_IMap( iface )->typed_iface, iid_count, iids );
}

static HRESULT WINAPI map_GetRuntimeClassName( IMap_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    return headers_GetRuntimeClassName( &impl_from_IMap( iface )->typed_iface, class_name );
}

static HRESULT WINAPI map_GetTrustLevel( IMap_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI map_Lookup( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct http_headers *impl = impl_from_IMap( iface );
    UINT32 len;
    const WCHAR *raw;
    HRESULT hr;
    int idx;

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_hstring( key ), value );

    if (!key || !value) return E_POINTER;
    raw = WindowsGetStringRawBuffer( key, &len );
    EnterCriticalSection( &impl->cs );
    if ((idx = find_line_locked( impl, raw, len )) < 0) hr = E_BOUNDS;
    else hr = WindowsCreateString( impl->lines[idx].value, wcslen( impl->lines[idx].value ), value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_HSTRING *iface, UINT32 *size )
{
    struct http_headers *impl = impl_from_IMap( iface );

    if (!size) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *size = impl->count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct http_headers *impl = impl_from_IMap( iface );
    UINT32 len;
    const WCHAR *raw;

    if (!key || !found) return E_POINTER;
    raw = WindowsGetStringRawBuffer( key, &len );
    EnterCriticalSection( &impl->cs );
    *found = find_line_locked( impl, raw, len ) >= 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **view )
{
    FIXME( "iface %p, view %p: IMapView of a header collection is not implemented.\n", iface, view );
    if (view) *view = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING value, boolean *replaced )
{
    struct http_headers *impl = impl_from_IMap( iface );
    UINT32 name_len, value_len;
    const WCHAR *n, *v;
    HRESULT hr;

    TRACE( "iface %p, key %s, value %s, replaced %p.\n", iface, debugstr_hstring( key ), debugstr_hstring( value ),
           replaced );

    if (!replaced) return E_POINTER;
    n = WindowsGetStringRawBuffer( key, &name_len );   /* an empty string is a NULL HSTRING */
    v = WindowsGetStringRawBuffer( value, &value_len );
    if (!header_text_valid( n, name_len, v, value_len )) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    *replaced = find_line_locked( impl, n, name_len ) >= 0;
    hr = headers_set_locked( impl, n, name_len, v, value_len, FALSE );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_HSTRING *iface, HSTRING key )
{
    struct http_headers *impl = impl_from_IMap( iface );
    UINT32 len;
    const WCHAR *raw;
    HRESULT hr = S_OK;
    int idx;

    if (!key) return E_POINTER;
    raw = WindowsGetStringRawBuffer( key, &len );
    EnterCriticalSection( &impl->cs );
    if ((idx = find_line_locked( impl, raw, len )) < 0) hr = E_BOUNDS;
    else
    {
        impl->bytes -= (wcslen( impl->lines[idx].name ) + wcslen( impl->lines[idx].value )) * sizeof(WCHAR);
        free( impl->lines[idx].name );
        free( impl->lines[idx].value );
        memmove( &impl->lines[idx], &impl->lines[idx + 1], (impl->count - idx - 1) * sizeof(impl->lines[0]) );
        impl->count--;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_HSTRING *iface )
{
    struct http_headers *impl = impl_from_IMap( iface );

    EnterCriticalSection( &impl->cs );
    headers_clear_locked( impl );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const IMap_HSTRING_HSTRINGVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    /* IInspectable methods */
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    /* IMap<HSTRING, HSTRING> methods */
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

/* ---- IIterable and its iterator: a snapshot of the lines ---- */

struct pair
{
    IKeyValuePair_HSTRING_HSTRING IKeyValuePair_iface;
    LONG ref;
    HSTRING key;
    HSTRING value;
};

static inline struct pair *impl_from_IKeyValuePair( IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct pair, IKeyValuePair_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct pair *impl = impl_from_IKeyValuePair( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyValuePair_HSTRING_HSTRING ))
    {
        *out = &impl->IKeyValuePair_iface;
        IKeyValuePair_HSTRING_HSTRING_AddRef( *out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_HSTRING *iface )
{
    return InterlockedIncrement( &impl_from_IKeyValuePair( iface )->ref );
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct pair *impl = impl_from_IKeyValuePair( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        WindowsDeleteString( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI pair_GetIids( IKeyValuePair_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    IID list = IID_IKeyValuePair_HSTRING_HSTRING;
    return json_get_iids( &list, 1, iid_count, iids );
}

static HRESULT WINAPI pair_GetRuntimeClassName( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Foundation.Collections.IKeyValuePair`2<String, String>", class_name );
}

static HRESULT WINAPI pair_GetTrustLevel( IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *key )
{
    if (!key) return E_POINTER;
    return WindowsDuplicateString( impl_from_IKeyValuePair( iface )->key, key );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IKeyValuePair( iface )->value, value );
}

static const IKeyValuePair_HSTRING_HSTRINGVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    /* IInspectable methods */
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    /* IKeyValuePair methods */
    pair_get_Key,
    pair_get_Value,
};

struct iterator
{
    IIterator_IKeyValuePair_HSTRING_HSTRING IIterator_iface;
    LONG ref;
    struct pair **pairs;
    UINT32 count;
    UINT32 pos;
};

static inline struct iterator *impl_from_IIterator( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_HSTRING_HSTRING ))
    {
        *out = &impl->IIterator_iface;
        IIterator_IKeyValuePair_HSTRING_HSTRING_AddRef( *out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return InterlockedIncrement( &impl_from_IIterator( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct iterator *impl = impl_from_IIterator( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IKeyValuePair_HSTRING_HSTRING_Release( &impl->pairs[i]->IKeyValuePair_iface );
        free( impl->pairs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    IID list = IID_IIterator_IKeyValuePair_HSTRING_HSTRING;
    return json_get_iids( &list, 1, iid_count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    return json_get_class_name( L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>", class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_HSTRING *iface,
                                            IKeyValuePair_HSTRING_HSTRING **value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (!value) return E_POINTER;
    if (impl->pos >= impl->count) return E_BOUNDS;
    *value = &impl->pairs[impl->pos]->IKeyValuePair_iface;
    IKeyValuePair_HSTRING_HSTRING_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (!value) return E_POINTER;
    *value = impl->pos < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (!value) return E_POINTER;
    if (impl->pos < impl->count) impl->pos++;
    *value = impl->pos < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, UINT32 capacity,
                                        IKeyValuePair_HSTRING_HSTRING **items, UINT32 *actual )
{
    struct iterator *impl = impl_from_IIterator( iface );
    UINT32 n = 0;

    if (!items || !actual) return E_POINTER;
    while (n < capacity && impl->pos < impl->count)
    {
        items[n] = &impl->pairs[impl->pos++]->IKeyValuePair_iface;
        IKeyValuePair_HSTRING_HSTRING_AddRef( items[n] );
        n++;
    }
    *actual = n;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_HSTRINGVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static inline struct http_headers *impl_from_IIterable( IIterable_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct http_headers, IIterable_iface );
}

static HRESULT WINAPI iterable_QueryInterface( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    return headers_QueryInterface( &impl_from_IIterable( iface )->typed_iface, iid, out );
}

static ULONG WINAPI iterable_AddRef( IIterable_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return headers_AddRef( &impl_from_IIterable( iface )->typed_iface );
}

static ULONG WINAPI iterable_Release( IIterable_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return headers_Release( &impl_from_IIterable( iface )->typed_iface );
}

static HRESULT WINAPI iterable_GetIids( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return headers_GetIids( &impl_from_IIterable( iface )->typed_iface, iid_count, iids );
}

static HRESULT WINAPI iterable_GetRuntimeClassName( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    return headers_GetRuntimeClassName( &impl_from_IIterable( iface )->typed_iface, class_name );
}

static HRESULT WINAPI iterable_GetTrustLevel( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI iterable_First( IIterable_IKeyValuePair_HSTRING_HSTRING *iface,
                                      IIterator_IKeyValuePair_HSTRING_HSTRING **first )
{
    struct http_headers *impl = impl_from_IIterable( iface );
    struct iterator *it;
    UINT32 i;
    HRESULT hr = S_OK;

    TRACE( "iface %p, first %p.\n", iface, first );

    if (!first) return E_POINTER;
    *first = NULL;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_iface.lpVtbl = &iterator_vtbl;
    it->ref = 1;

    EnterCriticalSection( &impl->cs );
    if (impl->count && !(it->pairs = calloc( impl->count, sizeof(*it->pairs) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED( hr ) && i < impl->count; i++)
    {
        struct pair *pair;

        if (!(pair = calloc( 1, sizeof(*pair) ))) { hr = E_OUTOFMEMORY; break; }
        pair->IKeyValuePair_iface.lpVtbl = &pair_vtbl;
        pair->ref = 1;
        it->pairs[i] = pair;
        it->count = i + 1;
        hr = WindowsCreateString( impl->lines[i].name, wcslen( impl->lines[i].name ), &pair->key );
        if (SUCCEEDED( hr ))
            hr = WindowsCreateString( impl->lines[i].value, wcslen( impl->lines[i].value ), &pair->value );
    }
    LeaveCriticalSection( &impl->cs );

    if (FAILED( hr ))
    {
        IIterator_IKeyValuePair_HSTRING_HSTRING_Release( &it->IIterator_iface );
        return hr;
    }
    *first = &it->IIterator_iface;
    return S_OK;
}

static const IIterable_IKeyValuePair_HSTRING_HSTRINGVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable methods */
    iterable_First,
};

/* ---- IStringable: "Name: value" lines ---- */

DEFINE_IINSPECTABLE_N( stringable, IStringable, struct http_headers, typed_iface )

static HRESULT WINAPI stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_headers *impl = CONTAINING_RECORD( iface, struct http_headers, IStringable_iface );
    struct strbuf buf = {0};
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    hr = strbuf_append( &buf, L"{\n", 2 );
    EnterCriticalSection( &impl->cs );
    for (i = 0; SUCCEEDED( hr ) && i < impl->count; i++)
    {
        hr = strbuf_append( &buf, impl->lines[i].name, wcslen( impl->lines[i].name ) );
        if (SUCCEEDED( hr )) hr = strbuf_append( &buf, L": ", 2 );
        if (SUCCEEDED( hr )) hr = strbuf_append( &buf, impl->lines[i].value, wcslen( impl->lines[i].value ) );
        if (SUCCEEDED( hr )) hr = strbuf_append( &buf, L"\n", 1 );
    }
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED( hr )) hr = strbuf_append( &buf, L"}", 1 );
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

/* ---- the internal interface ---- */

HRESULT http_headers_create( enum http_headers_kind kind, struct http_headers **out, IInspectable **iface )
{
    struct http_headers *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->typed_iface.lpVtbl = kind == HEADERS_REQUEST ? request_vtbl :
                               kind == HEADERS_CONTENT ? content_vtbl : response_vtbl;
    impl->IMap_iface.lpVtbl = &map_vtbl;
    impl->IIterable_iface.lpVtbl = &iterable_vtbl;
    impl->IStringable_iface.lpVtbl = &stringable_vtbl;
    impl->ref = 1;
    impl->kind = kind;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (out) *out = impl;
    if (iface) *iface = (IInspectable *)&impl->typed_iface;
    return S_OK;
}

struct http_headers *http_headers_from( IInspectable *obj )
{
    const void **vtbl;

    if (!obj) return NULL;
    vtbl = *(const void ***)obj;
    if (vtbl != request_vtbl && vtbl != content_vtbl && vtbl != response_vtbl) return NULL;
    return impl_from_typed( obj );
}

void http_headers_release( struct http_headers *headers )
{
    headers_Release( &headers->typed_iface );
}

void http_headers_free_copy( struct http_header_copy *lines, UINT32 count )
{
    UINT32 i;

    if (!lines) return;
    for (i = 0; i < count; i++)
    {
        free( lines[i].name );
        free( lines[i].value );
    }
    free( lines );
}

/* The strings of a collection are freed or reallocated by Insert, Remove, Clear and Append on any thread, so a caller
 * outside the lock works on copies taken under it. */
HRESULT http_headers_copy( struct http_headers *headers, struct http_header_copy **lines, UINT32 *count )
{
    struct http_header_copy *copy = NULL;
    HRESULT hr = S_OK;
    UINT32 i, n = 0;

    *lines = NULL;
    *count = 0;
    EnterCriticalSection( &headers->cs );
    if (headers->count && !(copy = calloc( headers->count, sizeof(*copy) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED( hr ) && i < headers->count; i++)
    {
        n = i + 1;
        if (!(copy[i].name = wcsdup( headers->lines[i].name )) || !(copy[i].value = wcsdup( headers->lines[i].value )))
            hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection( &headers->cs );
    if (FAILED( hr ))
    {
        http_headers_free_copy( copy, n );
        return hr;
    }
    *lines = copy;
    *count = n;
    return S_OK;
}

WCHAR *http_headers_find( struct http_headers *headers, const WCHAR *name )
{
    WCHAR *copy = NULL;
    int idx;

    EnterCriticalSection( &headers->cs );
    if ((idx = find_line_locked( headers, name, wcslen( name ) )) >= 0) copy = wcsdup( headers->lines[idx].value );
    LeaveCriticalSection( &headers->cs );
    return copy;
}

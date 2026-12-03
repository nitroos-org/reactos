/* WinRT Windows.Data.Json.JsonValue Implementation
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
 * Copyright (C) 2026 Olivia Ryan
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

#include <stdio.h>
#include <locale.h>
#include <math.h>

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/*
 * Behaviour the Windows.Data.Json documentation (learn.microsoft.com, Windows.Data.Json namespace) does not state,
 * and what is done here:
 *  - Parse accepts the JSON text grammar of RFC 8259 / ECMA-404: a value of any type at the top level, white space is
 *    space, tab, line feed and carriage return only, numbers are -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?,
 *    no comments, no trailing commas, no single quotes, no NaN or Infinity.
 *  - A malformed number (or one that overflows or underflows a double) fails with WEB_E_INVALID_JSON_NUMBER, every
 *    other malformed document with WEB_E_INVALID_JSON_STRING. A document nested deeper than JSON_MAX_DEPTH is
 *    malformed. A lone surrogate in a string (raw or as \uXXXX) is kept as it is.
 *  - Duplicate member names: the last one wins.
 *  - Stringify writes no white space; "\\ and the C0 control characters are escaped (\b \f \n \r \t, else \u00xx),
 *    / and everything above U+001F are written as they are. A number is written with the fewest of 15, 16 or 17
 *    significant digits that read back as the same double; NaN and Infinity cannot be written and fail with
 *    WEB_E_INVALID_JSON_NUMBER. Object members are written in the order of their names (code unit order).
 */

struct json_value_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonValueStatics IJsonValueStatics_iface;
    IJsonValueStatics2 IJsonValueStatics2_iface;
    LONG ref;
};

static inline struct json_value_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_value_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );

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

    if (IsEqualGUID( iid, &IID_IJsonValueStatics ))
    {
        *out = &impl->IJsonValueStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonValueStatics2 ))
    {
        *out = &impl->IJsonValueStatics2_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    static const IID *list[] = { &IID_IActivationFactory, &IID_IJsonValueStatics, &IID_IJsonValueStatics2 };
    IID copy[ARRAY_SIZE(list)];
    ULONG i;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    for (i = 0; i < ARRAY_SIZE(list); i++) copy[i] = *list[i];
    return json_get_iids( copy, ARRAY_SIZE(copy), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonValue, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );

    /* JsonValue has no default constructor */
    if (instance) *instance = NULL;
    return E_NOTIMPL;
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

struct json_value
{
    IJsonValue IJsonValue_iface;
    IStringable IStringable_iface;
    LONG ref;

    JsonValueType json_value_type;
    union
    {
        boolean boolean_value;
        HSTRING string_value;
        double number_value;
    };
};

static inline struct json_value *impl_from_IJsonValue( IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct json_value, IJsonValue_iface );
}

static HRESULT WINAPI json_value_QueryInterface( IJsonValue *iface, REFIID iid, void **out )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonValue ))
    {
        *out = &impl->IJsonValue_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IStringable ))
    {
        *out = &impl->IStringable_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI json_value_AddRef( IJsonValue *iface )
{
    struct json_value *impl = impl_from_IJsonValue( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_value_Release( IJsonValue *iface )
{
    struct json_value *impl = impl_from_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->json_value_type == JsonValueType_String)
            WindowsDeleteString( impl->string_value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_value_GetIids( IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IJsonValue;
    list[1] = IID_IStringable;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI json_value_GetRuntimeClassName( IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonValue, class_name );
}

static HRESULT WINAPI json_value_GetTrustLevel( IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI json_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;

    *value = impl->json_value_type;
    return S_OK;
}

static HRESULT WINAPI json_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    struct strbuf buf = {0};
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;

    if (SUCCEEDED(hr = json_stringify_value( iface, &buf, 0 ))) hr = strbuf_to_hstring( &buf, value );
    strbuf_free( &buf );
    return hr;
}

static HRESULT WINAPI json_value_GetString( IJsonValue *iface, HSTRING *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_String) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    return WindowsDuplicateString( impl->string_value, value );
}

static HRESULT WINAPI json_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_Number) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    *value = impl->number_value;
    return S_OK;
}

static HRESULT WINAPI json_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_Boolean) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    *value = impl->boolean_value;
    return S_OK;
}

static HRESULT WINAPI json_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static const struct IJsonValueVtbl json_value_vtbl =
{
    json_value_QueryInterface,
    json_value_AddRef,
    json_value_Release,
    /* IInspectable methods */
    json_value_GetIids,
    json_value_GetRuntimeClassName,
    json_value_GetTrustLevel,
    /* IJsonValue methods */
    json_value_get_ValueType,
    json_value_Stringify,
    json_value_GetString,
    json_value_GetNumber,
    json_value_GetBoolean,
    json_value_GetArray,
    json_value_GetObject,
};

DEFINE_IINSPECTABLE( json_value_stringable, IStringable, struct json_value, IJsonValue_iface )

static HRESULT WINAPI json_value_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct json_value *impl = impl_from_IStringable( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    return IJsonValue_Stringify( &impl->IJsonValue_iface, value );
}

static const struct IStringableVtbl json_value_stringable_vtbl =
{
    json_value_stringable_QueryInterface,
    json_value_stringable_AddRef,
    json_value_stringable_Release,
    /* IInspectable methods */
    json_value_stringable_GetIids,
    json_value_stringable_GetRuntimeClassName,
    json_value_stringable_GetTrustLevel,
    /* IStringable methods */
    json_value_stringable_ToString,
};

DEFINE_IINSPECTABLE( json_value_statics, IJsonValueStatics, struct json_value_statics, IActivationFactory_iface )

static HRESULT json_value_create( JsonValueType type, struct json_value **out )
{
    struct json_value *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonValue_iface.lpVtbl = &json_value_vtbl;
    impl->IStringable_iface.lpVtbl = &json_value_stringable_vtbl;
    impl->ref = 1;
    impl->json_value_type = type;

    *out = impl;
    return S_OK;
}

/* UTF-16 text output */

void strbuf_free( struct strbuf *buf )
{
    free( buf->str );
    buf->str = NULL;
    buf->len = buf->capacity = 0;
}

HRESULT strbuf_append( struct strbuf *buf, const WCHAR *str, UINT32 len )
{
    if (len > 0x7ffffff0 - buf->len) return E_OUTOFMEMORY;

    if (buf->len + len + 1 > buf->capacity)
    {
        UINT32 capacity = max( 64, buf->capacity );
        WCHAR *new;

        while (capacity < buf->len + len + 1) capacity *= 2;
        if (!(new = realloc( buf->str, capacity * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        buf->str = new;
        buf->capacity = capacity;
    }

    memcpy( buf->str + buf->len, str, len * sizeof(WCHAR) );
    buf->len += len;
    buf->str[buf->len] = 0;
    return S_OK;
}

HRESULT strbuf_append_char( struct strbuf *buf, WCHAR chr )
{
    return strbuf_append( buf, &chr, 1 );
}

HRESULT strbuf_to_hstring( struct strbuf *buf, HSTRING *out )
{
    return WindowsCreateString( buf->str, buf->len, out );
}

HRESULT json_append_string( struct strbuf *buf, const WCHAR *str, UINT32 len )
{
    static const WCHAR hex[] = L"0123456789abcdef";
    UINT32 i, start = 0;
    HRESULT hr;

    if (FAILED(hr = strbuf_append_char( buf, '"' ))) return hr;

    for (i = 0; i < len; i++)
    {
        WCHAR esc[6];
        UINT32 esc_len;

        if (str[i] >= ' ' && str[i] != '"' && str[i] != '\\') continue;

        if (FAILED(hr = strbuf_append( buf, str + start, i - start ))) return hr;
        start = i + 1;

        esc[0] = '\\';
        esc_len = 2;
        switch (str[i])
        {
            case '"':  esc[1] = '"'; break;
            case '\\': esc[1] = '\\'; break;
            case '\b': esc[1] = 'b'; break;
            case '\f': esc[1] = 'f'; break;
            case '\n': esc[1] = 'n'; break;
            case '\r': esc[1] = 'r'; break;
            case '\t': esc[1] = 't'; break;
            default:
                esc[1] = 'u';
                esc[2] = '0';
                esc[3] = '0';
                esc[4] = hex[str[i] >> 4];
                esc[5] = hex[str[i] & 0xf];
                esc_len = 6;
                break;
        }
        if (FAILED(hr = strbuf_append( buf, esc, esc_len ))) return hr;
    }

    if (FAILED(hr = strbuf_append( buf, str + start, len - start ))) return hr;
    return strbuf_append_char( buf, '"' );
}

static HRESULT append_number( struct strbuf *buf, double number )
{
    char text[64];
    WCHAR wide[64];
    char point = *localeconv()->decimal_point;
    int precision, i, len;

    if (!_finite( number )) return WEB_E_INVALID_JSON_NUMBER;

    /* the shortest of 15, 16 and 17 digits that reads back as the same double */
    for (precision = 15; precision <= 17; precision++)
    {
        sprintf( text, "%.*g", precision, number );
        if (strtod( text, NULL ) == number) break;
    }

    for (i = 0, len = 0; text[i]; i++)
    {
        wide[len++] = text[i] == point ? '.' : (unsigned char)text[i];

        /* the C library may write three exponent digits (1e+021): drop the leading zeros of the exponent */
        if (text[i] == 'e' && (text[i + 1] == '+' || text[i + 1] == '-'))
        {
            wide[len++] = text[++i];
            while (text[i + 1] == '0' && text[i + 2]) i++;
        }
    }
    return strbuf_append( buf, wide, len );
}

HRESULT json_stringify_value( IJsonValue *value, struct strbuf *buf, UINT32 depth )
{
    JsonValueType type;
    HRESULT hr;

    if (depth > JSON_MAX_DEPTH) return HRESULT_FROM_WIN32( ERROR_STACK_OVERFLOW );
    if (FAILED(hr = IJsonValue_get_ValueType( value, &type ))) return hr;

    switch (type)
    {
        case JsonValueType_Null:
            return strbuf_append( buf, L"null", 4 );

        case JsonValueType_Boolean:
        {
            boolean boolean_value;

            if (FAILED(hr = IJsonValue_GetBoolean( value, &boolean_value ))) return hr;
            return boolean_value ? strbuf_append( buf, L"true", 4 ) : strbuf_append( buf, L"false", 5 );
        }

        case JsonValueType_Number:
        {
            double number;

            if (FAILED(hr = IJsonValue_GetNumber( value, &number ))) return hr;
            return append_number( buf, number );
        }

        case JsonValueType_String:
        {
            HSTRING string;
            UINT32 len;
            const WCHAR *raw;

            if (FAILED(hr = IJsonValue_GetString( value, &string ))) return hr;
            raw = WindowsGetStringRawBuffer( string, &len );
            hr = json_append_string( buf, raw, len );
            WindowsDeleteString( string );
            return hr;
        }

        case JsonValueType_Array:
        {
            IJsonArray *array;

            if (FAILED(hr = IJsonValue_GetArray( value, &array ))) return hr;
            if (json_array_is_ours( array )) hr = json_array_stringify( array, buf, depth );
            else hr = E_NOTIMPL;
            IJsonArray_Release( array );
            break;
        }

        case JsonValueType_Object:
        {
            IJsonObject *object;

            if (FAILED(hr = IJsonValue_GetObject( value, &object ))) return hr;
            if (json_object_is_ours( object )) hr = json_object_stringify( object, buf, depth );
            else hr = E_NOTIMPL;
            IJsonObject_Release( object );
            break;
        }

        default:
            return E_UNEXPECTED;
    }

    if (hr == E_NOTIMPL)
    {
        /* a container that is not ours: it writes itself */
        HSTRING text;

        if (FAILED(hr = IJsonValue_Stringify( value, &text ))) return hr;
        hr = strbuf_append( buf, WindowsGetStringRawBuffer( text, NULL ), WindowsGetStringLen( text ) );
        WindowsDeleteString( text );
    }
    return hr;
}

/* parser */

struct json_parser
{
    const WCHAR *pos;
    const WCHAR *end;
    UINT32 depth;
};

static void json_skip_white( struct json_parser *json )
{
    while (json->pos < json->end && (*json->pos == ' ' || *json->pos == '\t' || *json->pos == '\n' || *json->pos == '\r'))
        json->pos++;
}

static BOOL json_take( struct json_parser *json, const WCHAR *str )
{
    UINT32 len = wcslen( str );

    if (json->end - json->pos < len || wcsncmp( json->pos, str, len )) return FALSE;
    json->pos += len;
    return TRUE;
}

static int hex_digit( WCHAR chr )
{
    if (chr >= '0' && chr <= '9') return chr - '0';
    if (chr >= 'a' && chr <= 'f') return chr - 'a' + 10;
    if (chr >= 'A' && chr <= 'F') return chr - 'A' + 10;
    return -1;
}

/* the opening quote is already taken */
static HRESULT parse_json_string( struct json_parser *json, HSTRING *output )
{
    WCHAR *buf, *dst;
    HRESULT hr;

    /* the decoded string is never longer than the rest of the text */
    if (!(buf = malloc( (json->end - json->pos + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    dst = buf;

    for (;;)
    {
        WCHAR chr;

        if (json->pos >= json->end) goto invalid;
        chr = *json->pos++;
        if (chr == '"') break;
        if (chr < ' ') goto invalid;

        if (chr != '\\')
        {
            *dst++ = chr;
            continue;
        }

        if (json->pos >= json->end) goto invalid;
        chr = *json->pos++;
        switch (chr)
        {
            case '"':  *dst++ = '"'; break;
            case '\\': *dst++ = '\\'; break;
            case '/':  *dst++ = '/'; break;
            case 'b':  *dst++ = '\b'; break;
            case 'f':  *dst++ = '\f'; break;
            case 'n':  *dst++ = '\n'; break;
            case 'r':  *dst++ = '\r'; break;
            case 't':  *dst++ = '\t'; break;
            case 'u':
            {
                WCHAR code = 0;
                int i, digit;

                if (json->end - json->pos < 4) goto invalid;
                for (i = 0; i < 4; i++)
                {
                    if ((digit = hex_digit( json->pos[i] )) < 0) goto invalid;
                    code = (code << 4) | digit;
                }
                json->pos += 4;
                *dst++ = code;
                break;
            }
            default:
                goto invalid;
        }
    }

    hr = WindowsCreateString( buf, dst - buf, output );
    free( buf );
    return hr;

invalid:
    free( buf );
    return WEB_E_INVALID_JSON_STRING;
}

static HRESULT parse_json_value( struct json_parser *json, IJsonValue **value );

static HRESULT parse_json_array( struct json_parser *json, IJsonValue **value )
{
    IJsonArray *array;
    IJsonValue *child;
    HRESULT hr;

    /* the opening bracket is already taken */
    if (FAILED(hr = IActivationFactory_ActivateInstance( json_array_factory, (IInspectable **)&array ))) return hr;

    json_skip_white( json );
    if (json->pos < json->end && *json->pos == ']')
    {
        json->pos++;
        goto done;
    }

    for (;;)
    {
        if (FAILED(hr = parse_json_value( json, &child ))) break;
        hr = json_array_push( array, child );
        IJsonValue_Release( child );
        if (FAILED(hr)) break;

        json_skip_white( json );
        if (json_take( json, L"," )) continue;
        if (json_take( json, L"]" )) goto done;
        hr = WEB_E_INVALID_JSON_STRING;
        break;
    }

    IJsonArray_Release( array );
    return hr;

done:
    hr = IJsonArray_QueryInterface( array, &IID_IJsonValue, (void **)value );
    IJsonArray_Release( array );
    return hr;
}

static HRESULT parse_json_object( struct json_parser *json, IJsonValue **value )
{
    IJsonObject *object;
    HRESULT hr;

    /* the opening brace is already taken */
    if (FAILED(hr = IActivationFactory_ActivateInstance( json_object_factory, (IInspectable **)&object ))) return hr;

    json_skip_white( json );
    if (json->pos < json->end && *json->pos == '}')
    {
        json->pos++;
        goto done;
    }

    for (;;)
    {
        IJsonValue *child;
        HSTRING name;

        json_skip_white( json );
        if (!json_take( json, L"\"" )) hr = WEB_E_INVALID_JSON_STRING;
        else if (SUCCEEDED(hr = parse_json_string( json, &name )))
        {
            json_skip_white( json );
            if (!json_take( json, L":" )) hr = WEB_E_INVALID_JSON_STRING;
            else if (SUCCEEDED(hr = parse_json_value( json, &child )))
            {
                hr = json_object_set( object, name, child );
                IJsonValue_Release( child );
            }
            WindowsDeleteString( name );
        }
        if (FAILED(hr)) break;

        json_skip_white( json );
        if (json_take( json, L"," )) continue;
        if (json_take( json, L"}" )) goto done;
        hr = WEB_E_INVALID_JSON_STRING;
        break;
    }

    IJsonObject_Release( object );
    return hr;

done:
    hr = IJsonObject_QueryInterface( object, &IID_IJsonValue, (void **)value );
    IJsonObject_Release( object );
    return hr;
}

static HRESULT parse_json_number( struct json_parser *json, struct json_value **value )
{
    const WCHAR *start = json->pos, *pos = json->pos;
    BOOL nonzero = FALSE;
    struct json_value *impl;
    char *text, point;
    double number;
    UINT32 i, len;
    HRESULT hr;

    if (pos < json->end && *pos == '-') pos++;
    if (pos >= json->end) return WEB_E_INVALID_JSON_NUMBER;

    if (*pos == '0') pos++;
    else if (*pos >= '1' && *pos <= '9')
    {
        nonzero = TRUE;
        while (pos < json->end && *pos >= '0' && *pos <= '9') pos++;
    }
    else return WEB_E_INVALID_JSON_NUMBER;

    if (pos < json->end && *pos == '.')
    {
        pos++;
        if (pos >= json->end || *pos < '0' || *pos > '9') return WEB_E_INVALID_JSON_NUMBER;
        while (pos < json->end && *pos >= '0' && *pos <= '9')
        {
            if (*pos != '0') nonzero = TRUE;
            pos++;
        }
    }

    if (pos < json->end && (*pos == 'e' || *pos == 'E'))
    {
        pos++;
        if (pos < json->end && (*pos == '+' || *pos == '-')) pos++;
        if (pos >= json->end || *pos < '0' || *pos > '9') return WEB_E_INVALID_JSON_NUMBER;
        while (pos < json->end && *pos >= '0' && *pos <= '9') pos++;
    }

    len = pos - start;
    if (!(text = malloc( len + 1 ))) return E_OUTOFMEMORY;
    point = *localeconv()->decimal_point;
    for (i = 0; i < len; i++) text[i] = start[i] == '.' ? point : (char)start[i];
    text[len] = 0;

    errno = 0;
    number = strtod( text, NULL );
    free( text );

    /* overflow, and underflow of a non-zero number to zero, are not numbers */
    if (!_finite( number ) || (number == 0 && nonzero)) return WEB_E_INVALID_JSON_NUMBER;

    if (FAILED(hr = json_value_create( JsonValueType_Number, &impl ))) return hr;
    impl->number_value = number;
    json->pos = pos;
    *value = impl;
    return S_OK;
}

static HRESULT parse_json_value( struct json_parser *json, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr;
    WCHAR chr;

    json_skip_white( json );
    if (json->pos >= json->end) return WEB_E_INVALID_JSON_STRING;
    chr = *json->pos;

    if (chr == '[' || chr == '{')
    {
        if (json->depth >= JSON_MAX_DEPTH) return WEB_E_INVALID_JSON_STRING;
        json->depth++;
        json->pos++;
        hr = chr == '[' ? parse_json_array( json, value ) : parse_json_object( json, value );
        json->depth--;
        return hr;
    }

    if (chr == '-' || (chr >= '0' && chr <= '9'))
    {
        if (FAILED(hr = parse_json_number( json, &impl ))) return hr;
        *value = &impl->IJsonValue_iface;
        return S_OK;
    }

    if (chr == '"')
    {
        HSTRING string;

        json->pos++;
        if (FAILED(hr = parse_json_string( json, &string ))) return hr;
        if (FAILED(hr = json_value_create( JsonValueType_String, &impl )))
        {
            WindowsDeleteString( string );
            return hr;
        }
        impl->string_value = string;
        *value = &impl->IJsonValue_iface;
        return S_OK;
    }

    if (json_take( json, L"null" ))
    {
        if (FAILED(hr = json_value_create( JsonValueType_Null, &impl ))) return hr;
    }
    else if (json_take( json, L"true" ))
    {
        if (FAILED(hr = json_value_create( JsonValueType_Boolean, &impl ))) return hr;
        impl->boolean_value = TRUE;
    }
    else if (json_take( json, L"false" ))
    {
        if (FAILED(hr = json_value_create( JsonValueType_Boolean, &impl ))) return hr;
        impl->boolean_value = FALSE;
    }
    else return WEB_E_INVALID_JSON_STRING;

    *value = &impl->IJsonValue_iface;
    return S_OK;
}

HRESULT json_parse( HSTRING string, IJsonValue **value )
{
    struct json_parser json;
    UINT32 len;
    HRESULT hr;

    json.pos = WindowsGetStringRawBuffer( string, &len );
    json.end = json.pos + len;
    json.depth = 0;

    if (FAILED(hr = parse_json_value( &json, value ))) return hr;

    json_skip_white( &json );
    if (json.pos != json.end)
    {
        IJsonValue_Release( *value );
        *value = NULL;
        return WEB_E_INVALID_JSON_STRING;
    }
    return S_OK;
}

static HRESULT WINAPI json_value_statics_Parse( IJsonValueStatics *iface, HSTRING input, IJsonValue **value )
{
    HRESULT hr;

    TRACE( "iface %p, input %s, value %p\n", iface, debugstr_hstring( input ), value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!input) return WEB_E_INVALID_JSON_STRING;

    if (SUCCEEDED(hr = json_parse( input, value )))
        TRACE( "created IJsonValue %p.\n", *value );

    return hr;
}

static HRESULT WINAPI json_value_statics_TryParse( IJsonValueStatics *iface, HSTRING input, IJsonValue **result, boolean *succeeded )
{
    HRESULT hr;

    TRACE( "iface %p, input %s, result %p, succeeded %p\n", iface, debugstr_hstring( input ), result, succeeded );

    if (!result || !succeeded) return E_POINTER;
    *result = NULL;
    *succeeded = FALSE;
    if (!input) return S_OK;

    hr = json_parse( input, result );
    if (SUCCEEDED(hr))
    {
        *succeeded = TRUE;
        return S_OK;
    }
    /* a malformed document is not an error here, running out of memory is */
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

static HRESULT WINAPI json_value_statics_CreateBooleanValue( IJsonValueStatics *iface, boolean input, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr;

    TRACE( "iface %p, input %d, value %p\n", iface, input, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = json_value_create( JsonValueType_Boolean, &impl ))) return hr;
    impl->boolean_value = input != FALSE;

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

static HRESULT WINAPI json_value_statics_CreateNumberValue( IJsonValueStatics *iface, DOUBLE input, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr;

    TRACE( "iface %p, input %f, value %p\n", iface, input, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = json_value_create( JsonValueType_Number, &impl ))) return hr;
    impl->number_value = input;

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

static HRESULT WINAPI json_value_statics_CreateStringValue( IJsonValueStatics *iface, HSTRING input, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr;

    TRACE( "iface %p, input %s, value %p\n", iface, debugstr_hstring( input ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = json_value_create( JsonValueType_String, &impl ))) return hr;
    if (FAILED(hr = WindowsDuplicateString( input, &impl->string_value )))
    {
        free( impl );
        return hr;
    }

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

DEFINE_IINSPECTABLE( json_value_statics2, IJsonValueStatics2, struct json_value_statics, IActivationFactory_iface )

static HRESULT WINAPI json_value_statics2_CreateNullValue( IJsonValueStatics2 *iface, IJsonValue **result )
{
    struct json_value *impl;
    HRESULT hr;

    TRACE( "iface %p, result %p\n", iface, result );

    if (!result) return E_POINTER;
    if (FAILED(hr = json_value_create( JsonValueType_Null, &impl ))) return hr;

    *result = &impl->IJsonValue_iface;
    return S_OK;
}

static const struct IJsonValueStatics2Vtbl json_value_statics2_vtbl =
{
    json_value_statics2_QueryInterface,
    json_value_statics2_AddRef,
    json_value_statics2_Release,
    /* IInspectable methods */
    json_value_statics2_GetIids,
    json_value_statics2_GetRuntimeClassName,
    json_value_statics2_GetTrustLevel,
    /* IJsonValueStatics2 methods */
    json_value_statics2_CreateNullValue,
};

static const struct IJsonValueStaticsVtbl json_value_statics_vtbl =
{
    json_value_statics_QueryInterface,
    json_value_statics_AddRef,
    json_value_statics_Release,
    /* IInspectable methods */
    json_value_statics_GetIids,
    json_value_statics_GetRuntimeClassName,
    json_value_statics_GetTrustLevel,
    /* IJsonValueStatics methods */
    json_value_statics_Parse,
    json_value_statics_TryParse,
    json_value_statics_CreateBooleanValue,
    json_value_statics_CreateNumberValue,
    json_value_statics_CreateStringValue,
};

static struct json_value_statics json_value_statics =
{
    {&factory_vtbl},
    {&json_value_statics_vtbl},
    {&json_value_statics2_vtbl},
    1,
};

IActivationFactory *json_value_factory = &json_value_statics.IActivationFactory_iface;

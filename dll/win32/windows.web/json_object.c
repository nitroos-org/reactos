/* WinRT Windows.Data.Json.JsonObject Implementation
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

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/*
 * The members are kept in a vector ordered by name (UTF-16 code unit order): lookups are binary searches and the
 * iteration and Stringify order is that order. A change of the member set bumps a counter; an iterator that sees a
 * different counter than the one it started with fails with E_CHANGED_STATE. Lookup and Remove of a missing name
 * fail with E_BOUNDS (the IMap contract), GetNamedValue of a missing name with WEB_E_JSON_VALUE_NOT_FOUND.
 */

struct member
{
    HSTRING name;
    IJsonValue *value;
};

struct json_object
{
    IJsonObject IJsonObject_iface;
    IJsonValue IJsonValue_iface;
    IJsonObjectWithDefaultValues IJsonObjectWithDefaultValues_iface;
    IMap_HSTRING_IJsonValue IMap_HSTRING_IJsonValue_iface;
    IIterable_IKeyValuePair_HSTRING_IJsonValue IIterable_IKeyValuePair_HSTRING_IJsonValue_iface;
    IStringable IStringable_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    struct member *members;
    UINT32 count;
    UINT32 capacity;
    UINT32 version;
};

static const struct IJsonObjectVtbl json_object_vtbl;

static inline struct json_object *impl_from_IJsonObject( IJsonObject *iface )
{
    return CONTAINING_RECORD( iface, struct json_object, IJsonObject_iface );
}

BOOL json_object_is_ours( IJsonObject *iface )
{
    return iface->lpVtbl == &json_object_vtbl;
}

static int compare_names( HSTRING a, HSTRING b )
{
    UINT32 len_a, len_b, i;
    const WCHAR *str_a = WindowsGetStringRawBuffer( a, &len_a );
    const WCHAR *str_b = WindowsGetStringRawBuffer( b, &len_b );

    for (i = 0; i < len_a && i < len_b; i++)
        if (str_a[i] != str_b[i]) return str_a[i] < str_b[i] ? -1 : 1;
    if (len_a == len_b) return 0;
    return len_a < len_b ? -1 : 1;
}

/* with the lock held; index is where the name is or would be inserted */
static BOOL find_member( struct json_object *impl, HSTRING name, UINT32 *index )
{
    UINT32 low = 0, high = impl->count;

    while (low < high)
    {
        UINT32 mid = low + (high - low) / 2;
        int cmp = compare_names( impl->members[mid].name, name );

        if (!cmp)
        {
            *index = mid;
            return TRUE;
        }
        if (cmp < 0) low = mid + 1;
        else high = mid;
    }
    *index = low;
    return FALSE;
}

static HRESULT WINAPI json_object_QueryInterface( IJsonObject *iface, REFIID iid, void **out )
{
    struct json_object *impl = impl_from_IJsonObject( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonObject ))
    {
        *out = &impl->IJsonObject_iface;
    }
    else if (IsEqualGUID( iid, &IID_IJsonValue ))
        *out = &impl->IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IJsonObjectWithDefaultValues ))
        *out = &impl->IJsonObjectWithDefaultValues_iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_IJsonValue ))
        *out = &impl->IMap_HSTRING_IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI json_object_AddRef( IJsonObject *iface )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_object_Release( IJsonObject *iface )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        UINT32 i;

        for (i = 0; i < impl->count; i++)
        {
            WindowsDeleteString( impl->members[i].name );
            IJsonValue_Release( impl->members[i].value );
        }
        free( impl->members );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_object_GetIids( IJsonObject *iface, ULONG *iid_count, IID **iids )
{
    IID list[6];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IJsonObject;
    list[1] = IID_IJsonValue;
    list[2] = IID_IJsonObjectWithDefaultValues;
    list[3] = IID_IMap_HSTRING_IJsonValue;
    list[4] = IID_IIterable_IKeyValuePair_HSTRING_IJsonValue;
    list[5] = IID_IStringable;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI json_object_GetRuntimeClassName( IJsonObject *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonObject, class_name );
}

static HRESULT WINAPI json_object_GetTrustLevel( IJsonObject *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

/* a reference to the value of a member, or NULL */
static IJsonValue *lookup_member( struct json_object *impl, HSTRING name )
{
    IJsonValue *value = NULL;
    UINT32 index;

    EnterCriticalSection( &impl->cs );
    if (find_member( impl, name, &index ))
    {
        value = impl->members[index].value;
        IJsonValue_AddRef( value );
    }
    LeaveCriticalSection( &impl->cs );
    return value;
}

static HRESULT WINAPI json_object_GetNamedValue( IJsonObject *iface, HSTRING name, IJsonValue **value )
{
    struct json_object *impl = impl_from_IJsonObject( iface );

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;

    if (!(*value = lookup_member( impl, name ))) return WEB_E_JSON_VALUE_NOT_FOUND;
    return S_OK;
}

HRESULT json_object_set( IJsonObject *iface, HSTRING name, IJsonValue *value )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    HSTRING copy = NULL;
    IJsonValue *old = NULL;
    UINT32 index;
    HRESULT hr;

    EnterCriticalSection( &impl->cs );

    if (find_member( impl, name, &index ))
    {
        old = impl->members[index].value;
        IJsonValue_AddRef( value );
        impl->members[index].value = value;
    }
    else if (FAILED(hr = WindowsDuplicateString( name, &copy ))) goto done;
    else
    {
        if (impl->count == impl->capacity)
        {
            UINT32 capacity = max( 8, impl->capacity * 2 );
            struct member *new;

            if (capacity < impl->capacity || !(new = realloc( impl->members, capacity * sizeof(*new) )))
            {
                WindowsDeleteString( copy );
                hr = E_OUTOFMEMORY;
                goto done;
            }
            impl->members = new;
            impl->capacity = capacity;
        }

        memmove( impl->members + index + 1, impl->members + index, (impl->count - index) * sizeof(*impl->members) );
        impl->members[index].name = copy;
        impl->members[index].value = value;
        IJsonValue_AddRef( value );
        impl->count++;
    }
    impl->version++;
    hr = old ? S_FALSE : S_OK;

done:
    LeaveCriticalSection( &impl->cs );
    if (old) IJsonValue_Release( old );
    return hr;
}

static HRESULT WINAPI json_object_SetNamedValue( IJsonObject *iface, HSTRING name, IJsonValue *value )
{
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    hr = json_object_set( iface, name, value );
    return SUCCEEDED(hr) ? S_OK : hr;
}

/* the member must exist and be of the given type, else the getter is not called */
static HRESULT get_typed_member( IJsonObject *iface, HSTRING name, JsonValueType type, IJsonValue **value )
{
    JsonValueType actual;
    HRESULT hr;

    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, value ))) return hr;
    if (SUCCEEDED(hr = IJsonValue_get_ValueType( *value, &actual )) && actual != type) hr = E_ILLEGAL_METHOD_CALL;
    if (FAILED(hr))
    {
        IJsonValue_Release( *value );
        *value = NULL;
    }
    return hr;
}

static HRESULT WINAPI json_object_GetNamedObject( IJsonObject *iface, HSTRING name, IJsonObject **value )
{
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = get_typed_member( iface, name, JsonValueType_Object, &member ))) return hr;

    hr = IJsonValue_GetObject( member, value );
    IJsonValue_Release( member );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedArray( IJsonObject *iface, HSTRING name, IJsonArray **value )
{
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = get_typed_member( iface, name, JsonValueType_Array, &member ))) return hr;

    hr = IJsonValue_GetArray( member, value );
    IJsonValue_Release( member );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedString( IJsonObject *iface, HSTRING name, HSTRING *value )
{
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = get_typed_member( iface, name, JsonValueType_String, &member ))) return hr;

    hr = IJsonValue_GetString( member, value );
    IJsonValue_Release( member );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedNumber( IJsonObject *iface, HSTRING name, DOUBLE *value )
{
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = get_typed_member( iface, name, JsonValueType_Number, &member ))) return hr;

    hr = IJsonValue_GetNumber( member, value );
    IJsonValue_Release( member );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedBoolean( IJsonObject *iface, HSTRING name, boolean *value )
{
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = get_typed_member( iface, name, JsonValueType_Boolean, &member ))) return hr;

    hr = IJsonValue_GetBoolean( member, value );
    IJsonValue_Release( member );
    return hr;
}

static const struct IJsonObjectVtbl json_object_vtbl =
{
    json_object_QueryInterface,
    json_object_AddRef,
    json_object_Release,
    /* IInspectable methods */
    json_object_GetIids,
    json_object_GetRuntimeClassName,
    json_object_GetTrustLevel,
    /* IJsonObject methods */
    json_object_GetNamedValue,
    json_object_SetNamedValue,
    json_object_GetNamedObject,
    json_object_GetNamedArray,
    json_object_GetNamedString,
    json_object_GetNamedNumber,
    json_object_GetNamedBoolean,
};

/* IJsonValue of the object */

DEFINE_IINSPECTABLE( json_object_value, IJsonValue, struct json_object, IJsonObject_iface )

static HRESULT WINAPI json_object_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    *value = JsonValueType_Object;
    return S_OK;
}

HRESULT json_object_stringify( IJsonObject *iface, struct strbuf *buf, UINT32 depth )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    UINT32 i;
    HRESULT hr;

    if (depth >= JSON_MAX_DEPTH) return HRESULT_FROM_WIN32( ERROR_STACK_OVERFLOW );
    if (FAILED(hr = strbuf_append_char( buf, '{' ))) return hr;

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++)
    {
        UINT32 len;
        const WCHAR *name = WindowsGetStringRawBuffer( impl->members[i].name, &len );

        if (i && FAILED(hr = strbuf_append_char( buf, ',' ))) break;
        if (FAILED(hr = json_append_string( buf, name, len ))) break;
        if (FAILED(hr = strbuf_append_char( buf, ':' ))) break;
        if (FAILED(hr = json_stringify_value( impl->members[i].value, buf, depth + 1 ))) break;
    }
    LeaveCriticalSection( &impl->cs );

    if (FAILED(hr)) return hr;
    return strbuf_append_char( buf, '}' );
}

static HRESULT WINAPI json_object_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    struct json_object *impl = impl_from_IJsonValue( iface );
    struct strbuf buf = {0};
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;

    if (SUCCEEDED(hr = json_object_stringify( &impl->IJsonObject_iface, &buf, 0 ))) hr = strbuf_to_hstring( &buf, value );
    strbuf_free( &buf );
    return hr;
}

static HRESULT WINAPI json_object_value_GetString( IJsonValue *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    struct json_object *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    IJsonObject_AddRef( &impl->IJsonObject_iface );
    *value = &impl->IJsonObject_iface;
    return S_OK;
}

static const struct IJsonValueVtbl json_object_value_vtbl =
{
    json_object_value_QueryInterface,
    json_object_value_AddRef,
    json_object_value_Release,
    /* IInspectable methods */
    json_object_value_GetIids,
    json_object_value_GetRuntimeClassName,
    json_object_value_GetTrustLevel,
    /* IJsonValue methods */
    json_object_value_get_ValueType,
    json_object_value_Stringify,
    json_object_value_GetString,
    json_object_value_GetNumber,
    json_object_value_GetBoolean,
    json_object_value_GetArray,
    json_object_value_GetObject,
};

/* IJsonObjectWithDefaultValues: a missing name gives the default, a member of another type is an error */

DEFINE_IINSPECTABLE( json_object_defaults, IJsonObjectWithDefaultValues, struct json_object, IJsonObject_iface )

/* S_OK: *member is a reference to the member; S_FALSE: no such member; else the member has another type */
static HRESULT get_member_or_default( struct json_object *impl, HSTRING name, JsonValueType type, IJsonValue **member )
{
    JsonValueType actual;
    HRESULT hr;

    if (!(*member = lookup_member( impl, name ))) return S_FALSE;
    if (type == (JsonValueType)-1) return S_OK;
    if (SUCCEEDED(hr = IJsonValue_get_ValueType( *member, &actual )) && actual != type) hr = E_ILLEGAL_METHOD_CALL;
    if (FAILED(hr))
    {
        IJsonValue_Release( *member );
        *member = NULL;
    }
    return hr;
}

static HRESULT WINAPI json_object_defaults_GetNamedValueOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                   IJsonValue *default_value, IJsonValue **value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, -1, value )) != S_FALSE) return hr;

    if ((*value = default_value)) IJsonValue_AddRef( default_value );
    return S_OK;
}

static HRESULT WINAPI json_object_defaults_GetNamedObjectOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                    IJsonObject *default_value, IJsonObject **value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, JsonValueType_Object, &member )) == S_OK)
    {
        hr = IJsonValue_GetObject( member, value );
        IJsonValue_Release( member );
        return hr;
    }
    if (FAILED(hr)) return hr;

    if ((*value = default_value)) IJsonObject_AddRef( default_value );
    return S_OK;
}

static HRESULT WINAPI json_object_defaults_GetNamedStringOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                    HSTRING default_value, HSTRING *value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %s, value %p.\n", iface, debugstr_hstring( name ),
           debugstr_hstring( default_value ), value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, JsonValueType_String, &member )) == S_OK)
    {
        hr = IJsonValue_GetString( member, value );
        IJsonValue_Release( member );
        return hr;
    }
    if (FAILED(hr)) return hr;

    return WindowsDuplicateString( default_value, value );
}

static HRESULT WINAPI json_object_defaults_GetNamedArrayOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                   IJsonArray *default_value, IJsonArray **value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, JsonValueType_Array, &member )) == S_OK)
    {
        hr = IJsonValue_GetArray( member, value );
        IJsonValue_Release( member );
        return hr;
    }
    if (FAILED(hr)) return hr;

    if ((*value = default_value)) IJsonArray_AddRef( default_value );
    return S_OK;
}

static HRESULT WINAPI json_object_defaults_GetNamedNumberOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                    DOUBLE default_value, DOUBLE *value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %f, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, JsonValueType_Number, &member )) == S_OK)
    {
        hr = IJsonValue_GetNumber( member, value );
        IJsonValue_Release( member );
        return hr;
    }
    if (FAILED(hr)) return hr;

    *value = default_value;
    return S_OK;
}

static HRESULT WINAPI json_object_defaults_GetNamedBooleanOrDefault( IJsonObjectWithDefaultValues *iface, HSTRING name,
                                                                     boolean default_value, boolean *value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    IJsonValue *member;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %d, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    if ((hr = get_member_or_default( impl, name, JsonValueType_Boolean, &member )) == S_OK)
    {
        hr = IJsonValue_GetBoolean( member, value );
        IJsonValue_Release( member );
        return hr;
    }
    if (FAILED(hr)) return hr;

    *value = default_value != FALSE;
    return S_OK;
}

static const struct IJsonObjectWithDefaultValuesVtbl json_object_defaults_vtbl =
{
    json_object_defaults_QueryInterface,
    json_object_defaults_AddRef,
    json_object_defaults_Release,
    /* IInspectable methods */
    json_object_defaults_GetIids,
    json_object_defaults_GetRuntimeClassName,
    json_object_defaults_GetTrustLevel,
    /* IJsonObjectWithDefaultValues methods */
    json_object_defaults_GetNamedValueOrDefault,
    json_object_defaults_GetNamedObjectOrDefault,
    json_object_defaults_GetNamedStringOrDefault,
    json_object_defaults_GetNamedArrayOrDefault,
    json_object_defaults_GetNamedNumberOrDefault,
    json_object_defaults_GetNamedBooleanOrDefault,
};

/* IStringable of the object */

DEFINE_IINSPECTABLE( json_object_stringable, IStringable, struct json_object, IJsonObject_iface )

static HRESULT WINAPI json_object_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct json_object *impl = impl_from_IStringable( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    return IJsonValue_Stringify( &impl->IJsonValue_iface, value );
}

static const struct IStringableVtbl json_object_stringable_vtbl =
{
    json_object_stringable_QueryInterface,
    json_object_stringable_AddRef,
    json_object_stringable_Release,
    /* IInspectable methods */
    json_object_stringable_GetIids,
    json_object_stringable_GetRuntimeClassName,
    json_object_stringable_GetTrustLevel,
    /* IStringable methods */
    json_object_stringable_ToString,
};

/* IKeyValuePair of a member */

struct key_value_pair
{
    IKeyValuePair_HSTRING_IJsonValue IKeyValuePair_HSTRING_IJsonValue_iface;
    LONG ref;
    HSTRING name;
    IJsonValue *value;
};

static inline struct key_value_pair *impl_from_IKeyValuePair_HSTRING_IJsonValue( IKeyValuePair_HSTRING_IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct key_value_pair, IKeyValuePair_HSTRING_IJsonValue_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_IJsonValue *iface, REFIID iid, void **out )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IKeyValuePair_HSTRING_IJsonValue ))
    {
        *out = &impl->IKeyValuePair_HSTRING_IJsonValue_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_IJsonValue *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_IJsonValue( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_IJsonValue *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        IJsonValue_Release( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI pair_GetIids( IKeyValuePair_HSTRING_IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list = IID_IKeyValuePair_HSTRING_IJsonValue;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return json_get_iids( &list, 1, iid_count, iids );
}

static HRESULT WINAPI pair_GetRuntimeClassName( IKeyValuePair_HSTRING_IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>", class_name );
}

static HRESULT WINAPI pair_GetTrustLevel( IKeyValuePair_HSTRING_IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_IJsonValue *iface, HSTRING *key )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, key %p.\n", iface, key );

    if (!key) return E_POINTER;
    return WindowsDuplicateString( impl->name, key );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_IJsonValue *iface, IJsonValue **value )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    IJsonValue_AddRef( impl->value );
    *value = impl->value;
    return S_OK;
}

static const IKeyValuePair_HSTRING_IJsonValueVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    /* IInspectable methods */
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    /* IKeyValuePair<HSTRING, IJsonValue *> methods */
    pair_get_Key,
    pair_get_Value,
};

/* a pair of the member at index, or NULL when the index is past the end */
static HRESULT create_pair( struct json_object *obj, UINT32 index, IKeyValuePair_HSTRING_IJsonValue **out )
{
    struct key_value_pair *pair;
    HRESULT hr = S_OK;

    if (!(pair = calloc( 1, sizeof(*pair) ))) return E_OUTOFMEMORY;
    pair->IKeyValuePair_HSTRING_IJsonValue_iface.lpVtbl = &pair_vtbl;
    pair->ref = 1;

    EnterCriticalSection( &obj->cs );
    if (index >= obj->count) hr = E_BOUNDS;
    else if (SUCCEEDED(hr = WindowsDuplicateString( obj->members[index].name, &pair->name )))
    {
        pair->value = obj->members[index].value;
        IJsonValue_AddRef( pair->value );
    }
    LeaveCriticalSection( &obj->cs );

    if (FAILED(hr))
    {
        free( pair );
        return hr;
    }
    *out = &pair->IKeyValuePair_HSTRING_IJsonValue_iface;
    return S_OK;
}

/* IIterator over the members */

struct member_iterator
{
    IIterator_IKeyValuePair_HSTRING_IJsonValue IIterator_IKeyValuePair_HSTRING_IJsonValue_iface;
    LONG ref;
    struct json_object *obj;
    UINT32 index;
    UINT32 version;
};

static inline struct member_iterator *impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct member_iterator, IIterator_IKeyValuePair_HSTRING_IJsonValue_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, REFIID iid, void **out )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_HSTRING_IJsonValue ))
    {
        *out = &impl->IIterator_IKeyValuePair_HSTRING_IJsonValue_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IJsonObject_Release( &impl->obj->IJsonObject_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list = IID_IIterator_IKeyValuePair_HSTRING_IJsonValue;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return json_get_iids( &list, 1, iid_count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>>", class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

/* with the lock held: the iterator is valid only for the set of members it started on */
static HRESULT iterator_check( struct member_iterator *impl )
{
    return impl->version == impl->obj->version ? S_OK : E_CHANGED_STATE;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, IKeyValuePair_HSTRING_IJsonValue **value )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;

    EnterCriticalSection( &impl->obj->cs );
    hr = iterator_check( impl );
    LeaveCriticalSection( &impl->obj->cs );
    if (FAILED(hr)) return hr;

    return create_pair( impl->obj, impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, boolean *value )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->obj->cs );
    if (SUCCEEDED(hr = iterator_check( impl ))) *value = impl->index < impl->obj->count;
    LeaveCriticalSection( &impl->obj->cs );
    return hr;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, boolean *value )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->obj->cs );
    if (SUCCEEDED(hr = iterator_check( impl )))
    {
        if (impl->index < impl->obj->count) impl->index++;
        *value = impl->index < impl->obj->count;
    }
    LeaveCriticalSection( &impl->obj->cs );
    return hr;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, UINT32 items_size,
                                        IKeyValuePair_HSTRING_IJsonValue **items, UINT32 *value )
{
    struct member_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IJsonValue( iface );
    UINT32 count = 0;
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, value %p.\n", iface, items_size, items, value );

    if (!value) return E_POINTER;
    *value = 0;
    if (items_size && !items) return E_POINTER;

    EnterCriticalSection( &impl->obj->cs );
    hr = iterator_check( impl );
    LeaveCriticalSection( &impl->obj->cs );
    if (FAILED(hr)) return hr;

    while (count < items_size && SUCCEEDED(hr = create_pair( impl->obj, impl->index, &items[count] )))
    {
        impl->index++;
        count++;
    }
    if (hr == E_BOUNDS) hr = S_OK;
    if (FAILED(hr))
    {
        while (count)
        {
            count--;
            IKeyValuePair_HSTRING_IJsonValue_Release( items[count] );
        }
        return hr;
    }

    *value = count;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_IJsonValueVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<IKeyValuePair<HSTRING, IJsonValue *> *> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static HRESULT create_iterator( struct json_object *obj, IIterator_IKeyValuePair_HSTRING_IJsonValue **out )
{
    struct member_iterator *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IIterator_IKeyValuePair_HSTRING_IJsonValue_iface.lpVtbl = &iterator_vtbl;
    impl->ref = 1;
    impl->obj = obj;
    IJsonObject_AddRef( &obj->IJsonObject_iface );

    EnterCriticalSection( &obj->cs );
    impl->version = obj->version;
    LeaveCriticalSection( &obj->cs );

    *out = &impl->IIterator_IKeyValuePair_HSTRING_IJsonValue_iface;
    return S_OK;
}

/* IIterable of the object */

DEFINE_IINSPECTABLE( json_object_iterable, IIterable_IKeyValuePair_HSTRING_IJsonValue, struct json_object, IJsonObject_iface )

static HRESULT WINAPI json_object_iterable_First( IIterable_IKeyValuePair_HSTRING_IJsonValue *iface,
                                                  IIterator_IKeyValuePair_HSTRING_IJsonValue **value )
{
    struct json_object *impl = impl_from_IIterable_IKeyValuePair_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return create_iterator( impl, value );
}

static const IIterable_IKeyValuePair_HSTRING_IJsonValueVtbl json_object_iterable_vtbl =
{
    json_object_iterable_QueryInterface,
    json_object_iterable_AddRef,
    json_object_iterable_Release,
    /* IInspectable methods */
    json_object_iterable_GetIids,
    json_object_iterable_GetRuntimeClassName,
    json_object_iterable_GetTrustLevel,
    /* IIterable<IKeyValuePair<HSTRING, IJsonValue *> *> methods */
    json_object_iterable_First,
};

/* IMapView: a read-only window on the same members */

struct map_view
{
    IMapView_HSTRING_IJsonValue IMapView_HSTRING_IJsonValue_iface;
    IIterable_IKeyValuePair_HSTRING_IJsonValue IIterable_IKeyValuePair_HSTRING_IJsonValue_iface;
    LONG ref;
    struct json_object *obj;
};

static inline struct map_view *impl_from_IMapView_HSTRING_IJsonValue( IMapView_HSTRING_IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct map_view, IMapView_HSTRING_IJsonValue_iface );
}

static HRESULT WINAPI map_view_QueryInterface( IMapView_HSTRING_IJsonValue *iface, REFIID iid, void **out )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMapView_HSTRING_IJsonValue ))
        *out = &impl->IMapView_HSTRING_IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_IJsonValue_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI map_view_AddRef( IMapView_HSTRING_IJsonValue *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI map_view_Release( IMapView_HSTRING_IJsonValue *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IJsonObject_Release( &impl->obj->IJsonObject_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI map_view_GetIids( IMapView_HSTRING_IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IMapView_HSTRING_IJsonValue;
    list[1] = IID_IIterable_IKeyValuePair_HSTRING_IJsonValue;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI map_view_GetRuntimeClassName( IMapView_HSTRING_IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Foundation.Collections.IMapView`2<String, Windows.Data.Json.IJsonValue>", class_name );
}

static HRESULT WINAPI map_view_GetTrustLevel( IMapView_HSTRING_IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT map_lookup( struct json_object *obj, HSTRING key, IJsonValue **value )
{
    if (!value) return E_POINTER;
    if (!(*value = lookup_member( obj, key ))) return E_BOUNDS;
    return S_OK;
}

static HRESULT map_get_size( struct json_object *obj, UINT32 *size )
{
    if (!size) return E_POINTER;
    EnterCriticalSection( &obj->cs );
    *size = obj->count;
    LeaveCriticalSection( &obj->cs );
    return S_OK;
}

static HRESULT map_has_key( struct json_object *obj, HSTRING key, boolean *found )
{
    UINT32 index;

    if (!found) return E_POINTER;
    EnterCriticalSection( &obj->cs );
    *found = find_member( obj, key, &index );
    LeaveCriticalSection( &obj->cs );
    return S_OK;
}

static HRESULT WINAPI map_view_Lookup( IMapView_HSTRING_IJsonValue *iface, HSTRING key, IJsonValue **value )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_hstring( key ), value );

    return map_lookup( impl->obj, key, value );
}

static HRESULT WINAPI map_view_get_Size( IMapView_HSTRING_IJsonValue *iface, UINT32 *size )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, size %p.\n", iface, size );

    return map_get_size( impl->obj, size );
}

static HRESULT WINAPI map_view_HasKey( IMapView_HSTRING_IJsonValue *iface, HSTRING key, boolean *found )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, key %s, found %p.\n", iface, debugstr_hstring( key ), found );

    return map_has_key( impl->obj, key, found );
}

static HRESULT WINAPI map_view_Split( IMapView_HSTRING_IJsonValue *iface, IMapView_HSTRING_IJsonValue **first,
                                      IMapView_HSTRING_IJsonValue **second )
{
    TRACE( "iface %p, first %p, second %p.\n", iface, first, second );

    if (!first || !second) return E_POINTER;
    /* the view is not splittable */
    *first = NULL;
    *second = NULL;
    return S_OK;
}

static const IMapView_HSTRING_IJsonValueVtbl map_view_vtbl =
{
    map_view_QueryInterface,
    map_view_AddRef,
    map_view_Release,
    /* IInspectable methods */
    map_view_GetIids,
    map_view_GetRuntimeClassName,
    map_view_GetTrustLevel,
    /* IMapView<HSTRING, IJsonValue *> methods */
    map_view_Lookup,
    map_view_get_Size,
    map_view_HasKey,
    map_view_Split,
};

DEFINE_IINSPECTABLE_( map_view_iterable, IIterable_IKeyValuePair_HSTRING_IJsonValue, struct map_view, map_view_from_iterable,
                      IIterable_IKeyValuePair_HSTRING_IJsonValue_iface, &impl->IMapView_HSTRING_IJsonValue_iface )

static HRESULT WINAPI map_view_iterable_First( IIterable_IKeyValuePair_HSTRING_IJsonValue *iface,
                                               IIterator_IKeyValuePair_HSTRING_IJsonValue **value )
{
    struct map_view *impl = map_view_from_iterable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return create_iterator( impl->obj, value );
}

static const IIterable_IKeyValuePair_HSTRING_IJsonValueVtbl map_view_iterable_vtbl =
{
    map_view_iterable_QueryInterface,
    map_view_iterable_AddRef,
    map_view_iterable_Release,
    /* IInspectable methods */
    map_view_iterable_GetIids,
    map_view_iterable_GetRuntimeClassName,
    map_view_iterable_GetTrustLevel,
    /* IIterable<IKeyValuePair<HSTRING, IJsonValue *> *> methods */
    map_view_iterable_First,
};

/* IMap of the object */

DEFINE_IINSPECTABLE( json_object_map, IMap_HSTRING_IJsonValue, struct json_object, IJsonObject_iface )

static HRESULT WINAPI json_object_map_Lookup( IMap_HSTRING_IJsonValue *iface, HSTRING key, IJsonValue **value )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_hstring( key ), value );

    return map_lookup( impl, key, value );
}

static HRESULT WINAPI json_object_map_get_Size( IMap_HSTRING_IJsonValue *iface, UINT32 *size )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, size %p.\n", iface, size );

    return map_get_size( impl, size );
}

static HRESULT WINAPI json_object_map_HasKey( IMap_HSTRING_IJsonValue *iface, HSTRING key, boolean *found )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );

    TRACE( "iface %p, key %s, found %p.\n", iface, debugstr_hstring( key ), found );

    return map_has_key( impl, key, found );
}

static HRESULT WINAPI json_object_map_GetView( IMap_HSTRING_IJsonValue *iface, IMapView_HSTRING_IJsonValue **view )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );
    struct map_view *object;

    TRACE( "iface %p, view %p.\n", iface, view );

    if (!view) return E_POINTER;
    if (!(object = calloc( 1, sizeof(*object) ))) return E_OUTOFMEMORY;

    object->IMapView_HSTRING_IJsonValue_iface.lpVtbl = &map_view_vtbl;
    object->IIterable_IKeyValuePair_HSTRING_IJsonValue_iface.lpVtbl = &map_view_iterable_vtbl;
    object->ref = 1;
    object->obj = impl;
    IJsonObject_AddRef( &impl->IJsonObject_iface );

    *view = &object->IMapView_HSTRING_IJsonValue_iface;
    return S_OK;
}

static HRESULT WINAPI json_object_map_Insert( IMap_HSTRING_IJsonValue *iface, HSTRING key, IJsonValue *value, boolean *replaced )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );
    HRESULT hr;

    TRACE( "iface %p, key %s, value %p, replaced %p.\n", iface, debugstr_hstring( key ), value, replaced );

    if (!value || !replaced) return E_POINTER;

    /* S_FALSE: the name was there and its value is replaced */
    if (FAILED(hr = json_object_set( &impl->IJsonObject_iface, key, value ))) return hr;
    *replaced = hr == S_FALSE;
    return S_OK;
}

static HRESULT WINAPI json_object_map_Remove( IMap_HSTRING_IJsonValue *iface, HSTRING key )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );
    struct member removed;
    UINT32 index;

    TRACE( "iface %p, key %s.\n", iface, debugstr_hstring( key ) );

    EnterCriticalSection( &impl->cs );
    if (!find_member( impl, key, &index ))
    {
        LeaveCriticalSection( &impl->cs );
        return E_BOUNDS;
    }
    removed = impl->members[index];
    memmove( impl->members + index, impl->members + index + 1, (impl->count - index - 1) * sizeof(*impl->members) );
    impl->count--;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    WindowsDeleteString( removed.name );
    IJsonValue_Release( removed.value );
    return S_OK;
}

static HRESULT WINAPI json_object_map_Clear( IMap_HSTRING_IJsonValue *iface )
{
    struct json_object *impl = impl_from_IMap_HSTRING_IJsonValue( iface );
    struct member *old;
    UINT32 i, count;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    old = impl->members;
    count = impl->count;
    impl->members = NULL;
    impl->count = impl->capacity = 0;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    for (i = 0; i < count; i++)
    {
        WindowsDeleteString( old[i].name );
        IJsonValue_Release( old[i].value );
    }
    free( old );
    return S_OK;
}

static const IMap_HSTRING_IJsonValueVtbl json_object_map_vtbl =
{
    json_object_map_QueryInterface,
    json_object_map_AddRef,
    json_object_map_Release,
    /* IInspectable methods */
    json_object_map_GetIids,
    json_object_map_GetRuntimeClassName,
    json_object_map_GetTrustLevel,
    /* IMap<HSTRING, IJsonValue *> methods */
    json_object_map_Lookup,
    json_object_map_get_Size,
    json_object_map_HasKey,
    json_object_map_GetView,
    json_object_map_Insert,
    json_object_map_Remove,
    json_object_map_Clear,
};

/* activation */

struct json_object_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonObjectStatics IJsonObjectStatics_iface;
    LONG ref;
};

static inline struct json_object_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_object_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );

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

    if (IsEqualGUID( iid, &IID_IJsonObjectStatics ))
    {
        *out = &impl->IJsonObjectStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IActivationFactory;
    list[1] = IID_IJsonObjectStatics;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonObject, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct json_object *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonObject_iface.lpVtbl = &json_object_vtbl;
    impl->IJsonValue_iface.lpVtbl = &json_object_value_vtbl;
    impl->IJsonObjectWithDefaultValues_iface.lpVtbl = &json_object_defaults_vtbl;
    impl->IMap_HSTRING_IJsonValue_iface.lpVtbl = &json_object_map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IJsonValue_iface.lpVtbl = &json_object_iterable_vtbl;
    impl->IStringable_iface.lpVtbl = &json_object_stringable_vtbl;
    impl->ref = 1;
    InitializeCriticalSection( &impl->cs );

    *instance = (IInspectable *)&impl->IJsonObject_iface;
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

DEFINE_IINSPECTABLE( json_object_statics, IJsonObjectStatics, struct json_object_statics, IActivationFactory_iface )

/* the text must be a JSON object, any other document is not a JsonObject */
static HRESULT parse_object( HSTRING input, IJsonObject **result )
{
    JsonValueType type;
    IJsonValue *value;
    HRESULT hr;

    if (FAILED(hr = json_parse( input, &value ))) return hr;
    if (SUCCEEDED(hr = IJsonValue_get_ValueType( value, &type )))
        hr = type == JsonValueType_Object ? IJsonValue_GetObject( value, result ) : WEB_E_INVALID_JSON_STRING;
    IJsonValue_Release( value );
    return hr;
}

static HRESULT WINAPI json_object_statics_Parse( IJsonObjectStatics *iface, HSTRING input, IJsonObject **result )
{
    TRACE( "iface %p, input %s, result %p.\n", iface, debugstr_hstring( input ), result );

    if (!result) return E_POINTER;
    *result = NULL;
    if (!input) return WEB_E_INVALID_JSON_STRING;
    return parse_object( input, result );
}

static HRESULT WINAPI json_object_statics_TryParse( IJsonObjectStatics *iface, HSTRING input, IJsonObject **result,
                                                    boolean *succeeded )
{
    HRESULT hr;

    TRACE( "iface %p, input %s, result %p, succeeded %p.\n", iface, debugstr_hstring( input ), result, succeeded );

    if (!result || !succeeded) return E_POINTER;
    *result = NULL;
    *succeeded = FALSE;
    if (!input) return S_OK;

    hr = parse_object( input, result );
    if (SUCCEEDED(hr))
    {
        *succeeded = TRUE;
        return S_OK;
    }
    /* a malformed document is not an error here, running out of memory is */
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

static const struct IJsonObjectStaticsVtbl json_object_statics_vtbl =
{
    json_object_statics_QueryInterface,
    json_object_statics_AddRef,
    json_object_statics_Release,
    /* IInspectable methods */
    json_object_statics_GetIids,
    json_object_statics_GetRuntimeClassName,
    json_object_statics_GetTrustLevel,
    /* IJsonObjectStatics methods */
    json_object_statics_Parse,
    json_object_statics_TryParse,
};

static struct json_object_statics json_object_statics =
{
    {&factory_vtbl},
    {&json_object_statics_vtbl},
    1,
};

IActivationFactory *json_object_factory = &json_object_statics.IActivationFactory_iface;

/* WinRT Windows.Data.Json.JsonArray Implementation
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
 * An index past the end fails with E_BOUNDS (InsertAt accepts the index of the end); IndexOf compares by object
 * identity; a change of the element list bumps a counter and an iterator that sees another counter than the one it
 * started with fails with E_CHANGED_STATE; a view and an iterator keep the array alive and see its later changes.
 */

struct json_array
{
    IJsonArray IJsonArray_iface;
    IJsonValue IJsonValue_iface;
    IVector_IJsonValue IVector_IJsonValue_iface;
    IIterable_IJsonValue IIterable_IJsonValue_iface;
    IStringable IStringable_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IJsonValue **elements;
    UINT32 count;
    UINT32 capacity;
    UINT32 version;
};

static const struct IJsonArrayVtbl json_array_vtbl;

static inline struct json_array *impl_from_IJsonArray( IJsonArray *iface )
{
    return CONTAINING_RECORD( iface, struct json_array, IJsonArray_iface );
}

BOOL json_array_is_ours( IJsonArray *iface )
{
    return iface->lpVtbl == &json_array_vtbl;
}

/* with the lock held; makes room for one more element */
static HRESULT reserve_element( struct json_array *impl )
{
    IJsonValue **new;
    UINT32 capacity;

    if (impl->count < impl->capacity) return S_OK;

    capacity = max( 8, impl->capacity * 2 );
    if (capacity < impl->capacity || !(new = realloc( impl->elements, capacity * sizeof(*new) ))) return E_OUTOFMEMORY;
    impl->elements = new;
    impl->capacity = capacity;
    return S_OK;
}

HRESULT json_array_push( IJsonArray *iface, IJsonValue *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (SUCCEEDED(hr = reserve_element( impl )))
    {
        impl->elements[impl->count++] = value;
        IJsonValue_AddRef( value );
        impl->version++;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI json_array_QueryInterface( IJsonArray *iface, REFIID iid, void **out )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonArray ))
    {
        *out = &impl->IJsonArray_iface;
    }
    else if (IsEqualGUID( iid, &IID_IJsonValue ))
        *out = &impl->IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IVector_IJsonValue ))
        *out = &impl->IVector_IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IJsonValue ))
        *out = &impl->IIterable_IJsonValue_iface;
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

static ULONG WINAPI json_array_AddRef( IJsonArray *iface )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_array_Release( IJsonArray *iface )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        UINT32 i;

        for (i = 0; i < impl->count; i++) IJsonValue_Release( impl->elements[i] );
        free( impl->elements );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_array_GetIids( IJsonArray *iface, ULONG *iid_count, IID **iids )
{
    IID list[5];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IJsonArray;
    list[1] = IID_IJsonValue;
    list[2] = IID_IVector_IJsonValue;
    list[3] = IID_IIterable_IJsonValue;
    list[4] = IID_IStringable;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI json_array_GetRuntimeClassName( IJsonArray *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonArray, class_name );
}

static HRESULT WINAPI json_array_GetTrustLevel( IJsonArray *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

/* a reference to the element at index, or NULL */
static IJsonValue *element_at( struct json_array *impl, UINT32 index )
{
    IJsonValue *value = NULL;

    EnterCriticalSection( &impl->cs );
    if (index < impl->count)
    {
        value = impl->elements[index];
        IJsonValue_AddRef( value );
    }
    LeaveCriticalSection( &impl->cs );
    return value;
}

static HRESULT WINAPI json_array_GetObjectAt( IJsonArray *iface, UINT32 index, IJsonObject **value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    IJsonValue *element;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (!(element = element_at( impl, index ))) return E_BOUNDS;

    hr = IJsonValue_GetObject( element, value );
    IJsonValue_Release( element );
    return hr;
}

static HRESULT WINAPI json_array_GetArrayAt( IJsonArray *iface, UINT32 index, IJsonArray **value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    IJsonValue *element;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (!(element = element_at( impl, index ))) return E_BOUNDS;

    hr = IJsonValue_GetArray( element, value );
    IJsonValue_Release( element );
    return hr;
}

static HRESULT WINAPI json_array_GetStringAt( IJsonArray *iface, UINT32 index, HSTRING *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    IJsonValue *element;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (!(element = element_at( impl, index ))) return E_BOUNDS;

    hr = IJsonValue_GetString( element, value );
    IJsonValue_Release( element );
    return hr;
}

static HRESULT WINAPI json_array_GetNumberAt( IJsonArray *iface, UINT32 index, DOUBLE *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    IJsonValue *element;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (!(element = element_at( impl, index ))) return E_BOUNDS;

    hr = IJsonValue_GetNumber( element, value );
    IJsonValue_Release( element );
    return hr;
}

static HRESULT WINAPI json_array_GetBooleanAt( IJsonArray *iface, UINT32 index, boolean *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    IJsonValue *element;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (!(element = element_at( impl, index ))) return E_BOUNDS;

    hr = IJsonValue_GetBoolean( element, value );
    IJsonValue_Release( element );
    return hr;
}

static const struct IJsonArrayVtbl json_array_vtbl =
{
    json_array_QueryInterface,
    json_array_AddRef,
    json_array_Release,
    /* IInspectable methods */
    json_array_GetIids,
    json_array_GetRuntimeClassName,
    json_array_GetTrustLevel,
    /* IJsonArray methods */
    json_array_GetObjectAt,
    json_array_GetArrayAt,
    json_array_GetStringAt,
    json_array_GetNumberAt,
    json_array_GetBooleanAt,
};

/* IJsonValue of the array */

DEFINE_IINSPECTABLE( json_array_value, IJsonValue, struct json_array, IJsonArray_iface )

static HRESULT WINAPI json_array_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    *value = JsonValueType_Array;
    return S_OK;
}

HRESULT json_array_stringify( IJsonArray *iface, struct strbuf *buf, UINT32 depth )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    UINT32 i;
    HRESULT hr;

    if (depth >= JSON_MAX_DEPTH) return HRESULT_FROM_WIN32( ERROR_STACK_OVERFLOW );
    if (FAILED(hr = strbuf_append_char( buf, '[' ))) return hr;

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++)
    {
        if (i && FAILED(hr = strbuf_append_char( buf, ',' ))) break;
        if (FAILED(hr = json_stringify_value( impl->elements[i], buf, depth + 1 ))) break;
    }
    LeaveCriticalSection( &impl->cs );

    if (FAILED(hr)) return hr;
    return strbuf_append_char( buf, ']' );
}

static HRESULT WINAPI json_array_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    struct json_array *impl = impl_from_IJsonValue( iface );
    struct strbuf buf = {0};
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;

    if (SUCCEEDED(hr = json_array_stringify( &impl->IJsonArray_iface, &buf, 0 ))) hr = strbuf_to_hstring( &buf, value );
    strbuf_free( &buf );
    return hr;
}

static HRESULT WINAPI json_array_value_GetString( IJsonValue *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    struct json_array *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    IJsonArray_AddRef( &impl->IJsonArray_iface );
    *value = &impl->IJsonArray_iface;
    return S_OK;
}

static HRESULT WINAPI json_array_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static const struct IJsonValueVtbl json_array_value_vtbl =
{
    json_array_value_QueryInterface,
    json_array_value_AddRef,
    json_array_value_Release,
    /* IInspectable methods */
    json_array_value_GetIids,
    json_array_value_GetRuntimeClassName,
    json_array_value_GetTrustLevel,
    /* IJsonValue methods */
    json_array_value_get_ValueType,
    json_array_value_Stringify,
    json_array_value_GetString,
    json_array_value_GetNumber,
    json_array_value_GetBoolean,
    json_array_value_GetArray,
    json_array_value_GetObject,
};

/* IStringable of the array */

DEFINE_IINSPECTABLE( json_array_stringable, IStringable, struct json_array, IJsonArray_iface )

static HRESULT WINAPI json_array_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct json_array *impl = impl_from_IStringable( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    return IJsonValue_Stringify( &impl->IJsonValue_iface, value );
}

static const struct IStringableVtbl json_array_stringable_vtbl =
{
    json_array_stringable_QueryInterface,
    json_array_stringable_AddRef,
    json_array_stringable_Release,
    /* IInspectable methods */
    json_array_stringable_GetIids,
    json_array_stringable_GetRuntimeClassName,
    json_array_stringable_GetTrustLevel,
    /* IStringable methods */
    json_array_stringable_ToString,
};

/* shared by the vector and its view */

static BOOL same_object( IJsonValue *a, IJsonValue *b )
{
    IUnknown *unk_a, *unk_b;
    BOOL same = FALSE;

    if (a == b) return TRUE;
    if (FAILED(IJsonValue_QueryInterface( a, &IID_IUnknown, (void **)&unk_a ))) return FALSE;
    if (SUCCEEDED(IJsonValue_QueryInterface( b, &IID_IUnknown, (void **)&unk_b )))
    {
        same = unk_a == unk_b;
        IUnknown_Release( unk_b );
    }
    IUnknown_Release( unk_a );
    return same;
}

static HRESULT array_get_at( struct json_array *impl, UINT32 index, IJsonValue **value )
{
    if (!value) return E_POINTER;
    if (!(*value = element_at( impl, index ))) return E_BOUNDS;
    return S_OK;
}

static HRESULT array_get_size( struct json_array *impl, UINT32 *size )
{
    if (!size) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *size = impl->count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT array_index_of( struct json_array *impl, IJsonValue *element, UINT32 *index, boolean *found )
{
    UINT32 i;

    if (!element || !index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++)
    {
        IJsonValue *candidate = impl->elements[i];

        IJsonValue_AddRef( candidate );
        LeaveCriticalSection( &impl->cs );
        *found = same_object( candidate, element );
        IJsonValue_Release( candidate );
        EnterCriticalSection( &impl->cs );
        if (*found)
        {
            *index = i;
            break;
        }
    }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT array_get_many( struct json_array *impl, UINT32 start, UINT32 items_size, IJsonValue **items, UINT32 *value )
{
    UINT32 i, count = 0;
    HRESULT hr = S_OK;

    if (!value) return E_POINTER;
    *value = 0;
    if (items_size && !items) return E_POINTER;

    EnterCriticalSection( &impl->cs );
    if (start > impl->count) hr = E_BOUNDS;
    else
    {
        count = min( items_size, impl->count - start );
        for (i = 0; i < count; i++)
        {
            items[i] = impl->elements[start + i];
            IJsonValue_AddRef( items[i] );
        }
    }
    LeaveCriticalSection( &impl->cs );

    if (SUCCEEDED(hr)) *value = count;
    return hr;
}

/* IIterator over the elements */

struct element_iterator
{
    IIterator_IJsonValue IIterator_IJsonValue_iface;
    LONG ref;
    struct json_array *array;
    UINT32 index;
    UINT32 version;
};

static inline struct element_iterator *impl_from_IIterator_IJsonValue( IIterator_IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct element_iterator, IIterator_IJsonValue_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IJsonValue *iface, REFIID iid, void **out )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_IJsonValue ))
    {
        *out = &impl->IIterator_IJsonValue_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IJsonValue *iface )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IJsonValue *iface )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IJsonArray_Release( &impl->array->IJsonArray_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list = IID_IIterator_IJsonValue;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return json_get_iids( &list, 1, iid_count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Json.IJsonValue>", class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI iterator_get_Current( IIterator_IJsonValue *iface, IJsonValue **value )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;

    EnterCriticalSection( &impl->array->cs );
    if (impl->version != impl->array->version) hr = E_CHANGED_STATE;
    else if (impl->index >= impl->array->count) hr = E_BOUNDS;
    else
    {
        *value = impl->array->elements[impl->index];
        IJsonValue_AddRef( *value );
    }
    LeaveCriticalSection( &impl->array->cs );
    return hr;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IJsonValue *iface, boolean *value )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->array->cs );
    if (impl->version != impl->array->version) hr = E_CHANGED_STATE;
    else *value = impl->index < impl->array->count;
    LeaveCriticalSection( &impl->array->cs );
    return hr;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IJsonValue *iface, boolean *value )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->array->cs );
    if (impl->version != impl->array->version) hr = E_CHANGED_STATE;
    else
    {
        if (impl->index < impl->array->count) impl->index++;
        *value = impl->index < impl->array->count;
    }
    LeaveCriticalSection( &impl->array->cs );
    return hr;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IJsonValue *iface, UINT32 items_size, IJsonValue **items, UINT32 *value )
{
    struct element_iterator *impl = impl_from_IIterator_IJsonValue( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, items_size %u, items %p, value %p.\n", iface, items_size, items, value );

    if (!value) return E_POINTER;
    *value = 0;
    if (items_size && !items) return E_POINTER;

    EnterCriticalSection( &impl->array->cs );
    if (impl->version != impl->array->version) hr = E_CHANGED_STATE;
    else
    {
        UINT32 i, count = 0;

        if (impl->index < impl->array->count) count = min( items_size, impl->array->count - impl->index );
        for (i = 0; i < count; i++)
        {
            items[i] = impl->array->elements[impl->index + i];
            IJsonValue_AddRef( items[i] );
        }
        impl->index += count;
        *value = count;
    }
    LeaveCriticalSection( &impl->array->cs );
    return hr;
}

static const IIterator_IJsonValueVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<IJsonValue *> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static HRESULT create_iterator( struct json_array *array, IIterator_IJsonValue **out )
{
    struct element_iterator *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IIterator_IJsonValue_iface.lpVtbl = &iterator_vtbl;
    impl->ref = 1;
    impl->array = array;
    IJsonArray_AddRef( &array->IJsonArray_iface );

    EnterCriticalSection( &array->cs );
    impl->version = array->version;
    LeaveCriticalSection( &array->cs );

    *out = &impl->IIterator_IJsonValue_iface;
    return S_OK;
}

/* IIterable of the array */

DEFINE_IINSPECTABLE( json_array_iterable, IIterable_IJsonValue, struct json_array, IJsonArray_iface )

static HRESULT WINAPI json_array_iterable_First( IIterable_IJsonValue *iface, IIterator_IJsonValue **value )
{
    struct json_array *impl = impl_from_IIterable_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return create_iterator( impl, value );
}

static const IIterable_IJsonValueVtbl json_array_iterable_vtbl =
{
    json_array_iterable_QueryInterface,
    json_array_iterable_AddRef,
    json_array_iterable_Release,
    /* IInspectable methods */
    json_array_iterable_GetIids,
    json_array_iterable_GetRuntimeClassName,
    json_array_iterable_GetTrustLevel,
    /* IIterable<IJsonValue *> methods */
    json_array_iterable_First,
};

/* IVectorView: a read-only window on the same elements */

struct vector_view
{
    IVectorView_IJsonValue IVectorView_IJsonValue_iface;
    IIterable_IJsonValue IIterable_IJsonValue_iface;
    LONG ref;
    struct json_array *array;
};

static inline struct vector_view *impl_from_IVectorView_IJsonValue( IVectorView_IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct vector_view, IVectorView_IJsonValue_iface );
}

static HRESULT WINAPI vector_view_QueryInterface( IVectorView_IJsonValue *iface, REFIID iid, void **out )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorView_IJsonValue ))
        *out = &impl->IVectorView_IJsonValue_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IJsonValue ))
        *out = &impl->IIterable_IJsonValue_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI vector_view_AddRef( IVectorView_IJsonValue *iface )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI vector_view_Release( IVectorView_IJsonValue *iface )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IJsonArray_Release( &impl->array->IJsonArray_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI vector_view_GetIids( IVectorView_IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IVectorView_IJsonValue;
    list[1] = IID_IIterable_IJsonValue;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI vector_view_GetRuntimeClassName( IVectorView_IJsonValue *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Json.IJsonValue>", class_name );
}

static HRESULT WINAPI vector_view_GetTrustLevel( IVectorView_IJsonValue *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI vector_view_GetAt( IVectorView_IJsonValue *iface, UINT32 index, IJsonValue **value )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    return array_get_at( impl->array, index, value );
}

static HRESULT WINAPI vector_view_get_Size( IVectorView_IJsonValue *iface, UINT32 *value )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return array_get_size( impl->array, value );
}

static HRESULT WINAPI vector_view_IndexOf( IVectorView_IJsonValue *iface, IJsonValue *element, UINT32 *index, BOOLEAN *found )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    return array_index_of( impl->array, element, index, found );
}

static HRESULT WINAPI vector_view_GetMany( IVectorView_IJsonValue *iface, UINT32 start, UINT32 items_size,
                                           IJsonValue **items, UINT32 *value )
{
    struct vector_view *impl = impl_from_IVectorView_IJsonValue( iface );

    TRACE( "iface %p, start %u, items_size %u, items %p, value %p.\n", iface, start, items_size, items, value );

    return array_get_many( impl->array, start, items_size, items, value );
}

static const IVectorView_IJsonValueVtbl vector_view_vtbl =
{
    vector_view_QueryInterface,
    vector_view_AddRef,
    vector_view_Release,
    /* IInspectable methods */
    vector_view_GetIids,
    vector_view_GetRuntimeClassName,
    vector_view_GetTrustLevel,
    /* IVectorView<IJsonValue *> methods */
    vector_view_GetAt,
    vector_view_get_Size,
    vector_view_IndexOf,
    vector_view_GetMany,
};

DEFINE_IINSPECTABLE_( vector_view_iterable, IIterable_IJsonValue, struct vector_view, vector_view_from_iterable,
                      IIterable_IJsonValue_iface, &impl->IVectorView_IJsonValue_iface )

static HRESULT WINAPI vector_view_iterable_First( IIterable_IJsonValue *iface, IIterator_IJsonValue **value )
{
    struct vector_view *impl = vector_view_from_iterable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return create_iterator( impl->array, value );
}

static const IIterable_IJsonValueVtbl vector_view_iterable_vtbl =
{
    vector_view_iterable_QueryInterface,
    vector_view_iterable_AddRef,
    vector_view_iterable_Release,
    /* IInspectable methods */
    vector_view_iterable_GetIids,
    vector_view_iterable_GetRuntimeClassName,
    vector_view_iterable_GetTrustLevel,
    /* IIterable<IJsonValue *> methods */
    vector_view_iterable_First,
};

/* IVector of the array */

DEFINE_IINSPECTABLE( json_array_vector, IVector_IJsonValue, struct json_array, IJsonArray_iface )

static HRESULT WINAPI json_array_vector_GetAt( IVector_IJsonValue *iface, UINT32 index, IJsonValue **value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    return array_get_at( impl, index, value );
}

static HRESULT WINAPI json_array_vector_get_Size( IVector_IJsonValue *iface, UINT32 *value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return array_get_size( impl, value );
}

static HRESULT WINAPI json_array_vector_GetView( IVector_IJsonValue *iface, IVectorView_IJsonValue **value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    struct vector_view *view;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(view = calloc( 1, sizeof(*view) ))) return E_OUTOFMEMORY;

    view->IVectorView_IJsonValue_iface.lpVtbl = &vector_view_vtbl;
    view->IIterable_IJsonValue_iface.lpVtbl = &vector_view_iterable_vtbl;
    view->ref = 1;
    view->array = impl;
    IJsonArray_AddRef( &impl->IJsonArray_iface );

    *value = &view->IVectorView_IJsonValue_iface;
    return S_OK;
}

static HRESULT WINAPI json_array_vector_IndexOf( IVector_IJsonValue *iface, IJsonValue *element, UINT32 *index, BOOLEAN *found )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    return array_index_of( impl, element, index, found );
}

static HRESULT WINAPI json_array_vector_SetAt( IVector_IJsonValue *iface, UINT32 index, IJsonValue *value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    IJsonValue *old;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->cs );
    if (index >= impl->count)
    {
        LeaveCriticalSection( &impl->cs );
        return E_BOUNDS;
    }
    old = impl->elements[index];
    IJsonValue_AddRef( value );
    impl->elements[index] = value;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    IJsonValue_Release( old );
    return S_OK;
}

static HRESULT WINAPI json_array_vector_InsertAt( IVector_IJsonValue *iface, UINT32 index, IJsonValue *value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (!value) return E_POINTER;

    EnterCriticalSection( &impl->cs );
    if (index > impl->count) hr = E_BOUNDS;
    else if (SUCCEEDED(hr = reserve_element( impl )))
    {
        memmove( impl->elements + index + 1, impl->elements + index, (impl->count - index) * sizeof(*impl->elements) );
        impl->elements[index] = value;
        IJsonValue_AddRef( value );
        impl->count++;
        impl->version++;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI json_array_vector_RemoveAt( IVector_IJsonValue *iface, UINT32 index )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    IJsonValue *old;

    TRACE( "iface %p, index %u.\n", iface, index );

    EnterCriticalSection( &impl->cs );
    if (index >= impl->count)
    {
        LeaveCriticalSection( &impl->cs );
        return E_BOUNDS;
    }
    old = impl->elements[index];
    memmove( impl->elements + index, impl->elements + index + 1, (impl->count - index - 1) * sizeof(*impl->elements) );
    impl->count--;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    IJsonValue_Release( old );
    return S_OK;
}

static HRESULT WINAPI json_array_vector_Append( IVector_IJsonValue *iface, IJsonValue *value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return json_array_push( &impl->IJsonArray_iface, value );
}

static HRESULT WINAPI json_array_vector_RemoveAtEnd( IVector_IJsonValue *iface )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    UINT32 count;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    count = impl->count;
    LeaveCriticalSection( &impl->cs );

    if (!count) return E_BOUNDS;
    /* a concurrent removal between the two steps fails with E_BOUNDS as well */
    return IVector_IJsonValue_RemoveAt( iface, count - 1 );
}

static HRESULT WINAPI json_array_vector_Clear( IVector_IJsonValue *iface )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    IJsonValue **old;
    UINT32 i, count;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    old = impl->elements;
    count = impl->count;
    impl->elements = NULL;
    impl->count = impl->capacity = 0;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    for (i = 0; i < count; i++) IJsonValue_Release( old[i] );
    free( old );
    return S_OK;
}

static HRESULT WINAPI json_array_vector_GetMany( IVector_IJsonValue *iface, UINT32 start, UINT32 items_size,
                                                 IJsonValue **items, UINT32 *value )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );

    TRACE( "iface %p, start %u, items_size %u, items %p, value %p.\n", iface, start, items_size, items, value );

    return array_get_many( impl, start, items_size, items, value );
}

static HRESULT WINAPI json_array_vector_ReplaceAll( IVector_IJsonValue *iface, UINT32 count, IJsonValue **items )
{
    struct json_array *impl = impl_from_IVector_IJsonValue( iface );
    IJsonValue **new = NULL, **old;
    UINT32 i, old_count;

    TRACE( "iface %p, count %u, items %p.\n", iface, count, items );

    if (count && !items) return E_POINTER;
    for (i = 0; i < count; i++) if (!items[i]) return E_POINTER;

    if (count && !(new = malloc( count * sizeof(*new) ))) return E_OUTOFMEMORY;
    for (i = 0; i < count; i++)
    {
        new[i] = items[i];
        IJsonValue_AddRef( new[i] );
    }

    EnterCriticalSection( &impl->cs );
    old = impl->elements;
    old_count = impl->count;
    impl->elements = new;
    impl->count = impl->capacity = count;
    impl->version++;
    LeaveCriticalSection( &impl->cs );

    for (i = 0; i < old_count; i++) IJsonValue_Release( old[i] );
    free( old );
    return S_OK;
}

static const IVector_IJsonValueVtbl json_array_vector_vtbl =
{
    json_array_vector_QueryInterface,
    json_array_vector_AddRef,
    json_array_vector_Release,
    /* IInspectable methods */
    json_array_vector_GetIids,
    json_array_vector_GetRuntimeClassName,
    json_array_vector_GetTrustLevel,
    /* IVector<IJsonValue *> methods */
    json_array_vector_GetAt,
    json_array_vector_get_Size,
    json_array_vector_GetView,
    json_array_vector_IndexOf,
    json_array_vector_SetAt,
    json_array_vector_InsertAt,
    json_array_vector_RemoveAt,
    json_array_vector_Append,
    json_array_vector_RemoveAtEnd,
    json_array_vector_Clear,
    json_array_vector_GetMany,
    json_array_vector_ReplaceAll,
};

/* activation */

struct json_array_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonArrayStatics IJsonArrayStatics_iface;
    LONG ref;
};

static inline struct json_array_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_array_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonArrayStatics ))
    {
        *out = &impl->IJsonArrayStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IActivationFactory;
    list[1] = IID_IJsonArrayStatics;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonArray, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct json_array *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonArray_iface.lpVtbl = &json_array_vtbl;
    impl->IJsonValue_iface.lpVtbl = &json_array_value_vtbl;
    impl->IVector_IJsonValue_iface.lpVtbl = &json_array_vector_vtbl;
    impl->IIterable_IJsonValue_iface.lpVtbl = &json_array_iterable_vtbl;
    impl->IStringable_iface.lpVtbl = &json_array_stringable_vtbl;
    impl->ref = 1;
    InitializeCriticalSection( &impl->cs );

    *instance = (IInspectable *)&impl->IJsonArray_iface;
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

DEFINE_IINSPECTABLE( json_array_statics, IJsonArrayStatics, struct json_array_statics, IActivationFactory_iface )

/* the text must be a JSON array, any other document is not a JsonArray */
static HRESULT parse_array( HSTRING input, IJsonArray **result )
{
    JsonValueType type;
    IJsonValue *value;
    HRESULT hr;

    if (FAILED(hr = json_parse( input, &value ))) return hr;
    if (SUCCEEDED(hr = IJsonValue_get_ValueType( value, &type )))
        hr = type == JsonValueType_Array ? IJsonValue_GetArray( value, result ) : WEB_E_INVALID_JSON_STRING;
    IJsonValue_Release( value );
    return hr;
}

static HRESULT WINAPI json_array_statics_Parse( IJsonArrayStatics *iface, HSTRING input, IJsonArray **result )
{
    TRACE( "iface %p, input %s, result %p.\n", iface, debugstr_hstring( input ), result );

    if (!result) return E_POINTER;
    *result = NULL;
    if (!input) return WEB_E_INVALID_JSON_STRING;
    return parse_array( input, result );
}

static HRESULT WINAPI json_array_statics_TryParse( IJsonArrayStatics *iface, HSTRING input, IJsonArray **result,
                                                   boolean *succeeded )
{
    HRESULT hr;

    TRACE( "iface %p, input %s, result %p, succeeded %p.\n", iface, debugstr_hstring( input ), result, succeeded );

    if (!result || !succeeded) return E_POINTER;
    *result = NULL;
    *succeeded = FALSE;
    if (!input) return S_OK;

    hr = parse_array( input, result );
    if (SUCCEEDED(hr))
    {
        *succeeded = TRUE;
        return S_OK;
    }
    /* a malformed document is not an error here, running out of memory is */
    return hr == E_OUTOFMEMORY ? hr : S_OK;
}

static const struct IJsonArrayStaticsVtbl json_array_statics_vtbl =
{
    json_array_statics_QueryInterface,
    json_array_statics_AddRef,
    json_array_statics_Release,
    /* IInspectable methods */
    json_array_statics_GetIids,
    json_array_statics_GetRuntimeClassName,
    json_array_statics_GetTrustLevel,
    /* IJsonArrayStatics methods */
    json_array_statics_Parse,
    json_array_statics_TryParse,
};

static struct json_array_statics json_array_statics =
{
    {&factory_vtbl},
    {&json_array_statics_vtbl},
    1,
};

IActivationFactory *json_array_factory = &json_array_statics.IActivationFactory_iface;

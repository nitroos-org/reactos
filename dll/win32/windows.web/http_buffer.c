/* WinRT Windows.Storage.Streams.IBuffer object for the HTTP classes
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
 * A fixed-capacity byte buffer: IBuffer (Capacity, Length, put_Length up to the capacity) and the byte access
 * interface (the public IBufferByteAccess, {905a0fef-bc53-11df-8c49-001e4fc686da}) that gives the pointer.
 * Measured on Windows 10 (the buffer GetBufferAsync returns): its runtime class name is Windows.Storage.Streams.IBuffer
 * and setting a Length above the capacity fails with E_INVALIDARG. Not measured: its capacity (Windows reports 147456
 * for a body of 100000 bytes; ours is the body length) and the interface list of GetIids. The bytes beyond a shortened
 * Length stay in the buffer.
 */

static const GUID IID_buffer_byte_access = { 0x905a0fef, 0xbc53, 0x11df, { 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda } };

struct byte_access_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *Buffer)( void *, BYTE ** );
};
struct byte_access { const struct byte_access_vtbl *lpVtbl; };

struct http_buffer
{
    IBuffer IBuffer_iface;
    struct byte_access access_iface;
    LONG ref;
    BYTE *data;
    UINT32 capacity;
    UINT32 length;
};

static inline struct http_buffer *impl_from_IBuffer( IBuffer *iface )
{
    return CONTAINING_RECORD( iface, struct http_buffer, IBuffer_iface );
}

static HRESULT WINAPI buffer_QueryInterface( IBuffer *iface, REFIID iid, void **out )
{
    struct http_buffer *impl = impl_from_IBuffer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBuffer ))
        *out = &impl->IBuffer_iface;
    else if (IsEqualGUID( iid, &IID_buffer_byte_access))
        *out = &impl->access_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)&impl->IBuffer_iface );
    return S_OK;
}

static ULONG WINAPI buffer_AddRef( IBuffer *iface )
{
    return InterlockedIncrement( &impl_from_IBuffer( iface )->ref );
}

static ULONG WINAPI buffer_Release( IBuffer *iface )
{
    struct http_buffer *impl = impl_from_IBuffer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl->data );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI buffer_GetIids( IBuffer *iface, ULONG *iid_count, IID **iids )
{
    IID list[2] = { IID_IBuffer, IID_buffer_byte_access };

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI buffer_GetRuntimeClassName( IBuffer *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( L"Windows.Storage.Streams.IBuffer", class_name );
}

static HRESULT WINAPI buffer_GetTrustLevel( IBuffer *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI buffer_get_Capacity( IBuffer *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IBuffer( iface )->capacity;
    return S_OK;
}

static HRESULT WINAPI buffer_get_Length( IBuffer *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IBuffer( iface )->length;
    return S_OK;
}

static HRESULT WINAPI buffer_put_Length( IBuffer *iface, UINT32 value )
{
    struct http_buffer *impl = impl_from_IBuffer( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    if (value > impl->capacity) return E_INVALIDARG;
    impl->length = value;
    return S_OK;
}

static const IBufferVtbl buffer_vtbl =
{
    buffer_QueryInterface,
    buffer_AddRef,
    buffer_Release,
    /* IInspectable methods */
    buffer_GetIids,
    buffer_GetRuntimeClassName,
    buffer_GetTrustLevel,
    /* IBuffer methods */
    buffer_get_Capacity,
    buffer_get_Length,
    buffer_put_Length,
};

static inline struct http_buffer *impl_from_access( void *iface )
{
    return CONTAINING_RECORD( iface, struct http_buffer, access_iface );
}

static HRESULT WINAPI access_QueryInterface( void *iface, REFIID iid, void **out )
{
    return buffer_QueryInterface( &impl_from_access( iface )->IBuffer_iface, iid, out );
}

static ULONG WINAPI access_AddRef( void *iface )
{
    return buffer_AddRef( &impl_from_access( iface )->IBuffer_iface );
}

static ULONG WINAPI access_Release( void *iface )
{
    return buffer_Release( &impl_from_access( iface )->IBuffer_iface );
}

static HRESULT WINAPI access_Buffer( void *iface, BYTE **value )
{
    if (!value) return E_POINTER;
    *value = impl_from_access( iface )->data;
    return S_OK;
}

static const struct byte_access_vtbl access_vtbl =
{
    access_QueryInterface,
    access_AddRef,
    access_Release,
    access_Buffer,
};

HRESULT http_buffer_create( const BYTE *bytes, SIZE_T len, IInspectable **out )
{
    struct http_buffer *impl;

    *out = NULL;
    if (len > HTTP_MAX_BODY_BYTES) return E_BOUNDS;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBuffer_iface.lpVtbl = &buffer_vtbl;
    impl->access_iface.lpVtbl = &access_vtbl;
    impl->ref = 1;
    /* a buffer always has storage, also an empty one */
    if (!(impl->data = malloc( len ? len : 1 )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    if (len) memcpy( impl->data, bytes, len );
    impl->capacity = impl->length = (UINT32)len;
    *out = (IInspectable *)&impl->IBuffer_iface;
    return S_OK;
}

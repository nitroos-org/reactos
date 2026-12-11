/* WinRT Windows.Web Implementation
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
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

#ifndef __WINE_WINDOWS_WEB_PRIVATE_H
#define __WINE_WINDOWS_WEB_PRIVATE_H

#include <stdarg.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "activation.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Json
#include "windows.data.json.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

/* Nesting limit of a parsed or stringified document: the documented internal limit of 1024 nested objects
 * (JsonErrorStatus.ImplementationLimit); a deeper document is refused, a cycle of containers is cut */
#define JSON_MAX_DEPTH 1024

extern IActivationFactory *json_array_factory;
extern IActivationFactory *json_object_factory;
extern IActivationFactory *json_value_factory;
extern IActivationFactory *json_error_factory;
extern IActivationFactory *http_client_factory_iface;

HRESULT json_parse( HSTRING string, IJsonValue **value );

/* growing UTF-16 buffer the Stringify methods write into */
struct strbuf
{
    WCHAR *str;
    UINT32 len;
    UINT32 capacity;
};

void strbuf_free( struct strbuf *buf );
HRESULT strbuf_append( struct strbuf *buf, const WCHAR *str, UINT32 len );
HRESULT strbuf_append_char( struct strbuf *buf, WCHAR chr );
HRESULT strbuf_to_hstring( struct strbuf *buf, HSTRING *out );
HRESULT json_append_string( struct strbuf *buf, const WCHAR *str, UINT32 len );
HRESULT json_stringify_value( IJsonValue *value, struct strbuf *buf, UINT32 depth );

HRESULT json_array_push( IJsonArray *iface, IJsonValue *value );
BOOL json_array_is_ours( IJsonArray *iface );
HRESULT json_array_stringify( IJsonArray *iface, struct strbuf *buf, UINT32 depth );

HRESULT json_object_set( IJsonObject *iface, HSTRING name, IJsonValue *value );
BOOL json_object_is_ours( IJsonObject *iface );
HRESULT json_object_stringify( IJsonObject *iface, struct strbuf *buf, UINT32 depth );

/* shared IInspectable implementations */
HRESULT json_get_iids( const IID *iids, ULONG count, ULONG *iid_count, IID **out );
HRESULT json_get_class_name( const WCHAR *name, HSTRING *class_name );
HRESULT json_get_trust_level( TrustLevel *trust_level );

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

#endif

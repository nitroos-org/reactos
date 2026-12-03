/* WinRT Windows.Data.Json.JsonError Implementation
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

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/*
 * JsonError is a static class: JsonError.GetJsonStatus maps the HRESULT of a failed JSON call to a JsonErrorStatus
 * (Unknown 0, InvalidJsonString 1, InvalidJsonNumber 2, JsonValueNotFound 3, ImplementationLimit 4, as documented on
 * learn.microsoft.com). The three web error codes this DLL returns map to their members, every other HRESULT is
 * Unknown. A document nested too deeply fails with WEB_E_INVALID_JSON_STRING here, so ImplementationLimit is not
 * returned for any HRESULT (the documentation names no HRESULT for it).
 */

struct json_error_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonErrorStatics2 IJsonErrorStatics2_iface;
    LONG ref;
};

static inline struct json_error_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_error_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_error_statics *impl = impl_from_IActivationFactory( iface );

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

    if (IsEqualGUID( iid, &IID_IJsonErrorStatics2 ))
    {
        *out = &impl->IJsonErrorStatics2_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_error_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_error_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IActivationFactory;
    list[1] = IID_IJsonErrorStatics2;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return json_get_class_name( RuntimeClass_Windows_Data_Json_JsonError, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );

    /* a static class has no instances */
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

DEFINE_IINSPECTABLE( json_error_statics, IJsonErrorStatics2, struct json_error_statics, IActivationFactory_iface )

static HRESULT WINAPI json_error_statics_GetJsonStatus( IJsonErrorStatics2 *iface, INT32 hresult, JsonErrorStatus *status )
{
    TRACE( "iface %p, hresult %#x, status %p.\n", iface, hresult, status );

    if (!status) return E_POINTER;

    switch ((HRESULT)hresult)
    {
        case WEB_E_INVALID_JSON_STRING: *status = JsonErrorStatus_InvalidJsonString; break;
        case WEB_E_INVALID_JSON_NUMBER: *status = JsonErrorStatus_InvalidJsonNumber; break;
        case WEB_E_JSON_VALUE_NOT_FOUND: *status = JsonErrorStatus_JsonValueNotFound; break;
        default: *status = JsonErrorStatus_Unknown; break;
    }
    return S_OK;
}

static const struct IJsonErrorStatics2Vtbl json_error_statics_vtbl =
{
    json_error_statics_QueryInterface,
    json_error_statics_AddRef,
    json_error_statics_Release,
    /* IInspectable methods */
    json_error_statics_GetIids,
    json_error_statics_GetRuntimeClassName,
    json_error_statics_GetTrustLevel,
    /* IJsonErrorStatics2 methods */
    json_error_statics_GetJsonStatus,
};

static struct json_error_statics json_error_statics =
{
    {&factory_vtbl},
    {&json_error_statics_vtbl},
    1,
};

IActivationFactory *json_error_factory = &json_error_statics.IActivationFactory_iface;

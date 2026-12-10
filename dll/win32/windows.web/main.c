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

#include "initguid.h"
#include "http.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

HRESULT json_get_iids( const IID *iids, ULONG count, ULONG *iid_count, IID **out )
{
    IID *copy;

    if (!iid_count || !out) return E_POINTER;

    /* the caller frees the array with CoTaskMemFree */
    if (!(copy = CoTaskMemAlloc( count * sizeof(*copy) )))
    {
        *iid_count = 0;
        *out = NULL;
        return E_OUTOFMEMORY;
    }
    memcpy( copy, iids, count * sizeof(*copy) );
    *iid_count = count;
    *out = copy;
    return S_OK;
}

HRESULT json_get_class_name( const WCHAR *name, HSTRING *class_name )
{
    if (!class_name) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

HRESULT json_get_trust_level( TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

static BOOL is_class( HSTRING classid, const WCHAR *name )
{
    HSTRING_HEADER header;
    HSTRING ref;
    INT32 order;

    if (FAILED(WindowsCreateStringReference( name, wcslen( name ), &header, &ref ))) return FALSE;
    if (FAILED(WindowsCompareStringOrdinal( classid, ref, &order ))) return FALSE;
    return !order;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    IActivationFactory *found = NULL;

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    if (!factory) return E_POINTER;
    *factory = NULL;
    if (!classid) return E_INVALIDARG;

    if (is_class( classid, RuntimeClass_Windows_Data_Json_JsonArray )) found = json_array_factory;
    else if (is_class( classid, RuntimeClass_Windows_Data_Json_JsonObject )) found = json_object_factory;
    else if (is_class( classid, RuntimeClass_Windows_Data_Json_JsonValue )) found = json_value_factory;
    else if (is_class( classid, RuntimeClass_Windows_Data_Json_JsonError )) found = json_error_factory;

    else if (is_class( classid, L"Windows.Web.Http.HttpClient" )) found = http_client_factory_iface;
    else if (is_class( classid, L"Windows.Web.Http.HttpMethod" )) found = http_method_factory_iface;
    else if (is_class( classid, L"Windows.Web.Http.HttpRequestMessage" )) found = http_request_factory_iface;
    else if (is_class( classid, L"Windows.Web.Http.HttpStringContent" )) found = http_string_content_factory_iface;

    if (!found) return CLASS_E_CLASSNOTAVAILABLE;
    IActivationFactory_QueryInterface( found, &IID_IActivationFactory, (void **)factory );
    return S_OK;
}

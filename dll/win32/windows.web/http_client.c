/* WinRT Windows.Web.Http.HttpClient Implementation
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
 * Windows.Web.Http.HttpClient, slice 1: the class can be activated and the object answers IHttpClient, IClosable and
 * IStringable. The request methods are not implemented yet: each logs a FIXME naming the call (so the first calls a
 * program makes are visible) and returns E_NOTIMPL. The interface IDs and the member order of IHttpClient and of its
 * factory come from the public Windows SDK metadata (see the ticket WINRT-windows-web-http-httpclient).
 */

static const GUID IID_IHttpClient_ = { 0x7fda1151, 0x3574, 0x4880, { 0xa8, 0xba, 0xe6, 0xb1, 0xe0, 0x06, 0x1f, 0x3d } };
static const GUID IID_IHttpClientFactory_ = { 0xc30c4eca, 0xe3fa, 0x4f99, { 0xaf, 0xb4, 0x63, 0xcc, 0x65, 0x00, 0x94, 0x62 } };

struct http_client;

typedef struct IHttpClient IHttpClient;
struct IHttpClientVtbl
{
    HRESULT (WINAPI *QueryInterface)( IHttpClient *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IHttpClient * );
    ULONG (WINAPI *Release)( IHttpClient * );
    HRESULT (WINAPI *GetIids)( IHttpClient *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IHttpClient *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IHttpClient *, TrustLevel * );
    HRESULT (WINAPI *DeleteAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *GetAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *GetWithOptionAsync)( IHttpClient *, void *, INT32, void ** );
    HRESULT (WINAPI *GetBufferAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *GetInputStreamAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *GetStringAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *PostAsync)( IHttpClient *, void *, void *, void ** );
    HRESULT (WINAPI *PutAsync)( IHttpClient *, void *, void *, void ** );
    HRESULT (WINAPI *SendRequestAsync)( IHttpClient *, void *, void ** );
    HRESULT (WINAPI *SendRequestWithOptionAsync)( IHttpClient *, void *, INT32, void ** );
    HRESULT (WINAPI *get_DefaultRequestHeaders)( IHttpClient *, void ** );
};
struct IHttpClient { const struct IHttpClientVtbl *lpVtbl; };

struct http_client
{
    IHttpClient IHttpClient_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    LONG closed;
};

static inline struct http_client *impl_from_IHttpClient( IHttpClient *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, IHttpClient_iface );
}

static HRESULT WINAPI client_QueryInterface( IHttpClient *iface, REFIID iid, void **out )
{
    struct http_client *impl = impl_from_IHttpClient( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHttpClient_ ))
        *out = &impl->IHttpClient_iface;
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

static ULONG WINAPI client_AddRef( IHttpClient *iface )
{
    struct http_client *impl = impl_from_IHttpClient( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI client_Release( IHttpClient *iface )
{
    struct http_client *impl = impl_from_IHttpClient( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI client_GetIids( IHttpClient *iface, ULONG *iid_count, IID **iids )
{
    IID list[3];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IHttpClient_;
    list[1] = IID_IClosable;
    list[2] = IID_IStringable;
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

#define CLIENT_STUB( name, args, out )                                         \
    static HRESULT WINAPI client_##name args                                   \
    {                                                                          \
        FIXME( "iface %p: " #name " not implemented.\n", iface );              \
        if (out) *(out) = NULL;                                                \
        return E_NOTIMPL;                                                      \
    }

CLIENT_STUB( DeleteAsync, (IHttpClient *iface, void *uri, void **op), op )
CLIENT_STUB( GetAsync, (IHttpClient *iface, void *uri, void **op), op )
CLIENT_STUB( GetWithOptionAsync, (IHttpClient *iface, void *uri, INT32 option, void **op), op )
CLIENT_STUB( GetBufferAsync, (IHttpClient *iface, void *uri, void **op), op )
CLIENT_STUB( GetInputStreamAsync, (IHttpClient *iface, void *uri, void **op), op )
CLIENT_STUB( GetStringAsync, (IHttpClient *iface, void *uri, void **op), op )
CLIENT_STUB( PostAsync, (IHttpClient *iface, void *uri, void *content, void **op), op )
CLIENT_STUB( PutAsync, (IHttpClient *iface, void *uri, void *content, void **op), op )
CLIENT_STUB( SendRequestAsync, (IHttpClient *iface, void *request, void **op), op )
CLIENT_STUB( SendRequestWithOptionAsync, (IHttpClient *iface, void *request, INT32 option, void **op), op )
CLIENT_STUB( get_DefaultRequestHeaders, (IHttpClient *iface, void **headers), headers )

static const struct IHttpClientVtbl client_vtbl =
{
    client_QueryInterface,
    client_AddRef,
    client_Release,
    /* IInspectable methods */
    client_GetIids,
    client_GetRuntimeClassName,
    client_GetTrustLevel,
    /* IHttpClient methods */
    client_DeleteAsync,
    client_GetAsync,
    client_GetWithOptionAsync,
    client_GetBufferAsync,
    client_GetInputStreamAsync,
    client_GetStringAsync,
    client_PostAsync,
    client_PutAsync,
    client_SendRequestAsync,
    client_SendRequestWithOptionAsync,
    client_get_DefaultRequestHeaders,
};

DEFINE_IINSPECTABLE( closable, IClosable, struct http_client, IHttpClient_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct http_client *impl = CONTAINING_RECORD( iface, struct http_client, IClosable_iface );

    TRACE( "iface %p.\n", iface );

    /* closing twice is harmless */
    InterlockedExchange( &impl->closed, 1 );
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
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

DEFINE_IINSPECTABLE( stringable, IStringable, struct http_client, IHttpClient_iface )

static HRESULT WINAPI stringable_ToString( IStringable *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return json_get_class_name( L"Windows.Web.Http.HttpClient", value );
}

static const struct IStringableVtbl stringable_vtbl =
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

static HRESULT http_client_create( IInspectable **out )
{
    struct http_client *impl;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpClient_iface.lpVtbl = &client_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->IStringable_iface.lpVtbl = &stringable_vtbl;
    impl->ref = 1;
    *out = (IInspectable *)&impl->IHttpClient_iface;
    return S_OK;
}

/* the factory: IActivationFactory (default constructor) and IHttpClientFactory (constructor with a filter) */

typedef struct IHttpClientFactory IHttpClientFactory;
struct IHttpClientFactoryVtbl
{
    HRESULT (WINAPI *QueryInterface)( IHttpClientFactory *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IHttpClientFactory * );
    ULONG (WINAPI *Release)( IHttpClientFactory * );
    HRESULT (WINAPI *GetIids)( IHttpClientFactory *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IHttpClientFactory *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IHttpClientFactory *, TrustLevel * );
    HRESULT (WINAPI *Create)( IHttpClientFactory *, void *, IInspectable ** );
};
struct IHttpClientFactory { const struct IHttpClientFactoryVtbl *lpVtbl; };

struct http_client_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpClientFactory IHttpClientFactory_iface;
    LONG ref;
};

static inline struct http_client_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct http_client_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct http_client_factory *impl = impl_from_IActivationFactory( iface );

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

    if (IsEqualGUID( iid, &IID_IHttpClientFactory_ ))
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
    struct http_client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct http_client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID list[2];

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    list[0] = IID_IActivationFactory;
    list[1] = IID_IHttpClientFactory_;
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

DEFINE_IINSPECTABLE( client_factory, IHttpClientFactory, struct http_client_factory, IActivationFactory_iface )

static HRESULT WINAPI client_factory_Create( IHttpClientFactory *iface, void *filter, IInspectable **instance )
{
    FIXME( "iface %p, filter %p: a filter is not implemented, creating a plain client.\n", iface, filter );
    return http_client_create( instance );
}

static const struct IHttpClientFactoryVtbl client_factory_vtbl =
{
    client_factory_QueryInterface,
    client_factory_AddRef,
    client_factory_Release,
    /* IInspectable methods */
    client_factory_GetIids,
    client_factory_GetRuntimeClassName,
    client_factory_GetTrustLevel,
    /* IHttpClientFactory methods */
    client_factory_Create,
};

static struct http_client_factory http_client_factory =
{
    {&factory_vtbl},
    {&client_factory_vtbl},
    1,
};

IActivationFactory *http_client_factory_iface = &http_client_factory.IActivationFactory_iface;

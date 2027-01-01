/*
 * Copyright 2008 Piotr Caban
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

#define COBJMACROS

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "msxml6.h"
#include "wininet.h"
#include "urlmon.h"
#include "winreg.h"
#include "shlwapi.h"
#include "objsafe.h"

#include "wine/debug.h"

#include "msxml_dispex.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

struct bsc_t {
    IBindStatusCallback IBindStatusCallback_iface;
    IBindCallbackRedirect IBindCallbackRedirect_iface;

    LONG ref;

    void *obj;
    HRESULT (*onDataAvailable)(void*,char*,DWORD);

    IBinding *binding;
    IStream *memstream;
    HRESULT hres;

    struct load_origin origin;
    HRESULT refused; /* why a redirection is not followed */
    BSTR location;   /* where an answer sends an object that a page uses */
};

/* A page or another caller that is not trusted uses the object. A host sets one of the two options or both */
bool is_untrusted(DWORD safety_options)
{
    return !!(safety_options & (INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA));
}

/* A program can have a scheme of its own, which has a name and no number. Without a host there is nothing to compare */
static bool is_same_own_scheme(IUri *uri, IUri *origin_uri)
{
    BSTR name = NULL, origin_name = NULL, host = NULL;
    bool ret;

    ret = IUri_GetSchemeName(uri, &name) == S_OK && IUri_GetSchemeName(origin_uri, &origin_name) == S_OK
            && !wcsicmp(name, origin_name) && IUri_GetHost(uri, &host) == S_OK && *host;
    SysFreeString(name);
    SysFreeString(origin_name);
    SysFreeString(host);

    return ret;
}

/* An object that a page uses loads only from the scheme and the host of that page, and nothing if the page is not known */
HRESULT check_load_origin(const struct load_origin *origin, IUri *uri)
{
    DWORD scheme, origin_scheme;
    BSTR host, origin_host;
    HRESULT hr;

    if (!is_untrusted(origin->safety_options))
        return S_OK;

    if (!origin->uri)
    {
        WARN("The address of the page is not known.\n");
        return E_ACCESSDENIED;
    }

    if (FAILED(hr = IUri_GetScheme(uri, &scheme)))
        return hr;
    if (FAILED(hr = IUri_GetScheme(origin->uri, &origin_scheme)))
        return hr;

    if (scheme != origin_scheme || (scheme == URL_SCHEME_UNKNOWN && !is_same_own_scheme(uri, origin->uri)))
    {
        WARN("Schemes don't match.\n");
        return E_ACCESSDENIED;
    }

    if (FAILED(hr = IUri_GetHost(uri, &host)))
        return hr;
    if (SUCCEEDED(hr = IUri_GetHost(origin->uri, &origin_host)))
    {
        hr = S_OK;
        if (wcsicmp(host, origin_host))
        {
            WARN("Hosts don't match.\n");
            hr = E_ACCESSDENIED;
        }
        SysFreeString(origin_host);
    }
    SysFreeString(host);

    return hr;
}

HRESULT check_redirection(const struct load_origin *origin, const WCHAR *url)
{
    HRESULT hr;
    IUri *uri;

    if (!is_untrusted(origin->safety_options))
        return S_OK;

    if (!url || FAILED(CreateUri(url, 0, 0, &uri)))
        return E_ACCESSDENIED;

    hr = check_load_origin(origin, uri);
    IUri_Release(uri);
    return hr;
}

/* An object that a page uses asks for no redirection by itself: the address that the answer gives, seen from the one that
   was asked, is checked before anything is sent there */
HRESULT get_redirection(const struct load_origin *origin, IUri *asked, const WCHAR *location, IUri **uri)
{
    HRESULT hr;

    *uri = NULL;
    if (!location)
        return INET_E_REDIRECT_FAILED;

    if (SUCCEEDED(hr = CoInternetCombineUrlEx(asked, location, 0, uri, 0))
            && FAILED(hr = check_load_origin(origin, *uri)))
    {
        IUri_Release(*uri);
        *uri = NULL;
    }
    return hr;
}

static inline bsc_t *impl_from_IBindStatusCallback( IBindStatusCallback *iface )
{
    return CONTAINING_RECORD(iface, bsc_t, IBindStatusCallback_iface);
}

static inline bsc_t *impl_from_IBindCallbackRedirect(IBindCallbackRedirect *iface)
{
    return CONTAINING_RECORD(iface, bsc_t, IBindCallbackRedirect_iface);
}

static HRESULT WINAPI bsc_QueryInterface(
    IBindStatusCallback *iface,
    REFIID riid,
    LPVOID *ppobj )
{
    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IBindStatusCallback))
    {
        IBindStatusCallback_AddRef( iface );
        *ppobj = iface;
        return S_OK;
    }

    if (IsEqualGUID(riid, &IID_IBindCallbackRedirect))
    {
        bsc_t *bsc = impl_from_IBindStatusCallback(iface);

        IBindStatusCallback_AddRef( iface );
        *ppobj = &bsc->IBindCallbackRedirect_iface;
        return S_OK;
    }

    TRACE("interface %s not implemented\n", debugstr_guid(riid));
    *ppobj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI bsc_AddRef(
    IBindStatusCallback *iface )
{
    bsc_t *bsc = impl_from_IBindStatusCallback(iface);
    LONG ref = InterlockedIncrement(&bsc->ref);

    TRACE("%p, refcount %ld.\n", iface, ref);

    return ref;
}

static ULONG WINAPI bsc_Release(
    IBindStatusCallback *iface )
{
    bsc_t *bsc = impl_from_IBindStatusCallback(iface);
    LONG ref = InterlockedDecrement(&bsc->ref);

    TRACE("%p, refcount %ld.\n", iface, ref);

    if (!ref)
    {
        if (bsc->binding)
            IBinding_Release(bsc->binding);
        if (bsc->memstream)
            IStream_Release(bsc->memstream);
        if (bsc->origin.uri)
            IUri_Release(bsc->origin.uri);
        SysFreeString(bsc->location);
        free(bsc);
    }

    return ref;
}

static HRESULT WINAPI bsc_OnStartBinding(
        IBindStatusCallback* iface,
        DWORD dwReserved,
        IBinding* pib)
{
    bsc_t *This = impl_from_IBindStatusCallback(iface);
    HRESULT hr;

    TRACE("%p, %lx, %p.\n", iface, dwReserved, pib);

    This->binding = pib;
    IBinding_AddRef(pib);

    hr = CreateStreamOnHGlobal(NULL, TRUE, &This->memstream);
    if(FAILED(hr))
        return hr;

    return S_OK;
}

static HRESULT WINAPI bsc_GetPriority(
        IBindStatusCallback* iface,
        LONG* pnPriority)
{
    return S_OK;
}

static HRESULT WINAPI bsc_OnLowResource(
        IBindStatusCallback* iface,
        DWORD reserved)
{
    return S_OK;
}

static HRESULT WINAPI bsc_OnProgress(
        IBindStatusCallback* iface,
        ULONG ulProgress,
        ULONG ulProgressMax,
        ULONG ulStatusCode,
        LPCWSTR szStatusText)
{
    bsc_t *bsc = impl_from_IBindStatusCallback(iface);

    if (ulStatusCode == BINDSTATUS_REDIRECTING && SUCCEEDED(bsc->refused))
        bsc->refused = check_redirection(&bsc->origin, szStatusText);

    return bsc->refused;
}

static HRESULT WINAPI bsc_OnStopBinding(
        IBindStatusCallback* iface,
        HRESULT hresult,
        LPCWSTR szError)
{
    bsc_t *This = impl_from_IBindStatusCallback(iface);
    HRESULT hr = S_OK;

    TRACE("%p, %#lx, %s.\n", iface, hresult, debugstr_w(szError));

    if(This->binding) {
        IBinding_Release(This->binding);
        This->binding = NULL;
    }

    if(This->obj && SUCCEEDED(hresult) && SUCCEEDED(This->refused)) {
        HGLOBAL hglobal;
        hr = GetHGlobalFromStream(This->memstream, &hglobal);
        if(SUCCEEDED(hr))
        {
            DWORD len = GlobalSize(hglobal);
            char *ptr = GlobalLock(hglobal);

            This->hres = This->onDataAvailable(This->obj, ptr, len);

            GlobalUnlock(hglobal);
        }
    }

    return hr;
}

static HRESULT WINAPI bsc_GetBindInfo(
        IBindStatusCallback* iface,
        DWORD* grfBINDF,
        BINDINFO* pbindinfo)
{
    bsc_t *bsc = impl_from_IBindStatusCallback(iface);

    *grfBINDF = BINDF_GETNEWESTVERSION|BINDF_PULLDATA|BINDF_RESYNCHRONIZE|BINDF_PRAGMA_NO_CACHE;
    if (is_untrusted(bsc->origin.safety_options))
        pbindinfo->dwOptions |= BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS;

    return S_OK;
}

static HRESULT WINAPI bsc_OnDataAvailable(
        IBindStatusCallback* iface,
        DWORD grfBSCF,
        DWORD dwSize,
        FORMATETC* pformatetc,
        STGMEDIUM* pstgmed)
{
    bsc_t *bsc = impl_from_IBindStatusCallback(iface);
    BYTE buf[4096];
    DWORD read, written;
    HRESULT hr;

    TRACE("%p, %lx, %lu, %p, %p.\n", iface, grfBSCF, dwSize, pformatetc, pstgmed);

    if (FAILED(bsc->refused))
        return bsc->refused;

    do
    {
        hr = IStream_Read(pstgmed->pstm, buf, sizeof(buf), &read);
        if(FAILED(hr))
            break;

        hr = IStream_Write(bsc->memstream, buf, read, &written);
    } while(SUCCEEDED(hr) && written != 0 && read != 0);

    return S_OK;
}

static HRESULT WINAPI bsc_OnObjectAvailable(
        IBindStatusCallback* iface,
        REFIID riid,
        IUnknown* punk)
{
    return S_OK;
}

static const struct IBindStatusCallbackVtbl bsc_vtbl =
{
    bsc_QueryInterface,
    bsc_AddRef,
    bsc_Release,
    bsc_OnStartBinding,
    bsc_GetPriority,
    bsc_OnLowResource,
    bsc_OnProgress,
    bsc_OnStopBinding,
    bsc_GetBindInfo,
    bsc_OnDataAvailable,
    bsc_OnObjectAvailable
};

static HRESULT WINAPI bsc_redirect_QueryInterface(IBindCallbackRedirect *iface, REFIID riid, void **obj)
{
    bsc_t *bsc = impl_from_IBindCallbackRedirect(iface);
    return IBindStatusCallback_QueryInterface(&bsc->IBindStatusCallback_iface, riid, obj);
}

static ULONG WINAPI bsc_redirect_AddRef(IBindCallbackRedirect *iface)
{
    bsc_t *bsc = impl_from_IBindCallbackRedirect(iface);
    return IBindStatusCallback_AddRef(&bsc->IBindStatusCallback_iface);
}

static ULONG WINAPI bsc_redirect_Release(IBindCallbackRedirect *iface)
{
    bsc_t *bsc = impl_from_IBindCallbackRedirect(iface);
    return IBindStatusCallback_Release(&bsc->IBindStatusCallback_iface);
}

/* The binding ends here, bind_url() starts the next one */
static HRESULT WINAPI bsc_redirect_Redirect(IBindCallbackRedirect *iface, const WCHAR *url, VARIANT_BOOL *cancel)
{
    bsc_t *bsc = impl_from_IBindCallbackRedirect(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_w(url), cancel);

    SysFreeString(bsc->location);
    bsc->location = SysAllocString(url);
    *cancel = VARIANT_TRUE;
    return S_OK;
}

static const IBindCallbackRedirectVtbl bsc_redirect_vtbl =
{
    bsc_redirect_QueryInterface,
    bsc_redirect_AddRef,
    bsc_redirect_Release,
    bsc_redirect_Redirect
};

HRESULT create_uri(IUri *base, const WCHAR *url, IUri **uri)
{
    WCHAR fileUrl[INTERNET_MAX_URL_LENGTH];
    HRESULT hr;

    TRACE("%s\n", debugstr_w(url));

    if (!PathIsURLW(url))
    {
        WCHAR fullpath[MAX_PATH];
        DWORD needed = ARRAY_SIZE(fileUrl);

        lstrcpynW(fileUrl, url, ARRAY_SIZE(fileUrl));
        UrlUnescapeW(fileUrl, NULL, NULL, URL_UNESCAPE_INPLACE);

        if (!PathSearchAndQualifyW(fileUrl, fullpath, ARRAY_SIZE(fullpath)))
        {
            WARN("can't find path\n");
            return E_FAIL;
        }

        if (FAILED(UrlApplySchemeW(fullpath, fileUrl, &needed, URL_APPLY_GUESSSCHEME | URL_APPLY_GUESSFILE |
                URL_APPLY_DEFAULT)))
        {
            ERR("Failed to apply url scheme.\n");
            return E_FAIL;
        }
        url = fileUrl;
    }

    hr = CreateUri(url, Uri_CREATE_ALLOW_RELATIVE | Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME, 0, uri);
    if (hr == S_OK && base)
    {
        IUri *rebased_uri;

        hr = CoInternetCombineIUri(base, *uri, 0, &rebased_uri, 0);
        IUri_Release(*uri);
        *uri = rebased_uri;
    }

    return hr;
}

/* The address of something to load, if it can be loaded */
HRESULT create_uri_for_origin(const struct load_origin *origin, IUri *base, const WCHAR *url, IUri **uri)
{
    HRESULT hr;

    *uri = NULL;

    /* A relative address is one on the server of the page, not a file in the current directory */
    if (is_untrusted(origin->safety_options) && origin->uri && url && PathIsRelativeW(url))
        hr = CoInternetCombineUrlEx(origin->uri, url, 0, uri, 0);
    else
        hr = create_uri(base, url, uri);
    if (FAILED(hr))
        return hr;

    if (FAILED(hr = check_load_origin(origin, *uri)))
    {
        IUri_Release(*uri);
        *uri = NULL;
    }

    return hr;
}

HRESULT create_moniker_from_url(LPCWSTR url, IMoniker **mon)
{
    HRESULT hr;
    IUri *uri;

    TRACE("%s\n", debugstr_w(url));

    if (FAILED(hr = create_uri(NULL, url, &uri)))
        return hr;

    hr = CreateURLMonikerEx2(NULL, uri, mon, 0);
    IUri_Release(uri);
    return hr;
}

/* The stream that a moniker of the caller returned, from the place where it stands to its end */
static HRESULT load_stream(bsc_t *bsc, IStream *stream)
{
    BYTE buf[4096] = {0};
    HGLOBAL hglobal;
    DWORD read;
    HRESULT hr;

    hr = CreateStreamOnHGlobal(NULL, TRUE, &bsc->memstream);
    if(FAILED(hr))
        return hr;

    do
    {
        read = 0;
        hr = IStream_Read(stream, buf, sizeof(buf), &read);
        /* It cannot have read more than it was asked for */
        if(SUCCEEDED(hr) && read > sizeof(buf))
            hr = STG_E_READFAULT;
        if(SUCCEEDED(hr) && read)
            hr = IStream_Write(bsc->memstream, buf, read, NULL);
    } while(SUCCEEDED(hr) && read);

    if(SUCCEEDED(hr))
        hr = GetHGlobalFromStream(bsc->memstream, &hglobal);
    if(FAILED(hr))
        return hr;

    bsc->hres = bsc->onDataAvailable(bsc->obj, GlobalLock(hglobal), GlobalSize(hglobal));
    GlobalUnlock(hglobal);

    return S_OK;
}

static HRESULT bind_moniker(IMoniker *mon, const struct load_origin *origin, HRESULT (*onDataAvailable)(void*,char*,DWORD),
        void *obj, bsc_t **ret, BSTR *location)
{
    bsc_t *bsc;
    IBindCtx *pbc;
    HRESULT hr;

    TRACE("%p\n", mon);

    hr = CreateBindCtx(0, &pbc);
    if(FAILED(hr))
        return hr;

    bsc = malloc(sizeof(bsc_t));

    bsc->IBindStatusCallback_iface.lpVtbl = &bsc_vtbl;
    bsc->IBindCallbackRedirect_iface.lpVtbl = &bsc_redirect_vtbl;
    bsc->ref = 1;
    bsc->obj = obj;
    bsc->onDataAvailable = onDataAvailable;
    bsc->binding = NULL;
    bsc->memstream = NULL;
    bsc->hres = S_OK;
    memset(&bsc->origin, 0, sizeof(bsc->origin));
    if (origin)
        bsc->origin = *origin;
    if (bsc->origin.uri)
        IUri_AddRef(bsc->origin.uri);
    bsc->refused = S_OK;
    bsc->location = NULL;

    hr = RegisterBindStatusCallback(pbc, &bsc->IBindStatusCallback_iface, NULL, 0);
    if(SUCCEEDED(hr))
    {
        IStream *stream = NULL;
        hr = IMoniker_BindToStorage(mon, pbc, NULL, &IID_IStream, (LPVOID*)&stream);
        /* A moniker of the caller can return its stream without any call of the callback. Only
           IPersistMoniker::Load passes such a moniker, all others are URL monikers */
        if(hr == S_OK && stream && !bsc->memstream)
            hr = load_stream(bsc, stream);
        if(stream)
            IStream_Release(stream);
        if(FAILED(bsc->refused))
            hr = bsc->refused;
    }
    IBindCtx_Release(pbc);

    if(FAILED(hr))
    {
        *location = bsc->location;
        bsc->location = NULL;
        IBindStatusCallback_Release(&bsc->IBindStatusCallback_iface);
        bsc = NULL;
    }

    *ret = bsc;
    return hr;
}

static HRESULT get_redirected_moniker(IMoniker *mon, const struct load_origin *origin, const WCHAR *location, IMoniker **ret)
{
    IUri *asked = NULL, *uri;
    IUriContainer *container;
    HRESULT hr;

    /* A moniker of the caller does not have to say what it asked for */
    if (FAILED(IMoniker_QueryInterface(mon, &IID_IUriContainer, (void **)&container)))
        return E_ACCESSDENIED;
    hr = IUriContainer_GetIUri(container, &asked);
    IUriContainer_Release(container);
    if (hr != S_OK || !asked)
        return E_ACCESSDENIED;

    hr = get_redirection(origin, asked, location, &uri);
    IUri_Release(asked);
    if (FAILED(hr))
        return hr;

    hr = CreateURLMonikerEx2(NULL, uri, ret, 0);
    IUri_Release(uri);
    return hr;
}

HRESULT bind_url(IMoniker *mon, const struct load_origin *origin, HRESULT (*onDataAvailable)(void*,char*,DWORD),
        void *obj, bsc_t **ret)
{
    unsigned int count = 0;
    IMoniker *next;
    HRESULT hr;

    IMoniker_AddRef(mon);
    for (;;)
    {
        BSTR location = NULL;

        hr = bind_moniker(mon, origin, onDataAvailable, obj, ret, &location);
        if (hr != INET_E_REDIRECT_FAILED || !origin || !is_untrusted(origin->safety_options)
                || ++count > MAX_REDIRECTIONS)
        {
            SysFreeString(location);
            break;
        }

        hr = get_redirected_moniker(mon, origin, location, &next);
        SysFreeString(location);
        if (FAILED(hr))
            break;
        IMoniker_Release(mon);
        mon = next;
    }
    IMoniker_Release(mon);

    return hr;
}

HRESULT detach_bsc(bsc_t *bsc)
{
    HRESULT hres;

    if(bsc->binding)
        IBinding_Abort(bsc->binding);

    bsc->obj = NULL;
    hres = bsc->hres;
    IBindStatusCallback_Release(&bsc->IBindStatusCallback_iface);

    return hres;
}

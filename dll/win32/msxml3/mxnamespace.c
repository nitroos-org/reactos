/*
 *    IMXNamespaceManager implementation
 *
 * Copyright 2011-2012 Nikolay Sivov for CodeWeavers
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

#include "msxml_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

struct ns
{
    BSTR prefix;
    BSTR uri;
};

struct nscontext
{
    struct list entry;

    struct ns *ns;
    int   count;
    int   max_alloc;
};

#define DEFAULT_PREFIX_ALLOC_COUNT 16

typedef struct
{
    DispatchEx dispex;
    IMXNamespaceManager   IMXNamespaceManager_iface;
    IVBMXNamespaceManager IVBMXNamespaceManager_iface;
    LONG ref;

    struct list ctxts;

    VARIANT_BOOL override;
} namespacemanager;

static inline namespacemanager *impl_from_IMXNamespaceManager( IMXNamespaceManager *iface )
{
    return CONTAINING_RECORD(iface, namespacemanager, IMXNamespaceManager_iface);
}

static inline namespacemanager *impl_from_IVBMXNamespaceManager( IVBMXNamespaceManager *iface )
{
    return CONTAINING_RECORD(iface, namespacemanager, IVBMXNamespaceManager_iface);
}

static HRESULT add_prefix(struct nscontext *ctxt, const WCHAR *prefix, const WCHAR *uri)
{
    struct ns *ns;

    if (ctxt->count == ctxt->max_alloc)
    {
        if (!(ns = realloc(ctxt->ns, 2 * ctxt->max_alloc * sizeof(*ns))))
            return E_OUTOFMEMORY;
        ctxt->ns = ns;
        ctxt->max_alloc *= 2;
    }

    ns = &ctxt->ns[ctxt->count];
    ns->prefix = SysAllocString(prefix);
    ns->uri = SysAllocString(uri);
    if (!ns->prefix || (uri && !ns->uri))
    {
        SysFreeString(ns->prefix);
        SysFreeString(ns->uri);
        return E_OUTOFMEMORY;
    }
    ctxt->count++;

    return S_OK;
}

static HRESULT declare_prefix(namespacemanager *This, const WCHAR *prefix, const WCHAR *uri)
{
    struct nscontext *ctxt = LIST_ENTRY(list_head(&This->ctxts), struct nscontext, entry);
    static const WCHAR emptyW[] = {0};
    struct ns *ns;
    int i;

    if (!prefix) prefix = emptyW;

    ns = NULL;
    for (i = 0; i < ctxt->count; i++)
        if (!wcscmp(ctxt->ns[i].prefix, prefix))
        {
            ns = &ctxt->ns[i];
            break;
        }

    if (ns)
    {
        if (This->override == VARIANT_TRUE)
        {
            SysFreeString(ns->uri);
            ns->uri = SysAllocString(uri);
            return S_FALSE;
        }
        else
            return E_FAIL;
    }

    return add_prefix(ctxt, prefix, uri);
}

/* returned stored pointer, caller needs to copy it */
static HRESULT get_declared_prefix_idx(const struct nscontext *ctxt, LONG index, BSTR *prefix)
{
    *prefix = NULL;

    if (index >= ctxt->count || index < 0) return E_FAIL;

    if (index > 0) index = ctxt->count - index;
    *prefix = ctxt->ns[index].prefix;

    return S_OK;
}

/* returned stored pointer, caller needs to copy it */
static HRESULT get_declared_prefix_uri(const struct list *ctxts, const WCHAR *uri, BSTR *prefix)
{
    struct nscontext *ctxt;

    LIST_FOR_EACH_ENTRY(ctxt, ctxts, struct nscontext, entry)
    {
        int i;
        for (i = 0; i < ctxt->count; i++)
            if (!wcscmp(ctxt->ns[i].uri, uri))
            {
                *prefix = ctxt->ns[i].prefix;
                return S_OK;
            }
    }

    *prefix = NULL;
    return E_FAIL;
}

static HRESULT get_uri_from_prefix(const struct nscontext *ctxt, const WCHAR *prefix, BSTR *uri)
{
    int i;

    for (i = 0; i < ctxt->count; i++)
        if (!wcscmp(ctxt->ns[i].prefix, prefix))
        {
            *uri = ctxt->ns[i].uri;
            return S_OK;
        }

    *uri = NULL;
    return S_FALSE;
}

static struct nscontext* alloc_ns_context(void)
{
    struct nscontext *ctxt;

    ctxt = malloc(sizeof(*ctxt));
    if (!ctxt) return NULL;

    ctxt->count = 0;
    ctxt->max_alloc = DEFAULT_PREFIX_ALLOC_COUNT;
    ctxt->ns = malloc(ctxt->max_alloc * sizeof(*ctxt->ns));
    if (!ctxt->ns)
    {
        free(ctxt);
        return NULL;
    }

    /* first allocated prefix is always 'xml' */
    ctxt->ns[0].prefix = SysAllocString(L"xml");
    ctxt->ns[0].uri = SysAllocString(L"http://www.w3.org/XML/1998/namespace");
    ctxt->count++;
    if (!ctxt->ns[0].prefix || !ctxt->ns[0].uri)
    {
        free(ctxt->ns);
        free(ctxt);
        return NULL;
    }

    return ctxt;
}

static void free_ns_context(struct nscontext *ctxt)
{
    int i;

    for (i = 0; i < ctxt->count; i++)
    {
        SysFreeString(ctxt->ns[i].prefix);
        SysFreeString(ctxt->ns[i].uri);
    }

    free(ctxt->ns);
    free(ctxt);
}

struct prefixes
{
    DispatchEx dispex;
    IMXNamespacePrefixes IMXNamespacePrefixes_iface;
    LONG refcount;

    BSTR *names;
    LONG count;
    LONG capacity;
};

static inline struct prefixes *impl_from_IMXNamespacePrefixes(IMXNamespacePrefixes *iface)
{
    return CONTAINING_RECORD(iface, struct prefixes, IMXNamespacePrefixes_iface);
}

static HRESULT WINAPI prefixes_QueryInterface(IMXNamespacePrefixes *iface, REFIID riid, void **obj)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IMXNamespacePrefixes))
    {
        *obj = iface;
    }
    else if (dispex_query_interface(&prefixes->dispex, riid, obj))
    {
        return *obj ? S_OK : E_NOINTERFACE;
    }
    else
    {
        TRACE("interface %s not implemented\n", debugstr_guid(riid));
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IMXNamespacePrefixes_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI prefixes_AddRef(IMXNamespacePrefixes *iface)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    ULONG refcount = InterlockedIncrement(&prefixes->refcount);

    TRACE("%p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static ULONG WINAPI prefixes_Release(IMXNamespacePrefixes *iface)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    ULONG refcount = InterlockedDecrement(&prefixes->refcount);
    LONG i;

    TRACE("%p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        for (i = 0; i < prefixes->count; i++)
            SysFreeString(prefixes->names[i]);
        free(prefixes->names);
        free(prefixes);
    }

    return refcount;
}

static HRESULT WINAPI prefixes_GetTypeInfoCount(IMXNamespacePrefixes *iface, UINT *count)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    return IDispatchEx_GetTypeInfoCount(&prefixes->dispex.IDispatchEx_iface, count);
}

static HRESULT WINAPI prefixes_GetTypeInfo(IMXNamespacePrefixes *iface, UINT index, LCID lcid, ITypeInfo **ti)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    return IDispatchEx_GetTypeInfo(&prefixes->dispex.IDispatchEx_iface, index, lcid, ti);
}

static HRESULT WINAPI prefixes_GetIDsOfNames(IMXNamespacePrefixes *iface, REFIID riid,
        LPOLESTR *names, UINT count, LCID lcid, DISPID *dispid)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    return IDispatchEx_GetIDsOfNames(&prefixes->dispex.IDispatchEx_iface, riid, names, count, lcid, dispid);
}

static HRESULT WINAPI prefixes_Invoke(IMXNamespacePrefixes *iface, DISPID dispid, REFIID riid, LCID lcid,
        WORD flags, DISPPARAMS *params, VARIANT *result, EXCEPINFO *ei, UINT *argerr)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);
    return IDispatchEx_Invoke(&prefixes->dispex.IDispatchEx_iface, dispid, riid, lcid, flags, params,
            result, ei, argerr);
}

static HRESULT WINAPI prefixes_get_item(IMXNamespacePrefixes *iface, LONG index, BSTR *prefix)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);

    TRACE("%p, %ld, %p.\n", iface, index, prefix);

    if (!prefix)
        return E_INVALIDARG;

    *prefix = NULL;

    if (index < 0 || index >= prefixes->count)
        return E_FAIL;

    *prefix = SysAllocString(prefixes->names[index]);
    return *prefix ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI prefixes_get_length(IMXNamespacePrefixes *iface, LONG *length)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes(iface);

    TRACE("%p, %p.\n", iface, length);

    if (!length)
        return E_INVALIDARG;

    *length = prefixes->count;
    return S_OK;
}

static HRESULT prefixes_get_enum_item(IUnknown *iface, LONG index, VARIANT *item)
{
    struct prefixes *prefixes = impl_from_IMXNamespacePrefixes((IMXNamespacePrefixes *)iface);

    if (index < 0 || index >= prefixes->count)
        return S_FALSE;

    V_VT(item) = VT_BSTR;
    return IMXNamespacePrefixes_get_item((IMXNamespacePrefixes *)iface, index, &V_BSTR(item));
}

static const struct enumvariant_funcs prefixes_enumvariant =
{
    prefixes_get_enum_item,
    NULL
};

static HRESULT WINAPI prefixes_get__newEnum(IMXNamespacePrefixes *iface, IUnknown **enumv)
{
    TRACE("%p, %p.\n", iface, enumv);

    return create_enumvariant((IUnknown *)iface, TRUE, &prefixes_enumvariant, (IEnumVARIANT **)enumv);
}

static const IMXNamespacePrefixesVtbl prefixes_vtbl =
{
    prefixes_QueryInterface,
    prefixes_AddRef,
    prefixes_Release,
    prefixes_GetTypeInfoCount,
    prefixes_GetTypeInfo,
    prefixes_GetIDsOfNames,
    prefixes_Invoke,
    prefixes_get_item,
    prefixes_get_length,
    prefixes_get__newEnum
};

/* The type information has the default property as a property only, callers use it as a method too. */
static HRESULT prefixes_invoke(IUnknown *iface, DISPID id, LCID lcid, WORD flags, DISPPARAMS *params,
        VARIANT *res, EXCEPINFO *ei)
{
    VARIANT index;
    HRESULT hr;
    BSTR name;

    TRACE("%p, %ld, %lx, %x, %p, %p, %p.\n", iface, id, lcid, flags, params, res, ei);

    if (id != DISPID_VALUE || flags != DISPATCH_METHOD)
        return DISP_E_UNKNOWNNAME;

    if (params->cArgs != 1 || params->cNamedArgs)
        return DISP_E_BADPARAMCOUNT;

    VariantInit(&index);
    if (FAILED(hr = VariantChangeType(&index, params->rgvarg, 0, VT_I4)))
        return hr;

    hr = IMXNamespacePrefixes_get_item((IMXNamespacePrefixes *)iface, V_I4(&index), &name);
    if (SUCCEEDED(hr) && res)
    {
        V_VT(res) = VT_BSTR;
        V_BSTR(res) = name;
    }
    else
    {
        SysFreeString(name);
    }

    return hr;
}

static const dispex_static_data_vtbl_t prefixes_dispex_vtbl =
{
    NULL,
    prefixes_invoke
};

static const tid_t prefixes_iface_tids[] =
{
    IMXNamespacePrefixes_tid,
    0
};

static dispex_static_data_t prefixes_dispex =
{
    &prefixes_dispex_vtbl,
    IMXNamespacePrefixes_tid,
    NULL,
    prefixes_iface_tids
};

static HRESULT create_prefixes(struct prefixes **ret)
{
    struct prefixes *prefixes;

    if (!(prefixes = calloc(1, sizeof(*prefixes))))
        return E_OUTOFMEMORY;

    prefixes->IMXNamespacePrefixes_iface.lpVtbl = &prefixes_vtbl;
    prefixes->refcount = 1;
    init_dispex(&prefixes->dispex, (IUnknown *)&prefixes->IMXNamespacePrefixes_iface, &prefixes_dispex);

    *ret = prefixes;
    return S_OK;
}

static bool prefixes_has(const struct prefixes *prefixes, const WCHAR *name)
{
    LONG i;

    for (i = 0; i < prefixes->count; i++)
    {
        if (!wcscmp(prefixes->names[i], name))
            return true;
    }
    return false;
}

static void prefixes_remove(struct prefixes *prefixes, const WCHAR *name)
{
    LONG i;

    for (i = 0; i < prefixes->count; i++)
    {
        if (!wcscmp(prefixes->names[i], name))
        {
            SysFreeString(prefixes->names[i]);
            prefixes->count--;
            memmove(&prefixes->names[i], &prefixes->names[i + 1], (prefixes->count - i) * sizeof(*prefixes->names));
            return;
        }
    }
}

static HRESULT prefixes_append(struct prefixes *prefixes, const WCHAR *name)
{
    if (prefixes->count == prefixes->capacity)
    {
        LONG capacity = max(prefixes->capacity * 2, 8);
        BSTR *names = realloc(prefixes->names, capacity * sizeof(*names));

        if (!names)
            return E_OUTOFMEMORY;
        prefixes->names = names;
        prefixes->capacity = capacity;
    }

    if (!(prefixes->names[prefixes->count] = SysAllocString(name)))
        return E_OUTOFMEMORY;
    prefixes->count++;
    return S_OK;
}

static HRESULT WINAPI namespacemanager_QueryInterface(IMXNamespaceManager *iface, REFIID riid, void **ppvObject)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_QueryInterface(&This->IVBMXNamespaceManager_iface, riid, ppvObject);
}

static ULONG WINAPI namespacemanager_AddRef(IMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_AddRef(&This->IVBMXNamespaceManager_iface);
}

static ULONG WINAPI namespacemanager_Release(IMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_Release(&This->IVBMXNamespaceManager_iface);
}

static HRESULT WINAPI namespacemanager_putAllowOverride(IMXNamespaceManager *iface,
    VARIANT_BOOL override)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_put_allowOverride(&This->IVBMXNamespaceManager_iface, override);
}

static HRESULT WINAPI namespacemanager_getAllowOverride(IMXNamespaceManager *iface,
    VARIANT_BOOL *override)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_get_allowOverride(&This->IVBMXNamespaceManager_iface, override);
}

static HRESULT WINAPI namespacemanager_reset(IMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_reset(&This->IVBMXNamespaceManager_iface);
}

static HRESULT WINAPI namespacemanager_pushContext(IMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_pushContext(&This->IVBMXNamespaceManager_iface);
}

static HRESULT WINAPI namespacemanager_pushNodeContext(IMXNamespaceManager *iface,
    IXMLDOMNode *node, VARIANT_BOOL deep)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_pushNodeContext(&This->IVBMXNamespaceManager_iface, node, deep);
}

static HRESULT WINAPI namespacemanager_popContext(IMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    return IVBMXNamespaceManager_popContext(&This->IVBMXNamespaceManager_iface);
}

static HRESULT WINAPI namespacemanager_declarePrefix(IMXNamespaceManager *iface,
    const WCHAR *prefix, const WCHAR *namespaceURI)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );

    TRACE("(%p)->(%s %s)\n", This, debugstr_w(prefix), debugstr_w(namespaceURI));

    if (prefix && (!wcscmp(prefix, L"xml") || !wcscmp(prefix, L"xmlns") || !namespaceURI))
        return E_INVALIDARG;

    return declare_prefix(This, prefix, namespaceURI);
}

static HRESULT WINAPI namespacemanager_getDeclaredPrefix(IMXNamespaceManager *iface,
    LONG index, WCHAR *prefix, int *prefix_len)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    struct nscontext *ctxt;
    HRESULT hr;
    BSTR prfx;

    TRACE("%p, %ld, %p, %p.\n", This, index, prefix, prefix_len);

    if (!prefix_len) return E_POINTER;

    ctxt = LIST_ENTRY(list_head(&This->ctxts), struct nscontext, entry);
    hr = get_declared_prefix_idx(ctxt, index, &prfx);
    if (hr != S_OK) return hr;

    if (prefix)
    {
        if (*prefix_len < (INT)SysStringLen(prfx)) return E_XML_BUFFERTOOSMALL;
        lstrcpyW(prefix, prfx);
    }

    *prefix_len = SysStringLen(prfx);

    return S_OK;
}

static HRESULT WINAPI namespacemanager_getPrefix(IMXNamespaceManager *iface,
    const WCHAR *uri, LONG index, WCHAR *prefix, int *prefix_len)
{
    namespacemanager *manager = impl_from_IMXNamespaceManager(iface);
    HRESULT hr;
    BSTR prfx;

    TRACE("%p, %s, %ld, %p, %p.\n", iface, debugstr_w(uri), index, prefix, prefix_len);

    if (!uri || !*uri || !prefix_len) return E_INVALIDARG;

    hr = get_declared_prefix_uri(&manager->ctxts, uri, &prfx);
    if (hr == S_OK)
    {
        /* TODO: figure out what index argument is for */
        if (index) return E_FAIL;

        if (prefix)
        {
            if (*prefix_len < (INT)SysStringLen(prfx)) return E_XML_BUFFERTOOSMALL;
            lstrcpyW(prefix, prfx);
        }

        *prefix_len = SysStringLen(prfx);
        TRACE("prefix=%s\n", debugstr_w(prfx));
    }

    return hr;
}

/* Declares the prefixes that an element declares, if the context does not have them yet. */
static HRESULT declare_node_prefixes(struct nscontext *ctxt, IXMLDOMNode *node)
{
    IXMLDOMNamedNodeMap *attributes = NULL;
    BSTR name, uri, declared;
    IXMLDOMNode *attribute;
    const WCHAR *prefix;
    HRESULT hr;

    hr = IXMLDOMNode_get_attributes(node, &attributes);
    if (FAILED(hr) || !attributes)
        return hr;

    while (IXMLDOMNamedNodeMap_nextNode(attributes, &attribute) == S_OK)
    {
        name = uri = NULL;
        prefix = NULL;

        hr = IXMLDOMNode_get_nodeName(attribute, &name);
        if (SUCCEEDED(hr) && name)
        {
            if (!wcscmp(name, L"xmlns"))
                prefix = L"";
            else if (!wcsncmp(name, L"xmlns:", 6))
                prefix = name + 6;
        }

        if (prefix && wcscmp(prefix, L"xml") && get_uri_from_prefix(ctxt, prefix, &declared) != S_OK)
        {
            hr = IXMLDOMNode_get_text(attribute, &uri);
            if (SUCCEEDED(hr))
                hr = add_prefix(ctxt, prefix, uri ? uri : L"");
        }

        SysFreeString(uri);
        SysFreeString(name);
        IXMLDOMNode_Release(attribute);
        if (FAILED(hr))
            break;
    }

    IXMLDOMNamedNodeMap_Release(attributes);
    return FAILED(hr) ? hr : S_OK;
}

/* The prefixes of a node, and with 'deep' the ones of the nodes around it. */
static HRESULT declare_context_prefixes(struct nscontext *ctxt, IXMLDOMNode *node, bool deep)
{
    IXMLDOMNode *parent;
    HRESULT hr;

    IXMLDOMNode_AddRef(node);
    for (;;)
    {
        hr = declare_node_prefixes(ctxt, node);
        parent = NULL;
        if (SUCCEEDED(hr) && deep)
            hr = IXMLDOMNode_get_parentNode(node, &parent);
        IXMLDOMNode_Release(node);
        if (FAILED(hr) || !parent)
            break;
        node = parent;
    }

    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI namespacemanager_getURI(IMXNamespaceManager *iface,
    const WCHAR *prefix, IXMLDOMNode *node, WCHAR *uri, int *uri_len)
{
    namespacemanager *This = impl_from_IMXNamespaceManager( iface );
    struct nscontext *ctxt, *node_ctxt = NULL;
    HRESULT hr;
    BSTR urib;

    TRACE("(%p)->(%s %p %p %p)\n", This, debugstr_w(prefix), node, uri, uri_len);

    if (!prefix) return E_INVALIDARG;
    if (!uri_len) return E_POINTER;

    if (node)
    {
        if (!(node_ctxt = alloc_ns_context()))
            return E_OUTOFMEMORY;

        if (FAILED(hr = declare_context_prefixes(node_ctxt, node, true)))
        {
            free_ns_context(node_ctxt);
            return hr;
        }
        ctxt = node_ctxt;
    }
    else
    {
        ctxt = LIST_ENTRY(list_head(&This->ctxts), struct nscontext, entry);
    }

    hr = get_uri_from_prefix(ctxt, prefix, &urib);
    if (hr == S_OK && uri && *uri_len < (INT)SysStringLen(urib))
    {
        hr = E_XML_BUFFERTOOSMALL;
    }
    else
    {
        if (uri)
            lstrcpyW(uri, urib ? urib : L"");
        *uri_len = SysStringLen(urib);
    }

    if (node_ctxt)
        free_ns_context(node_ctxt);

    return hr;
}

static const struct IMXNamespaceManagerVtbl MXNamespaceManagerVtbl =
{
    namespacemanager_QueryInterface,
    namespacemanager_AddRef,
    namespacemanager_Release,
    namespacemanager_putAllowOverride,
    namespacemanager_getAllowOverride,
    namespacemanager_reset,
    namespacemanager_pushContext,
    namespacemanager_pushNodeContext,
    namespacemanager_popContext,
    namespacemanager_declarePrefix,
    namespacemanager_getDeclaredPrefix,
    namespacemanager_getPrefix,
    namespacemanager_getURI
};

static HRESULT WINAPI vbnamespacemanager_QueryInterface(IVBMXNamespaceManager *iface, REFIID riid, void **obj)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), obj);

    if ( IsEqualGUID( riid, &IID_IMXNamespaceManager) ||
         IsEqualGUID( riid, &IID_IUnknown) )
    {
        *obj = &This->IMXNamespaceManager_iface;
    }
    else if ( IsEqualGUID( riid, &IID_IVBMXNamespaceManager) ||
              IsEqualGUID( riid, &IID_IDispatch) )
    {
        *obj = &This->IVBMXNamespaceManager_iface;
    }
    else if (dispex_query_interface(&This->dispex, riid, obj))
    {
        return *obj ? S_OK : E_NOINTERFACE;
    }
    else
    {
        TRACE("Unsupported interface %s\n", debugstr_guid(riid));
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IVBMXNamespaceManager_AddRef( iface );

    return S_OK;
}

static ULONG WINAPI vbnamespacemanager_AddRef(IVBMXNamespaceManager *iface)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    ULONG ref = InterlockedIncrement(&manager->ref);
    TRACE("%p, refcount %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI vbnamespacemanager_Release(IVBMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    ULONG ref = InterlockedDecrement( &This->ref );

    TRACE("%p, refcount %lu.\n", iface, ref);

    if (!ref)
    {
        struct nscontext *ctxt, *ctxt2;

        LIST_FOR_EACH_ENTRY_SAFE(ctxt, ctxt2, &This->ctxts, struct nscontext, entry)
        {
            list_remove(&ctxt->entry);
            free_ns_context(ctxt);
        }

        free(This);
    }

    return ref;
}

static HRESULT WINAPI vbnamespacemanager_GetTypeInfoCount(IVBMXNamespaceManager *iface, UINT *pctinfo)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    return IDispatchEx_GetTypeInfoCount(&This->dispex.IDispatchEx_iface, pctinfo);
}

static HRESULT WINAPI vbnamespacemanager_GetTypeInfo(IVBMXNamespaceManager *iface, UINT iTInfo,
        LCID lcid, ITypeInfo **ppTInfo)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    return IDispatchEx_GetTypeInfo(&This->dispex.IDispatchEx_iface,
        iTInfo, lcid, ppTInfo);
}

static HRESULT WINAPI vbnamespacemanager_GetIDsOfNames(IVBMXNamespaceManager *iface, REFIID riid,
        LPOLESTR *rgszNames, UINT cNames, LCID lcid, DISPID *rgDispId)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    return IDispatchEx_GetIDsOfNames(&This->dispex.IDispatchEx_iface,
        riid, rgszNames, cNames, lcid, rgDispId);
}

static HRESULT WINAPI vbnamespacemanager_Invoke(IVBMXNamespaceManager *iface, DISPID dispIdMember, REFIID riid,
        LCID lcid, WORD wFlags, DISPPARAMS *pDispParams, VARIANT *pVarResult,
        EXCEPINFO *pExcepInfo, UINT *puArgErr)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    return IDispatchEx_Invoke(&This->dispex.IDispatchEx_iface,
        dispIdMember, riid, lcid, wFlags, pDispParams, pVarResult, pExcepInfo, puArgErr);
}

static HRESULT WINAPI vbnamespacemanager_put_allowOverride(IVBMXNamespaceManager *iface,
    VARIANT_BOOL override)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );

    TRACE("(%p)->(%d)\n", This, override);
    This->override = override;

    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_get_allowOverride(IVBMXNamespaceManager *iface,
    VARIANT_BOOL *override)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );

    TRACE("(%p)->(%p)\n", This, override);

    if (!override) return E_POINTER;
    *override = This->override;

    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_reset(IVBMXNamespaceManager *iface)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    struct nscontext *ctxt, *next, *first;

    TRACE("%p.\n", iface);

    if (!(first = alloc_ns_context()))
        return E_OUTOFMEMORY;

    LIST_FOR_EACH_ENTRY_SAFE(ctxt, next, &manager->ctxts, struct nscontext, entry)
    {
        list_remove(&ctxt->entry);
        free_ns_context(ctxt);
    }
    list_add_head(&manager->ctxts, &first->entry);

    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_pushContext(IVBMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    struct nscontext *ctxt;

    TRACE("(%p)\n", This);

    ctxt = alloc_ns_context();
    if (!ctxt) return E_OUTOFMEMORY;

    list_add_head(&This->ctxts, &ctxt->entry);

    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_pushNodeContext(IVBMXNamespaceManager *iface,
    IXMLDOMNode *node, VARIANT_BOOL deep)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    struct nscontext *ctxt;
    HRESULT hr;

    TRACE("%p, %p, %d.\n", iface, node, deep);

    if (!node)
        return E_INVALIDARG;

    if (!(ctxt = alloc_ns_context()))
        return E_OUTOFMEMORY;

    if (FAILED(hr = declare_context_prefixes(ctxt, node, deep != VARIANT_FALSE)))
    {
        free_ns_context(ctxt);
        return hr;
    }

    list_add_head(&manager->ctxts, &ctxt->entry);
    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_popContext(IVBMXNamespaceManager *iface)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    const struct list *next;
    struct nscontext *ctxt;

    TRACE("(%p)\n", This);

    next = list_next(&This->ctxts, list_head(&This->ctxts));
    if (!next) return E_FAIL;

    ctxt = LIST_ENTRY(list_head(&This->ctxts), struct nscontext, entry);
    list_remove(list_head(&This->ctxts));

    free_ns_context(ctxt);

    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_declarePrefix(IVBMXNamespaceManager *iface,
    BSTR prefix, BSTR namespaceURI)
{
    namespacemanager *This = impl_from_IVBMXNamespaceManager( iface );
    return IMXNamespaceManager_declarePrefix(&This->IMXNamespaceManager_iface, prefix, namespaceURI);
}

static HRESULT WINAPI vbnamespacemanager_getDeclaredPrefixes(IVBMXNamespaceManager *iface,
    IMXNamespacePrefixes** prefixes)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    struct prefixes *object;
    struct nscontext *ctxt;
    HRESULT hr;
    int i;

    TRACE("%p, %p.\n", iface, prefixes);

    if (!prefixes)
        return E_POINTER;

    *prefixes = NULL;
    if (FAILED(hr = create_prefixes(&object)))
        return hr;

    /* From the oldest to the newest one. A prefix that is declared again has the place of its last declaration. */
    LIST_FOR_EACH_ENTRY_REV(ctxt, &manager->ctxts, struct nscontext, entry)
    {
        for (i = 0; i < ctxt->count && SUCCEEDED(hr); i++)
        {
            if (!wcscmp(ctxt->ns[i].prefix, L"xml"))
                continue;
            prefixes_remove(object, ctxt->ns[i].prefix);
            hr = prefixes_append(object, ctxt->ns[i].prefix);
        }
    }
    if (SUCCEEDED(hr))
        hr = prefixes_append(object, L"xml");

    if (FAILED(hr))
        IMXNamespacePrefixes_Release(&object->IMXNamespacePrefixes_iface);
    else
        *prefixes = &object->IMXNamespacePrefixes_iface;
    return hr;
}

static HRESULT WINAPI vbnamespacemanager_getPrefixes(IVBMXNamespaceManager *iface,
    BSTR namespaceURI, IMXNamespacePrefixes** prefixes)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    struct prefixes *object;
    struct nscontext *ctxt;
    HRESULT hr;
    int i;

    TRACE("%p, %s, %p.\n", iface, debugstr_w(namespaceURI), prefixes);

    if (!namespaceURI || !prefixes)
        return E_INVALIDARG;

    *prefixes = NULL;
    if (FAILED(hr = create_prefixes(&object)))
        return hr;

    LIST_FOR_EACH_ENTRY_REV(ctxt, &manager->ctxts, struct nscontext, entry)
    {
        for (i = 0; i < ctxt->count && SUCCEEDED(hr); i++)
        {
            if (ctxt->ns[i].uri && !wcscmp(ctxt->ns[i].uri, namespaceURI) && !prefixes_has(object, ctxt->ns[i].prefix))
                hr = prefixes_append(object, ctxt->ns[i].prefix);
        }
    }

    if (FAILED(hr))
        IMXNamespacePrefixes_Release(&object->IMXNamespacePrefixes_iface);
    else
        *prefixes = &object->IMXNamespacePrefixes_iface;
    return hr;
}

static HRESULT return_prefix_uri(const struct nscontext *ctxt, const WCHAR *prefix, VARIANT *uri)
{
    BSTR str;

    if (get_uri_from_prefix(ctxt, prefix ? prefix : L"", &str) != S_OK)
        return S_FALSE;

    V_VT(uri) = VT_BSTR;
    V_BSTR(uri) = SysAllocString(str ? str : L"");
    return S_OK;
}

static HRESULT WINAPI vbnamespacemanager_getURI(IVBMXNamespaceManager *iface,
    BSTR prefix, VARIANT* uri)
{
    namespacemanager *manager = impl_from_IVBMXNamespaceManager(iface);
    struct nscontext *ctxt;

    TRACE("%p, %s, %p.\n", iface, debugstr_w(prefix), uri);

    if (!uri)
        return E_INVALIDARG;

    LIST_FOR_EACH_ENTRY(ctxt, &manager->ctxts, struct nscontext, entry)
    {
        if (return_prefix_uri(ctxt, prefix, uri) == S_OK)
            return V_BSTR(uri) ? S_OK : E_OUTOFMEMORY;
    }

    V_VT(uri) = VT_NULL;
    return S_FALSE;
}

static HRESULT WINAPI vbnamespacemanager_getURIFromNode(IVBMXNamespaceManager *iface,
    BSTR prefix, IXMLDOMNode *node, VARIANT *uri)
{
    struct nscontext *ctxt;
    HRESULT hr;

    TRACE("%p, %s, %p, %p.\n", iface, debugstr_w(prefix), node, uri);

    if (!node || !uri)
        return E_INVALIDARG;

    if (!(ctxt = alloc_ns_context()))
        return E_OUTOFMEMORY;

    hr = declare_context_prefixes(ctxt, node, true);
    if (SUCCEEDED(hr))
    {
        hr = return_prefix_uri(ctxt, prefix, uri);
        if (hr != S_OK)
            V_VT(uri) = VT_NULL;
        else if (!V_BSTR(uri))
            hr = E_OUTOFMEMORY;
    }

    free_ns_context(ctxt);
    return hr;
}

static const struct IVBMXNamespaceManagerVtbl VBMXNamespaceManagerVtbl =
{
    vbnamespacemanager_QueryInterface,
    vbnamespacemanager_AddRef,
    vbnamespacemanager_Release,
    vbnamespacemanager_GetTypeInfoCount,
    vbnamespacemanager_GetTypeInfo,
    vbnamespacemanager_GetIDsOfNames,
    vbnamespacemanager_Invoke,
    vbnamespacemanager_put_allowOverride,
    vbnamespacemanager_get_allowOverride,
    vbnamespacemanager_reset,
    vbnamespacemanager_pushContext,
    vbnamespacemanager_pushNodeContext,
    vbnamespacemanager_popContext,
    vbnamespacemanager_declarePrefix,
    vbnamespacemanager_getDeclaredPrefixes,
    vbnamespacemanager_getPrefixes,
    vbnamespacemanager_getURI,
    vbnamespacemanager_getURIFromNode
};

static const tid_t namespacemanager_iface_tids[] = {
    IVBMXNamespaceManager_tid,
    0
};

static dispex_static_data_t namespacemanager_dispex = {
    NULL,
    IVBMXNamespaceManager_tid,
    NULL,
    namespacemanager_iface_tids
};

HRESULT MXNamespaceManager_create(void **obj)
{
    namespacemanager *This;
    struct nscontext *ctxt;

    TRACE("(%p)\n", obj);

    This = malloc(sizeof(*This));
    if( !This )
        return E_OUTOFMEMORY;

    This->IMXNamespaceManager_iface.lpVtbl = &MXNamespaceManagerVtbl;
    This->IVBMXNamespaceManager_iface.lpVtbl = &VBMXNamespaceManagerVtbl;
    This->ref = 1;
    init_dispex(&This->dispex, (IUnknown*)&This->IVBMXNamespaceManager_iface, &namespacemanager_dispex);

    list_init(&This->ctxts);
    ctxt = alloc_ns_context();
    if (!ctxt)
    {
        free(This);
        return E_OUTOFMEMORY;
    }

    list_add_head(&This->ctxts, &ctxt->entry);

    This->override = VARIANT_TRUE;

    *obj = &This->IMXNamespaceManager_iface;

    TRACE("returning iface %p\n", *obj);

    return S_OK;
}

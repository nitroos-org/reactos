/*
 *    XPath/XSLPattern query result node list implementation
 *
 * Copyright 2005 Mike McCormack
 * Copyright 2007 Mikolaj Zalewski
 * Copyright 2010 Adam Martinson for CodeWeavers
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
#include <libxml/parser.h>
#include <libxml/xmlerror.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <libxml/xmlsave.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "msxml6.h"
#include "msxml2did.h"

#include "msxml_private.h"
#include "xpath.h"

#include "wine/debug.h"

/* This file implements the object returned by a XPath query. Note that this is
 * not the IXMLDOMNodeList returned by childNodes - it's implemented in nodelist.c.
 * They are different because the list returned by XPath queries:
 *  - is static - gives the results for the XML tree as it existed during the
 *    execution of the query
 *  - supports IXMLDOMSelection
 *
 */

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

typedef struct
{
    IEnumVARIANT IEnumVARIANT_iface;
    LONG ref;

    IUnknown *outer;
    BOOL own;

    LONG pos;

    const struct enumvariant_funcs *funcs;
} enumvariant;

struct selected_list
{
    struct domnode **nodes;
    LONG count;
    LONG pos;
};

typedef struct
{
    DispatchEx dispex;
    IXMLDOMSelection IXMLDOMSelection_iface;
    LONG refcount;
    /* What was asked, and from where; empty if the nodes do not come from a query */
    struct domnode *node;
    BSTR query;
    BSTR namespaces; /* the prefixes at that time */
    bool xpath;

    struct selected_list result;
    HRESULT status; /* of the query, if it was set later */

    IEnumVARIANT *enumvariant;
} domselection;

static HRESULT selection_get_item(IUnknown *iface, LONG index, VARIANT* item)
{
    V_VT(item) = VT_DISPATCH;
    return IXMLDOMSelection_get_item((IXMLDOMSelection*)iface, index, (IXMLDOMNode**)&V_DISPATCH(item));
}

static HRESULT selection_next(IUnknown *iface)
{
    IXMLDOMNode *node;
    HRESULT hr = IXMLDOMSelection_nextNode((IXMLDOMSelection*)iface, &node);
    if (hr == S_OK) IXMLDOMNode_Release(node);
    return hr;
}

static const struct enumvariant_funcs selection_enumvariant =
{
    selection_get_item,
    selection_next
};

static HRESULT select_nodes(struct domnode *node, const WCHAR *query, bool xpath,
        const struct domdoc_properties *properties, struct selected_list *list);
static dispex_static_data_t domselection_dispex;
static const struct IXMLDOMSelectionVtbl domselection_vtbl;
static void release_nodes(struct selected_list *list);
static struct domdoc_properties *get_properties(const struct domnode *node);

static inline domselection *impl_from_IXMLDOMSelection( IXMLDOMSelection *iface )
{
    return CONTAINING_RECORD(iface, domselection, IXMLDOMSelection_iface);
}

static inline enumvariant *impl_from_IEnumVARIANT( IEnumVARIANT *iface )
{
    return CONTAINING_RECORD(iface, enumvariant, IEnumVARIANT_iface);
}

static HRESULT WINAPI domselection_QueryInterface(IXMLDOMSelection *iface, REFIID riid, void **obj)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (!obj)
        return E_INVALIDARG;

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IXMLDOMNodeList) ||
        IsEqualGUID(riid, &IID_IXMLDOMSelection))
    {
        *obj = &selection->IXMLDOMSelection_iface;
    }
    else if (IsEqualGUID(riid, &IID_IEnumVARIANT))
    {
        if (!selection->enumvariant)
        {
            HRESULT hr = create_enumvariant((IUnknown *)iface, FALSE, &selection_enumvariant, &selection->enumvariant);
            if (FAILED(hr)) return hr;
        }

        return IEnumVARIANT_QueryInterface(selection->enumvariant, &IID_IEnumVARIANT, obj);
    }
    else if (dispex_query_interface(&selection->dispex, riid, obj))
    {
        return *obj ? S_OK : E_NOINTERFACE;
    }
    else
    {
        TRACE("interface %s not implemented\n", debugstr_guid(riid));
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IXMLDOMSelection_AddRef(iface);

    return S_OK;
}

static ULONG WINAPI domselection_AddRef(IXMLDOMSelection *iface)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    ULONG refcount = InterlockedIncrement(&selection->refcount);

    TRACE("%p, refcount %lu.\n", iface, refcount);

    return refcount;
}

static ULONG WINAPI domselection_Release(IXMLDOMSelection *iface)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    ULONG refcount = InterlockedDecrement(&selection->refcount);

    TRACE("%p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        if (selection->enumvariant)
            IEnumVARIANT_Release(selection->enumvariant);

        release_nodes(&selection->result);
        if (selection->node)
            domnode_release(selection->node);
        SysFreeString(selection->query);
        SysFreeString(selection->namespaces);
        free(selection);
    }

    return refcount;
}

static HRESULT WINAPI domselection_GetTypeInfoCount(IXMLDOMSelection *iface, UINT *count)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    return IDispatchEx_GetTypeInfoCount(&selection->dispex.IDispatchEx_iface, count);
}

static HRESULT WINAPI domselection_GetTypeInfo(IXMLDOMSelection *iface, UINT index, LCID lcid, ITypeInfo **ti)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    return IDispatchEx_GetTypeInfo(&selection->dispex.IDispatchEx_iface, index, lcid, ti);
}

static HRESULT WINAPI domselection_GetIDsOfNames(IXMLDOMSelection *iface, REFIID riid, LPOLESTR *names,
        UINT name_count, LCID lcid, DISPID *dispid)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    return IDispatchEx_GetIDsOfNames(&selection->dispex.IDispatchEx_iface, riid, names, name_count, lcid, dispid);
}

static HRESULT WINAPI domselection_Invoke(IXMLDOMSelection *iface, DISPID dispIdMember, REFIID riid,
        LCID lcid, WORD flags, DISPPARAMS *params, VARIANT *result, EXCEPINFO *ei, UINT *argerr)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    return IDispatchEx_Invoke(&selection->dispex.IDispatchEx_iface, dispIdMember, riid, lcid, flags,
            params, result, ei, argerr);
}

static HRESULT WINAPI domselection_get_item(IXMLDOMSelection *iface, LONG index, IXMLDOMNode **item)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %ld, %p.\n", iface, index, item);

    if (!item)
        return E_INVALIDARG;

    *item = NULL;

    if (FAILED(selection->status))
        return selection->status;

    if (index < 0 || index >= selection->result.count)
        return S_FALSE;

    selection->result.pos = index + 1;

    return create_node(selection->result.nodes[index], item);
}

static HRESULT WINAPI domselection_get_length(IXMLDOMSelection *iface, LONG *length)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %p.\n", iface, length);

    if (!length)
        return E_INVALIDARG;

    if (FAILED(selection->status))
        return selection->status;

    *length = selection->result.count;
    return S_OK;
}

static HRESULT WINAPI domselection_nextNode(IXMLDOMSelection *iface, IXMLDOMNode **node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %p.\n", iface, node);

    if (!node)
        return E_INVALIDARG;

    *node = NULL;

    if (FAILED(selection->status))
        return selection->status;

    if (selection->result.pos >= selection->result.count)
        return S_FALSE;

    return create_node(selection->result.nodes[selection->result.pos++], node);
}

static HRESULT WINAPI domselection_reset(IXMLDOMSelection *iface)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p.\n", iface);

    selection->result.pos = 0;
    return S_OK;
}

static HRESULT WINAPI domselection_get__newEnum(IXMLDOMSelection *iface, IUnknown **enumv)
{
    TRACE("%p, %p.\n", iface, enumv);

    return create_enumvariant((IUnknown *)iface, TRUE, &selection_enumvariant, (IEnumVARIANT**)enumv);
}

static HRESULT WINAPI domselection_get_expr(IXMLDOMSelection *iface, BSTR *p)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %p.\n", iface, p);

    if (!p)
        return E_INVALIDARG;

    *p = NULL;
    if (!selection->query)
        return E_NOTIMPL;

    *p = SysAllocString(selection->query);
    return *p ? S_OK : E_OUTOFMEMORY;
}

/* The properties of the document of a node, with the prefixes of the selection */
static void init_selection_properties(const domselection *selection, const struct domnode *node, struct domdoc_properties *properties)
{
    *properties = *get_properties(node);
    list_init(&properties->namespaces.entries);
    xpath_parse_selection_namespaces(selection->namespaces, properties);
}

static HRESULT selection_evaluate(const domselection *selection, struct domnode *node, const WCHAR *query, struct selected_list *list)
{
    struct domdoc_properties properties;
    HRESULT hr;

    memset(list, 0, sizeof(*list));
    init_selection_properties(selection, node, &properties);
    hr = select_nodes(node, query, selection->xpath, &properties, list);
    domdoc_properties_clear_selection_namespaces(&properties);
    return hr;
}

static void selection_set_result(domselection *selection, const struct selected_list *list, HRESULT status)
{
    release_nodes(&selection->result);
    selection->result = *list;
    selection->status = status;
}

static HRESULT WINAPI domselection_put_expr(IXMLDOMSelection *iface, BSTR p)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    struct selected_list list;
    HRESULT hr;
    BSTR query;

    TRACE("%p, %s.\n", iface, debugstr_w(p));

    if (!p || !selection->query)
        return E_NOTIMPL;

    /* MSXML 6.0 gives the error of a wrong expression with the nodes */
    hr = selection_evaluate(selection, selection->node, p, &list);
    if (FAILED(hr) && get_properties(selection->node)->version < MSXML6)
        return hr;

    if (!(query = SysAllocString(p)))
    {
        release_nodes(&list);
        return E_OUTOFMEMORY;
    }

    SysFreeString(selection->query);
    selection->query = query;
    selection_set_result(selection, &list, hr);
    return S_OK;
}

static HRESULT WINAPI domselection_get_context(IXMLDOMSelection *iface, IXMLDOMNode **node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %p.\n", iface, node);

    if (!node)
        return E_INVALIDARG;

    *node = NULL;
    if (!selection->node)
        return E_NOTIMPL;

    return create_node(selection->node, node);
}

static HRESULT WINAPI domselection_putref_context(IXMLDOMSelection *iface, IXMLDOMNode *node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    struct caller_node caller;
    struct selected_list list;
    struct domnode *context;
    HRESULT hr;

    TRACE("%p, %p.\n", iface, node);

    if (!node || !selection->query)
        return E_NOTIMPL;

    caller_node_init(&caller, selection->node, node);
    if (!(context = caller.node))
        return get_properties(selection->node)->version < MSXML6 ? E_FAIL : E_INVALIDARG;

    hr = selection_evaluate(selection, context, selection->query, &list);
    if (FAILED(hr) && get_properties(context)->version < MSXML6)
    {
        caller_node_cleanup(&caller);
        return hr;
    }

    /* The selection takes the reference */
    domnode_release(selection->node);
    selection->node = context;
    selection_set_result(selection, &list, hr);
    return S_OK;
}

static HRESULT WINAPI domselection_peekNode(IXMLDOMSelection *iface, IXMLDOMNode **node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);

    TRACE("%p, %p.\n", iface, node);

    if (!node)
        return E_INVALIDARG;

    *node = NULL;

    if (FAILED(selection->status))
        return selection->status;

    if (selection->result.pos >= selection->result.count)
        return S_FALSE;

    return create_node(selection->result.nodes[selection->result.pos], node);
}

/* The end of the first part of a union, or NULL if there is a step that a pattern cannot have */
static const WCHAR *get_pattern_end(const WCHAR *query)
{
    const WCHAR *p, *axis = query;
    unsigned int depth = 0;
    WCHAR quote = 0;

    for (p = query; *p; ++p)
    {
        if (quote)
        {
            if (*p == quote)
                quote = 0;
        }
        else if (*p == '\'' || *p == '"')
            quote = *p;
        else if (*p == '[' || *p == '(')
            ++depth;
        else if (*p == ']' || *p == ')')
        {
            if (depth)
                --depth;
        }
        else if (depth)
            continue;
        else if (*p == '|')
            break;
        else if (*p == ':' && p[1] == ':')
        {
            size_t length;

            while (iswspace(*axis))
                ++axis;
            for (length = p - axis; length && iswspace(axis[length - 1]); --length)
                ;
            if (!(length == 5 && !wcsncmp(axis, L"child", 5)) && !(length == 9 && !wcsncmp(axis, L"attribute", 9)))
                return NULL;
            ++p;
        }
        else if (*p == '/')
            axis = p + 1;
        /* A dot in a name is not a step */
        else if (*p == '.' && p == axis + wcsspn(axis, L" \t\r\n"))
            return NULL;
    }

    return p;
}

/* Gives the node from which the query finds the other one: the document if the path starts there, or the nearest one */
static HRESULT match_node(const domselection *selection, const WCHAR *query, const struct domdoc_properties *properties,
        struct domnode *node, struct domnode **context)
{
    struct domnode *from;
    bool absolute;
    HRESULT hr;

    query += wcsspn(query, L" \t\r\n");
    /* Version 6 finds what is anywhere in the document from the nearest node */
    if (properties->version == MSXML6 && query[0] == '/' && query[1] == '/')
        query += 2;
    absolute = query[0] == '/';

    for (from = node; from && !*context; from = from->parent)
    {
        struct selected_list list = { 0 };

        if (absolute && from->parent)
            continue;

        if (FAILED(hr = select_nodes(from, query, selection->xpath, properties, &list)))
            return hr;

        for (LONG i = 0; i < list.count && !*context; ++i)
        {
            if (list.nodes[i] == node)
                *context = from;
        }
        release_nodes(&list);
    }

    return S_OK;
}

static HRESULT WINAPI domselection_matches(IXMLDOMSelection *iface, IXMLDOMNode *node, IXMLDOMNode **out_node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    struct domnode *domnode, *context = NULL;
    struct domdoc_properties properties;
    struct caller_node caller;
    const WCHAR *query, *end;
    HRESULT hr = S_OK;
    BSTR part;

    TRACE("%p, %p, %p.\n", iface, node, out_node);

    if (!node || !out_node)
        return E_INVALIDARG;

    *out_node = NULL;

    if (!selection->query || !selection->xpath)
        return E_NOTIMPL;

    caller_node_init(&caller, selection->node, node);
    if (!(domnode = caller.node))
        return get_properties(selection->node)->version < MSXML6 ? E_FAIL : E_INVALIDARG;

    for (query = selection->query; (end = get_pattern_end(query)) && *end; query = end + 1)
        ;
    if (!end)
    {
        FIXME("Not a pattern: %s.\n", debugstr_w(selection->query));
        caller_node_cleanup(&caller);
        return get_properties(selection->node)->version < MSXML6 ? E_NOTIMPL : E_FAIL;
    }

    init_selection_properties(selection, domnode, &properties);
    for (query = selection->query; SUCCEEDED(hr) && !context; query = end + 1)
    {
        end = get_pattern_end(query);
        if (!(part = SysAllocStringLen(query, end - query)))
            hr = E_OUTOFMEMORY;
        else
            hr = match_node(selection, part, &properties, domnode, &context);
        SysFreeString(part);
        if (!*end)
            break;
    }
    /* Of several patterns version 6 does not say from where the node is found */
    if (context && *get_pattern_end(selection->query) && properties.version == MSXML6)
        context = domnode;
    domdoc_properties_clear_selection_namespaces(&properties);

    if (SUCCEEDED(hr) && context)
        hr = create_node(context, out_node);
    caller_node_cleanup(&caller);
    return hr;
}

static HRESULT remove_node(struct domnode *node)
{
    IXMLDOMNode *object;
    HRESULT hr;

    if (!node->parent)
        return S_OK;

    if (FAILED(hr = create_node(node, &object)))
        return hr;

    if (node->type == NODE_ATTRIBUTE)
        hr = node_remove_attribute_node(node->parent, (IXMLDOMAttribute *)object, NULL);
    else
        hr = node_remove_child(node->parent, object, NULL);
    IXMLDOMNode_Release(object);

    return hr;
}

static HRESULT WINAPI domselection_removeNext(IXMLDOMSelection *iface, IXMLDOMNode **node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    struct selected_list *list = &selection->result;
    struct domnode *next;
    HRESULT hr;

    TRACE("%p, %p.\n", iface, node);

    if (!node)
        return E_NOTIMPL;

    *node = NULL;

    if (FAILED(selection->status))
        return selection->status;

    if (list->pos >= list->count)
        return S_FALSE;

    next = list->nodes[list->pos];
    if (FAILED(hr = create_node(next, node)))
        return hr;

    if (FAILED(hr = remove_node(next)))
    {
        IXMLDOMNode_Release(*node);
        *node = NULL;
        return hr;
    }

    --list->count;
    memmove(&list->nodes[list->pos], &list->nodes[list->pos + 1], (list->count - list->pos) * sizeof(*list->nodes));
    domnode_release(next);
    return S_OK;
}

static HRESULT WINAPI domselection_removeAll(IXMLDOMSelection *iface)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    HRESULT hr;

    TRACE("%p.\n", iface);

    if (FAILED(selection->status))
        return selection->status;

    for (LONG i = 0; i < selection->result.count; ++i)
    {
        if (FAILED(hr = remove_node(selection->result.nodes[i])))
            return hr;
    }

    release_nodes(&selection->result);
    memset(&selection->result, 0, sizeof(selection->result));
    return S_OK;
}

static HRESULT WINAPI domselection_clone(IXMLDOMSelection *iface, IXMLDOMSelection **node)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface), *object;

    TRACE("%p, %p.\n", iface, node);

    if (!node)
        return E_INVALIDARG;

    *node = NULL;
    if (!selection->query)
        return E_NOTIMPL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->query = SysAllocString(selection->query);
    object->namespaces = SysAllocString(selection->namespaces);
    object->result.nodes = calloc(selection->result.count, sizeof(*object->result.nodes));
    if (!object->query || (selection->namespaces && !object->namespaces) || (selection->result.count && !object->result.nodes))
    {
        SysFreeString(object->query);
        SysFreeString(object->namespaces);
        free(object->result.nodes);
        free(object);
        return E_OUTOFMEMORY;
    }

    for (LONG i = 0; i < selection->result.count; ++i)
        object->result.nodes[i] = domnode_addref(selection->result.nodes[i]);
    object->result.count = selection->result.count;
    object->result.pos = selection->result.pos;
    object->node = domnode_addref(selection->node);
    object->xpath = selection->xpath;
    object->status = selection->status;

    object->IXMLDOMSelection_iface.lpVtbl = &domselection_vtbl;
    object->refcount = 1;
    init_dispex(&object->dispex, (IUnknown *)&object->IXMLDOMSelection_iface, &domselection_dispex);

    *node = &object->IXMLDOMSelection_iface;
    return S_OK;
}

static HRESULT WINAPI domselection_getProperty(IXMLDOMSelection *iface, BSTR p, VARIANT *var)
{
    domselection *selection = impl_from_IXMLDOMSelection(iface);
    const WCHAR *value;

    TRACE("%p, %s, %p.\n", iface, debugstr_w(p), var);

    if (!p || !var || !selection->query)
        return E_NOTIMPL;

    if (!wcsicmp(p, L"SelectionLanguage"))
        value = selection->xpath ? L"XPath" : L"XSLPattern";
    else if (!wcscmp(p, L"SelectionNamespaces"))
        value = selection->namespaces ? selection->namespaces : L"";
    else
        return E_FAIL;

    V_VT(var) = VT_BSTR;
    V_BSTR(var) = SysAllocString(value);
    return V_BSTR(var) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI domselection_setProperty(IXMLDOMSelection *iface, BSTR p, VARIANT var)
{
    FIXME("%p, %s, %s.\n", iface, debugstr_w(p), debugstr_variant(&var));

    return E_NOTIMPL;
}

static const struct IXMLDOMSelectionVtbl domselection_vtbl =
{
    domselection_QueryInterface,
    domselection_AddRef,
    domselection_Release,
    domselection_GetTypeInfoCount,
    domselection_GetTypeInfo,
    domselection_GetIDsOfNames,
    domselection_Invoke,
    domselection_get_item,
    domselection_get_length,
    domselection_nextNode,
    domselection_reset,
    domselection_get__newEnum,
    domselection_get_expr,
    domselection_put_expr,
    domselection_get_context,
    domselection_putref_context,
    domselection_peekNode,
    domselection_matches,
    domselection_removeNext,
    domselection_removeAll,
    domselection_clone,
    domselection_getProperty,
    domselection_setProperty
};

static HRESULT WINAPI enumvariant_QueryInterface(
    IEnumVARIANT *iface,
    REFIID riid,
    void** ppvObject )
{
    enumvariant *This = impl_from_IEnumVARIANT( iface );

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppvObject);

    *ppvObject = NULL;

    if (IsEqualGUID( riid, &IID_IUnknown ))
    {
        if (This->own)
            *ppvObject = &This->IEnumVARIANT_iface;
        else
            return IUnknown_QueryInterface(This->outer, riid, ppvObject);
    }
    else if (IsEqualGUID( riid, &IID_IEnumVARIANT ))
    {
        *ppvObject = &This->IEnumVARIANT_iface;
    }
    else
        return IUnknown_QueryInterface(This->outer, riid, ppvObject);

    IEnumVARIANT_AddRef( iface );

    return S_OK;
}

static ULONG WINAPI enumvariant_AddRef(IEnumVARIANT *iface )
{
    enumvariant *This = impl_from_IEnumVARIANT( iface );
    ULONG ref = InterlockedIncrement( &This->ref );
    TRACE("%p, refcount %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI enumvariant_Release(IEnumVARIANT *iface)
{
    enumvariant *This = impl_from_IEnumVARIANT( iface );
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("%p, refcount %lu.\n", iface, ref);
    if ( ref == 0 )
    {
        if (This->own) IUnknown_Release(This->outer);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI enumvariant_Next(IEnumVARIANT *iface, ULONG celt, VARIANT *var, ULONG *fetched)
{
    enumvariant *This = impl_from_IEnumVARIANT( iface );
    ULONG ret_count = 0;

    TRACE("%p, %lu, %p, %p.\n", iface, celt, var, fetched);

    if (fetched) *fetched = 0;

    if (celt && !var) return E_INVALIDARG;

    for (; celt > 0; celt--, var++, This->pos++)
    {
        HRESULT hr = This->funcs->get_item(This->outer, This->pos, var);
        if (hr != S_OK)
        {
            V_VT(var) = VT_EMPTY;
            break;
        }
        ret_count++;
    }

    if (fetched) *fetched = ret_count;

    /* we need to advance one step more for some reason */
    if (ret_count)
    {
        if (This->funcs->next)
            This->funcs->next(This->outer);
    }

    return celt == 0 ? S_OK : S_FALSE;
}

static HRESULT WINAPI enumvariant_Skip(IEnumVARIANT *iface, ULONG celt)
{
    FIXME("%p, %lu: stub\n", iface, celt);

    return E_NOTIMPL;
}

static HRESULT WINAPI enumvariant_Reset(IEnumVARIANT *iface)
{
    enumvariant *This = impl_from_IEnumVARIANT( iface );

    TRACE("%p\n", This);
    This->pos = 0;
    return S_OK;
}

static HRESULT WINAPI enumvariant_Clone(IEnumVARIANT *iface, IEnumVARIANT **ppenum)
{
    FIXME("%p, %p: stub\n", iface, ppenum);

    return E_NOTIMPL;
}

static const struct IEnumVARIANTVtbl EnumVARIANTVtbl =
{
    enumvariant_QueryInterface,
    enumvariant_AddRef,
    enumvariant_Release,
    enumvariant_Next,
    enumvariant_Skip,
    enumvariant_Reset,
    enumvariant_Clone
};

HRESULT create_enumvariant(IUnknown *outer, BOOL own, const struct enumvariant_funcs *funcs, IEnumVARIANT **penum)
{
    enumvariant *This;

    This = malloc(sizeof(enumvariant));
    if (!This) return E_OUTOFMEMORY;

    This->IEnumVARIANT_iface.lpVtbl = &EnumVARIANTVtbl;
    This->ref = 0;
    This->outer = outer;
    This->own = own;
    This->pos = 0;
    This->funcs = funcs;

    if (This->own)
        IUnknown_AddRef(This->outer);

    *penum = &This->IEnumVARIANT_iface;
    IEnumVARIANT_AddRef(*penum);
    return S_OK;
}

static HRESULT domselection_get_dispid(IUnknown *iface, BSTR name, DWORD flags, DISPID *dispid)
{
    WCHAR *ptr;
    int idx = 0;

    for(ptr = name; *ptr >= '0' && *ptr <= '9'; ptr++)
        idx = idx*10 + (*ptr-'0');
    if(*ptr)
        return DISP_E_UNKNOWNNAME;

    *dispid = DISPID_DOM_COLLECTION_BASE + idx;
    TRACE("ret %lx\n", *dispid);
    return S_OK;
}

static HRESULT domselection_invoke(IUnknown *iface, DISPID id, LCID lcid, WORD flags, DISPPARAMS *params,
        VARIANT *res, EXCEPINFO *ei)
{
    domselection *selection = impl_from_IXMLDOMSelection((IXMLDOMSelection *)iface);

    TRACE("%p, %ld, %lx, %x, %p, %p, %p.\n", iface, id, lcid, flags, params, res, ei);

    V_VT(res) = VT_DISPATCH;
    V_DISPATCH(res) = NULL;

    if (id < DISPID_DOM_COLLECTION_BASE || id > DISPID_DOM_COLLECTION_MAX)
        return DISP_E_UNKNOWNNAME;

    switch(flags)
    {
        case INVOKE_PROPERTYGET:
        {
            IXMLDOMNode *disp = NULL;

            IXMLDOMSelection_get_item(&selection->IXMLDOMSelection_iface, id - DISPID_DOM_COLLECTION_BASE, &disp);
            V_DISPATCH(res) = (IDispatch*)disp;
            break;
        }
        default:
        {
            FIXME("unimplemented flags %x\n", flags);
            break;
        }
    }

    TRACE("ret %p\n", V_DISPATCH(res));

    return S_OK;
}

static const dispex_static_data_vtbl_t domselection_dispex_vtbl =
{
    domselection_get_dispid,
    domselection_invoke
};

static const tid_t domselection_iface_tids[] =
{
    IXMLDOMSelection_tid,
    0
};

static dispex_static_data_t domselection_dispex =
{
    &domselection_dispex_vtbl,
    IXMLDOMSelection_tid,
    NULL,
    domselection_iface_tids
};

static struct domdoc_properties *get_properties(const struct domnode *node)
{
    return node->owner ? node->owner->properties : node->properties;
}

static HRESULT select_nodes(struct domnode *node, const WCHAR *query, bool xpath,
        const struct domdoc_properties *properties, struct selected_list *list)
{
    struct xpath_object *result;
    struct xpath_context *ctxt;
    HRESULT hr;

    ctxt = xpath_create_context(xpath, node, properties);

    result = xpath_eval(query, ctxt);
    if (result && result->type == _XPATH_NODESET)
    {
        list->count = result->nodesetval ? result->nodesetval->count : 0;
        list->nodes = calloc(list->count, sizeof(*list->nodes));

        for (int i = 0; i < list->count; ++i)
            list->nodes[i] = domnode_addref(result->nodesetval->nodes[i]);

        TRACE("found %ld matches\n", list->count);
        hr = S_OK;
    }
    else
    {
        hr = E_FAIL;
    }

    xpath_free_object(result);
    xpath_free_context(ctxt);

    return hr;
}

static void release_nodes(struct selected_list *list)
{
    for (LONG i = 0; i < list->count; ++i)
        domnode_release(list->nodes[i]);
    free(list->nodes);
}

HRESULT create_selection(struct domnode *node, BSTR query, bool xpath, IXMLDOMNodeList **out)
{
    domselection *object;
    HRESULT hr;

    TRACE("%p, %s, %p.\n", node, debugstr_w(query), out);

    *out = NULL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    if (!(object->query = SysAllocString(query)))
    {
        free(object);
        return E_OUTOFMEMORY;
    }

    if (FAILED(hr = select_nodes(node, query, xpath, get_properties(node), &object->result)))
    {
        SysFreeString(object->query);
        free(object);
        return hr;
    }

    object->node = domnode_addref(node);
    object->xpath = xpath;
    object->namespaces = SysAllocString(get_properties(node)->namespaces.value);

    object->IXMLDOMSelection_iface.lpVtbl = &domselection_vtbl;
    object->refcount = 1;
    init_dispex(&object->dispex, (IUnknown *)&object->IXMLDOMSelection_iface, &domselection_dispex);

    *out = (IXMLDOMNodeList *)&object->IXMLDOMSelection_iface;

    return S_OK;
}

HRESULT create_selection_from_nodeset(xmlXPathObjectPtr result, IXMLDOMNodeList **out)
{
    struct domnode *node;
    xmlNodePtr xmlnode;
    domselection *obj;

    TRACE("%p, %p.\n", result, out);

    *out = NULL;

    if (!(obj = calloc(1, sizeof(*obj))))
        return E_OUTOFMEMORY;

    obj->IXMLDOMSelection_iface.lpVtbl = &domselection_vtbl;
    obj->refcount = 1;
    init_dispex(&obj->dispex, (IUnknown *)&obj->IXMLDOMSelection_iface, &domselection_dispex);

    if (result && result->type == XPATH_NODESET)
    {
        obj->result.count = xmlXPathNodeSetGetLength(result->nodesetval);
        obj->result.nodes = calloc(obj->result.count, sizeof(*obj->result.nodes));

        for (int i = 0; i < obj->result.count; ++i)
        {
            xmlnode = xmlXPathNodeSetItem(result->nodesetval, i);

            if (xmlnode->type == XML_NAMESPACE_DECL)
            {
                FIXME("Not implemented for namespace nodes.\n");
                obj->result.count--;
                continue;
            }
            else if (!xmlnode->_private2)
            {
                WARN("Skipping untracked node.\n");
                obj->result.count--;
                continue;
            }
            else
            {
                node = xmlnode->_private2;
                obj->result.nodes[i] = domnode_addref(node);
            }
        }
    }

    *out = (IXMLDOMNodeList *)&obj->IXMLDOMSelection_iface;

    return S_OK;
}

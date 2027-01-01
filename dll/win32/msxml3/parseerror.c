/*
 *    ParseError implementation
 *
 * Copyright 2005 Huw Davies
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

#include "ole2.h"
#include "msxml6.h"

#include "msxml_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

typedef struct
{
    DispatchEx dispex;
    IXMLDOMParseError2 IXMLDOMParseError2_iface;
    LONG ref;
    LONG code, line, linepos, filepos;
    BSTR url, reason, srcText;
    bool validation;                     /* the result of a validation, not of a load */
    IXMLDOMParseErrorCollection *errors; /* NULL without the MultipleErrorMessages property */
} parse_error_t;

static inline parse_error_t *impl_from_IXMLDOMParseError2( IXMLDOMParseError2 *iface )
{
    return CONTAINING_RECORD(iface, parse_error_t, IXMLDOMParseError2_iface);
}

static HRESULT WINAPI parseError_QueryInterface(
    IXMLDOMParseError2 *iface,
    REFIID riid,
    void** ppvObject )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppvObject);

    if ( IsEqualGUID( riid, &IID_IUnknown ) ||
         IsEqualGUID( riid, &IID_IDispatch ) ||
         IsEqualGUID( riid, &IID_IXMLDOMParseError ) ||
         IsEqualGUID( riid, &IID_IXMLDOMParseError2 ) )
    {
        *ppvObject = iface;
    }
    else if (dispex_query_interface(&This->dispex, riid, ppvObject))
    {
        return *ppvObject ? S_OK : E_NOINTERFACE;
    }
    else
    {
        FIXME("interface %s not implemented\n", debugstr_guid(riid));
        *ppvObject = NULL;
        return E_NOINTERFACE;
    }

    IXMLDOMParseError2_AddRef( iface );

    return S_OK;
}

static ULONG WINAPI parseError_AddRef(
    IXMLDOMParseError2 *iface )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    ULONG ref = InterlockedIncrement( &This->ref );
    TRACE("%p, refcount %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI parseError_Release(
    IXMLDOMParseError2 *iface )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    ULONG ref = InterlockedDecrement( &This->ref );

    TRACE("%p, refcount %lu.\n", iface, ref);

    if (!ref)
    {
        SysFreeString(This->url);
        SysFreeString(This->reason);
        SysFreeString(This->srcText);
        if (This->errors)
            IXMLDOMParseErrorCollection_Release(This->errors);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI parseError_GetTypeInfoCount(
    IXMLDOMParseError2 *iface,
    UINT* pctinfo )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    return IDispatchEx_GetTypeInfoCount(&This->dispex.IDispatchEx_iface, pctinfo);
}

static HRESULT WINAPI parseError_GetTypeInfo(
    IXMLDOMParseError2 *iface,
    UINT iTInfo,
    LCID lcid,
    ITypeInfo** ppTInfo )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    return IDispatchEx_GetTypeInfo(&This->dispex.IDispatchEx_iface,
        iTInfo, lcid, ppTInfo);
}

static HRESULT WINAPI parseError_GetIDsOfNames(
    IXMLDOMParseError2 *iface,
    REFIID riid,
    LPOLESTR* rgszNames,
    UINT cNames,
    LCID lcid,
    DISPID* rgDispId )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    return IDispatchEx_GetIDsOfNames(&This->dispex.IDispatchEx_iface,
        riid, rgszNames, cNames, lcid, rgDispId);
}

static HRESULT WINAPI parseError_Invoke(
    IXMLDOMParseError2 *iface,
    DISPID dispIdMember,
    REFIID riid,
    LCID lcid,
    WORD wFlags,
    DISPPARAMS* pDispParams,
    VARIANT* pVarResult,
    EXCEPINFO* pExcepInfo,
    UINT* puArgErr )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    return IDispatchEx_Invoke(&This->dispex.IDispatchEx_iface,
        dispIdMember, riid, lcid, wFlags, pDispParams, pVarResult, pExcepInfo, puArgErr);
}

static HRESULT WINAPI parseError_get_errorCode(
    IXMLDOMParseError2 *iface,
    LONG *code )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    TRACE("(%p)->(%p)\n", This, code);

    *code = This->code;

    if(This->code == 0)
        return S_FALSE;

    return S_OK;
}

static HRESULT WINAPI parseError_get_url(
    IXMLDOMParseError2 *iface,
    BSTR *url )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    FIXME("(%p)->(%p)\n", This, url);
    return E_NOTIMPL;
}

static HRESULT WINAPI parseError_get_reason(
    IXMLDOMParseError2 *iface,
    BSTR *reason )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    TRACE("(%p)->(%p)\n", This, reason);
    
    if(!This->reason)
    {
        *reason = NULL;
        return S_FALSE;
    }
    *reason = SysAllocString(This->reason);
    return S_OK;
}

static HRESULT WINAPI parseError_get_srcText(
    IXMLDOMParseError2 *iface,
    BSTR *srcText )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );

    TRACE("(%p)->(%p)\n", This, srcText);

    if (!srcText) return E_INVALIDARG;

    *srcText = SysAllocString(This->srcText);

    return S_OK;
}

static HRESULT WINAPI parseError_get_line(
    IXMLDOMParseError2 *iface,
    LONG *line )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );

    TRACE("%p, %p.\n", This, line);

    if (!line) return E_INVALIDARG;

    *line = This->line;
    return S_OK;
}

static HRESULT WINAPI parseError_get_linepos(
    IXMLDOMParseError2 *iface,
    LONG *linepos )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );

    TRACE("(%p)->(%p)\n", This, linepos);

    if (!linepos) return E_INVALIDARG;

    *linepos = This->linepos;
    return S_OK;
}

static HRESULT WINAPI parseError_get_filepos(
    IXMLDOMParseError2 *iface,
    LONG *filepos )
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    FIXME("(%p)->(%p)\n", This, filepos);
    return E_NOTIMPL;
}

static HRESULT WINAPI parseError_get_errorXPath(
    IXMLDOMParseError2 *iface,
    BSTR *xpathexpr)
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    FIXME("(%p)->(%p)\n", This, xpathexpr);
    return E_NOTIMPL;
}

/* The errors of one validation. They all have the same code */
struct error_collection
{
    DispatchEx dispex;
    IXMLDOMParseErrorCollection IXMLDOMParseErrorCollection_iface;
    LONG refcount;
    LONG code, count, next;
};

static inline struct error_collection *impl_from_IXMLDOMParseErrorCollection(IXMLDOMParseErrorCollection *iface)
{
    return CONTAINING_RECORD(iface, struct error_collection, IXMLDOMParseErrorCollection_iface);
}

static HRESULT WINAPI error_collection_QueryInterface(IXMLDOMParseErrorCollection *iface, REFIID riid, void **obj)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IXMLDOMParseErrorCollection))
    {
        *obj = iface;
    }
    else if (dispex_query_interface(&collection->dispex, riid, obj))
    {
        return *obj ? S_OK : E_NOINTERFACE;
    }
    else
    {
        FIXME("interface %s not implemented\n", debugstr_guid(riid));
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IXMLDOMParseErrorCollection_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI error_collection_AddRef(IXMLDOMParseErrorCollection *iface)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    ULONG refcount = InterlockedIncrement(&collection->refcount);

    TRACE("%p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static ULONG WINAPI error_collection_Release(IXMLDOMParseErrorCollection *iface)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    ULONG refcount = InterlockedDecrement(&collection->refcount);

    TRACE("%p, refcount %lu.\n", iface, refcount);

    if (!refcount)
        free(collection);

    return refcount;
}

static HRESULT WINAPI error_collection_GetTypeInfoCount(IXMLDOMParseErrorCollection *iface, UINT *count)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    return IDispatchEx_GetTypeInfoCount(&collection->dispex.IDispatchEx_iface, count);
}

static HRESULT WINAPI error_collection_GetTypeInfo(IXMLDOMParseErrorCollection *iface, UINT index, LCID lcid, ITypeInfo **ti)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    return IDispatchEx_GetTypeInfo(&collection->dispex.IDispatchEx_iface, index, lcid, ti);
}

static HRESULT WINAPI error_collection_GetIDsOfNames(IXMLDOMParseErrorCollection *iface, REFIID riid,
        LPOLESTR *names, UINT count, LCID lcid, DISPID *dispid)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    return IDispatchEx_GetIDsOfNames(&collection->dispex.IDispatchEx_iface, riid, names, count, lcid, dispid);
}

static HRESULT WINAPI error_collection_Invoke(IXMLDOMParseErrorCollection *iface, DISPID dispid, REFIID riid, LCID lcid,
        WORD flags, DISPPARAMS *params, VARIANT *result, EXCEPINFO *ei, UINT *argerr)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    return IDispatchEx_Invoke(&collection->dispex.IDispatchEx_iface, dispid, riid, lcid, flags, params,
            result, ei, argerr);
}

static HRESULT WINAPI error_collection_get_item(IXMLDOMParseErrorCollection *iface, LONG index, IXMLDOMParseError2 **error)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);

    TRACE("%p, %ld, %p.\n", iface, index, error);

    if (!error)
        return E_INVALIDARG;

    *error = NULL;

    if (index < 0 || index >= collection->count)
        return S_FALSE;

    return create_validation_error(collection->code, false, 1, (IXMLDOMParseError **)error);
}

static HRESULT WINAPI error_collection_get_length(IXMLDOMParseErrorCollection *iface, LONG *length)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);

    TRACE("%p, %p.\n", iface, length);

    if (!length)
        return E_INVALIDARG;

    *length = collection->count;
    return S_OK;
}

static HRESULT WINAPI error_collection_get_next(IXMLDOMParseErrorCollection *iface, IXMLDOMParseError2 **error)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);
    HRESULT hr;

    TRACE("%p, %p.\n", iface, error);

    hr = IXMLDOMParseErrorCollection_get_item(iface, collection->next, error);
    if (hr == S_OK)
        collection->next++;

    return hr;
}

static HRESULT WINAPI error_collection_reset(IXMLDOMParseErrorCollection *iface)
{
    struct error_collection *collection = impl_from_IXMLDOMParseErrorCollection(iface);

    TRACE("%p.\n", iface);

    collection->next = 0;
    return S_OK;
}

static HRESULT error_collection_get_enum_item(IUnknown *iface, LONG index, VARIANT *item)
{
    V_VT(item) = VT_DISPATCH;
    return IXMLDOMParseErrorCollection_get_item((IXMLDOMParseErrorCollection *)iface, index,
            (IXMLDOMParseError2 **)&V_DISPATCH(item));
}

static const struct enumvariant_funcs error_collection_enumvariant =
{
    error_collection_get_enum_item,
    NULL
};

static HRESULT WINAPI error_collection_get__newEnum(IXMLDOMParseErrorCollection *iface, IUnknown **enumv)
{
    TRACE("%p, %p.\n", iface, enumv);

    return create_enumvariant((IUnknown *)iface, TRUE, &error_collection_enumvariant, (IEnumVARIANT **)enumv);
}

static const IXMLDOMParseErrorCollectionVtbl error_collection_vtbl =
{
    error_collection_QueryInterface,
    error_collection_AddRef,
    error_collection_Release,
    error_collection_GetTypeInfoCount,
    error_collection_GetTypeInfo,
    error_collection_GetIDsOfNames,
    error_collection_Invoke,
    error_collection_get_item,
    error_collection_get_length,
    error_collection_get_next,
    error_collection_reset,
    error_collection_get__newEnum
};

static const tid_t error_collection_iface_tids[] =
{
    IXMLDOMParseErrorCollection_tid,
    0
};

static dispex_static_data_t error_collection_dispex =
{
    NULL,
    IXMLDOMParseErrorCollection_tid,
    NULL,
    error_collection_iface_tids
};

static HRESULT create_error_collection(LONG code, LONG count, IXMLDOMParseErrorCollection **ret)
{
    struct error_collection *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->IXMLDOMParseErrorCollection_iface.lpVtbl = &error_collection_vtbl;
    object->refcount = 1;
    object->code = code;
    object->count = count;
    init_dispex(&object->dispex, (IUnknown *)&object->IXMLDOMParseErrorCollection_iface, &error_collection_dispex);

    *ret = &object->IXMLDOMParseErrorCollection_iface;
    return S_OK;
}

static HRESULT WINAPI parseError_get_AllErrors(
    IXMLDOMParseError2 *iface,
    IXMLDOMParseErrorCollection **allErrors)
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );

    if (!This->validation)
    {
        FIXME("(%p)->(%p)\n", This, allErrors);
        return E_NOTIMPL;
    }

    TRACE("(%p)->(%p)\n", This, allErrors);

    if (!allErrors) return E_INVALIDARG;

    *allErrors = This->errors;
    if (This->errors)
        IXMLDOMParseErrorCollection_AddRef(This->errors);
    return S_OK;
}

static HRESULT WINAPI parseError_errorParameters(
    IXMLDOMParseError2 *iface,
    LONG index,
    BSTR *param)
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    FIXME("(%p)->(%p)\n", This, param);
    return E_NOTIMPL;
}

static HRESULT WINAPI parseError_get_errorParametersCount(
    IXMLDOMParseError2 *iface,
    LONG *count)
{
    parse_error_t *This = impl_from_IXMLDOMParseError2( iface );
    FIXME("(%p)->(%p)\n", This, count);
    return E_NOTIMPL;
}

static const struct IXMLDOMParseError2Vtbl XMLDOMParseError2Vtbl =
{
    parseError_QueryInterface,
    parseError_AddRef,
    parseError_Release,
    parseError_GetTypeInfoCount,
    parseError_GetTypeInfo,
    parseError_GetIDsOfNames,
    parseError_Invoke,
    parseError_get_errorCode,
    parseError_get_url,
    parseError_get_reason,
    parseError_get_srcText,
    parseError_get_line,
    parseError_get_linepos,
    parseError_get_filepos,
    parseError_get_errorXPath,
    parseError_get_AllErrors,
    parseError_errorParameters,
    parseError_get_errorParametersCount
};

static const tid_t parseError_iface_tids[] = {
    IXMLDOMParseError2_tid,
    0
};

static dispex_static_data_t parseError_dispex = {
    NULL,
    IXMLDOMParseError2_tid,
    NULL,
    parseError_iface_tids
};

HRESULT create_parse_error(LONG code, BSTR reason, IXMLDOMParseError **ret)
{
    parse_error_t *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->IXMLDOMParseError2_iface.lpVtbl = &XMLDOMParseError2Vtbl;
    object->ref = 1;

    object->code = code;
    object->reason = reason;

    init_dispex(&object->dispex, (IUnknown *)&object->IXMLDOMParseError2_iface, &parseError_dispex);

    *ret = (IXMLDOMParseError *)&object->IXMLDOMParseError2_iface;

    return S_OK;
}

/* With list the object has the collection of all errors, count of them */
HRESULT create_validation_error(LONG code, bool list, LONG count, IXMLDOMParseError **ret)
{
    IXMLDOMParseErrorCollection *errors = NULL;
    parse_error_t *object;
    HRESULT hr;

    if (list && FAILED(hr = create_error_collection(code, count, &errors)))
        return hr;

    if (FAILED(hr = create_parse_error(code, NULL, ret)))
    {
        if (errors)
            IXMLDOMParseErrorCollection_Release(errors);
        return hr;
    }

    object = impl_from_IXMLDOMParseError2((IXMLDOMParseError2 *)*ret);
    object->validation = true;
    object->errors = errors;
    return S_OK;
}

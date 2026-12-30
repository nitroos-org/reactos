/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Objects that an application gives to an XSLT processor, and the state of the processor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>
#include <msxml2.h>

static const CLSID s_FreeThreaded30 = { 0xF5078F33, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID s_FreeThreaded60 = { 0x88D96A06, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
static const CLSID s_Template30 = { 0xF5078F36, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID s_Template60 = { 0x88D96A08, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };

static const PCWSTR s_Names[] =
{
    L"text", L"number", L"int", L"yes", L"nothing", L"null", L"first", L"same", L"args", L"fail", L"prop",
    L"get-prop", L"node", L"date", L"money", L"parameters", L"output", L"input", L"nested"
};
enum
{
    F_TEXT = 1, F_NUMBER, F_INT, F_YES, F_NOTHING, F_NULL, F_FIRST, F_SAME, F_ARGS, F_FAIL, F_PROP,
    F_GETPROP, F_NODE, F_DATE, F_MONEY, F_PARAMETERS, F_OUTPUT, F_INPUT, F_NESTED
};

/* What the object was asked last */
static LONG s_Calls;
static WORD s_Flags;
static CHAR s_Types[64];

typedef struct
{
    IDispatch IDispatch_iface;
    LONG Refs;
    PCWSTR Text;
    IXMLDOMNode *Node;
    IXSLProcessor *Processor;   /* that calls the object */
    IUnknown *Other;            /* what the processor gets */
} OBJECT;

static HRESULT WINAPI Object_QueryInterface(IDispatch *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_IDispatch))
        return E_NOINTERFACE;
    *Out = This;
    IDispatch_AddRef(This);
    return S_OK;
}

static ULONG WINAPI Object_AddRef(IDispatch *This)
{
    return InterlockedIncrement(&((OBJECT *)This)->Refs);
}

static ULONG WINAPI Object_Release(IDispatch *This)
{
    return InterlockedDecrement(&((OBJECT *)This)->Refs);
}

static HRESULT WINAPI Object_GetTypeInfoCount(IDispatch *This, UINT *Count)
{
    *Count = 0;
    return S_OK;
}

static HRESULT WINAPI Object_GetTypeInfo(IDispatch *This, UINT Index, LCID Lcid, ITypeInfo **Info)
{
    *Info = NULL;
    return DISP_E_BADINDEX;
}

static HRESULT WINAPI Object_GetIDsOfNames(IDispatch *This, REFIID Iid, LPOLESTR *Names, UINT Count, LCID Lcid, DISPID *Ids)
{
    UINT i;

    Ids[0] = DISPID_UNKNOWN;
    for (i = 0; i < _countof(s_Names) && Count == 1; i++)
    {
        if (!lstrcmpW(Names[0], s_Names[i]))
        {
            Ids[0] = i + 1;
            return S_OK;
        }
    }
    return DISP_E_UNKNOWNNAME;
}

/* Calls into the processor while its transform runs */
static void CallBack(OBJECT *Object, DISPID Id)
{
    VARIANT_BOOL Done;
    WCHAR Name[10];
    VARIANT Value;
    HRESULT hr = E_FAIL;
    BSTR Text;
    UINT i;

    switch (Id)
    {
        case F_PARAMETERS:
            V_VT(&Value) = VT_BSTR;
            V_BSTR(&Value) = SysAllocString(L"1");
            for (i = 0; i < 50; i++)
            {
                swprintf(Name, _countof(Name), L"n%u", i);
                Text = SysAllocString(Name);
                hr = IXSLProcessor_addParameter(Object->Processor, Text, Value, NULL);
                SysFreeString(Text);
            }
            VariantClear(&Value);
            break;
        case F_OUTPUT:
        case F_INPUT:
            V_VT(&Value) = VT_UNKNOWN;
            V_UNKNOWN(&Value) = Object->Other;
            if (Id == F_OUTPUT)
                hr = IXSLProcessor_put_output(Object->Processor, Value);
            else
                hr = IXSLProcessor_put_input(Object->Processor, Value);
            break;
        case F_NESTED:
            if (!Object->Node)
                return;
            Object->Node = NULL;
            hr = IXSLProcessor_transform(Object->Processor, &Done);
            break;
    }
    ok(hr == S_OK, "Call %ld: 0x%lx\n", Id, hr);
}

static HRESULT WINAPI Object_Invoke(IDispatch *This, DISPID Id, REFIID Iid, LCID Lcid, WORD Flags, DISPPARAMS *Params,
                                    VARIANT *Result, EXCEPINFO *Info, UINT *Error)
{
    OBJECT *Object = (OBJECT *)This;
    IXMLDOMNodeList *List;
    VARIANT *First = Params->cArgs ? &Params->rgvarg[Params->cArgs - 1] : NULL;
    UINT i;

    s_Calls++;
    s_Flags = Flags;
    s_Types[0] = 0;
    /* The first argument is the last of the array */
    for (i = Params->cArgs; i-- > 0;)
        sprintf(s_Types + strlen(s_Types), "%u ", V_VT(&Params->rgvarg[i]));

    if (!Result)
        return S_OK;

    switch (Id)
    {
        case F_TEXT:
            V_VT(Result) = VT_BSTR;
            V_BSTR(Result) = SysAllocString(Object->Text);
            break;
        case F_NUMBER:
            V_VT(Result) = VT_R8;
            V_R8(Result) = 2.5;
            break;
        case F_INT:
            V_VT(Result) = VT_I4;
            V_I4(Result) = -7;
            break;
        case F_YES:
            V_VT(Result) = VT_BOOL;
            V_BOOL(Result) = VARIANT_TRUE;
            break;
        case F_NULL:
            V_VT(Result) = VT_NULL;
            break;
        case F_FIRST:
            V_VT(Result) = VT_DISPATCH;
            V_DISPATCH(Result) = NULL;
            if (First && V_VT(First) == VT_DISPATCH &&
                IDispatch_QueryInterface(V_DISPATCH(First), &IID_IXMLDOMNodeList, (void **)&List) == S_OK)
            {
                IXMLDOMNodeList_get_item(List, 0, (IXMLDOMNode **)&V_DISPATCH(Result));
                IXMLDOMNodeList_Release(List);
            }
            break;
        case F_SAME:
            return First ? VariantCopy(Result, First) : S_OK;
        case F_ARGS:
            V_VT(Result) = VT_I4;
            V_I4(Result) = Params->cArgs;
            break;
        case F_FAIL:
            return E_ACCESSDENIED;
        case F_PROP:
        case F_GETPROP:
            V_VT(Result) = VT_BSTR;
            V_BSTR(Result) = SysAllocString(Id == F_PROP ? L"prop" : L"get-prop");
            break;
        case F_NODE:
            V_VT(Result) = VT_DISPATCH;
            V_DISPATCH(Result) = (IDispatch *)Object->Node;
            IXMLDOMNode_AddRef(Object->Node);
            break;
        case F_DATE:
            V_VT(Result) = VT_DATE;
            V_DATE(Result) = 2.0;
            break;
        case F_MONEY:
            V_VT(Result) = VT_CY;
            V_CY(Result).int64 = 15000;
            break;
        case F_PARAMETERS:
        case F_OUTPUT:
        case F_INPUT:
        case F_NESTED:
            CallBack(Object, Id);
            V_VT(Result) = VT_BSTR;
            V_BSTR(Result) = SysAllocString(L"done");
            break;
    }
    return S_OK;
}

static IDispatchVtbl s_ObjectVtbl =
{
    Object_QueryInterface, Object_AddRef, Object_Release, Object_GetTypeInfoCount, Object_GetTypeInfo,
    Object_GetIDsOfNames, Object_Invoke
};

static IXMLDOMDocument2 *NewDocument(BOOL Six, PCWSTR Xml)
{
    IXMLDOMDocument2 *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(Six ? &s_FreeThreaded60 : &s_FreeThreaded30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    if (hr != S_OK)
        return NULL;
    Text = SysAllocString(Xml);
    IXMLDOMDocument2_put_async(Doc, VARIANT_FALSE);
    IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    SysFreeString(Text);
    ok(Loaded == VARIANT_TRUE, "The document is not loaded\n");
    return Doc;
}

/* The stylesheet writes the value of one expression */
static IXSLProcessor *NewProcessor(BOOL Six, PCWSTR Expression)
{
    IXSLTemplate *Template = NULL;
    IXSLProcessor *Processor = NULL;
    IXMLDOMDocument2 *Sheet, *Input;
    WCHAR Text[1000];
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(Six ? &s_Template60 : &s_Template30, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    if (hr != S_OK)
        return NULL;
    swprintf(Text, _countof(Text),
              L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' xmlns:o='urn:mine' "
              L"exclude-result-prefixes='o'><xsl:output method='text'/><xsl:param name='p' select=\"'default'\"/>"
              L"<xsl:template match='/'><xsl:value-of select=\"%s\"/></xsl:template></xsl:stylesheet>", Expression);
    Sheet = NewDocument(Six, Text);
    Input = NewDocument(Six, L"<r><a>1</a><b>2</b><b>3</b></r>");
    if (Sheet && Input)
    {
        hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
        ok_hex(hr, S_OK);
        hr = IXSLTemplate_createProcessor(Template, &Processor);
        ok_hex(hr, S_OK);
        if (Processor)
        {
            V_VT(&Value) = VT_DISPATCH;
            V_DISPATCH(&Value) = (IDispatch *)Input;
            hr = IXSLProcessor_put_input(Processor, Value);
            ok_hex(hr, S_OK);
        }
    }
    if (Input)
        IXMLDOMDocument2_Release(Input);
    if (Sheet)
        IXMLDOMDocument2_Release(Sheet);
    IXSLTemplate_Release(Template);
    return Processor;
}

static HRESULT AddObject(IXSLProcessor *Processor, OBJECT *Object, PCWSTR Uri)
{
    BSTR Text = SysAllocString(Uri);
    HRESULT hr = IXSLProcessor_addObject(Processor, Object ? &Object->IDispatch_iface : NULL, Text);

    SysFreeString(Text);
    return hr;
}

static void CheckState(PCSTR What, IXSLProcessor *Processor, LONG Expected, PCWSTR Text)
{
    LONG State = -1;
    VARIANT Output;
    HRESULT hr;

    hr = IXSLProcessor_get_readyState(Processor, &State);
    ok(hr == S_OK && State == Expected, "%s: readyState 0x%lx %ld, expected %ld\n", What, hr, State, Expected);
    VariantInit(&Output);
    hr = IXSLProcessor_get_output(Processor, &Output);
    ok(hr == S_OK && V_VT(&Output) == VT_BSTR, "%s: output 0x%lx type %u\n", What, hr, V_VT(&Output));
    if (V_VT(&Output) == VT_BSTR)
        ok(!lstrcmpW(V_BSTR(&Output) ? V_BSTR(&Output) : L"", Text), "%s: output %S, expected %S\n", What, V_BSTR(&Output), Text);
    VariantClear(&Output);
}

/* A NULL text: the transform fails */
static void Transform(PCSTR What, IXSLProcessor *Processor, PCWSTR Text)
{
    VARIANT_BOOL Done = 0x55;
    HRESULT hr = IXSLProcessor_transform(Processor, &Done);

    ok(hr == (Text ? S_OK : E_FAIL), "%s: transform 0x%lx\n", What, hr);
    ok(Done == VARIANT_TRUE, "%s: done %d\n", What, Done);
    CheckState(What, Processor, READYSTATE_COMPLETE, Text ? Text : L"");
}

/* An output that can only be written */
typedef struct
{
    ISequentialStream ISequentialStream_iface;
    LONG Refs;
    ULONG Written;
} WRITER;

static HRESULT WINAPI Writer_QueryInterface(ISequentialStream *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_ISequentialStream))
        return E_NOINTERFACE;
    *Out = This;
    ISequentialStream_AddRef(This);
    return S_OK;
}

static ULONG WINAPI Writer_AddRef(ISequentialStream *This)
{
    return InterlockedIncrement(&((WRITER *)This)->Refs);
}

static ULONG WINAPI Writer_Release(ISequentialStream *This)
{
    return InterlockedDecrement(&((WRITER *)This)->Refs);
}

static HRESULT WINAPI Writer_Read(ISequentialStream *This, void *Data, ULONG Size, ULONG *Done)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Writer_Write(ISequentialStream *This, const void *Data, ULONG Size, ULONG *Done)
{
    ((WRITER *)This)->Written += Size;
    if (Done)
        *Done = Size;
    return S_OK;
}

static ISequentialStreamVtbl s_WriterVtbl =
{
    Writer_QueryInterface, Writer_AddRef, Writer_Release, Writer_Read, Writer_Write
};

/* A method of the object calls the processor: the transform goes on with what it started with */
static void Test_CallBack(BOOL Six)
{
    WRITER Writer = { { &s_WriterVtbl }, 1 };
    IXMLDOMDocument2 *Other = NewDocument(Six, L"<q/>");
    OBJECT Object = { { &s_ObjectVtbl }, 1, L"one", (IXMLDOMNode *)Other };
    IXSLProcessor *Processor;
    VARIANT_BOOL Done;
    VARIANT Value;
    HRESULT hr;
    BSTR Name;

    if (!Other)
        return;
    Object.Other = (IUnknown *)Other;

    if ((Object.Processor = Processor = NewProcessor(Six, L"concat(o:parameters(), $p)")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        Name = SysAllocString(L"p");
        V_VT(&Value) = VT_BSTR;
        V_BSTR(&Value) = SysAllocString(L"given");
        hr = IXSLProcessor_addParameter(Processor, Name, Value, NULL);
        ok_hex(hr, S_OK);
        VariantClear(&Value);
        SysFreeString(Name);
        Transform("parameters", Processor, L"donegiven");
        IXSLProcessor_Release(Processor);
    }

    if ((Object.Processor = Processor = NewProcessor(Six, L"concat(o:input(), count(o:same(/r/b)), o:first(/r/b))")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        Transform("input", Processor, L"done22");
        IXSLProcessor_Release(Processor);
    }

    if ((Object.Processor = Processor = NewProcessor(Six, L"concat(o:nested(), $p)")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        Transform("nested", Processor, L"donedefault");
        IXSLProcessor_Release(Processor);
    }

    /* The output that is set meanwhile is a document, which is loaded and not written to */
    if ((Object.Processor = Processor = NewProcessor(Six, L"concat(o:output(), $p)")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        hr = IXSLProcessor_transform(Processor, &Done);
        ok_hex(hr, S_OK);
        IXSLProcessor_Release(Processor);
    }

    if ((Object.Processor = Processor = NewProcessor(Six, L"concat(o:output(), $p)")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        V_VT(&Value) = VT_UNKNOWN;
        V_UNKNOWN(&Value) = (IUnknown *)&Writer.ISequentialStream_iface;
        hr = IXSLProcessor_put_output(Processor, Value);
        ok_hex(hr, S_OK);
        hr = IXSLProcessor_transform(Processor, &Done);
        ok_hex(hr, S_OK);
        ok(Writer.Written != 0, "Nothing is written\n");
        IXSLProcessor_Release(Processor);
        ok(Writer.Refs == 1, "%ld references of the output are left\n", Writer.Refs);
    }

    /* A stylesheet that asks for a function and then ends the transform */
    if ((Processor = NewProcessor(Six, L"function-available('o:missing')\"/><xsl:message terminate='yes'>m</xsl:message>"
                                       L"<xsl:value-of select=\"1")))
    {
        AddObject(Processor, &Object, L"urn:mine");
        hr = IXSLProcessor_transform(Processor, &Done);
        ok_hex(hr, S_OK);
        IXSLProcessor_Release(Processor);
    }

    ok(Object.Refs == 1, "%ld references of the object are left\n", Object.Refs);
    IXMLDOMDocument2_Release(Other);
}

static const struct
{
    PCWSTR Expression;
    PCWSTR Text;            /* NULL: the transform fails */
    LONG Calls;
    WORD Flags;
    PCSTR Types;            /* of the arguments */
} s_Expressions[] =
{
    { L"o:text()", L"a<b", 1, DISPATCH_METHOD, "" },
    { L"string-length(o:text())", L"3", 1, DISPATCH_METHOD, "" },
    { L"o:number()", L"2.5", 1, DISPATCH_METHOD, "" },
    { L"o:number() + 1", L"3.5", 1, DISPATCH_METHOD, "" },
    { L"o:int()", L"-7", 1, DISPATCH_METHOD, "" },
    { L"o:int() + 1", L"-6", 1, DISPATCH_METHOD, "" },
    { L"o:yes()", L"true", 1, DISPATCH_METHOD, "" },
    { L"not(o:yes())", L"false", 1, DISPATCH_METHOD, "" },
    { L"o:date()", NULL, 1, DISPATCH_METHOD, "" },
    { L"o:money()", NULL, 1, DISPATCH_METHOD, "" },
    { L"concat('[', o:nothing(), ']')", NULL, 1, DISPATCH_METHOD, "" },
    { L"count(o:nothing())", NULL, 1, DISPATCH_METHOD, "" },
    { L"concat('[', o:null(), ']')", NULL, 1, DISPATCH_METHOD, "" },
    { L"count(o:null())", NULL, 1, DISPATCH_METHOD, "" },
    { L"o:first(/r/b)", L"2", 1, DISPATCH_METHOD, "9 " },
    { L"name(o:first(/r/b))", L"b", 1, DISPATCH_METHOD, "9 " },
    { L"count(o:first(/r/b)/following-sibling::*)", L"1", 1, DISPATCH_METHOD, "9 " },
    { L"count(o:first(/r/b) | /r/b)", L"2", 1, DISPATCH_METHOD, "9 " },
    { L"count(o:first(/r/none))", NULL, 1, DISPATCH_METHOD, "9 " },
    { L"count(o:same(/r/b))", L"2", 1, DISPATCH_METHOD, "9 " },
    { L"o:same(/r/b)[2]", L"3", 1, DISPATCH_METHOD, "9 " },
    { L"count(o:same(/r/b) | /r/*)", L"3", 1, DISPATCH_METHOD, "9 " },
    { L"o:same('s')", L"s", 1, DISPATCH_METHOD, "8 " },
    { L"o:same(1.5) + 1", L"2.5", 1, DISPATCH_METHOD, "5 " },
    { L"o:same(true())", L"true", 1, DISPATCH_METHOD, "11 " },
    { L"name(o:node())", L"w", 1, DISPATCH_METHOD, "" },
    { L"o:node()", L"other", 1, DISPATCH_METHOD, "" },
    { L"count(o:node()/ancestor::*)", L"1", 1, DISPATCH_METHOD, "" },
    { L"o:args()", L"0", 1, DISPATCH_METHOD, "" },
    { L"o:args('s', 1.5, true(), /r/b)", L"4", 1, DISPATCH_METHOD, "8 5 11 9 " },
    { L"o:args(/r/@none)", L"1", 1, DISPATCH_METHOD, "9 " },
    { L"o:args('', 0 div 0)", L"2", 1, DISPATCH_METHOD, "8 5 " },
    { L"o:prop()", L"prop", 1, DISPATCH_METHOD, "" },
    { L"o:get-prop()", L"prop", 1, DISPATCH_PROPERTYGET, "" },
    { L"o:get-prop('x')", L"prop", 1, DISPATCH_PROPERTYGET, "8 " },
    { L"o:get-text()", L"a<b", 1, DISPATCH_PROPERTYGET, "" },
    { L"o:get-missing()", NULL, 0, 0, "" },
    { L"o:fail()", NULL, 1, DISPATCH_METHOD, "" },
    { L"o:missing()", NULL, 0, 0, "" },
    { L"o:TEXT()", NULL, 0, 0, "" },
    { L"function-available('o:text')", L"true", 0, 0, "" },
    { L"function-available('o:missing')", L"false", 0, 0, "" },
    { L"function-available('o:get-prop')", L"true", 0, 0, "" },
};

static void Test_Expressions(BOOL Six)
{
    IXMLDOMDocument2 *Other = NewDocument(Six, L"<q><w>other</w></q>");
    IXMLDOMElement *Root = NULL;
    IXMLDOMNode *Node = NULL;
    UINT i;

    if (!Other)
        return;
    IXMLDOMDocument2_get_documentElement(Other, &Root);
    IXMLDOMElement_get_firstChild(Root, &Node);

    for (i = 0; i < _countof(s_Expressions); i++)
    {
        OBJECT Object = { { &s_ObjectVtbl }, 1, L"a<b", Node };
        IXSLProcessor *Processor = NewProcessor(Six, s_Expressions[i].Expression);
        CHAR What[80];
        HRESULT hr;

        if (!Processor)
            continue;
        sprintf(What, "%d.0 %S", Six ? 6 : 3, s_Expressions[i].Expression);
        hr = AddObject(Processor, &Object, L"urn:mine");
        ok(hr == S_OK, "%s: addObject 0x%lx\n", What, hr);
        s_Calls = 0;
        s_Flags = 0;
        s_Types[0] = 0;
        Transform(What, Processor, s_Expressions[i].Text);
        ok(s_Calls == s_Expressions[i].Calls, "%s: %ld calls\n", What, s_Calls);
        ok(s_Flags == s_Expressions[i].Flags, "%s: flags %x\n", What, s_Flags);
        ok(!strcmp(s_Types, s_Expressions[i].Types), "%s: arguments %s\n", What, s_Types);
        IXSLProcessor_Release(Processor);
        ok(Object.Refs == 1, "%s: %ld references are left\n", What, Object.Refs);
    }

    IXMLDOMNode_Release(Node);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument2_Release(Other);
}

static void Test_Processor(BOOL Six)
{
    OBJECT One = { { &s_ObjectVtbl }, 1, L"one" }, Two = { { &s_ObjectVtbl }, 1, L"two" };
    IXSLProcessor *Processor = NewProcessor(Six, L"concat(o:text(), $p)");
    IXMLDOMNode *Sheet = NULL;
    DOMNodeType Type;
    VARIANT Value;
    HRESULT hr;
    BSTR Name;

    if (!Processor)
        return;

    CheckState("new", Processor, READYSTATE_LOADED, L"");
    hr = AddObject(Processor, &One, L"urn:mine");
    ok_hex(hr, S_OK);
    Transform("one", Processor, L"onedefault");
    Transform("one again", Processor, L"onedefault");

    hr = AddObject(Processor, &Two, L"urn:mine");
    ok_hex(hr, S_OK);
    ok(One.Refs == 1, "%ld references of the first object are left\n", One.Refs);
    Transform("two", Processor, L"twodefault");

    hr = AddObject(Processor, &One, L"");
    ok_hex(hr, E_INVALIDARG);
    hr = AddObject(Processor, NULL, L"urn:other");
    ok_hex(hr, Six ? S_OK : E_INVALIDARG);
    Transform("none for another address", Processor, L"twodefault");

    /* Neither parameters nor objects nor the input are gone after a reset */
    Name = SysAllocString(L"p");
    V_VT(&Value) = VT_BSTR;
    V_BSTR(&Value) = SysAllocString(L"given");
    hr = IXSLProcessor_addParameter(Processor, Name, Value, NULL);
    ok_hex(hr, S_OK);
    VariantClear(&Value);
    SysFreeString(Name);
    hr = IXSLProcessor_reset(Processor);
    ok_hex(hr, S_OK);
    CheckState("reset", Processor, READYSTATE_LOADED, L"");
    VariantInit(&Value);
    hr = IXSLProcessor_get_input(Processor, &Value);
    ok_hex(hr, S_OK);
    ok_int(V_VT(&Value), VT_DISPATCH);
    VariantClear(&Value);
    Transform("behind a reset", Processor, L"twogiven");

    hr = IXSLProcessor_get_stylesheet(Processor, &Sheet);
    ok_hex(hr, S_OK);
    if (hr == S_OK)
    {
        Type = NODE_INVALID;
        IXMLDOMNode_get_nodeType(Sheet, &Type);
        ok_int(Type, NODE_DOCUMENT);
        IXMLDOMNode_Release(Sheet);
    }

    /* Only the later version takes an object away for a NULL */
    hr = AddObject(Processor, NULL, L"urn:mine");
    ok_hex(hr, Six ? S_OK : E_INVALIDARG);
    ok(Two.Refs == (Six ? 1 : 2), "%ld references of the second object are left\n", Two.Refs);

    IXSLProcessor_Release(Processor);
    ok(Two.Refs == 1, "%ld references of the second object are left\n", Two.Refs);
}

START_TEST(XsltProcessor)
{
    CoInitialize(NULL);
    Test_Expressions(FALSE);
    Test_Expressions(TRUE);
    Test_Processor(FALSE);
    Test_Processor(TRUE);
    Test_CallBack(FALSE);
    Test_CallBack(TRUE);
    CoUninitialize();
}

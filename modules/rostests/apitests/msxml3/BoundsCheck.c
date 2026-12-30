/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML: a negative index, and a range that ends far behind the text
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <initguid.h>
#include <msxml2.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_XMLSchemaCache30, 0xF5078F34, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XMLSchemaCache60, 0x88D96A07, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_SAXAttributes30, 0x3E784A01, 0xF3AE, 0x4DC0, 0x93, 0x54, 0x95, 0x26, 0xB9, 0x37, 0x0E, 0xBA);
DEFINE_CLSID(TEST_SAXAttributes60, 0x88D96A0E, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);

static const LONG Outside[] = { 1, 2, MAXLONG, -1, -2, -1000, MINLONG };

static IXMLDOMDocument *NewDocument(REFCLSID Clsid, PCWSTR Text)
{
    IXMLDOMDocument *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Source = SysAllocString(Text);
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        IXMLDOMDocument_loadXML(Doc, Source, &Loaded);
        ok(Loaded == VARIANT_TRUE, "Not loaded\n");
    }
    SysFreeString(Source);
    return Doc;
}

/* A collection with one namespace */
static void TestCollection(REFCLSID Clsid, REFCLSID DocClsid)
{
    IXMLDOMDocument *Doc = NewDocument(DocClsid,
        L"<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' targetNamespace='urn:one'><xs:element name='a'/></xs:schema>");
    IXMLDOMSchemaCollection *Cache = NULL;
    BSTR Uri = SysAllocString(L"urn:one"), Found;
    VARIANT Var;
    HRESULT hr;
    UINT i;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMSchemaCollection, (void **)&Cache);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK && Doc)
    {
        V_VT(&Var) = VT_DISPATCH;
        V_DISPATCH(&Var) = (IDispatch *)Doc;
        hr = IXMLDOMSchemaCollection_add(Cache, Uri, Var);
        ok(hr == S_OK, "add returned 0x%lx\n", hr);
        Found = NULL;
        hr = IXMLDOMSchemaCollection_get_namespaceURI(Cache, 0, &Found);
        ok(hr == S_OK && Found && !lstrcmpW(Found, Uri), "index 0: 0x%lx\n", hr);
        SysFreeString(Found);
        for (i = 0; i < _countof(Outside); i++)
        {
            Found = NULL;
            hr = IXMLDOMSchemaCollection_get_namespaceURI(Cache, Outside[i], &Found);
            ok(hr == E_FAIL && !Found, "index %ld: 0x%lx, %p\n", Outside[i], hr, Found);
        }
    }
    if (Cache)
        IXMLDOMSchemaCollection_Release(Cache);
    if (Doc)
        IXMLDOMDocument_Release(Doc);
    SysFreeString(Uri);
}

/* The object for the attributes of a writer, with one attribute */
static void TestAttributes(REFCLSID Clsid)
{
    BSTR Uri = SysAllocString(L"u"), Local = SysAllocString(L"l"), Name = SysAllocString(L"p:l");
    BSTR Type = SysAllocString(L"CDATA"), Value = SysAllocString(L"v");
    ISAXAttributes *Attributes = NULL;
    IMXAttributes *Writer = NULL;
    const WCHAR *Text;
    int Length;
    HRESULT hr;
    UINT i;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IMXAttributes, (void **)&Writer);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK && IMXAttributes_QueryInterface(Writer, &IID_ISAXAttributes, (void **)&Attributes) == S_OK)
    {
        hr = IMXAttributes_addAttribute(Writer, Uri, Local, Name, Type, Value);
        ok(hr == S_OK, "addAttribute returned 0x%lx\n", hr);
        Text = NULL;
        hr = ISAXAttributes_getValue(Attributes, 0, &Text, &Length);
        ok(hr == S_OK && Length == 1 && Text[0] == L'v', "index 0: 0x%lx\n", hr);
        for (i = 0; i < _countof(Outside); i++)
        {
            winetest_push_context("index %ld", Outside[i]);
            Text = NULL;
            hr = ISAXAttributes_getURI(Attributes, Outside[i], &Text, &Length);
            ok(hr == E_INVALIDARG && !Text, "getURI returned 0x%lx\n", hr);
            hr = ISAXAttributes_getLocalName(Attributes, Outside[i], &Text, &Length);
            ok(hr == E_INVALIDARG && !Text, "getLocalName returned 0x%lx\n", hr);
            hr = ISAXAttributes_getQName(Attributes, Outside[i], &Text, &Length);
            ok(hr == E_INVALIDARG && !Text, "getQName returned 0x%lx\n", hr);
            hr = ISAXAttributes_getType(Attributes, Outside[i], &Text, &Length);
            ok(hr == E_INVALIDARG && !Text, "getType returned 0x%lx\n", hr);
            hr = ISAXAttributes_getValue(Attributes, Outside[i], &Text, &Length);
            ok(hr == E_INVALIDARG && !Text, "getValue returned 0x%lx\n", hr);
            winetest_pop_context();
        }
        ISAXAttributes_Release(Attributes);
    }
    if (Writer)
        IMXAttributes_Release(Writer);
    SysFreeString(Uri);
    SysFreeString(Local);
    SysFreeString(Name);
    SysFreeString(Type);
    SysFreeString(Value);
}

/* Lists of a document with one child, one attribute and one selected node */
static void TestDocument(REFCLSID Clsid)
{
    IXMLDOMDocument *Doc = NewDocument(Clsid, L"<r a='1'>0123456789012345678901234567890123456789</r>");
    IXMLDOMNamedNodeMap *Map = NULL;
    IXMLDOMNodeList *Children = NULL, *Selected = NULL;
    IXMLDOMElement *Root = NULL;
    IXMLDOMText *Text = NULL;
    IXMLDOMNode *Node;
    BSTR Query = SysAllocString(L"/r"), Data;
    HRESULT hr;
    UINT i;

    if (!Doc)
        return;
    IXMLDOMDocument_get_documentElement(Doc, &Root);
    IXMLDOMElement_get_attributes(Root, &Map);
    IXMLDOMElement_get_childNodes(Root, &Children);
    IXMLDOMDocument_selectNodes(Doc, Query, &Selected);
    for (i = 0; i < _countof(Outside); i++)
    {
        winetest_push_context("index %ld", Outside[i]);
        Node = NULL;
        hr = IXMLDOMNamedNodeMap_get_item(Map, Outside[i], &Node);
        ok(hr == S_FALSE && !Node, "The map returned 0x%lx\n", hr);
        hr = IXMLDOMNodeList_get_item(Children, Outside[i], &Node);
        ok(hr == S_FALSE && !Node, "The children returned 0x%lx\n", hr);
        hr = IXMLDOMNodeList_get_item(Selected, Outside[i], &Node);
        ok(hr == S_FALSE && !Node, "The selection returned 0x%lx\n", hr);
        winetest_pop_context();
    }

    /* All of the text that is there, however long the range is */
    IXMLDOMElement_get_firstChild(Root, &Node);
    IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMText, (void **)&Text);
    IXMLDOMNode_Release(Node);
    for (i = 0; i < 4; i++)
    {
        static const LONG Counts[] = { 2, 3, MAXLONG - 36, MAXLONG };

        Data = NULL;
        hr = IXMLDOMText_substringData(Text, 38, Counts[i], &Data);
        ok(hr == S_OK && Data && !lstrcmpW(Data, L"89"), "%ld characters: 0x%lx\n", Counts[i], hr);
        SysFreeString(Data);
    }
    IXMLDOMText_Release(Text);
    IXMLDOMNodeList_Release(Selected);
    IXMLDOMNodeList_Release(Children);
    IXMLDOMNamedNodeMap_Release(Map);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument_Release(Doc);
    SysFreeString(Query);
}

START_TEST(BoundsCheck)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    TestCollection(&TEST_XMLSchemaCache30, &TEST_DOMDocument30);
    TestCollection(&TEST_XMLSchemaCache60, &TEST_DOMDocument60);
    TestAttributes(&TEST_SAXAttributes30);
    TestAttributes(&TEST_SAXAttributes60);
    TestDocument(&TEST_DOMDocument30);
    TestDocument(&TEST_DOMDocument60);
    CoUninitialize();
}

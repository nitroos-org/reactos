/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Set the typed value of an attribute that has no type
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml2.h>

#define DEFINE_GUID_(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const GUID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_GUID_(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_GUID_(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_GUID_(TEST_IID_IXMLDOMDocument, 0x2933BF81, 0x7B36, 0x11D2, 0xB2, 0x0E, 0x00, 0xC0, 0x4F, 0x98, 0x3E, 0x60);

static const struct
{
    PCWSTR Value;
    PCWSTR Xml;
} Values[] =
{
    { L"new", L"<root a=\"new\"/>" },
    { L"", L"<root a=\"\"/>" },
    { L"12", L"<root a=\"12\"/>" },
    { L"a & b", L"<root a=\"a &amp; b\"/>" },
};

static void CheckValue(IXMLDOMNode *Node, PCWSTR Expected, const char *Name)
{
    BSTR Text = NULL;
    VARIANT Value;
    HRESULT hr;

    VariantInit(&Value);
    hr = IXMLDOMNode_get_nodeValue(Node, &Value);
    ok(hr == S_OK && V_VT(&Value) == VT_BSTR, "%s: get_nodeValue 0x%08lx, type %d\n", Name, hr, V_VT(&Value));
    if (V_VT(&Value) == VT_BSTR)
        ok(!wcscmp(V_BSTR(&Value), Expected), "%s: value \"%ls\", expected \"%ls\"\n", Name, V_BSTR(&Value), Expected);
    VariantClear(&Value);
    hr = IXMLDOMNode_get_text(Node, &Text);
    ok(hr == S_OK && Text && !wcscmp(Text, Expected), "%s: text 0x%08lx \"%ls\", expected \"%ls\"\n", Name, hr,
       Text ? Text : L"(none)", Expected);
    SysFreeString(Text);
}

static void TestDocument(const GUID *Clsid, const char *Name)
{
    BSTR Source = SysAllocString(L"<root a=\"old\"/>"), Query = SysAllocString(L"/root/@a"), Xml;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    IXMLDOMDocument *Document = NULL;
    IXMLDOMElement *Root = NULL;
    IXMLDOMNode *Node = NULL;
    VARIANT Value;
    HRESULT hr;
    UINT i;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "%s: CoCreateInstance 0x%08lx\n", Name, hr);
    if (FAILED(hr))
        goto Exit;
    hr = IXMLDOMDocument_loadXML(Document, Source, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML 0x%08lx\n", Name, hr);
    IXMLDOMDocument_get_documentElement(Document, &Root);
    hr = IXMLDOMDocument_selectSingleNode(Document, Query, &Node);
    ok(hr == S_OK && Root && Node, "%s: no attribute 0x%08lx\n", Name, hr);
    if (!Root || !Node)
        goto Exit;

    for (i = 0; i < _countof(Values); i++)
    {
        V_VT(&Value) = VT_BSTR;
        V_BSTR(&Value) = SysAllocString(Values[i].Value);
        hr = IXMLDOMNode_put_nodeTypedValue(Node, Value);
        ok(hr == S_OK, "%s: put_nodeTypedValue \"%ls\" 0x%08lx\n", Name, Values[i].Value, hr);
        VariantClear(&Value);
        CheckValue(Node, Values[i].Value, Name);
        Xml = NULL;
        hr = IXMLDOMElement_get_xml(Root, &Xml);
        ok(hr == S_OK && Xml && !wcscmp(Xml, Values[i].Xml), "%s: xml 0x%08lx \"%ls\", expected \"%ls\"\n", Name, hr,
           Xml ? Xml : L"(none)", Values[i].Xml);
        SysFreeString(Xml);
    }

Exit:
    if (Node)
        IXMLDOMNode_Release(Node);
    if (Root)
        IXMLDOMElement_Release(Root);
    if (Document)
        IXMLDOMDocument_Release(Document);
    SysFreeString(Query);
    SysFreeString(Source);
}

START_TEST(AttributeTypedValue)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ok(hr == S_OK, "CoInitializeEx 0x%08lx\n", hr);
    TestDocument(&TEST_DOMDocument30, "3.0");
    TestDocument(&TEST_DOMDocument60, "6.0");
    CoUninitialize();
}

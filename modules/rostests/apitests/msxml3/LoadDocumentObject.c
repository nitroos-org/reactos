/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Load a document from another document that is given as an IDispatch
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

static void TestLoad(const GUID *ClsidSource, const GUID *Clsid, const char *Name)
{
    BSTR Xml = SysAllocString(L"<a b=\"1\">t<c/></a>"), Other = SysAllocString(L"<old/>"), Text = NULL;
    IXMLDOMDocument *Source = NULL, *Document = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    IXMLDOMElement *Root = NULL;
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(ClsidSource, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_IXMLDOMDocument, (void **)&Source);
    ok(hr == S_OK, "%s: CoCreateInstance 0x%08lx\n", Name, hr);
    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "%s: CoCreateInstance 0x%08lx\n", Name, hr);
    if (!Source || !Document)
        goto Exit;
    hr = IXMLDOMDocument_loadXML(Source, Xml, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML 0x%08lx\n", Name, hr);
    hr = IXMLDOMDocument_loadXML(Document, Other, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML 0x%08lx\n", Name, hr);

    V_VT(&Value) = VT_DISPATCH;
    V_DISPATCH(&Value) = (IDispatch *)Source;
    Loaded = VARIANT_FALSE;
    hr = IXMLDOMDocument_load(Document, Value, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: load 0x%08lx, %d\n", Name, hr, Loaded);

    /* The document has a tree of its own */
    hr = IXMLDOMDocument_loadXML(Source, Other, &Loaded);
    ok(hr == S_OK, "%s: loadXML 0x%08lx\n", Name, hr);
    hr = IXMLDOMDocument_get_documentElement(Document, &Root);
    ok(hr == S_OK && Root, "%s: no root element 0x%08lx\n", Name, hr);
    if (Root)
    {
        hr = IXMLDOMElement_get_xml(Root, &Text);
        ok(hr == S_OK && Text && !wcscmp(Text, Xml), "%s: xml 0x%08lx \"%ls\"\n", Name, hr, Text ? Text : L"(none)");
        SysFreeString(Text);
        IXMLDOMElement_Release(Root);
    }

Exit:
    if (Document)
        IXMLDOMDocument_Release(Document);
    if (Source)
        IXMLDOMDocument_Release(Source);
    SysFreeString(Other);
    SysFreeString(Xml);
}

/* Objects that give no document: load answers hrExpected, and the document has the text Expected afterwards */
static void TestNoDocument(const GUID *Clsid, const WCHAR *SourceXml, BOOL Element, VARTYPE Type, HRESULT hrExpected,
                           const WCHAR *Expected, const char *Name)
{
    IXMLDOMDocument *Source = NULL, *Document = NULL;
    BSTR Xml = SysAllocString(SourceXml), Other = SysAllocString(L"<old/>"), Text = NULL;
    VARIANT_BOOL Loaded;
    IXMLDOMElement *Root = NULL;
    IUnknown *Object;
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_IXMLDOMDocument, (void **)&Source);
    ok(hr == S_OK, "%s: CoCreateInstance 0x%08lx\n", Name, hr);
    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "%s: CoCreateInstance 0x%08lx\n", Name, hr);
    if (!Source || !Document)
        goto Exit;
    if (*SourceXml)
    {
        hr = IXMLDOMDocument_loadXML(Source, Xml, &Loaded);
        ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML 0x%08lx\n", Name, hr);
    }
    hr = IXMLDOMDocument_loadXML(Document, Other, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML 0x%08lx\n", Name, hr);

    Object = (IUnknown *)Source;
    if (Element)
    {
        hr = IXMLDOMDocument_get_documentElement(Source, &Root);
        ok(hr == S_OK && Root, "%s: no root element 0x%08lx\n", Name, hr);
        if (!Root)
            goto Exit;
        Object = (IUnknown *)Root;
    }
    V_VT(&Value) = Type;
    if (Type == VT_DISPATCH)
        V_DISPATCH(&Value) = (IDispatch *)Object;
    else
        V_UNKNOWN(&Value) = Object;
    Loaded = VARIANT_TRUE;
    hr = IXMLDOMDocument_load(Document, Value, &Loaded);
    ok(hr == hrExpected && Loaded == VARIANT_FALSE, "%s, type %u: load 0x%08lx, %d, expected 0x%08lx\n", Name, Type, hr, Loaded,
       hrExpected);
    hr = IXMLDOMDocument_get_xml(Document, &Text);
    ok(SUCCEEDED(hr) && !wcsncmp(Text ? Text : L"", Expected, max(wcslen(Expected), 1)), "%s, type %u: xml 0x%08lx \"%ls\"\n", Name, Type,
       hr, Text ? Text : L"(none)");
    SysFreeString(Text);

Exit:
    if (Root)
        IXMLDOMElement_Release(Root);
    if (Document)
        IXMLDOMDocument_Release(Document);
    if (Source)
        IXMLDOMDocument_Release(Source);
    SysFreeString(Other);
    SysFreeString(Xml);
}

START_TEST(LoadDocumentObject)
{
    static const VARTYPE Types[] = { VT_UNKNOWN, VT_DISPATCH };
    UINT i;

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ok(hr == S_OK, "CoInitializeEx 0x%08lx\n", hr);
    TestLoad(&TEST_DOMDocument30, &TEST_DOMDocument30, "3.0");
    TestLoad(&TEST_DOMDocument60, &TEST_DOMDocument60, "6.0");
    for (i = 0; i < _countof(Types); i++)
    {
        TestNoDocument(&TEST_DOMDocument30, L"", FALSE, Types[i], S_FALSE, L"", "3.0, no root element");
        TestNoDocument(&TEST_DOMDocument60, L"", FALSE, Types[i], S_FALSE, L"", "6.0, no root element");
        TestNoDocument(&TEST_DOMDocument30, L"<a/>", TRUE, Types[i], E_INVALIDARG, L"<old/>", "3.0, an element");
        TestNoDocument(&TEST_DOMDocument60, L"<a/>", TRUE, Types[i], E_INVALIDARG, L"<old/>", "6.0, an element");
        TestNoDocument(&TEST_DOMDocument30, L"<?xml version=\"1.0\" encoding=\"no-such-name\"?><a/>", FALSE, Types[i], S_FALSE,
                       L"", "3.0, unknown encoding");
        TestNoDocument(&TEST_DOMDocument60, L"<?xml version=\"1.0\" encoding=\"no-such-name\"?><a/>", FALSE, Types[i], S_FALSE,
                       L"", "6.0, unknown encoding");
    }
    CoUninitialize();
}

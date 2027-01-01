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

START_TEST(LoadDocumentObject)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ok(hr == S_OK, "CoInitializeEx 0x%08lx\n", hr);
    TestLoad(&TEST_DOMDocument30, &TEST_DOMDocument30, "3.0");
    TestLoad(&TEST_DOMDocument60, &TEST_DOMDocument60, "6.0");
    CoUninitialize();
}

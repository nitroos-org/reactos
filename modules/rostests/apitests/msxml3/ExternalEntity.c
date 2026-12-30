/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML: a reference to an external entity that is declared, but not loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml2.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_SAXXMLReader30, 0x3124C396, 0xFB13, 0x4836, 0xA6, 0xAD, 0x13, 0x17, 0xF1, 0x71, 0x36, 0x88);
DEFINE_CLSID(TEST_SAXXMLReader60, 0x88D96A0C, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_IXMLDOMDocument2, 0x2933BF95, 0x7B36, 0x11D2, 0xB2, 0x0E, 0x00, 0xC0, 0x4F, 0x98, 0x3E, 0x60);
DEFINE_CLSID(TEST_ISAXXMLReader, 0xA4F96ED0, 0xF829, 0x476E, 0x81, 0xC0, 0xCD, 0xC7, 0xBD, 0x2A, 0x08, 0x02);
DEFINE_CLSID(TEST_ISAXContentHandler, 0x1545CDFA, 0x9E4E, 0x4497, 0xA8, 0xA4, 0x2B, 0xF7, 0xD0, 0x11, 0x2C, 0x44);

/* Nothing with this name is there */
#define EXTERNAL L"SYSTEM 'file:///C:/externalentity-not-there.xml'"

static const struct
{
    PCSTR What;
    PCWSTR Xml;
    PCWSTR Skipped; /* the names, each followed by a space */
    PCWSTR Text;
} Tests[] =
{
    { "external", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L">]><r>a&e;b</r>", L"e ", L"ab" },
    { "external, public", L"<!DOCTYPE r [<!ENTITY e PUBLIC 'p' 'file:///C:/externalentity-not-there.xml'>]><r>a&e;b</r>", L"e ", L"ab" },
    { "external, twice", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L">]><r>&e;a<x>&e;</x></r>", L"e e ", L"a" },
    { "external in an internal one", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L"><!ENTITY i 'x&e;y'>]><r>a&i;b</r>", L"e ", L"axyb" },
    { "internal", L"<!DOCTYPE r [<!ENTITY i 'xy'>]><r>a&i;b</r>", L"", L"axyb" },
    { "internal, empty", L"<!DOCTYPE r [<!ENTITY i ''>]><r>a&i;b</r>", L"i ", L"ab" },
    { "parameter", L"<!DOCTYPE r [<!ENTITY % p " EXTERNAL L"> %p;]><r>ab</r>", NULL, L"ab" },
};

static WCHAR s_Skipped[64], s_Text[64];

static void Append(PWSTR Buffer, PCWSTR Text, INT Length)
{
    SIZE_T Used = lstrlenW(Buffer);

    if (Used + Length < 64)
    {
        CopyMemory(Buffer + Used, Text, Length * sizeof(WCHAR));
        Buffer[Used + Length] = 0;
    }
}

static HRESULT STDMETHODCALLTYPE Handler_QueryInterface(ISAXContentHandler *This, REFIID riid, void **Object)
{
    *Object = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &TEST_ISAXContentHandler) ? This : NULL;
    return *Object ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Handler_AddRef(ISAXContentHandler *This) { return 2; }
static ULONG STDMETHODCALLTYPE Handler_Release(ISAXContentHandler *This) { return 1; }
static HRESULT STDMETHODCALLTYPE Handler_putDocumentLocator(ISAXContentHandler *This, ISAXLocator *Locator) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_startDocument(ISAXContentHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_endDocument(ISAXContentHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_startPrefixMapping(ISAXContentHandler *This, const WCHAR *Prefix, int PrefixLength,
        const WCHAR *Uri, int UriLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_endPrefixMapping(ISAXContentHandler *This, const WCHAR *Prefix, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_startElement(ISAXContentHandler *This, const WCHAR *Uri, int UriLength,
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength, ISAXAttributes *Attributes) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_endElement(ISAXContentHandler *This, const WCHAR *Uri, int UriLength,
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Handler_characters(ISAXContentHandler *This, const WCHAR *Text, int Length)
{
    Append(s_Text, Text, Length);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Handler_ignorableWhitespace(ISAXContentHandler *This, const WCHAR *Text, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_processingInstruction(ISAXContentHandler *This, const WCHAR *Target, int TargetLength,
        const WCHAR *Data, int DataLength) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Handler_skippedEntity(ISAXContentHandler *This, const WCHAR *Name, int Length)
{
    Append(s_Skipped, Name, Length);
    Append(s_Skipped, L" ", 1);
    return S_OK;
}

static const ISAXContentHandlerVtbl HandlerVtbl =
{
    Handler_QueryInterface, Handler_AddRef, Handler_Release, Handler_putDocumentLocator, Handler_startDocument,
    Handler_endDocument, Handler_startPrefixMapping, Handler_endPrefixMapping, Handler_startElement, Handler_endElement,
    Handler_characters, Handler_ignorableWhitespace, Handler_processingInstruction, Handler_skippedEntity
};
static ISAXContentHandler s_Handler = { (ISAXContentHandlerVtbl *)&HandlerVtbl };

static void SetProhibitDtd(IUnknown *Object, BOOL Reader)
{
    VARIANT Value;
    HRESULT hr;
    BSTR Name;

    V_VT(&Value) = VT_BOOL;
    V_BOOL(&Value) = VARIANT_FALSE;
    Name = SysAllocString(Reader ? L"prohibit-dtd" : L"ProhibitDTD");
    if (Reader)
        hr = ISAXXMLReader_putFeature((ISAXXMLReader *)Object, Name, VARIANT_FALSE);
    else
        hr = IXMLDOMDocument2_setProperty((IXMLDOMDocument2 *)Object, Name, Value);
    ok(hr == S_OK, "ProhibitDTD returned 0x%lx\n", hr);
    SysFreeString(Name);
}

static void TestReader(REFCLSID Clsid, UINT Version, UINT Test)
{
    ISAXXMLReader *Reader = NULL;
    VARIANT Text;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_ISAXXMLReader, (void **)&Reader);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    if (Version == 6)
        SetProhibitDtd((IUnknown *)Reader, TRUE);
    s_Skipped[0] = s_Text[0] = 0;
    ISAXXMLReader_putContentHandler(Reader, &s_Handler);
    V_VT(&Text) = VT_BSTR;
    V_BSTR(&Text) = SysAllocString(Tests[Test].Xml);
    hr = ISAXXMLReader_parse(Reader, Text);
    ok(hr == S_OK, "parse returned 0x%lx\n", hr);
    ok(!lstrcmpW(s_Text, Tests[Test].Text), "text '%ls'\n", s_Text);
    if (Tests[Test].Skipped)
        ok(!lstrcmpW(s_Skipped, Tests[Test].Skipped), "skipped '%ls'\n", s_Skipped);
    VariantClear(&Text);
    ISAXXMLReader_Release(Reader);
}

static void TestDocument(REFCLSID Clsid, UINT Version, UINT Test)
{
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    IXMLDOMDocument2 *Doc = NULL;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    IXMLDOMDocument2_put_async(Doc, VARIANT_FALSE);
    IXMLDOMDocument2_put_resolveExternals(Doc, VARIANT_FALSE);
    IXMLDOMDocument2_put_validateOnParse(Doc, VARIANT_FALSE);
    if (Version == 6)
        SetProhibitDtd((IUnknown *)Doc, FALSE);
    Text = SysAllocString(Tests[Test].Xml);
    hr = IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "loadXML returned 0x%lx, %d\n", hr, Loaded);
    SysFreeString(Text);
    IXMLDOMDocument2_Release(Doc);
}

START_TEST(ExternalEntity)
{
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    for (i = 0; i < _countof(Tests); i++)
    {
        winetest_push_context("%s", Tests[i].What);
        TestReader(&TEST_SAXXMLReader30, 3, i);
        TestReader(&TEST_SAXXMLReader60, 6, i);
        TestDocument(&TEST_DOMDocument30, 3, i);
        TestDocument(&TEST_DOMDocument60, 6, i);
        winetest_pop_context();
    }
    CoUninitialize();
}

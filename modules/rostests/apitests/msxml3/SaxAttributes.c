/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML ISAXAttributes: finding an attribute by its name, with an empty text and with no text
 *              for a missing namespace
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

DEFINE_CLSID(TEST_SAXXMLReader30, 0x3124C396, 0xFB13, 0x4836, 0xA6, 0xAD, 0x13, 0x17, 0xF1, 0x71, 0x36, 0x88);
DEFINE_CLSID(TEST_SAXXMLReader40, 0x7C6E29BC, 0x8B8B, 0x4C3D, 0x85, 0x9E, 0xAF, 0x6C, 0xD1, 0x58, 0xBE, 0x0F);
DEFINE_CLSID(TEST_SAXXMLReader60, 0x88D96A0C, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_ISAXXMLReader, 0xA4F96ED0, 0xF829, 0x476E, 0x81, 0xC0, 0xCD, 0xC7, 0xBD, 0x2A, 0x08, 0x02);
DEFINE_CLSID(TEST_ISAXContentHandler, 0x1545CDFA, 0x9E4E, 0x4497, 0xA8, 0xA4, 0x2B, 0xF7, 0xD0, 0x11, 0x2C, 0x44);

/* What the methods return for the attributes of <r xmlns:p="urn:test:p" a="1" p:b="2"/>. 3.0 counts the declaration */
static const struct
{
    PCWSTR Uri;
    INT UriLength;
    PCWSTR Name;
    struct { HRESULT hr; INT Index; } Version3, Version6;
    WCHAR Value;
} Tests[] =
{
    { L"",           0,  L"a", { S_OK, 1 },          { S_OK, 0 },         L'1' },
    { NULL,          0,  L"a", { E_INVALIDARG, -1 }, { S_OK, 0 },         L'1' },
    { L"urn:test:p", 10, L"b", { S_OK, 2 },          { S_OK, 1 },         L'2' },
    { L"",           0,  L"b", { E_INVALIDARG, -1 }, { E_INVALIDARG, 0 }, 0 },
    { NULL,          0,  L"b", { E_INVALIDARG, -1 }, { E_INVALIDARG, 0 }, 0 },
    { L"",           0,  L"c", { E_INVALIDARG, -1 }, { E_INVALIDARG, 0 }, 0 },
    { NULL,          0,  L"c", { E_INVALIDARG, -1 }, { E_INVALIDARG, 0 }, 0 },
};

static UINT s_Version, s_Elements;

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
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength, ISAXAttributes *Attributes)
{
    static const INT Lengths[] = { 1, 10, -1, 0 };
    HRESULT hr, hrExpected;
    const WCHAR *Value, *Type;
    INT Index, Expected, Length;
    UINT i;

    s_Elements++;

    /* No text, but a length: refused before anything is read. 4.0 refuses it without a length too */
    for (i = 0; i < (s_Version == 4 ? 4 : 3); i++)
    {
        winetest_push_context("%u.0, length %d", s_Version, Lengths[i]);
        hr = ISAXAttributes_getIndexFromName(Attributes, NULL, Lengths[i], L"a", 1, &Index);
        ok(hr == E_POINTER, "getIndexFromName returned 0x%lx\n", hr);
        hr = ISAXAttributes_getValueFromName(Attributes, NULL, Lengths[i], L"a", 1, &Value, &Length);
        ok(hr == E_POINTER, "getValueFromName returned 0x%lx\n", hr);
        hr = ISAXAttributes_getTypeFromName(Attributes, NULL, Lengths[i], L"a", 1, &Type, &Length);
        ok(hr == E_POINTER, "getTypeFromName returned 0x%lx\n", hr);
        winetest_pop_context();
    }
    if (s_Version == 4)
        return S_OK;

    for (i = 0; i < _countof(Tests); i++)
    {
        winetest_push_context("%u.0, %S, %S", s_Version, Tests[i].Uri ? Tests[i].Uri : L"(none)", Tests[i].Name);
        hrExpected = s_Version == 3 ? Tests[i].Version3.hr : Tests[i].Version6.hr;
        Expected = s_Version == 3 ? Tests[i].Version3.Index : Tests[i].Version6.Index;

        Index = -1;
        hr = ISAXAttributes_getIndexFromName(Attributes, Tests[i].Uri, Tests[i].UriLength, Tests[i].Name, 1, &Index);
        ok(hr == hrExpected && Index == Expected, "getIndexFromName returned 0x%lx, %d\n", hr, Index);

        Value = NULL;
        Length = -1;
        hr = ISAXAttributes_getValueFromName(Attributes, Tests[i].Uri, Tests[i].UriLength, Tests[i].Name, 1, &Value, &Length);
        ok(hr == hrExpected, "getValueFromName returned 0x%lx\n", hr);
        if (hr == S_OK)
            ok(Length == 1 && Value && *Value == Tests[i].Value, "value of length %d\n", Length);

        hr = ISAXAttributes_getTypeFromName(Attributes, Tests[i].Uri, Tests[i].UriLength, Tests[i].Name, 1, &Type, &Length);
        todo_ros_if(hrExpected == S_OK)
            ok(hr == hrExpected, "getTypeFromName returned 0x%lx\n", hr);
        winetest_pop_context();
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Handler_endElement(ISAXContentHandler *This, const WCHAR *Uri, int UriLength,
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_characters(ISAXContentHandler *This, const WCHAR *Text, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_ignorableWhitespace(ISAXContentHandler *This, const WCHAR *Text, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_processingInstruction(ISAXContentHandler *This, const WCHAR *Target, int TargetLength,
        const WCHAR *Data, int DataLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_skippedEntity(ISAXContentHandler *This, const WCHAR *Name, int Length) { return S_OK; }

static const ISAXContentHandlerVtbl HandlerVtbl =
{
    Handler_QueryInterface, Handler_AddRef, Handler_Release, Handler_putDocumentLocator, Handler_startDocument,
    Handler_endDocument, Handler_startPrefixMapping, Handler_endPrefixMapping, Handler_startElement, Handler_endElement,
    Handler_characters, Handler_ignorableWhitespace, Handler_processingInstruction, Handler_skippedEntity
};
static ISAXContentHandler s_Handler = { (ISAXContentHandlerVtbl *)&HandlerVtbl };

static void TestReader(REFCLSID Clsid, UINT Version)
{
    ISAXXMLReader *Reader = NULL;
    VARIANT Text;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_ISAXXMLReader, (void **)&Reader);
    if (Version == 4 && hr == REGDB_E_CLASSNOTREG)
    {
        /* A 32-bit program on a 64-bit system */
        skip("No 4.0\n");
        return;
    }
    ok(hr == S_OK, "%u.0: CoCreateInstance returned 0x%lx\n", Version, hr);
    if (hr != S_OK)
        return;
    s_Version = Version;
    s_Elements = 0;
    ISAXXMLReader_putContentHandler(Reader, &s_Handler);
    V_VT(&Text) = VT_BSTR;
    V_BSTR(&Text) = SysAllocString(L"<r xmlns:p=\"urn:test:p\" a=\"1\" p:b=\"2\"/>");
    hr = ISAXXMLReader_parse(Reader, Text);
    ok(hr == S_OK, "%u.0: parse returned 0x%lx\n", Version, hr);
    ok(s_Elements == 1, "%u.0: %u elements\n", Version, s_Elements);
    VariantClear(&Text);
    ISAXXMLReader_Release(Reader);
}

START_TEST(SaxAttributes)
{
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    TestReader(&TEST_SAXXMLReader30, 3);
    TestReader(&TEST_SAXXMLReader40, 4);
    TestReader(&TEST_SAXXMLReader60, 6);
    CoUninitialize();
}

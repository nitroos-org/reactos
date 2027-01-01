/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML: what a SAX reader reports for a reference to an entity, and in which order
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
DEFINE_CLSID(TEST_SAXXMLReader60, 0x88D96A0C, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_MXXMLWriter30, 0x3D813DFE, 0x6C91, 0x4A4E, 0x8F, 0x41, 0x04, 0x34, 0x6A, 0x84, 0x1D, 0x9C);
DEFINE_CLSID(TEST_MXXMLWriter60, 0x88D96A0F, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_ISAXXMLReader, 0xA4F96ED0, 0xF829, 0x476E, 0x81, 0xC0, 0xCD, 0xC7, 0xBD, 0x2A, 0x08, 0x02);
DEFINE_CLSID(TEST_ISAXContentHandler, 0x1545CDFA, 0x9E4E, 0x4497, 0xA8, 0xA4, 0x2B, 0xF7, 0xD0, 0x11, 0x2C, 0x44);
DEFINE_CLSID(TEST_ISAXLexicalHandler, 0x7F85D5F5, 0x47A8, 0x4497, 0xBD, 0xA5, 0x84, 0xBA, 0x04, 0x81, 0x9E, 0xA6);

/* Nothing with this name is there, and nothing is read */
#define EXTERNAL L"SYSTEM 'file:///C:/saxentities-not-there.xml'"

/* 'text': characters, (e and )e: start and end of the entity e, !e: e is skipped, <n> and </n>: an element */
static const struct
{
    PCSTR What;
    PCWSTR Xml;
    PCWSTR Calls;
} Tests[] =
{
    { "internal", L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>a&e;b</r>", L"<r>'a'(e'xy')e'b'</r>" },
    { "empty", L"<!DOCTYPE r [<!ENTITY e ''>]><r>a&e;b</r>", L"<r>'a'(e)e'b'</r>" },
    { "declared only", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L">]><r>ab</r>", L"<r>'ab'</r>" },
    { "external", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L">]><r>a&e;b</r>", L"<r>'a'!e'b'</r>" },
    { "external in an internal one", L"<!DOCTYPE r [<!ENTITY e " EXTERNAL L"><!ENTITY i 'x&e;y'>]><r>a&i;b</r>",
      L"<r>'a'(i'x'!e'y')i'b'</r>" },
    { "external parameter entity", L"<!DOCTYPE r [<!ENTITY % p " EXTERNAL L"> %p;]><r>ab</r>", L"!%p<r>'ab'</r>" },
    /* The same rules put together */
    { "internal in an internal one", L"<!DOCTYPE r [<!ENTITY e 'xy'><!ENTITY i 'm&e;n'>]><r>a&i;b</r>", L"<r>'a'(i'm'(e'xy')e'n')i'b'</r>" },
    { "two that end together", L"<!DOCTYPE r [<!ENTITY e 'xy'><!ENTITY i 'm&e;'>]><r>a&i;b</r>", L"<r>'a'(i'm'(e'xy')e)i'b'</r>" },
    { "before a tag", L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>&e;<n/>&e;</r>", L"<r>(e'xy')e<n></n>(e'xy')e</r>" },
    { "empty, before a tag", L"<!DOCTYPE r [<!ENTITY e ''>]><r>&e;<n/>&e;</r>", L"<r>(e)e<n></n>(e)e</r>" },
    { "twice", L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>&e;&e;</r>", L"<r>(e'xy')e(e'xy')e</r>" },
    { "with an element", L"<!DOCTYPE r [<!ENTITY e 'x<n>y</n>z'>]><r>a&e;b</r>", L"<r>'a'(e'x'<n>'y'</n>'z')e'b'</r>" },
};

static WCHAR s_Calls[200];
static HRESULT s_Characters;
static UINT s_CharacterCalls;

static void Add(PCWSTR Before, PCWSTR Text, INT Length, PCWSTR Behind)
{
    SIZE_T Used = lstrlenW(s_Calls);

    if (Used + lstrlenW(Before) + Length + lstrlenW(Behind) >= _countof(s_Calls))
        return;
    lstrcpyW(s_Calls + Used, Before);
    Used += lstrlenW(Before);
    CopyMemory(s_Calls + Used, Text, Length * sizeof(WCHAR));
    lstrcpyW(s_Calls + Used + Length, Behind);
}

static HRESULT STDMETHODCALLTYPE Content_QueryInterface(ISAXContentHandler *This, REFIID riid, void **Object)
{
    *Object = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &TEST_ISAXContentHandler) ? This : NULL;
    return *Object ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Content_AddRef(ISAXContentHandler *This) { return 2; }
static ULONG STDMETHODCALLTYPE Content_Release(ISAXContentHandler *This) { return 1; }
static HRESULT STDMETHODCALLTYPE Content_putDocumentLocator(ISAXContentHandler *This, ISAXLocator *Locator) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Content_startDocument(ISAXContentHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Content_endDocument(ISAXContentHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Content_startPrefixMapping(ISAXContentHandler *This, const WCHAR *Prefix, int PrefixLength,
        const WCHAR *Uri, int UriLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Content_endPrefixMapping(ISAXContentHandler *This, const WCHAR *Prefix, int Length) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Content_startElement(ISAXContentHandler *This, const WCHAR *Uri, int UriLength,
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength, ISAXAttributes *Attributes)
{
    Add(L"<", QName, QNameLength, L">");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Content_endElement(ISAXContentHandler *This, const WCHAR *Uri, int UriLength,
        const WCHAR *Name, int NameLength, const WCHAR *QName, int QNameLength)
{
    Add(L"</", QName, QNameLength, L">");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Content_characters(ISAXContentHandler *This, const WCHAR *Text, int Length)
{
    s_CharacterCalls++;
    Add(L"'", Text, Length, L"'");
    return s_Characters;
}

static HRESULT STDMETHODCALLTYPE Content_ignorableWhitespace(ISAXContentHandler *This, const WCHAR *Text, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Content_processingInstruction(ISAXContentHandler *This, const WCHAR *Target, int TargetLength,
        const WCHAR *Data, int DataLength) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Content_skippedEntity(ISAXContentHandler *This, const WCHAR *Name, int Length)
{
    Add(L"!", Name, Length, L"");
    return S_OK;
}

static ISAXContentHandlerVtbl s_ContentVtbl =
{
    Content_QueryInterface, Content_AddRef, Content_Release, Content_putDocumentLocator, Content_startDocument,
    Content_endDocument, Content_startPrefixMapping, Content_endPrefixMapping, Content_startElement, Content_endElement,
    Content_characters, Content_ignorableWhitespace, Content_processingInstruction, Content_skippedEntity
};
static ISAXContentHandler s_Content = { &s_ContentVtbl };

static HRESULT STDMETHODCALLTYPE Lexical_QueryInterface(ISAXLexicalHandler *This, REFIID riid, void **Object)
{
    *Object = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &TEST_ISAXLexicalHandler) ? This : NULL;
    return *Object ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Lexical_AddRef(ISAXLexicalHandler *This) { return 2; }
static ULONG STDMETHODCALLTYPE Lexical_Release(ISAXLexicalHandler *This) { return 1; }
static HRESULT STDMETHODCALLTYPE Lexical_startDTD(ISAXLexicalHandler *This, const WCHAR *Name, int NameLength,
        const WCHAR *PublicId, int PublicLength, const WCHAR *SystemId, int SystemLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Lexical_endDTD(ISAXLexicalHandler *This) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Lexical_startEntity(ISAXLexicalHandler *This, const WCHAR *Name, int Length)
{
    Add(L"(", Name, Length, L"");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Lexical_endEntity(ISAXLexicalHandler *This, const WCHAR *Name, int Length)
{
    Add(L")", Name, Length, L"");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Lexical_startCDATA(ISAXLexicalHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Lexical_endCDATA(ISAXLexicalHandler *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Lexical_comment(ISAXLexicalHandler *This, const WCHAR *Text, int Length) { return S_OK; }

static ISAXLexicalHandlerVtbl s_LexicalVtbl =
{
    Lexical_QueryInterface, Lexical_AddRef, Lexical_Release, Lexical_startDTD, Lexical_endDTD, Lexical_startEntity,
    Lexical_endEntity, Lexical_startCDATA, Lexical_endCDATA, Lexical_comment
};
static ISAXLexicalHandler s_Lexical = { &s_LexicalVtbl };

static ISAXXMLReader *NewReader(UINT Version)
{
    ISAXXMLReader *Reader = NULL;
    VARIANT Handler;
    HRESULT hr;

    hr = CoCreateInstance(Version == 3 ? &TEST_SAXXMLReader30 : &TEST_SAXXMLReader60, NULL, CLSCTX_INPROC_SERVER,
                          &TEST_ISAXXMLReader, (void **)&Reader);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return NULL;
    if (Version == 6)
    {
        hr = ISAXXMLReader_putFeature(Reader, L"prohibit-dtd", VARIANT_FALSE);
        ok(hr == S_OK, "prohibit-dtd returned 0x%lx\n", hr);
    }
    ISAXXMLReader_putContentHandler(Reader, &s_Content);
    V_VT(&Handler) = VT_UNKNOWN;
    V_UNKNOWN(&Handler) = (IUnknown *)&s_Lexical;
    hr = ISAXXMLReader_putProperty(Reader, L"http://xml.org/sax/properties/lexical-handler", Handler);
    ok(hr == S_OK, "lexical-handler returned 0x%lx\n", hr);
    s_Calls[0] = 0;
    s_CharacterCalls = 0;
    return Reader;
}

static HRESULT Parse(ISAXXMLReader *Reader, PCWSTR Xml)
{
    VARIANT Text;
    HRESULT hr;

    V_VT(&Text) = VT_BSTR;
    V_BSTR(&Text) = SysAllocString(Xml);
    hr = ISAXXMLReader_parse(Reader, Text);
    VariantClear(&Text);
    return hr;
}

static void TestCalls(UINT Version, UINT Test)
{
    ISAXXMLReader *Reader = NewReader(Version);
    HRESULT hr;

    if (!Reader)
        return;
    hr = Parse(Reader, Tests[Test].Xml);
    ok(hr == S_OK, "%s, %u.0: parse returned 0x%lx\n", Tests[Test].What, Version, hr);
    ok(!lstrcmpW(s_Calls, Tests[Test].Calls), "%s, %u.0: %ls, expected %ls\n", Tests[Test].What, Version, s_Calls, Tests[Test].Calls);
    ISAXXMLReader_Release(Reader);
}

static void TestFeatures(UINT Version)
{
    static const PCWSTR Features[] = { L"http://xml.org/sax/features/external-general-entities",
                                       L"http://xml.org/sax/features/external-parameter-entities" };
    static const VARIANT_BOOL Set[] = { VARIANT_TRUE, VARIANT_FALSE };
    ISAXXMLReader *Reader = NewReader(Version);
    VARIANT_BOOL Value;
    HRESULT hr;
    UINT i, j;

    if (!Reader)
        return;
    for (i = 0; i < _countof(Features); i++)
    {
        Value = 0x55;
        hr = ISAXXMLReader_getFeature(Reader, Features[i], &Value);
        ok(hr == S_OK && Value == VARIANT_FALSE, "%u.0, %u: a new reader has 0x%lx, %d\n", Version, i, hr, Value);
        for (j = 0; j < _countof(Set); j++)
        {
            hr = ISAXXMLReader_putFeature(Reader, Features[i], Set[j]);
            ok(hr == S_OK, "%u.0, %u: putFeature %d returned 0x%lx\n", Version, i, Set[j], hr);
            Value = 0x55;
            hr = ISAXXMLReader_getFeature(Reader, Features[i], &Value);
            ok(hr == S_OK && Value == Set[j], "%u.0, %u: 0x%lx, %d, expected %d\n", Version, i, hr, Value, Set[j]);
        }
    }
    ISAXXMLReader_Release(Reader);
}

/* The writer as the content handler, as a program copies a document */
static void TestWriter(UINT Version, PCWSTR Xml, PCWSTR Expected)
{
    ISAXXMLReader *Reader = NewReader(Version);
    ISAXContentHandler *Content = NULL;
    IMXWriter *Writer = NULL;
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(Version == 3 ? &TEST_MXXMLWriter30 : &TEST_MXXMLWriter60, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IMXWriter, (void **)&Writer);
    ok(hr == S_OK, "%u.0: no writer, 0x%lx\n", Version, hr);
    if (hr == S_OK)
    {
        hr = IMXWriter_QueryInterface(Writer, &TEST_ISAXContentHandler, (void **)&Content);
        ok(hr == S_OK, "%u.0: no ISAXContentHandler, 0x%lx\n", Version, hr);
    }
    if (Reader && Content)
    {
        IMXWriter_put_omitXMLDeclaration(Writer, VARIANT_TRUE);
        ISAXXMLReader_putContentHandler(Reader, Content);
        hr = Parse(Reader, Xml);
        ok(hr == S_OK, "%ls, writer %u.0: parse returned 0x%lx\n", Xml, Version, hr);
        VariantInit(&Value);
        hr = IMXWriter_get_output(Writer, &Value);
        ok(hr == S_OK && V_VT(&Value) == VT_BSTR && V_BSTR(&Value) && !lstrcmpW(V_BSTR(&Value), Expected),
           "%ls, writer %u.0: 0x%lx, %ls, expected %ls\n", Xml, Version, hr, V_VT(&Value) == VT_BSTR ? V_BSTR(&Value) : L"nothing", Expected);
        VariantClear(&Value);
        ISAXXMLReader_putContentHandler(Reader, NULL);
    }
    if (Content)
        ISAXContentHandler_Release(Content);
    if (Writer)
        IMXWriter_Release(Writer);
    if (Reader)
        ISAXXMLReader_Release(Reader);
}

/* A handler that fails ends the parsing, also in the middle of a text */
static void TestFailure(UINT Version, PCWSTR Xml)
{
    ISAXXMLReader *Reader = NewReader(Version);
    HRESULT hr;

    if (!Reader)
        return;
    s_Characters = E_FAIL;
    hr = Parse(Reader, Xml);
    s_Characters = S_OK;
    ok(hr == E_FAIL && s_CharacterCalls == 1, "%u.0: parse returned 0x%lx, %u calls\n", Version, hr, s_CharacterCalls);
    ISAXXMLReader_Release(Reader);
}

START_TEST(SaxEntities)
{
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    for (i = 0; i < _countof(Tests); i++)
    {
        TestCalls(3, i);
        TestCalls(6, i);
    }
    TestFeatures(3);
    TestFeatures(6);
    for (i = 3; i <= 6; i += 3)
    {
        TestWriter(i, L"<!DOCTYPE r [<!ENTITY % p " EXTERNAL L"> %p;]><r>ab</r>", L"<r>ab</r>");
        TestWriter(i, L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>a&e;b</r>", L"<r>axyb</r>");
        TestWriter(i, L"<!DOCTYPE r [<!ENTITY e ''>]><r>a&e;b</r>", L"<r>ab</r>");
    }
    TestFailure(3, L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>&e;b</r>");
    TestFailure(6, L"<!DOCTYPE r [<!ENTITY e 'xy'>]><r>&e;b</r>");
    TestFailure(3, L"<r>a\r\nb</r>");
    TestFailure(6, L"<r>a\r\nb</r>");
    CoUninitialize();
}

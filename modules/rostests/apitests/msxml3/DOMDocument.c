/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML3 COM class registration: the DOMDocument coclasses must be
 *              creatable through CoCreateInstance, as installers do.
 *              Long documents in several encodings, from streams that give blocks of any size.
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
DEFINE_CLSID(TEST_DOMDocument,   0xF6D90F11, 0x9C73, 0x11D3, 0xB3, 0x2E, 0x00, 0xC0, 0x4F, 0x99, 0x0B, 0xB4);
DEFINE_CLSID(TEST_FreeThreadedDOMDocument30, 0xF5078F33, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_FreeThreadedDOMDocument,   0xF6D90F12, 0x9C73, 0x11D3, 0xB3, 0x2E, 0x00, 0xC0, 0x4F, 0x99, 0x0B, 0xB4);
DEFINE_CLSID(TEST_XMLHTTP30,     0xF5078F35, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XMLSchemaCache30, 0xF5078F34, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XSLTemplate30, 0xF5078F36, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_SAXXMLReader30, 0x3124C396, 0xFB13, 0x4836, 0xA6, 0xAD, 0x13, 0x17, 0xF1, 0x71, 0x36, 0x88);
DEFINE_CLSID(TEST_MXXMLWriter30, 0x3D813DFE, 0x6C91, 0x4A4E, 0x8F, 0x41, 0x04, 0x34, 0x6A, 0x84, 0x1D, 0x9C);
DEFINE_CLSID(TEST_SAXAttributes30, 0x3E784A01, 0xF3AE, 0x4DC0, 0x93, 0x54, 0x95, 0x26, 0xB9, 0x37, 0x0E, 0xBA);

DEFINE_CLSID(TEST_IID_ISAXXMLReader, 0xA4F96ED0, 0xF829, 0x476E, 0x81, 0xC0, 0xCD, 0xC7, 0xBD, 0x2A, 0x08, 0x02);
DEFINE_CLSID(TEST_IID_ISAXContentHandler, 0x1545CDFA, 0x9E4E, 0x4497, 0xA8, 0xA4, 0x2B, 0xF7, 0xD0, 0x11, 0x2C, 0x44);

static const struct
{
    const CLSID *clsid;
    const char *name;
} classes[] =
{
    { &TEST_DOMDocument30, "DOMDocument30" },
    { &TEST_DOMDocument, "DOMDocument" },
    { &TEST_FreeThreadedDOMDocument30, "FreeThreadedDOMDocument30" },
    { &TEST_FreeThreadedDOMDocument, "FreeThreadedDOMDocument" },
    { &TEST_XMLHTTP30, "XMLHTTP30" },
    { &TEST_XMLSchemaCache30, "XMLSchemaCache30" },
    { &TEST_XSLTemplate30, "XSLTemplate30" },
    { &TEST_SAXXMLReader30, "SAXXMLReader30" },
    { &TEST_MXXMLWriter30, "MXXMLWriter30" },
    { &TEST_SAXAttributes30, "SAXAttributes30" },
};

static HRESULT Invoke(IDispatch *Disp, PCWSTR Name, WORD Flags, VARIANT *Args, UINT ArgCount, VARIANT *Result)
{
    DISPID Id;
    DISPPARAMS Params = { Args, NULL, ArgCount, 0 };
    DISPID Named = DISPID_PROPERTYPUT;
    HRESULT hr;
    PWSTR Names[1];

    Names[0] = (PWSTR)Name;
    hr = Disp->lpVtbl->GetIDsOfNames(Disp, &IID_NULL, Names, 1, LOCALE_USER_DEFAULT, &Id);
    if (FAILED(hr))
        return hr;
    if (Flags == DISPATCH_PROPERTYPUT)
    {
        Params.rgdispidNamedArgs = &Named;
        Params.cNamedArgs = 1;
    }
    return Disp->lpVtbl->Invoke(Disp, Id, &IID_NULL, LOCALE_USER_DEFAULT, Flags, &Params, Result, NULL, NULL);
}

static void TestDocument(void)
{
    CLSID ProgIdClsid;
    IDispatch *Doc = NULL, *Root = NULL;
    VARIANT Arg, Result;
    HRESULT hr;

    hr = CLSIDFromProgID(L"Msxml2.DOMDocument.3.0", &ProgIdClsid);
    ok(hr == S_OK, "CLSIDFromProgID(Msxml2.DOMDocument.3.0) returned 0x%lx\n", hr);
    if (hr == S_OK)
        ok(IsEqualCLSID(&ProgIdClsid, &TEST_DOMDocument30), "ProgID maps to the wrong CLSID\n");

    hr = CoCreateInstance(&TEST_DOMDocument30, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance(DOMDocument30) returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;

    /* Load a trivial document and read the root element name back. */
    VariantInit(&Arg);
    VariantInit(&Result);
    V_VT(&Arg) = VT_BSTR;
    V_BSTR(&Arg) = SysAllocString(L"<root><child>1</child></root>");
    hr = Invoke(Doc, L"loadXML", DISPATCH_METHOD, &Arg, 1, &Result);
    ok(hr == S_OK, "loadXML returned 0x%lx\n", hr);
    ok(V_VT(&Result) == VT_BOOL && V_BOOL(&Result) == VARIANT_TRUE, "loadXML result vt=%u\n", V_VT(&Result));
    SysFreeString(V_BSTR(&Arg));
    VariantClear(&Result);

    hr = Invoke(Doc, L"documentElement", DISPATCH_PROPERTYGET, NULL, 0, &Result);
    ok(hr == S_OK, "documentElement returned 0x%lx\n", hr);
    if (hr == S_OK && V_VT(&Result) == VT_DISPATCH && V_DISPATCH(&Result))
    {
        Root = V_DISPATCH(&Result);
        VariantInit(&Result);
        hr = Invoke(Root, L"nodeName", DISPATCH_PROPERTYGET, NULL, 0, &Result);
        ok(hr == S_OK, "nodeName returned 0x%lx\n", hr);
        ok(V_VT(&Result) == VT_BSTR && V_BSTR(&Result) && !lstrcmpW(V_BSTR(&Result), L"root"),
           "nodeName vt=%u\n", V_VT(&Result));
        VariantClear(&Result);
        Root->lpVtbl->Release(Root);
    }
    else
    {
        ok(0, "documentElement vt=%u\n", V_VT(&Result));
    }
    Doc->lpVtbl->Release(Doc);
}

/* A stream that gives at most Block bytes at a time */
typedef struct
{
    IStream Iface;
    const BYTE *Data;
    ULONG Size, Pos, Block;
} BLOCK_STREAM;

static HRESULT WINAPI Stream_QueryInterface(IStream *Iface, REFIID Iid, void **Out)
{
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_ISequentialStream) && !IsEqualIID(Iid, &IID_IStream))
        return E_NOINTERFACE;
    *Out = Iface;
    return S_OK;
}

static ULONG WINAPI Stream_AddRef(IStream *Iface)
{
    return 2;
}

static ULONG WINAPI Stream_Release(IStream *Iface)
{
    return 1;
}

static HRESULT WINAPI Stream_Read(IStream *Iface, void *Buffer, ULONG Size, ULONG *Done)
{
    BLOCK_STREAM *This = CONTAINING_RECORD(Iface, BLOCK_STREAM, Iface);

    Size = min(min(Size, This->Block), This->Size - This->Pos);
    CopyMemory(Buffer, This->Data + This->Pos, Size);
    This->Pos += Size;
    if (Done)
        *Done = Size;
    return Size ? S_OK : S_FALSE;
}

static HRESULT WINAPI Stream_Write(IStream *Iface, const void *Buffer, ULONG Size, ULONG *Done) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_Seek(IStream *Iface, LARGE_INTEGER Move, DWORD Origin, ULARGE_INTEGER *Pos) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_SetSize(IStream *Iface, ULARGE_INTEGER Size) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_CopyTo(IStream *Iface, IStream *To, ULARGE_INTEGER Size, ULARGE_INTEGER *Read, ULARGE_INTEGER *Written) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_Commit(IStream *Iface, DWORD Flags) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_Revert(IStream *Iface) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_LockRegion(IStream *Iface, ULARGE_INTEGER Pos, ULARGE_INTEGER Size, DWORD Type) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_UnlockRegion(IStream *Iface, ULARGE_INTEGER Pos, ULARGE_INTEGER Size, DWORD Type) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_Stat(IStream *Iface, STATSTG *Stat, DWORD Flags) { return E_NOTIMPL; }
static HRESULT WINAPI Stream_Clone(IStream *Iface, IStream **Out) { return E_NOTIMPL; }

static IStreamVtbl StreamVtbl =
{
    Stream_QueryInterface, Stream_AddRef, Stream_Release, Stream_Read, Stream_Write, Stream_Seek, Stream_SetSize,
    Stream_CopyTo, Stream_Commit, Stream_Revert, Stream_LockRegion, Stream_UnlockRegion, Stream_Stat, Stream_Clone
};

/* Collects the text the SAX reader gives */
static WCHAR *s_Collected;
static ULONG s_CollectedLength, s_CollectedMax;

static HRESULT STDMETHODCALLTYPE Handler_QueryInterface(ISAXContentHandler *This, REFIID Iid, void **Out)
{
    *Out = IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &TEST_IID_ISAXContentHandler) ? This : NULL;
    return *Out ? S_OK : E_NOINTERFACE;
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
    if (Length > 0 && s_CollectedLength + Length <= s_CollectedMax)
        CopyMemory(s_Collected + s_CollectedLength, Text, Length * sizeof(WCHAR));
    s_CollectedLength += Length;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Handler_ignorableWhitespace(ISAXContentHandler *This, const WCHAR *Text, int Length) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_processingInstruction(ISAXContentHandler *This, const WCHAR *Target, int TargetLength,
        const WCHAR *Data, int DataLength) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Handler_skippedEntity(ISAXContentHandler *This, const WCHAR *Name, int Length) { return S_OK; }

static ISAXContentHandlerVtbl HandlerVtbl =
{
    Handler_QueryInterface, Handler_AddRef, Handler_Release, Handler_putDocumentLocator, Handler_startDocument,
    Handler_endDocument, Handler_startPrefixMapping, Handler_endPrefixMapping, Handler_startElement, Handler_endElement,
    Handler_characters, Handler_ignorableWhitespace, Handler_processingInstruction, Handler_skippedEntity
};
static ISAXContentHandler s_Handler = { &HandlerVtbl };

/* Appends text in the encoding of the document: one byte for a letter, or two in either order */
static ULONG AddAscii(BYTE *Data, ULONG Pos, PCSTR Text, int Wide)
{
    for (; *Text; Text++)
    {
        if (Wide == 2)
            Data[Pos++] = 0;
        Data[Pos++] = *Text;
        if (Wide == 1)
            Data[Pos++] = 0;
    }
    return Pos;
}

static void CheckText(int Line, PCWSTR Text, ULONG Length, ULONG Shift, PCWSTR Expected, ULONG Letters)
{
    ULONG Count = lstrlenW(Expected), Wrong = 0, Pos;

    ok_(__FILE__, Line)(Length == Shift + Letters * Count, "%lu characters\n", Length);
    for (Pos = Shift; Pos < Length; Pos++)
    {
        if (Text[Pos] != Expected[(Pos - Shift) % Count])
            Wrong++;
    }
    ok_(__FILE__, Line)(Wrong == 0, "%lu wrong characters\n", Wrong);
}

/* A letter of several bytes can lie across the end of a block. The text has to come out whole. */
static void TestBlocks(void)
{
#define LETTERS 13000
    static const struct
    {
        PCSTR Name, Letter;
        ULONG Size;
        PCWSTR Expected;
        int Wide;
    } Tests[] =
    {
        { "utf-8", "\xd0\x96", 2, L"\x0416" },
        { "utf-8", "\xe4\xb8\xad", 3, L"\x4e2d" },
        { "utf-8", "\xf0\x9f\x98\x80", 4, L"\xd83d\xde00" },
        { "gbk", "\xd6\xd0", 2, L"\x4e2d" },
        { "shift_jis", "\x93\xfa", 2, L"\x65e5" },
        { "windows-1251", "\xc6", 1, L"\x0416" },
        { "utf-16", "\x2d\x4e", 2, L"\x4e2d", 1 },
        { "utf-16", "\x4e\x2d", 2, L"\x4e2d", 2 },
    };
    static const ULONG Blocks[] = { MAXLONG, 4096, 1001, 7 };
    ULONG i, k, Shift, Pos, Count;
    BLOCK_STREAM Stream;
    VARIANT Arg, Result;
    CHAR Start[80];
    IDispatch *Doc;
    HRESULT hr;
    ISAXXMLReader *Reader;
    BYTE *Data;

    s_CollectedMax = LETTERS * 2 + 1024;
    s_Collected = HeapAlloc(GetProcessHeap(), 0, s_CollectedMax * sizeof(WCHAR));
    Data = HeapAlloc(GetProcessHeap(), 0, LETTERS * 4 + 1024);
    if (!Data || !s_Collected)
    {
        skip("no memory\n");
        return;
    }
    for (i = 0; i < _countof(Tests) * _countof(Blocks) * 4; i++)
    {
        k = i / 4 / _countof(Blocks);
        Shift = i % 4;
        winetest_push_context("%s, letters of %lu bytes, blocks of %lu, %lu before", Tests[k].Name, Tests[k].Size,
                              Blocks[i / 4 % _countof(Blocks)], Shift);

        Pos = 0;
        if (Tests[k].Wide)
        {
            Data[Pos++] = Tests[k].Wide == 1 ? 0xff : 0xfe;
            Data[Pos++] = Tests[k].Wide == 1 ? 0xfe : 0xff;
        }
        sprintf(Start, "<?xml version=\"1.0\" encoding=\"%s\"?><r>%.*s", Tests[k].Name, (int)Shift, "...");
        Pos = AddAscii(Data, Pos, Start, Tests[k].Wide);
        for (Count = 0; Count < LETTERS; Count++, Pos += Tests[k].Size)
            CopyMemory(Data + Pos, Tests[k].Letter, Tests[k].Size);
        Pos = AddAscii(Data, Pos, "</r>", Tests[k].Wide);

        Stream.Iface.lpVtbl = &StreamVtbl;
        Stream.Data = Data;
        Stream.Size = Pos;
        Stream.Pos = 0;
        Stream.Block = Blocks[i / 4 % _countof(Blocks)];

        hr = CoCreateInstance(&TEST_DOMDocument30, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
        {
            winetest_pop_context();
            break;
        }
        V_VT(&Arg) = VT_UNKNOWN;
        V_UNKNOWN(&Arg) = (IUnknown *)&Stream.Iface;
        VariantInit(&Result);
        hr = Invoke(Doc, L"load", DISPATCH_METHOD, &Arg, 1, &Result);
        ok(hr == S_OK && V_VT(&Result) == VT_BOOL && V_BOOL(&Result) == VARIANT_TRUE, "load returned 0x%lx\n", hr);
        VariantClear(&Result);

        hr = Invoke(Doc, L"text", DISPATCH_PROPERTYGET, NULL, 0, &Result);
        ok(hr == S_OK && V_VT(&Result) == VT_BSTR, "text returned 0x%lx\n", hr);
        if (hr == S_OK && V_VT(&Result) == VT_BSTR)
            CheckText(__LINE__, V_BSTR(&Result), SysStringLen(V_BSTR(&Result)), Shift, Tests[k].Expected, LETTERS);
        VariantClear(&Result);
        Doc->lpVtbl->Release(Doc);

        /* The reader takes the blocks as they come */
        hr = CoCreateInstance(&TEST_SAXXMLReader30, NULL, CLSCTX_INPROC_SERVER, &TEST_IID_ISAXXMLReader, (void **)&Reader);
        ok(hr == S_OK, "CoCreateInstance of the reader returned 0x%lx\n", hr);
        if (hr == S_OK)
        {
            Stream.Pos = 0;
            s_CollectedLength = 0;
            ISAXXMLReader_putContentHandler(Reader, &s_Handler);
            hr = ISAXXMLReader_parse(Reader, Arg);
            ok(hr == S_OK, "parse returned 0x%lx\n", hr);
            CheckText(__LINE__, s_Collected, min(s_CollectedLength, s_CollectedMax), Shift, Tests[k].Expected, LETTERS);
            ISAXXMLReader_Release(Reader);
        }
        winetest_pop_context();
    }
    HeapFree(GetProcessHeap(), 0, s_Collected);
    HeapFree(GetProcessHeap(), 0, Data);
}

START_TEST(DOMDocument)
{
    HRESULT hr;
    ULONG i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);

    for (i = 0; i < ARRAYSIZE(classes); i++)
    {
        IUnknown *Unk = NULL;

        hr = CoCreateInstance(classes[i].clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&Unk);
        ok(hr == S_OK, "CoCreateInstance(%s) returned 0x%lx\n", classes[i].name, hr);
        if (Unk)
            Unk->lpVtbl->Release(Unk);
    }

    TestDocument();
    TestBlocks();
    CoUninitialize();
}

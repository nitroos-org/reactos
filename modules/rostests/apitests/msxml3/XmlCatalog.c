/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A catalog of XML files, named by the environment or by the document, does not
 *              decide from where an external file is read
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE

#include <apitest.h>
#include <stdlib.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml6.h>

static const CLSID TEST_DOMDocument60 =
    { 0x88D96A05, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };

/* Nobody has this file */
#define MISSING L"file:///C:/there/is/no/such.dtd"

/* Writes a file, and gives its address */
static void WriteOwnFile(PCWSTR Name, WCHAR *Url, const char *Text)
{
    HANDLE File = CreateFileW(Name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD Written;

    ok(File != INVALID_HANDLE_VALUE, "no file, %lu\n", GetLastError());
    WriteFile(File, Text, (DWORD)strlen(Text), &Written, NULL);
    CloseHandle(File);
    wsprintfW(Url, L"file:///%s", Name);
    for (; *Url; Url++)
        if (*Url == '\\')
            *Url = '/';
}

/* Without its external subset the document is not valid */
static HRESULT Validate(PCWSTR Catalog, PCWSTR Subset)
{
    IXMLDOMParseError *Error = NULL;
    IXMLDOMDocument2 *Doc;
    VARIANT_BOOL Success;
    WCHAR Text[1000];
    VARIANT False;
    BSTR Str;
    HRESULT hr;

    hr = CoCreateInstance(&TEST_DOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return hr;
    V_VT(&False) = VT_BOOL;
    V_BOOL(&False) = VARIANT_FALSE;
    Str = SysAllocString(L"ProhibitDTD");
    IXMLDOMDocument2_setProperty(Doc, Str, False);
    SysFreeString(Str);

    Text[0] = 0;
    if (Catalog)
        wsprintfW(Text, L"<?oasis-xml-catalog catalog=\"%s\"?>", Catalog);
    wsprintfW(Text + wcslen(Text), L"<!DOCTYPE d SYSTEM '%s' [<!ELEMENT d EMPTY>]><d/>", Subset);
    Str = SysAllocString(Text);
    hr = IXMLDOMDocument2_loadXML(Doc, Str, &Success);
    ok(hr == S_OK, "loadXML returned 0x%lx for %S\n", hr, Text);
    SysFreeString(Str);

    hr = IXMLDOMDocument2_validate(Doc, &Error);
    if (Error)
        IXMLDOMParseError_Release(Error);
    IXMLDOMDocument2_Release(Doc);
    return hr;
}

START_TEST(XmlCatalog)
{
    WCHAR Subset[MAX_PATH], SubsetUrl[MAX_PATH + 10], Catalog[MAX_PATH], CatalogUrl[MAX_PATH + 10], Variable[MAX_PATH + 40];
    char Text[1000];
    HRESULT hr;

    GetTempPathW(MAX_PATH - 20, Subset);
    wcscpy(Catalog, Subset);
    wcscat(Subset, L"catalogtest.dtd");
    wcscat(Catalog, L"catalogtest.xml");
    WriteOwnFile(Subset, SubsetUrl, "<!ELEMENT e EMPTY>");
    wsprintfA(Text, "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
              "<system systemId='%S' uri='%S'/><uri name='%S' uri='%S'/></catalog>", MISSING, SubsetUrl, MISSING, SubsetUrl);
    WriteOwnFile(Catalog, CatalogUrl, Text);

    /* It is read once, so the variable has to be there first */
    wsprintfW(Variable, L"XML_CATALOG_FILES=%s", CatalogUrl);
    _wputenv(Variable);
    CoInitialize(NULL);

    hr = Validate(NULL, SubsetUrl);
    ok(hr == S_OK, "with its subset: 0x%lx\n", hr);
    hr = Validate(NULL, MISSING);
    ok(hr == S_FALSE, "a catalog of the environment: 0x%lx\n", hr);
    hr = Validate(CatalogUrl, MISSING);
    ok(hr == S_FALSE, "a catalog of the document: 0x%lx\n", hr);

    CoUninitialize();
    _wputenv(L"XML_CATALOG_FILES=");
    DeleteFileW(Subset);
    DeleteFileW(Catalog);
}

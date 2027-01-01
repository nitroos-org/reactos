/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML3 schema cache: adding a loaded schema document whose XML declaration names
 *              a different encoding than the in-memory text (Click-to-Run/App-V does this with an
 *              encoding="utf-16" schema resource) must succeed. A schema that imports a namespace
 *              without a schemaLocation, or uses it without an import, takes its types from the schema in
 *              the collection. While validateOnLoad is off, added schemas wait for a validation.
 *              Safety options of a collection, and the list of all errors of a validation.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>
#include <objsafe.h>
#include <msxml2.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)     static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XMLSchemaCache30, 0xF5078F34, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);

DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_XMLSchemaCache60, 0x88D96A07, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_IXMLDOMSchemaCollection2, 0x50EA08B0, 0xDD1B, 0x4664, 0x9A, 0x50, 0xC2, 0xF4, 0x0F, 0x4B, 0xD7, 0x9A);

static HRESULT Invoke(IDispatch *Disp, PCWSTR Name, WORD Flags, VARIANT *Args, UINT ArgCount, VARIANT *Result)
{
    DISPID Id;
    DISPPARAMS Params = { Args, NULL, ArgCount, 0 };
    HRESULT hr;
    PWSTR Names[1];

    Names[0] = (PWSTR)Name;
    hr = Disp->lpVtbl->GetIDsOfNames(Disp, &IID_NULL, Names, 1, LOCALE_USER_DEFAULT, &Id);
    if (FAILED(hr))
        return hr;
    return Disp->lpVtbl->Invoke(Disp, Id, &IID_NULL, LOCALE_USER_DEFAULT, Flags, &Params, Result, NULL, NULL);
}

static const WCHAR SchemaBody[] =
    L"<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" targetNamespace=\"urn:offbis:test\" "
    L"xmlns:t=\"urn:offbis:test\" elementFormDefault=\"qualified\">"
    L"<xs:element name=\"root\" type=\"xs:string\"/></xs:schema>";

static void TestAdd(PCWSTR Name, PCWSTR Declaration)
{
    IDispatch *Doc = NULL, *Cache = NULL;
    VARIANT Args[2], Result;
    WCHAR Text[1024];
    HRESULT hr;

    lstrcpyW(Text, Declaration);
    lstrcatW(Text, SchemaBody);

    hr = CoCreateInstance(&TEST_DOMDocument30, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "%S: CoCreateInstance(DOMDocument30) returned 0x%lx\n", Name, hr);
    hr = CoCreateInstance(&TEST_XMLSchemaCache30, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Cache);
    ok(hr == S_OK, "%S: CoCreateInstance(XMLSchemaCache30) returned 0x%lx\n", Name, hr);
    if (!Doc || !Cache)
        goto done;

    VariantInit(&Args[0]);
    VariantInit(&Result);
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(Text);
    hr = Invoke(Doc, L"loadXML", DISPATCH_METHOD, Args, 1, &Result);
    ok(hr == S_OK, "%S: loadXML returned 0x%lx\n", Name, hr);
    ok(V_VT(&Result) == VT_BOOL && V_BOOL(&Result) == VARIANT_TRUE, "%S: loadXML result vt=%u\n", Name, V_VT(&Result));
    SysFreeString(V_BSTR(&Args[0]));
    VariantClear(&Result);

    /* IXMLDOMSchemaCollection::add(uri, var): args are passed last to first */
    VariantInit(&Args[0]);
    VariantInit(&Args[1]);
    V_VT(&Args[0]) = VT_DISPATCH;
    V_DISPATCH(&Args[0]) = Doc;
    V_VT(&Args[1]) = VT_BSTR;
    V_BSTR(&Args[1]) = SysAllocString(L"urn:offbis:test");
    hr = Invoke(Cache, L"add", DISPATCH_METHOD, Args, 2, &Result);
    ok(hr == S_OK, "%S: schema cache add(document) returned 0x%lx\n", Name, hr);
    SysFreeString(V_BSTR(&Args[1]));
    VariantClear(&Result);

    hr = Invoke(Cache, L"length", DISPATCH_PROPERTYGET, NULL, 0, &Result);
    ok(hr == S_OK, "%S: length returned 0x%lx\n", Name, hr);
    ok(V_VT(&Result) == VT_I4 && V_I4(&Result) == 1, "%S: length vt=%u value=%ld\n", Name, V_VT(&Result), V_I4(&Result));
    VariantClear(&Result);

done:
    if (Doc)
        Doc->lpVtbl->Release(Doc);
    if (Cache)
        Cache->lpVtbl->Release(Cache);
}

#define SCHEMA_START(ns) \
    L"<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xmlns:a=\"urn:test:a\" xmlns:c=\"http://test.invalid/c?d=1%20e#f\" " \
    L"targetNamespace=\"" ns L"\" elementFormDefault=\"qualified\">"
#define SCHEMA_END L"</xs:schema>"
#define SCHEMA(ns, body) SCHEMA_START(ns) body SCHEMA_END
#define IMPORT(ns) L"<xs:import namespace=\"" ns L"\"/>"
#define ROOT(type) \
    L"<xs:element name=\"root\"><xs:complexType><xs:attribute name=\"v\" type=\"" type L"\"/></xs:complexType></xs:element>"

/* the pattern is one that only MSXML writes like this: \x79 is y */
static const WCHAR SchemaA[] =
    SCHEMA(L"urn:test:a", L"<xs:simpleType name=\"yesno\"><xs:restriction base=\"xs:string\">"
                          L"<xs:pattern value=\"\\x79es|no\"/></xs:restriction></xs:simpleType>");
static const WCHAR SchemaB[] = SCHEMA(L"urn:test:b", IMPORT(L"urn:test:a") ROOT(L"a:yesno"));
static const WCHAR SchemaBNoImport[] = SCHEMA(L"urn:test:b", ROOT(L"a:yesno"));
static const WCHAR SchemaBNoType[] = SCHEMA(L"urn:test:b", IMPORT(L"urn:test:a") ROOT(L"a:missing"));
/* one more step: b uses c, c uses a */
static const WCHAR SchemaC[] =
    SCHEMA(L"http://test.invalid/c?d=1%20e#f", IMPORT(L"urn:test:a") L"<xs:simpleType name=\"short\"><xs:restriction base=\"a:yesno\">"
                                 L"<xs:maxLength value=\"3\"/></xs:restriction></xs:simpleType>");
static const WCHAR SchemaB2[] = SCHEMA(L"urn:test:b", IMPORT(L"http://test.invalid/c?d=1%20e#f") ROOT(L"c:short"));

static IDispatch *LoadText(PCWSTR Text)
{
    IDispatch *Doc = NULL;
    VARIANT Arg, Result;
    HRESULT hr;

    hr = CoCreateInstance(&TEST_DOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance(DOMDocument60) returned 0x%lx\n", hr);
    if (!Doc)
        return NULL;
    VariantInit(&Result);
    V_VT(&Arg) = VT_BSTR;
    V_BSTR(&Arg) = SysAllocString(Text);
    hr = Invoke(Doc, L"loadXML", DISPATCH_METHOD, &Arg, 1, &Result);
    ok(hr == S_OK && V_VT(&Result) == VT_BOOL && V_BOOL(&Result) == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
    SysFreeString(V_BSTR(&Arg));
    return Doc;
}

static void AddSchema(IXMLDOMSchemaCollection2 *Cache, PCWSTR Name, PCWSTR Namespace, PCWSTR Text, HRESULT Expected)
{
    IDispatch *Doc = LoadText(Text);
    BSTR Uri = SysAllocString(Namespace);
    VARIANT Var;
    HRESULT hr;

    if (Doc)
    {
        V_VT(&Var) = VT_DISPATCH;
        V_DISPATCH(&Var) = Doc;
        hr = IXMLDOMSchemaCollection2_add(Cache, Uri, Var);
        ok(hr == Expected, "%S: add(%S) returned 0x%lx, expected 0x%lx\n", Name, Namespace, hr, Expected);
        Doc->lpVtbl->Release(Doc);
    }
    SysFreeString(Uri);
}

/* The error code of validate() for a document with the schemas of the collection */
static LONG ValidateDocument(IXMLDOMSchemaCollection2 *Cache, PCWSTR Name, PCWSTR Text)
{
    IDispatch *Doc = LoadText(Text);
    DISPID Id, Put = DISPID_PROPERTYPUT;
    WCHAR SchemasName[] = L"schemas";
    PWSTR Names[1] = { SchemasName };
    VARIANT Arg, Result;
    DISPPARAMS Params = { &Arg, &Put, 1, 1 };
    LONG Code = -1;
    HRESULT hr;

    if (!Doc)
        return Code;
    V_VT(&Arg) = VT_DISPATCH;
    V_DISPATCH(&Arg) = (IDispatch *)Cache;
    hr = Doc->lpVtbl->GetIDsOfNames(Doc, &IID_NULL, Names, 1, LOCALE_USER_DEFAULT, &Id);
    if (SUCCEEDED(hr))
        hr = Doc->lpVtbl->Invoke(Doc, Id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUTREF, &Params, NULL, NULL, NULL);
    ok(hr == S_OK, "%S: schemas returned 0x%lx\n", Name, hr);

    VariantInit(&Result);
    hr = Invoke(Doc, L"validate", DISPATCH_METHOD, NULL, 0, &Result);
    ok(SUCCEEDED(hr) && V_VT(&Result) == VT_DISPATCH, "%S: validate returned 0x%lx, vt=%u\n", Name, hr, V_VT(&Result));
    if (SUCCEEDED(hr) && V_VT(&Result) == VT_DISPATCH && V_DISPATCH(&Result))
    {
        VARIANT Error;

        VariantInit(&Error);
        hr = Invoke(V_DISPATCH(&Result), L"errorCode", DISPATCH_PROPERTYGET, NULL, 0, &Error);
        ok(hr == S_OK && V_VT(&Error) == VT_I4, "%S: errorCode returned 0x%lx, vt=%u\n", Name, hr, V_VT(&Error));
        if (hr == S_OK && V_VT(&Error) == VT_I4)
            Code = V_I4(&Error);
    }
    VariantClear(&Result);
    Doc->lpVtbl->Release(Doc);
    return Code;
}

#define NOT_SET 2

static const struct
{
    PCWSTR Name;
    struct { PCWSTR Namespace, Text; HRESULT hr; } Add[3];
    int OnLoad;
    LONG Length;
    HRESULT hrValidate;
    BOOL Valid; /* a document with a right value is valid */
} ImportTests[] =
{
#define A(hr) { L"urn:test:a", SchemaA, hr }
#define B(text, hr) { L"urn:test:b", text, hr }
#define C(hr) { L"http://test.invalid/c?d=1%20e#f", SchemaC, hr }
    { L"import", { A(S_OK), B(SchemaB, S_OK) }, NOT_SET, 2, S_OK, TRUE },
    { L"import, on load", { A(S_OK), B(SchemaB, S_OK) }, VARIANT_TRUE, 2, S_OK, TRUE },
    { L"import, not on load", { A(S_OK), B(SchemaB, S_OK) }, VARIANT_FALSE, 0, S_OK, TRUE },
    { L"import before", { B(SchemaB, E_FAIL), A(S_OK) }, NOT_SET, 1, S_OK, FALSE },
    { L"import before, not on load", { B(SchemaB, S_OK), A(S_OK) }, VARIANT_FALSE, 0, S_OK, TRUE },
    { L"import of nothing", { B(SchemaB, E_FAIL) }, NOT_SET, 0, S_OK, FALSE },
    { L"import of nothing, not on load", { B(SchemaB, S_OK) }, VARIANT_FALSE, 0, E_FAIL, FALSE },
    { L"no import", { A(S_OK), B(SchemaBNoImport, S_OK) }, NOT_SET, 2, S_OK, TRUE },
    { L"no import, not on load", { A(S_OK), B(SchemaBNoImport, S_OK) }, VARIANT_FALSE, 0, S_OK, TRUE },
    { L"no such type", { A(S_OK), B(SchemaBNoType, E_FAIL) }, NOT_SET, 1, S_OK, FALSE },
    { L"no such type, not on load", { A(S_OK), B(SchemaBNoType, S_OK) }, VARIANT_FALSE, 0, E_FAIL, FALSE },
    { L"import of an importing schema", { A(S_OK), C(S_OK), B(SchemaB2, S_OK) }, NOT_SET, 3, S_OK, TRUE },
#undef A
#undef B
#undef C
};

/* Validate: call validate of the collection, or leave it to the documents */
static void TestImport(UINT i, BOOL Validate)
{
    PCWSTR Name = ImportTests[i].Name;
    IXMLDOMSchemaCollection2 *Cache = NULL;
    LONG Code, Length = -1;
    HRESULT hr;
    UINT k;

    hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
    ok(hr == S_OK, "%S: CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", Name, hr);
    if (!Cache)
        return;

    if (ImportTests[i].OnLoad != NOT_SET)
    {
        hr = IXMLDOMSchemaCollection2_put_validateOnLoad(Cache, (VARIANT_BOOL)ImportTests[i].OnLoad);
        ok(hr == S_OK, "%S: put_validateOnLoad returned 0x%lx\n", Name, hr);
    }
    for (k = 0; k < _countof(ImportTests[i].Add) && ImportTests[i].Add[k].Text; k++)
        AddSchema(Cache, Name, ImportTests[i].Add[k].Namespace, ImportTests[i].Add[k].Text, ImportTests[i].Add[k].hr);

    hr = IXMLDOMSchemaCollection2_get_length(Cache, &Length);
    ok(hr == S_OK && Length == ImportTests[i].Length, "%S: length returned 0x%lx, %ld\n", Name, hr, Length);
    if (Validate)
    {
        hr = IXMLDOMSchemaCollection2_validate(Cache);
        ok(hr == ImportTests[i].hrValidate, "%S: validate returned 0x%lx\n", Name, hr);
    }

    Code = ValidateDocument(Cache, Name, L"<root xmlns=\"urn:test:b\" v=\"yes\"/>");
    if (ImportTests[i].Valid)
        ok(Code == 0, "%S: a right value gave error 0x%lx\n", Name, Code);
    else
        ok(Code == (LONG)0xc00ce224, "%S: a document without a schema gave error 0x%lx\n", Name, Code);
    Code = ValidateDocument(Cache, Name, L"<root xmlns=\"urn:test:b\" v=\"maybe\"/>");
    ok(Code != 0 && Code != -1, "%S: a wrong value gave error 0x%lx\n", Name, Code);
    IXMLDOMSchemaCollection2_Release(Cache);
}

static void CheckLength(IXMLDOMSchemaCollection2 *Cache, PCSTR What, LONG Expected)
{
    LONG Length = -1;
    HRESULT hr = IXMLDOMSchemaCollection2_get_length(Cache, &Length);

    ok(hr == S_OK && Length == Expected, "%s: length returned 0x%lx, %ld\n", What, hr, Length);
}

/* Schemas that wait because validateOnLoad was off when they were added */
static void TestWaiting(void)
{
    IXMLDOMSchemaCollection2 *Cache = NULL;
    BSTR Name = NULL;
    HRESULT hr;
    UINT i;

    for (i = 0; i < 3; i++)
    {
        hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
        ok(hr == S_OK, "CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", hr);
        if (hr != S_OK)
            return;
        IXMLDOMSchemaCollection2_put_validateOnLoad(Cache, VARIANT_FALSE);
        if (i == 0)
        {
            AddSchema(Cache, L"name", L"urn:test:a", SchemaA, S_OK);
            hr = IXMLDOMSchemaCollection2_get_namespaceURI(Cache, 0, &Name);
            ok(hr == E_FAIL && !Name, "name of a waiting one returned 0x%lx\n", hr);
            CheckLength(Cache, "after the name", 0);
            hr = IXMLDOMSchemaCollection2_validate(Cache);
            ok(hr == S_OK, "validate returned 0x%lx\n", hr);
            CheckLength(Cache, "after validate", 1);
            hr = IXMLDOMSchemaCollection2_get_namespaceURI(Cache, 0, &Name);
            ok(hr == S_OK && Name && !lstrcmpW(Name, L"urn:test:a"), "name returned 0x%lx\n", hr);
            SysFreeString(Name);
        }
        else if (i == 1)
        {
            AddSchema(Cache, L"dropped", L"urn:test:b", SchemaB, S_OK);
            hr = IXMLDOMSchemaCollection2_validate(Cache);
            ok(hr == E_FAIL, "validate without the other returned 0x%lx\n", hr);
            CheckLength(Cache, "after validate without the other", 0);
            AddSchema(Cache, L"dropped", L"urn:test:a", SchemaA, S_OK);
            hr = IXMLDOMSchemaCollection2_validate(Cache);
            ok(hr == S_OK, "validate with the other returned 0x%lx\n", hr);
            CheckLength(Cache, "after validate with the other", 1);
        }
        else
        {
            AddSchema(Cache, L"on again", L"urn:test:a", SchemaA, S_OK);
            hr = IXMLDOMSchemaCollection2_put_validateOnLoad(Cache, VARIANT_TRUE);
            ok(hr == S_OK, "put_validateOnLoad returned 0x%lx\n", hr);
            CheckLength(Cache, "on again", 0);
            AddSchema(Cache, L"on again", L"urn:test:b", SchemaB, E_FAIL);
            CheckLength(Cache, "on again, after the second", 0);
        }
        IXMLDOMSchemaCollection2_Release(Cache);
    }
}

typedef struct
{
    IUnknown IUnknown_iface;
    LONG Refs;
} SITE;

/* Writes a file of this name in the temporary directory. Path gets its name with / */
static void WriteTemp(PWSTR Path, PCWSTR Name, PCSTR Text)
{
    WCHAR Temp[MAX_PATH];
    HANDLE File;
    DWORD Done;
    UINT i;

    GetTempPathW(_countof(Temp), Temp);
    /* without spaces, an address with one is no address */
    GetShortPathNameW(Temp, Temp, _countof(Temp));
    _snwprintf(Path, MAX_PATH + 32, L"%s%s%lu", Temp, Name, GetCurrentProcessId());
    for (i = 0; Path[i]; i++)
    {
        if (Path[i] == L'\\')
            Path[i] = L'/';
    }
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    WriteFile(File, Text, lstrlenA(Text), &Done, NULL);
    CloseHandle(File);
}

/* What compiles alone does not depend on the other schemas, here on one whose included file is gone */
static void TestAlone(void)
{
    static const char Part[] = "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' targetNamespace='urn:test:a'>"
        "<xs:simpleType name='part'><xs:restriction base='xs:string'/></xs:simpleType></xs:schema>";
    WCHAR Path[MAX_PATH + 32], Text[1024];
    IXMLDOMSchemaCollection2 *Cache = NULL;
    HRESULT hr;

    WriteTemp(Path, L"part", Part);
    hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
    ok(hr == S_OK, "CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    /* no format text: the macro has a % */
    lstrcpyW(Text, SCHEMA_START(L"urn:test:a") L"<xs:include schemaLocation=\"file:///");
    lstrcatW(Text, Path);
    lstrcatW(Text, L"\"/>" ROOT(L"a:part") SCHEMA_END);
    AddSchema(Cache, L"file there", L"urn:test:a", Text, S_OK);
    ok(DeleteFileW(Path), "DeleteFileW failed %lu\n", GetLastError());

    AddSchema(Cache, L"file gone, only a prefix", L"urn:test:b", SCHEMA(L"urn:test:b", ROOT(L"xs:string")), S_OK);
    AddSchema(Cache, L"file gone, import not used", L"urn:test:d", SCHEMA(L"urn:test:d", IMPORT(L"urn:test:a") ROOT(L"xs:string")), S_OK);
    CheckLength(Cache, "file gone", 3);
    ok(ValidateDocument(Cache, L"file gone", L"<root xmlns=\"urn:test:b\" v=\"x\"/>") == 0, "file gone: document not valid\n");
    IXMLDOMSchemaCollection2_Release(Cache);
}

/* An external entity of a waiting schema is not read for another one that uses it. The type is only in the file */
static void TestEntity(void)
{
    WCHAR Path[MAX_PATH + 32], Text[1024];
    IDispatch *Doc = NULL, *Root = NULL;
    IXMLDOMSchemaCollection2 *Cache = NULL;
    VARIANT Args[2], Result;
    HRESULT hr;
    BSTR Uri;

    WriteTemp(Path, L"entity", "<xs:simpleType xmlns:xs='http://www.w3.org/2001/XMLSchema' name='missing'>"
              "<xs:restriction base='xs:string'/></xs:simpleType>");
    lstrcpyW(Text, L"<!DOCTYPE xs:schema [<!ENTITY e SYSTEM \"file:///");
    lstrcatW(Text, Path);
    lstrcatW(Text, L"\">]>");
    lstrcatW(Text, SchemaA);

    hr = CoCreateInstance(&TEST_DOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance(DOMDocument60) returned 0x%lx\n", hr);
    hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
    ok(hr == S_OK, "CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", hr);
    if (!Doc || !Cache)
        return;

    V_VT(&Args[0]) = VT_BOOL;
    V_BOOL(&Args[0]) = VARIANT_FALSE;
    V_VT(&Args[1]) = VT_BSTR;
    V_BSTR(&Args[1]) = SysAllocString(L"ProhibitDTD");
    hr = Invoke(Doc, L"setProperty", DISPATCH_METHOD, Args, 2, NULL);
    ok(hr == S_OK, "setProperty returned 0x%lx\n", hr);
    VariantClear(&Args[1]);
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(Text);
    VariantInit(&Result);
    hr = Invoke(Doc, L"loadXML", DISPATCH_METHOD, Args, 1, &Result);
    ok(hr == S_OK && V_BOOL(&Result) == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
    VariantClear(&Args[0]);

    /* the reference as the last node of the schema */
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(L"e");
    VariantInit(&Result);
    hr = Invoke(Doc, L"createEntityReference", DISPATCH_METHOD, Args, 1, &Result);
    ok(hr == S_OK && V_VT(&Result) == VT_DISPATCH, "createEntityReference returned 0x%lx\n", hr);
    VariantClear(&Args[0]);
    Args[0] = Result;
    VariantInit(&Result);
    hr = Invoke(Doc, L"documentElement", DISPATCH_PROPERTYGET, NULL, 0, &Result);
    ok(hr == S_OK && V_VT(&Result) == VT_DISPATCH, "documentElement returned 0x%lx\n", hr);
    Root = V_DISPATCH(&Result);
    VariantInit(&Result);
    hr = Invoke(Root, L"appendChild", DISPATCH_METHOD, Args, 1, &Result);
    ok(hr == S_OK, "appendChild returned 0x%lx\n", hr);
    VariantClear(&Result);
    VariantClear(&Args[0]);
    Root->lpVtbl->Release(Root);

    IXMLDOMSchemaCollection2_put_validateOnLoad(Cache, VARIANT_FALSE);
    AddSchema(Cache, L"entity", L"urn:test:b", SchemaBNoType, S_OK);
    Uri = SysAllocString(L"urn:test:a");
    V_VT(&Args[0]) = VT_DISPATCH;
    V_DISPATCH(&Args[0]) = Doc;
    hr = IXMLDOMSchemaCollection2_add(Cache, Uri, Args[0]);
    ok(hr == S_OK, "add returned 0x%lx\n", hr);
    SysFreeString(Uri);
    hr = IXMLDOMSchemaCollection2_validate(Cache);
    ok(hr == E_FAIL, "validate returned 0x%lx\n", hr);
    CheckLength(Cache, "entity", 1);

    IXMLDOMSchemaCollection2_Release(Cache);
    Doc->lpVtbl->Release(Doc);
    ok(DeleteFileW(Path), "DeleteFileW failed %lu\n", GetLastError());
}

/* A waiting schema uses the MSXML datatypes and is used by another one, added in both orders */
static void TestWaitingDatatypes(void)
{
    static const WCHAR Datatypes[] =
        L"<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xmlns:dt=\"urn:schemas-microsoft-com:datatypes\" "
        L"targetNamespace=\"urn:test:a\"><xs:simpleType name=\"yesno\"><xs:restriction base=\"dt:char\"/></xs:simpleType></xs:schema>";
    IXMLDOMSchemaCollection2 *Cache;
    HRESULT hr;
    UINT i;

    for (i = 0; i < 2; i++)
    {
        Cache = NULL;
        hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
        ok(hr == S_OK, "CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", hr);
        if (hr != S_OK)
            return;
        IXMLDOMSchemaCollection2_put_validateOnLoad(Cache, VARIANT_FALSE);
        AddSchema(Cache, L"datatypes", i ? L"urn:test:a" : L"urn:test:b", i ? Datatypes : SchemaB, S_OK);
        AddSchema(Cache, L"datatypes", i ? L"urn:test:b" : L"urn:test:a", i ? SchemaB : Datatypes, S_OK);
        hr = IXMLDOMSchemaCollection2_validate(Cache);
        ok(hr == S_OK, "order %u: validate returned 0x%lx\n", i, hr);
        CheckLength(Cache, "datatypes", 2);
        ok(ValidateDocument(Cache, L"datatypes", L"<root xmlns=\"urn:test:b\" v=\"y\"/>") == 0, "order %u: document not valid\n", i);
        IXMLDOMSchemaCollection2_Release(Cache);
    }
}

/* Two threads validate documents with one collection, the first one compiles what waits */
#define THREAD_ROUNDS 100
static IXMLDOMSchemaCollection2 *s_Shared[THREAD_ROUNDS];
static HANDLE s_Start;
static LONG s_Ready;

static DWORD WINAPI ValidateThread(PVOID Context)
{
    DWORD Valid = 0;
    UINT i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    InterlockedIncrement(&s_Ready);
    WaitForSingleObject(s_Start, INFINITE);
    for (i = 0; i < THREAD_ROUNDS; i++)
        Valid += ValidateDocument(s_Shared[i], L"thread", L"<root xmlns=\"urn:test:b\" v=\"yes\"/>") == 0;
    CoUninitialize();
    return Valid;
}

static void TestThreads(void)
{
    HANDLE Threads[2];
    DWORD Valid;
    HRESULT hr;
    UINT i;

    for (i = 0; i < THREAD_ROUNDS; i++)
    {
        hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&s_Shared[i]);
        ok(hr == S_OK, "CoCreateInstance(XMLSchemaCache60) returned 0x%lx\n", hr);
        if (hr != S_OK)
            return;
        IXMLDOMSchemaCollection2_put_validateOnLoad(s_Shared[i], VARIANT_FALSE);
        AddSchema(s_Shared[i], L"thread", L"urn:test:b", SchemaB2, S_OK);
        AddSchema(s_Shared[i], L"thread", L"http://test.invalid/c?d=1%20e#f", SchemaC, S_OK);
        AddSchema(s_Shared[i], L"thread", L"urn:test:a", SchemaA, S_OK);
    }
    s_Start = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < _countof(Threads); i++)
        Threads[i] = CreateThread(NULL, 0, ValidateThread, NULL, 0, NULL);
    while (s_Ready < _countof(Threads))
        Sleep(1);
    SetEvent(s_Start);
    for (i = 0; i < _countof(Threads); i++)
    {
        ok(WaitForSingleObject(Threads[i], 30000) == WAIT_OBJECT_0, "thread %u did not end\n", i);
        Valid = 0;
        GetExitCodeThread(Threads[i], &Valid);
        ok(Valid == THREAD_ROUNDS, "thread %u: %lu documents are valid\n", i, Valid);
        CloseHandle(Threads[i]);
    }
    CloseHandle(s_Start);
    for (i = 0; i < THREAD_ROUNDS; i++)
        IXMLDOMSchemaCollection2_Release(s_Shared[i]);
}

static HRESULT STDMETHODCALLTYPE Site_QueryInterface(IUnknown *This, REFIID riid, void **Object)
{
    *Object = IsEqualIID(riid, &IID_IUnknown) ? This : NULL;
    if (*Object)
        IUnknown_AddRef(This);
    return *Object ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Site_AddRef(IUnknown *This)
{
    return InterlockedIncrement(&CONTAINING_RECORD(This, SITE, IUnknown_iface)->Refs);
}

static ULONG STDMETHODCALLTYPE Site_Release(IUnknown *This)
{
    return InterlockedDecrement(&CONTAINING_RECORD(This, SITE, IUnknown_iface)->Refs);
}

static const IUnknownVtbl SiteVtbl = { Site_QueryInterface, Site_AddRef, Site_Release };

static void TestSite(REFCLSID Clsid, PCSTR Name, HRESULT hrNone)
{
    SITE Site = { { (IUnknownVtbl *)&SiteVtbl }, 1 };
    IObjectWithSite *Object = NULL;
    IUnknown *Cache = NULL, *Got;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&Cache);
    ok(hr == S_OK, "%s: CoCreateInstance returned 0x%lx\n", Name, hr);
    if (!Cache)
        return;
    hr = IUnknown_QueryInterface(Cache, &IID_IObjectWithSite, (void **)&Object);
    ok(hr == S_OK && Object, "%s: IObjectWithSite returned 0x%lx\n", Name, hr);
    if (Object)
    {
        Got = &Site.IUnknown_iface;
        hr = IObjectWithSite_GetSite(Object, &IID_IUnknown, (void **)&Got);
        ok(hr == hrNone && !Got, "%s: GetSite at first returned 0x%lx, %p\n", Name, hr, Got);
        hr = IObjectWithSite_SetSite(Object, &Site.IUnknown_iface);
        ok(hr == S_OK && Site.Refs == 2, "%s: SetSite returned 0x%lx, %ld references\n", Name, hr, Site.Refs);
        Got = NULL;
        hr = IObjectWithSite_GetSite(Object, &IID_IUnknown, (void **)&Got);
        ok(hr == S_OK && Got == &Site.IUnknown_iface && Site.Refs == 3, "%s: GetSite returned 0x%lx, %p, %ld references\n", Name, hr, Got, Site.Refs);
        if (Got)
            IUnknown_Release(Got);
        hr = IObjectWithSite_SetSite(Object, NULL);
        ok(hr == S_OK && Site.Refs == 1, "%s: SetSite(NULL) returned 0x%lx, %ld references\n", Name, hr, Site.Refs);
        Got = &Site.IUnknown_iface;
        hr = IObjectWithSite_GetSite(Object, &IID_IUnknown, (void **)&Got);
        ok(hr == hrNone && !Got, "%s: GetSite at last returned 0x%lx, %p\n", Name, hr, Got);
        IObjectWithSite_SetSite(Object, &Site.IUnknown_iface);
        IObjectWithSite_Release(Object);
    }
    IUnknown_Release(Cache);
    ok(Site.Refs == 1, "%s: %ld references at the end\n", Name, Site.Refs);
}

static void TestSafety(REFCLSID Clsid, PCSTR Name)
{
    static const IID *Ids[] = { &IID_IUnknown, &IID_IDispatch, &TEST_IXMLDOMSchemaCollection2 };
    static const struct { DWORD Mask, Set; HRESULT hr; DWORD Enabled; } Steps[] =
    {
        { INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA, 3, S_OK, 3 },
        { INTERFACE_USES_DISPEX, 4, E_FAIL, 3 },
        { INTERFACE_USES_SECURITY_MANAGER, 8, S_OK, 0xb },
        { INTERFACESAFE_FOR_UNTRUSTED_DATA, 0, S_OK, 9 },
    };
    IObjectSafety *Safety;
    DWORD Supported, Enabled;
    IUnknown *Cache, *Identity[2];
    HRESULT hr;
    UINT i, j;

    for (i = 0; i < _countof(Ids); i++)
    {
        winetest_push_context("%s, id %u", Name, i);
        Cache = NULL;
        Safety = NULL;
        hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&Cache);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (Cache)
        {
            hr = IUnknown_QueryInterface(Cache, &IID_IObjectSafety, (void **)&Safety);
            ok(hr == S_OK && Safety, "IObjectSafety returned 0x%lx\n", hr);
        }
        if (Safety)
        {
            Supported = Enabled = 0xdeadbeef;
            hr = IObjectSafety_GetInterfaceSafetyOptions(Safety, Ids[i], &Supported, &Enabled);
            ok(hr == S_OK && Supported == 0xb && !Enabled, "at first 0x%lx, 0x%lx, 0x%lx\n", hr, Supported, Enabled);
            for (j = 0; j < _countof(Steps); j++)
            {
                hr = IObjectSafety_SetInterfaceSafetyOptions(Safety, Ids[i], Steps[j].Mask, Steps[j].Set);
                ok(hr == Steps[j].hr, "step %u: set returned 0x%lx\n", j, hr);
                hr = IObjectSafety_GetInterfaceSafetyOptions(Safety, Ids[i], &Supported, &Enabled);
                ok(hr == S_OK && Supported == 0xb && Enabled == Steps[j].Enabled, "step %u: 0x%lx, 0x%lx, 0x%lx\n", j, hr, Supported, Enabled);
            }
            IUnknown_QueryInterface(Cache, &IID_IUnknown, (void **)&Identity[0]);
            IObjectSafety_QueryInterface(Safety, &IID_IUnknown, (void **)&Identity[1]);
            ok(Identity[0] == Identity[1], "another object\n");
            IUnknown_Release(Identity[0]);
            IUnknown_Release(Identity[1]);
            IObjectSafety_Release(Safety);
        }
        if (Cache)
        {
            j = IUnknown_Release(Cache);
            ok(!j, "%u references at the end\n", j);
        }
        winetest_pop_context();
    }
}

static HRESULT GetBool(IXMLDOMDocument2 *Doc, PCWSTR Name, VARIANT_BOOL *Value)
{
    BSTR Property = SysAllocString(Name);
    VARIANT Var;
    HRESULT hr;

    VariantInit(&Var);
    hr = IXMLDOMDocument2_getProperty(Doc, Property, &Var);
    if (hr == S_OK)
    {
        ok(V_VT(&Var) == VT_BOOL, "%S: type %u\n", Name, V_VT(&Var));
        *Value = V_BOOL(&Var);
    }
    SysFreeString(Property);
    VariantClear(&Var);
    return hr;
}

static HRESULT SetBool(IXMLDOMDocument2 *Doc, PCWSTR Name, VARIANT_BOOL Value)
{
    BSTR Property = SysAllocString(Name);
    VARIANT Var;
    HRESULT hr;

    V_VT(&Var) = VT_BOOL;
    V_BOOL(&Var) = Value;
    hr = IXMLDOMDocument2_setProperty(Doc, Property, Var);
    SysFreeString(Property);
    return hr;
}

/* A document of 3.0 does not have the properties */
static void TestProperties(REFCLSID Clsid, BOOL Has)
{
    static const PCWSTR Names[] = { L"MultipleErrorMessages", L"UseInlineSchema" };
    IXMLDOMDocument2 *Doc = NULL;
    IXMLDOMNode *Copy;
    IXMLDOMDocument2 *Clone;
    VARIANT_BOOL Value;
    HRESULT hr, Expected = Has ? S_OK : E_FAIL;
    UINT i;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (!Doc)
        return;
    for (i = 0; i < _countof(Names); i++)
    {
        Value = 5;
        hr = GetBool(Doc, Names[i], &Value);
        ok(hr == Expected && Value == (Has ? VARIANT_FALSE : 5), "%S: 0x%lx, %d at first\n", Names[i], hr, Value);
        hr = SetBool(Doc, Names[i], VARIANT_TRUE);
        ok(hr == Expected, "%S: set returned 0x%lx\n", Names[i], hr);
        hr = GetBool(Doc, Names[i], &Value);
        ok(hr == Expected && Value == (Has ? VARIANT_TRUE : 5), "%S: 0x%lx, %d after true\n", Names[i], hr, Value);
        if (Has && IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Copy) == S_OK)
        {
            if (IXMLDOMNode_QueryInterface(Copy, &IID_IXMLDOMDocument2, (void **)&Clone) == S_OK)
            {
                Value = 5;
                hr = GetBool(Clone, Names[i], &Value);
                ok(hr == S_OK && Value == VARIANT_TRUE, "%S: 0x%lx, %d in a copy\n", Names[i], hr, Value);
                IXMLDOMDocument2_Release(Clone);
            }
            IXMLDOMNode_Release(Copy);
        }
        Value = 5;
        hr = SetBool(Doc, Names[i], VARIANT_FALSE);
        ok(hr == Expected, "%S: set returned 0x%lx\n", Names[i], hr);
        hr = GetBool(Doc, Names[i], &Value);
        ok(hr == Expected && Value == (Has ? VARIANT_FALSE : 5), "%S: 0x%lx, %d after false\n", Names[i], hr, Value);
    }
    IXMLDOMDocument2_Release(Doc);
}

/* Set: MultipleErrorMessages is not set, false or true */
static void TestErrors(int Set)
{
    static const PCWSTR Texts[] =
    {
        L"<r xmlns='urn:t'><n>1</n></r>",
        L"<r xmlns='urn:t'><n>1</n>\n<n>y</n></r>",
        L"<r xmlns='urn:t'>\n<n>x</n>\n<n>y</n>\n</r>",
    };
    IXMLDOMSchemaCollection2 *Cache = NULL;
    IXMLDOMParseErrorCollection *Errors;
    IXMLDOMParseError2 *Error2, *Item;
    IXMLDOMParseError *Error;
    IXMLDOMDocument2 *Doc;
    IEnumVARIANT *Enum;
    VARIANT_BOOL Loaded;
    VARIANT Schemas, Result;
    LONG Code, ItemCode, Length;
    ULONG Fetched;
    BSTR Text;
    HRESULT hr;
    LONG i, j;

    hr = CoCreateInstance(&TEST_XMLSchemaCache60, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMSchemaCollection2, (void **)&Cache);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (!Cache)
        return;
    AddSchema(Cache, L"errors", L"urn:t", L"<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' targetNamespace='urn:t' "
              L"elementFormDefault='qualified'><xs:element name='r'><xs:complexType><xs:sequence>"
              L"<xs:element name='n' type='xs:int' maxOccurs='unbounded'/></xs:sequence></xs:complexType></xs:element></xs:schema>", S_OK);

    for (i = 0; i < (LONG)_countof(Texts); i++)
    {
        winetest_push_context("property %d, %ld errors", Set, i);
        Doc = NULL;
        hr = CoCreateInstance(&TEST_DOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (!Doc)
            break;
        if (Set >= 0)
        {
            hr = SetBool(Doc, L"MultipleErrorMessages", Set ? VARIANT_TRUE : VARIANT_FALSE);
            ok(hr == S_OK, "setProperty returned 0x%lx\n", hr);
        }
        Text = SysAllocString(Texts[i]);
        hr = IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
        ok(hr == S_OK && Loaded == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
        SysFreeString(Text);
        V_VT(&Schemas) = VT_DISPATCH;
        V_DISPATCH(&Schemas) = (IDispatch *)Cache;
        hr = IXMLDOMDocument2_putref_schemas(Doc, Schemas);
        ok(hr == S_OK, "schemas returned 0x%lx\n", hr);
        Error = NULL;
        hr = IXMLDOMDocument2_validate(Doc, &Error);
        ok(hr == (i ? S_FALSE : S_OK) && Error, "validate returned 0x%lx\n", hr);
        if (Error)
        {
            Code = 0;
            IXMLDOMParseError_get_errorCode(Error, &Code);
            ok(!Code == !i, "code 0x%lx\n", Code);
            hr = IXMLDOMParseError_QueryInterface(Error, &IID_IXMLDOMParseError2, (void **)&Error2);
            ok(hr == S_OK, "IXMLDOMParseError2 returned 0x%lx\n", hr);
            IXMLDOMParseError_Release(Error);
            Errors = (IXMLDOMParseErrorCollection *)&Errors;
            hr = IXMLDOMParseError2_get_allErrors(Error2, &Errors);
            ok(hr == S_OK, "allErrors returned 0x%lx\n", hr);
            if (hr != S_OK)
                Errors = NULL;
            ok(!Errors == (Set <= 0), "the list is %p\n", Errors);
            if (Errors)
            {
                /* The list stays when its error is gone */
                IXMLDOMParseError2_Release(Error2);
                Error2 = NULL;
                Length = -1;
                hr = IXMLDOMParseErrorCollection_get_length(Errors, &Length);
                ok(hr == S_OK && Length == i, "length returned 0x%lx, %ld\n", hr, Length);
                for (j = 0; j < i; j++)
                {
                    Item = NULL;
                    hr = IXMLDOMParseErrorCollection_get_item(Errors, j, &Item);
                    ok(hr == S_OK && Item, "item %ld returned 0x%lx\n", j, hr);
                    if (!Item)
                        continue;
                    ItemCode = 0;
                    IXMLDOMParseError2_get_errorCode(Item, &ItemCode);
                    ok(ItemCode == Code, "item %ld: code 0x%lx\n", j, ItemCode);
                    IXMLDOMParseError2_Release(Item);
                }
                for (j = 0; j < 10 && IXMLDOMParseErrorCollection_get_next(Errors, &Item) == S_OK && Item; j++)
                    IXMLDOMParseError2_Release(Item);
                ok(j == i, "next gave %ld\n", j);
                hr = IXMLDOMParseErrorCollection_reset(Errors);
                ok(hr == S_OK, "reset returned 0x%lx\n", hr);
                for (j = 0; j < 10 && IXMLDOMParseErrorCollection_get_next(Errors, &Item) == S_OK && Item; j++)
                    IXMLDOMParseError2_Release(Item);
                ok(j == i, "next gave %ld after reset\n", j);

                /* As a script does it: by name, and one after the other */
                VariantInit(&Result);
                hr = Invoke((IDispatch *)Errors, L"length", DISPATCH_PROPERTYGET, NULL, 0, &Result);
                ok(hr == S_OK && V_VT(&Result) == VT_I4 && V_I4(&Result) == i, "length by name returned 0x%lx\n", hr);
                VariantClear(&Result);
                Enum = NULL;
                hr = IXMLDOMParseErrorCollection_get__newEnum(Errors, (IUnknown **)&Enum);
                ok(hr == S_OK && Enum, "_newEnum returned 0x%lx\n", hr);
                if (Enum)
                {
                    for (j = 0; j < 10 && IEnumVARIANT_Next(Enum, 1, &Result, &Fetched) == S_OK; j++)
                    {
                        ok(V_VT(&Result) == VT_DISPATCH && V_DISPATCH(&Result), "type %u\n", V_VT(&Result));
                        VariantClear(&Result);
                    }
                    ok(j == i, "the enumeration gave %ld\n", j);
                    IEnumVARIANT_Release(Enum);
                }
                Length = IXMLDOMParseErrorCollection_Release(Errors);
                ok(!Length, "%ld references at the end\n", Length);
            }
            if (Error2)
                IXMLDOMParseError2_Release(Error2);
        }
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }
    IXMLDOMSchemaCollection2_Release(Cache);
}

START_TEST(SchemaCache)
{
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);

    TestAdd(L"no declaration", L"");
    TestAdd(L"utf-8", L"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    TestAdd(L"utf-16", L"<?xml version=\"1.0\" encoding=\"utf-16\"?>\n");
    TestAdd(L"UTF-16 + comment", L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n<!-- schema resource -->\n");

    TestWaiting();
    TestAlone();
    TestEntity();
    TestWaitingDatatypes();
    TestThreads();
    TestSite(&TEST_XMLSchemaCache30, "3.0", S_OK);
    TestSite(&TEST_XMLSchemaCache60, "6.0", E_FAIL);
    TestSafety(&TEST_XMLSchemaCache30, "3.0");
    TestSafety(&TEST_XMLSchemaCache60, "6.0");
    TestProperties(&TEST_DOMDocument30, FALSE);
    TestProperties(&TEST_DOMDocument60, TRUE);
    TestErrors(-1);
    TestErrors(FALSE);
    TestErrors(TRUE);

    for (i = 0; i < _countof(ImportTests); i++)
    {
        TestImport(i, TRUE);
        TestImport(i, FALSE);
    }

    CoUninitialize();
}

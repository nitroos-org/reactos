/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML transforms: a stylesheet writes no file, and script blocks, document() and included
 *              sheets are used only when the properties of its document allow it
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
#include <mshtml.h>
#include <urlmon.h>
#include <objsafe.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_DOMDocument40, 0x88D969C0, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_XSLTemplate30, 0xF5078F36, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_FreeThreadedDOMDocument30, 0xF5078F33, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XSLTemplate60, 0x88D96A08, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_FreeThreadedDOMDocument60, 0x88D96A06, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);

DEFINE_CLSID(TEST_XMLHTTP30, 0xF5078F35, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XMLView, 0x48123BC4, 0x99D9, 0x11D1, 0xA6, 0xB3, 0x00, 0xC0, 0x4F, 0xD9, 0x15, 0x55);
DEFINE_CLSID(TEST_IID_IHTMLDocument2, 0x332C4425, 0x26CB, 0x11D0, 0xB4, 0x83, 0x00, 0xC0, 0x4F, 0xD9, 0x01, 0x19);

#define SHEET(ns, body) \
    L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' " ns L">" \
    L"<xsl:output method='text'/>" body L"</xsl:stylesheet>"
#define MATCH(body) L"<xsl:template match='/'>" body L"</xsl:template>"
#define SCRIPT_NS L"xmlns:msxsl='urn:schemas-microsoft-com:xslt' xmlns:u='urn:test:user'"
#define SCRIPT_BLOCK L"<msxsl:script language='JScript' implements-prefix='u'><![CDATA[function f() { return 'ran'; }]]></msxsl:script>"

static WCHAR s_Dir[MAX_PATH], s_Url[MAX_PATH + 16];

static IXMLDOMDocument2 *NewDocument(REFCLSID Clsid, PCWSTR Text)
{
    IXMLDOMDocument2 *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Source;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return NULL;
    IXMLDOMDocument2_put_async(Doc, VARIANT_FALSE);
    Source = SysAllocString(Text);
    hr = IXMLDOMDocument2_loadXML(Doc, Source, &Loaded);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
    SysFreeString(Source);
    return Doc;
}

/* 4.0 is not there for 32-bit programs of a 64-bit system */
static BOOL s_Has40;

static const CLSID *ClsidOf(UINT Version)
{
    return Version == 6 ? &TEST_DOMDocument60 : Version == 4 ? &TEST_DOMDocument40 : &TEST_DOMDocument30;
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

/* VARIANT_TRUE, VARIANT_FALSE, or the failure */
static LONG GetBool(IXMLDOMDocument2 *Doc, PCWSTR Name)
{
    BSTR Property = SysAllocString(Name);
    VARIANT Var;
    HRESULT hr;

    VariantInit(&Var);
    hr = IXMLDOMDocument2_getProperty(Doc, Property, &Var);
    SysFreeString(Property);
    if (hr != S_OK)
        return hr;
    ok(V_VT(&Var) == VT_BOOL, "%ls: type %d\n", Name, V_VT(&Var));
    return V_BOOL(&Var);
}

/* Applies the sheet and compares. Expected NULL: the transform has to fail, without a result */
static void Check(int Line, IXMLDOMDocument2 *Sheet, PCWSTR Expected)
{
    IXMLDOMDocument2 *Doc = NewDocument(&TEST_DOMDocument30, L"<r>text</r>");
    BSTR Result = NULL;
    HRESULT hr;

    if (!Doc || !Sheet)
        return;
    hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Result);
    if (Expected)
    {
        ok_(__FILE__, Line)(hr == S_OK, "transformNode returned 0x%lx\n", hr);
        ok_(__FILE__, Line)(Result && !lstrcmpW(Result, Expected), "result '%ls'\n", Result ? Result : L"(none)");
    }
    else
    {
        ok_(__FILE__, Line)(FAILED(hr), "transformNode returned 0x%lx\n", hr);
        ok_(__FILE__, Line)(!Result, "result '%ls'\n", Result ? Result : L"(none)");
    }
    SysFreeString(Result);
    IXMLDOMDocument2_Release(Doc);
}

static void WriteText(PCWSTR Name, PCSTR Text)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;
    DWORD Done;

    wsprintfW(Path, L"%s\\%s", s_Dir, Name);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    WriteFile(File, Text, lstrlenA(Text), &Done, NULL);
    CloseHandle(File);
}

static void DeleteText(PCWSTR Name)
{
    WCHAR Path[MAX_PATH];

    wsprintfW(Path, L"%s\\%s", s_Dir, Name);
    ok(DeleteFileW(Path), "DeleteFileW failed %lu\n", GetLastError());
}

/* Everything in the directory of the test, but . and .. */
static int CountEntries(void)
{
    WCHAR Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    int Count = 0;

    wsprintfW(Path, L"%s\\*", s_Dir);
    Find = FindFirstFileW(Path, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return -1;
    do
    {
        if (lstrcmpW(Data.cFileName, L".") && lstrcmpW(Data.cFileName, L".."))
            Count++;
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
    return Count;
}

static void TestProperties(void)
{
    static const PCWSTR Names[] = { L"AllowXsltScript", L"AllowDocumentFunction" };
    static const VARIANT_BOOL Default40[] = { VARIANT_FALSE, VARIANT_TRUE };
    IXMLDOMDocument2 *Doc, *Copy;
    VARIANT_BOOL Resolve;
    IXMLDOMNode *Node;
    UINT i;

    for (i = 0; i < _countof(Names); i++)
    {
        Doc = NewDocument(&TEST_DOMDocument30, L"<r/>");
        ok(GetBool(Doc, Names[i]) == VARIANT_TRUE, "3.0: %ls is not on\n", Names[i]);
        ok(SetBool(Doc, Names[i], VARIANT_FALSE) == S_OK, "3.0: %ls not set\n", Names[i]);
        ok(GetBool(Doc, Names[i]) == VARIANT_FALSE, "3.0: %ls is not off\n", Names[i]);
        ok(IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node) == S_OK, "cloneNode failed\n");
        IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument2, (void **)&Copy);
        ok(GetBool(Copy, Names[i]) == VARIANT_FALSE, "3.0: %ls is on in a copy\n", Names[i]);
        IXMLDOMDocument2_Release(Copy);
        IXMLDOMNode_Release(Node);
        ok(SetBool(Doc, Names[i], VARIANT_TRUE) == S_OK, "3.0: %ls not set\n", Names[i]);
        ok(GetBool(Doc, Names[i]) == VARIANT_TRUE, "3.0: %ls is not on again\n", Names[i]);
        IXMLDOMDocument2_Release(Doc);

        Doc = NewDocument(&TEST_DOMDocument60, L"<r/>");
        ok(GetBool(Doc, Names[i]) == VARIANT_FALSE, "6.0: %ls is not off\n", Names[i]);
        ok(SetBool(Doc, Names[i], VARIANT_TRUE) == S_OK, "6.0: %ls not set\n", Names[i]);
        ok(GetBool(Doc, Names[i]) == VARIANT_TRUE, "6.0: %ls is not on\n", Names[i]);
        ok(IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node) == S_OK, "cloneNode failed\n");
        IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument2, (void **)&Copy);
        ok(GetBool(Copy, Names[i]) == VARIANT_FALSE, "6.0: %ls is on in a copy\n", Names[i]);
        IXMLDOMDocument2_Release(Copy);
        IXMLDOMNode_Release(Node);
        IXMLDOMDocument2_Release(Doc);
    }

    for (i = 0; s_Has40 && i < _countof(Names); i++)
    {
        Doc = NewDocument(&TEST_DOMDocument40, L"<r/>");
        ok(GetBool(Doc, Names[i]) == Default40[i], "4.0: %ls is %ld\n", Names[i], GetBool(Doc, Names[i]));
        IXMLDOMDocument2_Release(Doc);
    }

    Doc = NewDocument(&TEST_DOMDocument30, L"<r/>");
    ok(GetBool(Doc, L"ResolveExternals") == E_FAIL, "3.0 has the property ResolveExternals\n");
    ok(IXMLDOMDocument2_get_resolveExternals(Doc, &Resolve) == S_OK && Resolve == VARIANT_TRUE, "3.0: resolveExternals is off\n");
    IXMLDOMDocument2_Release(Doc);

    Doc = NewDocument(&TEST_DOMDocument60, L"<r/>");
    ok(IXMLDOMDocument2_get_resolveExternals(Doc, &Resolve) == S_OK && !Resolve, "6.0: resolveExternals is on\n");
    ok(GetBool(Doc, L"ResolveExternals") == VARIANT_FALSE, "ResolveExternals is not off\n");
    ok(SetBool(Doc, L"ResolveExternals", VARIANT_TRUE) == S_OK, "ResolveExternals not set\n");
    ok(GetBool(Doc, L"ResolveExternals") == VARIANT_TRUE, "ResolveExternals is not on\n");
    IXMLDOMDocument2_Release(Doc);
}

/* The other ways to get a result: a stream, a document, and the root element as the stylesheet */
static void CheckOutputs(IXMLDOMDocument2 *Sheet, BOOL Works)
{
    IXMLDOMDocument2 *Doc = NewDocument(&TEST_DOMDocument30, L"<r>text</r>");
    IXMLDOMDocument2 *Out = NewDocument(&TEST_DOMDocument30, L"<r/>");
    IXMLDOMElement *Root = NULL;
    IStream *Stream = NULL;
    BSTR Result = NULL;
    STATSTG Stat;
    VARIANT Var;
    HRESULT hr;

    CreateStreamOnHGlobal(NULL, TRUE, &Stream);
    V_VT(&Var) = VT_UNKNOWN;
    V_UNKNOWN(&Var) = (IUnknown *)Stream;
    hr = IXMLDOMDocument2_transformNodeToObject(Doc, (IXMLDOMNode *)Sheet, Var);
    ok(Works ? hr == S_OK : FAILED(hr), "transformNodeToObject to a stream returned 0x%lx\n", hr);
    hr = IStream_Stat(Stream, &Stat, STATFLAG_NONAME);
    ok(hr == S_OK && (Works || Stat.cbSize.QuadPart == 0), "%lu bytes in the stream\n", Stat.cbSize.LowPart);
    IStream_Release(Stream);

    if (!Works)
    {
        V_UNKNOWN(&Var) = (IUnknown *)Out;
        hr = IXMLDOMDocument2_transformNodeToObject(Doc, (IXMLDOMNode *)Sheet, Var);
        ok(FAILED(hr), "transformNodeToObject to a document returned 0x%lx\n", hr);
    }

    hr = IXMLDOMDocument2_get_documentElement(Sheet, &Root);
    ok(hr == S_OK && Root, "get_documentElement returned 0x%lx\n", hr);
    hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Root, &Result);
    ok(Works ? hr == S_OK : FAILED(hr) && !Result, "transformNode with an element returned 0x%lx\n", hr);
    SysFreeString(Result);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument2_Release(Out);
    IXMLDOMDocument2_Release(Doc);
}

/* The elements for a second output. exsl:document is not known here: there is no result, and no error. With all properties on too, no transform may write */
static void TestWrite(void)
{
    static const struct { PCWSTR Name, Namespace, Element, Attribute, Result; } Writers[] =
    {
        { L"xsl:document", L"", L"xsl:document", L"href='%s'" },
        { L"exsl:document", L"xmlns:e='http://exslt.org/common' extension-element-prefixes='e'", L"e:document", L"href='%s'", L"" },
        { L"xt:document", L"xmlns:e='http://www.jclark.com/xt' extension-element-prefixes='e'", L"e:document", L"href='%s'" },
        { L"saxon:output", L"xmlns:e='http://icl.com/saxon' extension-element-prefixes='e'", L"e:output", L"href='%s'" },
        { L"saxon:output file", L"xmlns:e='http://icl.com/saxon' extension-element-prefixes='e'", L"e:output", L"file='%s'" },
        { L"xalan:write", L"xmlns:e='org.apache.xalan.xslt.extensions.Redirect' extension-element-prefixes='e'", L"e:write", L"select=\"'%s'\"" },
        { L"xalan:write file", L"xmlns:e='org.apache.xalan.xslt.extensions.Redirect' extension-element-prefixes='e'", L"e:write", L"file='%s'" },
    };
    static const UINT Versions[] = { 3, 4, 6 };
    static const PCWSTR Targets[] = { L"%s/out.txt", L"%s/new/out.txt" };
    WCHAR Sheet[2048], Path[MAX_PATH + 32], Attribute[MAX_PATH + 64];
    IXMLDOMDocument2 *Doc;
    UINT i, t, Version, Url;

    for (i = 0; i < _countof(Writers) * _countof(Targets) * 6; i++)
    {
        t = i / _countof(Writers) % _countof(Targets);
        Version = Versions[i / (_countof(Writers) * _countof(Targets)) % _countof(Versions)];
        Url = i / (_countof(Writers) * _countof(Targets) * _countof(Versions));
        if (Version == 4 && !s_Has40)
            continue;
        wsprintfW(Path, Targets[t], Url ? s_Url : s_Dir);
        wsprintfW(Attribute, Writers[i % _countof(Writers)].Attribute, Path);
        wsprintfW(Sheet, L"<xsl:stylesheet version='1.1' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' %s>"
                  L"<xsl:output method='text'/><xsl:template match='/'>before<%s %s>data</%s>after</xsl:template></xsl:stylesheet>",
                  Writers[i % _countof(Writers)].Namespace, Writers[i % _countof(Writers)].Element, Attribute,
                  Writers[i % _countof(Writers)].Element);
        winetest_push_context("%ls %u.0 %ls", Writers[i % _countof(Writers)].Name, Version, Path);
        Doc = NewDocument(ClsidOf(Version), Sheet);
        SetBool(Doc, L"AllowXsltScript", VARIANT_TRUE);
        SetBool(Doc, L"AllowDocumentFunction", VARIANT_TRUE);
        SetBool(Doc, L"ResolveExternals", VARIANT_TRUE);
        Check(__LINE__, Doc, Writers[i % _countof(Writers)].Result);
        CheckOutputs(Doc, Writers[i % _countof(Writers)].Result != NULL);
        ok(CountEntries() == 0, "%d entries in the directory\n", CountEntries());
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }
}

static void TestScript(void)
{
    static const WCHAR Called[] = SHEET(SCRIPT_NS, SCRIPT_BLOCK MATCH(L"<xsl:value-of select='u:f()'/>"));
    static const WCHAR NotCalled[] = SHEET(SCRIPT_NS, SCRIPT_BLOCK MATCH(L"<xsl:value-of select='r'/>"));
    IXMLDOMDocument2 *Doc;

    Doc = NewDocument(&TEST_DOMDocument30, Called);
    Check(__LINE__, Doc, L"ran");
    SetBool(Doc, L"AllowXsltScript", VARIANT_FALSE);
    Check(__LINE__, Doc, NULL);
    IXMLDOMDocument2_Release(Doc);

    Doc = NewDocument(&TEST_DOMDocument60, Called);
    Check(__LINE__, Doc, NULL);
    SetBool(Doc, L"AllowXsltScript", VARIANT_TRUE);
    Check(__LINE__, Doc, L"ran");
    IXMLDOMDocument2_Release(Doc);

    Doc = NewDocument(&TEST_DOMDocument30, NotCalled);
    SetBool(Doc, L"AllowXsltScript", VARIANT_FALSE);
    Check(__LINE__, Doc, L"text");
    IXMLDOMDocument2_Release(Doc);

    Doc = NewDocument(&TEST_DOMDocument60, NotCalled);
    Check(__LINE__, Doc, NULL);
    SetBool(Doc, L"AllowXsltScript", VARIANT_TRUE);
    Check(__LINE__, Doc, L"text");
    IXMLDOMDocument2_Release(Doc);
}

/* A site that only counts */
static LONG s_SiteRefs;

static HRESULT WINAPI Site_QueryInterface(IUnknown *This, REFIID Iid, void **Obj)
{
    *Obj = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown))
        return E_NOINTERFACE;
    IUnknown_AddRef(This);
    *Obj = This;
    return S_OK;
}

static ULONG WINAPI Site_AddRef(IUnknown *This)
{
    return InterlockedIncrement(&s_SiteRefs);
}

static ULONG WINAPI Site_Release(IUnknown *This)
{
    return InterlockedDecrement(&s_SiteRefs);
}

static IUnknownVtbl s_SiteVtbl = { Site_QueryInterface, Site_AddRef, Site_Release };
static IUnknown s_Site = { &s_SiteVtbl };

#define ALL_OPTIONS (INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA | INTERFACE_USES_SECURITY_MANAGER)

static void SetOptions(IUnknown *Object, DWORD Options)
{
    IObjectSafety *Safety = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface(Object, &IID_IObjectSafety, (void **)&Safety);
    ok(hr == S_OK, "No IObjectSafety 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = IObjectSafety_SetInterfaceSafetyOptions(Safety, &IID_IDispatch, ALL_OPTIONS, Options);
    ok(hr == S_OK, "SetInterfaceSafetyOptions returned 0x%lx\n", hr);
    IObjectSafety_Release(Safety);
}

static void CheckOwner(int Line, void *Object, DWORD Options, IUnknown *Site)
{
    DWORD Supported = 0, Enabled = ~0u;
    IObjectWithSite *WithSite = NULL;
    IObjectSafety *Safety = NULL;
    IUnknown *Found = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface((IUnknown *)Object, &IID_IObjectSafety, (void **)&Safety);
    ok_(__FILE__, Line)(hr == S_OK, "No IObjectSafety 0x%lx\n", hr);
    if (hr == S_OK)
    {
        IObjectSafety_GetInterfaceSafetyOptions(Safety, &IID_IDispatch, &Supported, &Enabled);
        ok_(__FILE__, Line)(Enabled == Options, "options 0x%lx, not 0x%lx\n", Enabled, Options);
        IObjectSafety_Release(Safety);
    }
    hr = IUnknown_QueryInterface((IUnknown *)Object, &IID_IObjectWithSite, (void **)&WithSite);
    ok_(__FILE__, Line)(hr == S_OK, "No IObjectWithSite 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IObjectWithSite_GetSite(WithSite, &IID_IUnknown, (void **)&Found);
        ok_(__FILE__, Line)(hr == (Site ? S_OK : E_FAIL) && Found == Site, "GetSite returned 0x%lx, %p\n", hr, Found);
        if (Found)
            IUnknown_Release(Found);
        IObjectWithSite_Release(WithSite);
    }
}

/* The options and the site are the same whatever way leads to the document, and a copy has them too */
static void TestOwner(UINT Version)
{
    IXMLDOMDocument2 *Doc = NewDocument(ClsidOf(Version), L"<r><a/></r>");
    IXMLDOMDocument *Owner = NULL;
    IObjectWithSite *WithSite = NULL;
    IXMLDOMElement *Root = NULL;
    IXMLDOMNode *Node = NULL, *Child = NULL;
    VARIANT_BOOL Loaded;
    LONG Refs = s_SiteRefs;
    BSTR Text;

    CheckOwner(__LINE__, Doc, 0, NULL);
    SetOptions((IUnknown *)Doc, ALL_OPTIONS);
    IXMLDOMDocument2_QueryInterface(Doc, &IID_IObjectWithSite, (void **)&WithSite);
    IObjectWithSite_SetSite(WithSite, &s_Site);
    IObjectWithSite_SetSite(WithSite, &s_Site);
    CheckOwner(__LINE__, Doc, ALL_OPTIONS, &s_Site);

    Text = SysAllocString(L"<broken>");
    IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    SysFreeString(Text);
    CheckOwner(__LINE__, Doc, ALL_OPTIONS, &s_Site);
    Text = SysAllocString(L"<r><b/></r>");
    IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    SysFreeString(Text);
    ok(Loaded == VARIANT_TRUE, "Not loaded\n");
    CheckOwner(__LINE__, Doc, ALL_OPTIONS, &s_Site);

    IXMLDOMDocument2_get_documentElement(Doc, &Root);
    IXMLDOMElement_get_ownerDocument(Root, &Owner);
    CheckOwner(__LINE__, Owner, ALL_OPTIONS, &s_Site);
    IXMLDOMElement_get_parentNode(Root, &Node);
    CheckOwner(__LINE__, Node, ALL_OPTIONS, &s_Site);
    IXMLDOMNode_Release(Node);
    IXMLDOMElement_get_firstChild(Root, &Child);
    IXMLDOMNode_Release(Child);

    IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node);
    CheckOwner(__LINE__, Node, ALL_OPTIONS, &s_Site);
    IXMLDOMNode_get_firstChild(Node, &Child);
    IXMLDOMNode_Release(Node);
    IXMLDOMNode_get_parentNode(Child, &Node);
    CheckOwner(__LINE__, Node, ALL_OPTIONS, &s_Site);
    IXMLDOMNode_Release(Node);
    IXMLDOMNode_Release(Child);

    /* What is set on the way counts for the document */
    SetOptions((IUnknown *)Owner, INTERFACE_USES_SECURITY_MANAGER);
    CheckOwner(__LINE__, Doc, INTERFACE_USES_SECURITY_MANAGER, &s_Site);
    SetOptions((IUnknown *)Owner, ALL_OPTIONS);

    /* The document lives on in its element */
    IXMLDOMDocument_Release(Owner);
    IObjectWithSite_Release(WithSite);
    IXMLDOMDocument2_Release(Doc);
    IXMLDOMElement_get_ownerDocument(Root, &Owner);
    CheckOwner(__LINE__, Owner, ALL_OPTIONS, &s_Site);
    IXMLDOMDocument_QueryInterface(Owner, &IID_IObjectWithSite, (void **)&WithSite);
    IObjectWithSite_SetSite(WithSite, NULL);
    CheckOwner(__LINE__, Owner, ALL_OPTIONS, NULL);
    ok(s_SiteRefs == Refs, "%ld references of the site are left\n", s_SiteRefs - Refs);
    IObjectWithSite_SetSite(WithSite, &s_Site);
    IObjectWithSite_Release(WithSite);
    IXMLDOMDocument_Release(Owner);
    IXMLDOMElement_Release(Root);
    ok(s_SiteRefs == Refs, "%ld references of the site are left\n", s_SiteRefs - Refs);
}

/* With any of the options a script gets no object where the site has no security manager */
static void TestScriptObjects(void)
{
    static const WCHAR Text[] = SHEET(SCRIPT_NS, L"<msxsl:script language='VBScript' implements-prefix='u'><![CDATA[\n"
        L"Function f()\nOn Error Resume Next\nDim d\nSet d = CreateObject(\"Scripting.Dictionary\")\n"
        L"If IsObject(d) Then\nf = \"created\"\nElse\nf = \"refused\"\nEnd If\nEnd Function\n]]></msxsl:script>"
        MATCH(L"<xsl:value-of select='u:f()'/>"));
    static const DWORD Options[] = { 0, INTERFACESAFE_FOR_UNTRUSTED_DATA, INTERFACESAFE_FOR_UNTRUSTED_CALLER,
        INTERFACE_USES_SECURITY_MANAGER, ALL_OPTIONS };
    IXMLDOMDocument2 *Doc, *Copy;
    IXMLDOMElement *Root;
    IXMLDOMNode *Node;
    UINT i;

    for (i = 0; i < _countof(Options); i++)
    {
        PCWSTR Expected = Options[i] ? L"refused" : L"created";

        winetest_push_context("options 0x%lx", Options[i]);
        Doc = NewDocument(&TEST_DOMDocument30, Text);
        SetOptions((IUnknown *)Doc, Options[i]);
        Check(__LINE__, Doc, Expected);
        IXMLDOMDocument2_get_documentElement(Doc, &Root);
        Check(__LINE__, (IXMLDOMDocument2 *)Root, Expected);
        IXMLDOMElement_Release(Root);
        IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node);
        IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument2, (void **)&Copy);
        Check(__LINE__, Copy, Expected);
        IXMLDOMDocument2_Release(Copy);
        IXMLDOMNode_Release(Node);
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }
}

/* A stylesheet as the text of a document. Its script says whether it could create an object */
#define INNER_SHEET "&lt;xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' " \
    "xmlns:msxsl='urn:schemas-microsoft-com:xslt' xmlns:u='urn:test:user'>&lt;xsl:output method='text'/>" \
    "&lt;msxsl:script language='JScript' implements-prefix='u'>&lt;![CDATA[" \
    "function g() { try { new ActiveXObject('Scripting.Dictionary'); return 'created'; } catch (e) { return 'refused'; } }" \
    "]]&gt;&lt;/msxsl:script>&lt;xsl:template match='/'>&lt;xsl:value-of select='u:g()'/>&lt;/xsl:template>&lt;/xsl:stylesheet>"
/* Puts the text t into a copy of the document that the node n.item(0) belongs to, and transforms with it */
#define USE_INNER_SHEET "var c = n.item(0).ownerDocument.cloneNode(false); c.loadXML(t); return c.transformNode(c);"

#define JSCRIPT(body) L"<msxsl:script language='JScript' implements-prefix='u'><![CDATA[" body L"]]></msxsl:script>"

/* A script gets nodes of the document that is transformed. That one has no fewer options than the script then */
static void TestScriptNodes(void)
{
    static const WCHAR Text[] = SHEET(SCRIPT_NS, JSCRIPT(L"function f(n) { return n.length; }")
        MATCH(L"<xsl:value-of select='u:f(//a)'/>"));
    static const WCHAR NoNode[] = SHEET(SCRIPT_NS, JSCRIPT(L"function f(n) { return n; }")
        MATCH(L"<xsl:value-of select='u:f(count(//a))'/>"));
    static const WCHAR Inner[] = SHEET(SCRIPT_NS, JSCRIPT(L"function f(n, t) { " USE_INNER_SHEET L" }")
        MATCH(L"<xsl:value-of select='u:f(//a, string(//a))'/>"));
    static const struct
    {
        PCWSTR Sheet;
        DWORD Options, Source, After;
    } Cases[] =
    {
        { Text, 0, 0, 0 },
        { Text, ALL_OPTIONS, 0, ALL_OPTIONS },
        { Text, INTERFACESAFE_FOR_UNTRUSTED_DATA, 0, INTERFACESAFE_FOR_UNTRUSTED_DATA },
        { Text, INTERFACESAFE_FOR_UNTRUSTED_DATA, INTERFACESAFE_FOR_UNTRUSTED_CALLER,
          INTERFACESAFE_FOR_UNTRUSTED_DATA | INTERFACESAFE_FOR_UNTRUSTED_CALLER },
        { Text, 0, ALL_OPTIONS, ALL_OPTIONS },
        { NoNode, ALL_OPTIONS, 0, 0 },
    };
    IXMLDOMDocument2 *Doc, *Sheet;
    IXMLDOMElement *Root;
    IXSLProcessor *Processor;
    IXSLTemplate *Template;
    WCHAR Url[MAX_PATH + 32];
    VARIANT_BOOL Done;
    BSTR Result;
    VARIANT Var;
    HRESULT hr;
    UINT i;

    for (i = 0; i < _countof(Cases); i++)
    {
        winetest_push_context("case %u", i);
        Doc = NewDocument(&TEST_DOMDocument30, L"<r><a/><a/></r>");
        Sheet = NewDocument(&TEST_DOMDocument30, Cases[i].Sheet);
        SetOptions((IUnknown *)Doc, Cases[i].Source);
        SetOptions((IUnknown *)Sheet, Cases[i].Options);
        Result = NULL;
        hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Result);
        ok(hr == S_OK && Result && wcschr(Result, L'2'), "transformNode returned 0x%lx, '%ls'\n", hr, Result ? Result : L"(none)");
        SysFreeString(Result);
        CheckOwner(__LINE__, Doc, Cases[i].After, NULL);
        CheckOwner(__LINE__, Sheet, Cases[i].Options, NULL);
        IXMLDOMDocument2_Release(Sheet);
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }

    /* With an element, and what the script can do then */
    for (i = 0; i < 2; i++)
    {
        winetest_push_context("element, options %u", i);
        Doc = NewDocument(&TEST_DOMDocument30, L"<r><a>" INNER_SHEET L"</a></r>");
        Sheet = NewDocument(&TEST_DOMDocument30, Inner);
        IXMLDOMDocument2_get_documentElement(Doc, &Root);
        SetOptions((IUnknown *)Sheet, i ? ALL_OPTIONS : 0);
        Result = NULL;
        hr = IXMLDOMElement_transformNode(Root, (IXMLDOMNode *)Sheet, &Result);
        ok(hr == S_OK && Result && wcsstr(Result, i ? L"refused" : L"created"), "transformNode returned 0x%lx, '%ls'\n",
           hr, Result ? Result : L"(none)");
        SysFreeString(Result);
        CheckOwner(__LINE__, Doc, i ? ALL_OPTIONS : 0, NULL);
        IXMLDOMElement_Release(Root);
        IXMLDOMDocument2_Release(Sheet);
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }

    /* A processor that loads its input itself */
    WriteText(L"input.xml", "<r><a>" INNER_SHEET "</a></r>");
    Sheet = NewDocument(&TEST_FreeThreadedDOMDocument30, Inner);
    SetOptions((IUnknown *)Sheet, ALL_OPTIONS);
    hr = CoCreateInstance(&TEST_XSLTemplate30, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
    ok(hr == S_OK, "putref_stylesheet returned 0x%lx\n", hr);
    hr = IXSLTemplate_createProcessor(Template, &Processor);
    ok(hr == S_OK, "createProcessor returned 0x%lx\n", hr);
    wsprintfW(Url, L"%s/input.xml", s_Url);
    V_VT(&Var) = VT_BSTR;
    V_BSTR(&Var) = SysAllocString(Url);
    hr = IXSLProcessor_put_input(Processor, Var);
    ok(hr == S_OK, "put_input returned 0x%lx\n", hr);
    VariantClear(&Var);
    hr = IXSLProcessor_transform(Processor, &Done);
    ok(hr == S_OK, "transform returned 0x%lx\n", hr);
    hr = IXSLProcessor_get_output(Processor, &Var);
    ok(hr == S_OK && V_VT(&Var) == VT_BSTR && wcsstr(V_BSTR(&Var), L"refused"), "output 0x%lx, '%ls'\n", hr,
       V_VT(&Var) == VT_BSTR ? V_BSTR(&Var) : L"(none)");
    VariantClear(&Var);
    IXSLProcessor_Release(Processor);
    IXSLTemplate_Release(Template);
    IXMLDOMDocument2_Release(Sheet);
    DeleteText(L"input.xml");
}

/* The document of an answer has the options of the request */
static void TestRequest(void)
{
    static const DWORD Options = INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACE_USES_SECURITY_MANAGER;
    IXMLHTTPRequest *Request = NULL;
    IDispatch *Body = NULL;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 32];
    BSTR Method, Address;
    HRESULT hr;

    hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    WriteText(L"answer.xml", "<a/>");
    wsprintfW(Url, L"%s/answer.xml", s_Url);
    Method = SysAllocString(L"GET");
    Address = SysAllocString(Url);
    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_BOOL(&Async) = VARIANT_FALSE;
    hr = IXMLHTTPRequest_open(Request, Method, Address, Async, Empty, Empty);
    ok(hr == S_OK, "open returned 0x%lx\n", hr);
    hr = IXMLHTTPRequest_send(Request, Empty);
    ok(hr == S_OK, "send returned 0x%lx\n", hr);
    /* A restricted request without a page would not have loaded anything */
    SetOptions((IUnknown *)Request, Options);
    hr = IXMLHTTPRequest_get_responseXML(Request, &Body);
    ok(hr == S_OK && Body, "get_responseXML returned 0x%lx\n", hr);
    if (Body)
    {
        CheckOwner(__LINE__, Body, Options, NULL);
        IDispatch_Release(Body);
    }
    SysFreeString(Method);
    SysFreeString(Address);
    IXMLHTTPRequest_Release(Request);
    DeleteText(L"answer.xml");
}

/* A template keeps what its stylesheet was allowed when it was set */
static void TestTemplate(void)
{
    static const WCHAR Text[] = SHEET(L"", MATCH(L"<xsl:value-of select=\"count(document(''))\"/>"));
    IXMLDOMDocument2 *Doc = NewDocument(&TEST_DOMDocument60, L"<r/>");
    IXSLProcessor *Processor;
    IXSLTemplate *Template;
    IXMLDOMDocument2 *Sheet;
    VARIANT_BOOL Done;
    VARIANT Var;
    HRESULT hr;
    UINT i;

    for (i = 0; i < 4; i++)
    {
        BOOL Before = i & 1, After = i >> 1;

        winetest_push_context("%d then %d", Before, After);
        Sheet = NewDocument(&TEST_FreeThreadedDOMDocument60, Text);
        SetBool(Sheet, L"AllowDocumentFunction", Before ? VARIANT_TRUE : VARIANT_FALSE);
        hr = CoCreateInstance(&TEST_XSLTemplate60, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
        ok(hr == S_OK, "putref_stylesheet returned 0x%lx\n", hr);
        SetBool(Sheet, L"AllowDocumentFunction", After ? VARIANT_TRUE : VARIANT_FALSE);
        hr = IXSLTemplate_createProcessor(Template, &Processor);
        ok(hr == S_OK, "createProcessor returned 0x%lx\n", hr);
        V_VT(&Var) = VT_UNKNOWN;
        V_UNKNOWN(&Var) = (IUnknown *)Doc;
        IXSLProcessor_put_input(Processor, Var);
        hr = IXSLProcessor_transform(Processor, &Done);
        ok(hr == (Before ? S_OK : E_FAIL), "transform returned 0x%lx\n", hr);
        /* Set again, it counts again */
        hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
        ok(hr == S_OK, "putref_stylesheet returned 0x%lx\n", hr);
        hr = IXSLProcessor_transform(Processor, &Done);
        ok(hr == (After ? S_OK : E_FAIL), "second transform returned 0x%lx\n", hr);
        IXSLProcessor_Release(Processor);
        IXSLTemplate_Release(Template);
        IXMLDOMDocument2_Release(Sheet);
        winetest_pop_context();
    }
    IXMLDOMDocument2_Release(Doc);
}

/* External entities of a loaded file. The internal ones stay */
static void TestEntities(void)
{
    static const UINT Versions[] = { 3, 4, 6 };
    IXMLDOMDocument2 *Doc, *Copy;
    IXMLDOMNode *Node;
    WCHAR Sheet[2048];
    char File[1024], Url[MAX_PATH];
    UINT i;

    WriteText(L"part.txt", "outside");
    WriteText(L"part.dtd", "<!ENTITY p 'subset'>");
    WideCharToMultiByte(CP_ACP, 0, s_Url, -1, Url, _countof(Url), NULL, NULL);
    wsprintfA(File, "<!DOCTYPE d [<!ENTITY i 'inside'><!ENTITY x SYSTEM '%s/part.txt'>"
              "<!ENTITY %% q SYSTEM '%s/part.dtd'>%%q;]><d>&i;,&x;,</d>", Url, Url);
    WriteText(L"data.xml", File);
    wsprintfW(Sheet, SHEET(L"", MATCH(L"<xsl:value-of select=\"document('%s/data.xml')/d\"/>")), s_Url);

    for (i = 0; i < _countof(Versions); i++)
    {
        if (Versions[i] == 4 && !s_Has40)
            continue;
        winetest_push_context("%u.0", Versions[i]);
        Doc = NewDocument(ClsidOf(Versions[i]), Sheet);
        SetBool(Doc, L"AllowDocumentFunction", VARIANT_TRUE);
        SetBool(Doc, L"ProhibitDTD", VARIANT_FALSE);
        Check(__LINE__, Doc, Versions[i] == 6 ? L"inside,," : L"inside,outside,");
        IXMLDOMDocument2_put_resolveExternals(Doc, VARIANT_FALSE);
        Check(__LINE__, Doc, L"inside,,");
        IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node);
        IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument2, (void **)&Copy);
        SetBool(Copy, L"AllowDocumentFunction", VARIANT_TRUE);
        Check(__LINE__, Copy, L"inside,,");
        IXMLDOMDocument2_Release(Copy);
        IXMLDOMNode_Release(Node);
        IXMLDOMDocument2_put_resolveExternals(Doc, VARIANT_TRUE);
        Check(__LINE__, Doc, L"inside,outside,");
        IXMLDOMDocument2_Release(Doc);
        winetest_pop_context();
    }
    DeleteText(L"part.txt");
    DeleteText(L"part.dtd");
    DeleteText(L"data.xml");
}

static void TestRead(void)
{
    static const char Imported[] = "<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
        "<xsl:template name='t'>part</xsl:template></xsl:stylesheet>";
    static const PCWSTR Elements[] = { L"import", L"include" };
    IXMLDOMDocument2 *Doc;
    WCHAR Sheet[2048];
    UINT i;

    WriteText(L"data.xml", "<d>data</d>");
    WriteText(L"dtd.xml", "<!DOCTYPE d [<!ENTITY e 'entity'>]><d>&e;</d>");
    WriteText(L"part.xsl", Imported);

    wsprintfW(Sheet, SHEET(L"", MATCH(L"<xsl:value-of select=\"document('%s/data.xml')/d\"/>")), s_Url);
    Doc = NewDocument(&TEST_DOMDocument30, Sheet);
    Check(__LINE__, Doc, L"data");
    SetBool(Doc, L"AllowDocumentFunction", VARIANT_FALSE);
    Check(__LINE__, Doc, NULL);
    IXMLDOMDocument2_Release(Doc);

    Doc = NewDocument(&TEST_DOMDocument60, Sheet);
    Check(__LINE__, Doc, NULL);
    SetBool(Doc, L"AllowDocumentFunction", VARIANT_TRUE);
    Check(__LINE__, Doc, L"data");
    IXMLDOMDocument2_Release(Doc);

    /* A document type declaration in what document() loads */
    wsprintfW(Sheet, SHEET(L"", MATCH(L"<xsl:value-of select=\"document('%s/dtd.xml')/d\"/>")), s_Url);
    Doc = NewDocument(&TEST_DOMDocument30, Sheet);
    Check(__LINE__, Doc, L"entity");
    SetBool(Doc, L"ProhibitDTD", VARIANT_TRUE);
    Check(__LINE__, Doc, NULL);
    IXMLDOMDocument2_Release(Doc);

    for (i = 0; i < _countof(Elements); i++)
    {
        wsprintfW(Sheet, L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                  L"<xsl:%s href='%s/part.xsl'/><xsl:output method='text'/>"
                  L"<xsl:template match='/'><xsl:call-template name='t'/></xsl:template></xsl:stylesheet>", Elements[i], s_Url);
        Doc = NewDocument(&TEST_DOMDocument30, Sheet);
        Check(__LINE__, Doc, L"part");
        IXMLDOMDocument2_Release(Doc);

        Doc = NewDocument(&TEST_DOMDocument60, Sheet);
        Check(__LINE__, Doc, NULL);
        SetBool(Doc, L"ResolveExternals", VARIANT_TRUE);
        Check(__LINE__, Doc, L"part");
        IXMLDOMDocument2_Release(Doc);
    }

    DeleteText(L"data.xml");
    DeleteText(L"dtd.xml");
    DeleteText(L"part.xsl");
}

/* What a new document allows, through transformNode and through a processor. Nothing with this name is there */
#define NO_FILE L"file:///C:/xsltpolicy-not-there.xml"

typedef struct
{
    HRESULT hrStylesheet, hrTransform;
    PCWSTR Result;
} EXPECTED;

static const struct
{
    PCSTR What;
    PCWSTR Sheet;
    EXPECTED Version3, Version6;
} Defaults[] =
{
    { "plain", SHEET(L"", MATCH(L"<xsl:value-of select='r'/>")), { S_OK, S_OK, L"text" }, { S_OK, S_OK, L"text" } },
    { "script, called", SHEET(SCRIPT_NS, SCRIPT_BLOCK MATCH(L"<xsl:value-of select='u:f()'/>")),
        { S_OK, S_OK, L"ran" }, { E_FAIL } },
    { "script, not called", SHEET(SCRIPT_NS, SCRIPT_BLOCK MATCH(L"<xsl:value-of select='r'/>")),
        { S_OK, S_OK, L"text" }, { E_FAIL } },
    { "script, function-available", SHEET(SCRIPT_NS, SCRIPT_BLOCK MATCH(L"<xsl:value-of select=\"function-available('u:f')\"/>")),
        { S_OK, S_OK, L"true" }, { E_FAIL } },
    { "function without a script", SHEET(SCRIPT_NS, MATCH(L"<xsl:value-of select='u:f()'/>")),
        { S_OK, E_FAIL }, { S_OK, E_FAIL } },
    { "document of the stylesheet", SHEET(L"", MATCH(L"<xsl:value-of select=\"count(document(''))\"/>")),
        { S_OK, S_OK, L"1" }, { S_OK, E_FAIL } },
    { "document of no file", SHEET(L"", MATCH(L"<xsl:value-of select=\"count(document('" NO_FILE L"'))\"/>")),
        { S_OK, INET_E_OBJECT_NOT_FOUND }, { S_OK, E_FAIL } },
    { "document, not reached", SHEET(L"", MATCH(L"<xsl:if test='false()'><xsl:value-of select=\"count(document(''))\"/></xsl:if>text")),
        { S_OK, S_OK, L"text" }, { S_OK, S_OK, L"text" } },
    { "import of no file", L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'><xsl:import href='" NO_FILE L"'/>"
        L"<xsl:output method='text'/>" MATCH(L"text") L"</xsl:stylesheet>",
        { INET_E_OBJECT_NOT_FOUND }, { S_OK, S_OK, L"text" } },
    { "include of no file", SHEET(L"", L"<xsl:include href='" NO_FILE L"'/>" MATCH(L"text")),
        { INET_E_OBJECT_NOT_FOUND }, { S_OK, S_OK, L"text" } },
    { "no such template", SHEET(L"", MATCH(L"<xsl:call-template name='none'/>")), { E_FAIL }, { E_FAIL } },
};

static void TestDefault(UINT Version, PCWSTR Text, const EXPECTED *Expected)
{
    IXMLDOMDocument2 *Sheet = NewDocument(Version == 3 ? &TEST_FreeThreadedDOMDocument30 : &TEST_FreeThreadedDOMDocument60, Text);
    IXMLDOMDocument2 *Doc = NewDocument(Version == 3 ? &TEST_DOMDocument30 : &TEST_DOMDocument60, L"<r>text</r>");
    HRESULT hr, hrExpected = Expected->hrStylesheet != S_OK ? Expected->hrStylesheet : Expected->hrTransform;
    IXSLProcessor *Processor = NULL;
    IXSLTemplate *Template = NULL;
    VARIANT_BOOL Done = VARIANT_FALSE;
    BSTR Result = NULL;
    VARIANT Var;

    hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Result);
    ok(hr == hrExpected, "transformNode returned 0x%lx\n", hr);
    ok(Expected->Result ? Result && !lstrcmpW(Result, Expected->Result) : !Result, "result '%ls'\n", Result ? Result : L"(none)");
    SysFreeString(Result);

    hr = CoCreateInstance(Version == 3 ? &TEST_XSLTemplate30 : &TEST_XSLTemplate60, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
        ok(hr == Expected->hrStylesheet, "putref_stylesheet returned 0x%lx\n", hr);
        if (hr == S_OK && IXSLTemplate_createProcessor(Template, &Processor) == S_OK)
        {
            V_VT(&Var) = VT_UNKNOWN;
            V_UNKNOWN(&Var) = (IUnknown *)Doc;
            hr = IXSLProcessor_put_input(Processor, Var);
            ok(hr == S_OK, "put_input returned 0x%lx\n", hr);
            hr = IXSLProcessor_transform(Processor, &Done);
            ok(hr == Expected->hrTransform && Done == VARIANT_TRUE, "transform returned 0x%lx, %d\n", hr, Done);
            VariantInit(&Var);
            hr = IXSLProcessor_get_output(Processor, &Var);
            ok(hr == S_OK && V_VT(&Var) == VT_BSTR && V_BSTR(&Var) && !lstrcmpW(V_BSTR(&Var), Expected->Result ? Expected->Result : L""),
               "get_output returned 0x%lx, type %d\n", hr, V_VT(&Var));
            VariantClear(&Var);
            IXSLProcessor_Release(Processor);
        }
        IXSLTemplate_Release(Template);
    }
    IXMLDOMDocument2_Release(Sheet);
    IXMLDOMDocument2_Release(Doc);
}

static void TestDefaults(void)
{
    UINT i;

    for (i = 0; i < _countof(Defaults) * 2; i++)
    {
        winetest_push_context("%s, %u.0", Defaults[i / 2].What, i % 2 ? 6 : 3);
        TestDefault(i % 2 ? 6 : 3, Defaults[i / 2].Sheet, i % 2 ? &Defaults[i / 2].Version6 : &Defaults[i / 2].Version3);
        winetest_pop_context();
    }
}

/* The view of an XML document in the browser: its sheet may not create the objects that it names */
static void TestView(void)
{
    static const char Xml[] = "<?xml-stylesheet type='text/xsl' href='view.xsl'?><r><a/></r>";
    static const char Xsl[] = "<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:msxsl='urn:schemas-microsoft-com:xslt' xmlns:u='urn:test:user'><xsl:output method='html'/>"
        "<msxsl:script language='JScript' implements-prefix='u'><![CDATA["
        "function f() { try { new ActiveXObject('Scripting.Dictionary'); return 'created'; } catch (e) { return 'refused'; } }"
        "function h(n, t) { " USE_INNER_SHEET " }"
        "]]></msxsl:script>"
        "<xsl:template match='/'><xsl:variable name='t'>" INNER_SHEET "</xsl:variable>"
        "<html><body><xsl:value-of select='u:f()'/>,<xsl:value-of select='u:h(//a, string($t))'/></body></html></xsl:template></xsl:stylesheet>";
    IPersistMoniker *Persist = NULL;
    IHTMLDocument2 *Html = NULL;
    IHTMLElement *Body = NULL;
    WCHAR Url[MAX_PATH + 32];
    IMoniker *Moniker = NULL;
    IBindCtx *Context = NULL;
    BSTR Text = NULL, State;
    BOOL Complete = FALSE;
    DWORD Start;
    HRESULT hr;
    MSG Msg;

    hr = CoCreateInstance(&TEST_XMLView, NULL, CLSCTX_INPROC_SERVER, &IID_IPersistMoniker, (void **)&Persist);
    if (hr != S_OK || IPersistMoniker_QueryInterface(Persist, &TEST_IID_IHTMLDocument2, (void **)&Html) != S_OK)
    {
        skip("No XML view 0x%lx\n", hr);
        if (Persist)
            IPersistMoniker_Release(Persist);
        return;
    }
    WriteText(L"view.xml", Xml);
    WriteText(L"view.xsl", Xsl);
    wsprintfW(Url, L"%s/view.xml", s_Url);
    hr = CreateURLMoniker(NULL, Url, &Moniker);
    ok(hr == S_OK, "CreateURLMoniker returned 0x%lx\n", hr);
    CreateBindCtx(0, &Context);
    hr = IPersistMoniker_Load(Persist, TRUE, Moniker, Context, 0);
    ok(hr == S_OK, "Load returned 0x%lx\n", hr);

    for (Start = GetTickCount(); !Complete && GetTickCount() - Start < 10000; Sleep(10))
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        State = NULL;
        IHTMLDocument2_get_readyState(Html, &State);
        Complete = State && !lstrcmpW(State, L"complete");
        SysFreeString(State);
    }
    ok(Complete, "The view is not complete\n");
    if (IHTMLDocument2_get_body(Html, &Body) == S_OK && Body)
    {
        IHTMLElement_get_innerText(Body, &Text);
        IHTMLElement_Release(Body);
    }
    ok(Text && !lstrcmpW(Text, L"refused,refused"), "text '%ls'\n", Text ? Text : L"(none)");
    SysFreeString(Text);

    IBindCtx_Release(Context);
    IMoniker_Release(Moniker);
    IHTMLDocument2_Release(Html);
    IPersistMoniker_Release(Persist);
    DeleteText(L"view.xml");
    DeleteText(L"view.xsl");
}

/* A character without a place in the code page is a reference in markup and converted by the system in plain
   text. U+FF1C is a wide "<", which the system would convert to "<". */
static void TestEncoding(void)
{
    static const struct
    {
        PCWSTR Method, Name;
        PCSTR Expected;
    } Tests[] =
    {
        { L"text", L"windows-1252", "\xe9?" },
        { L"text", L"Windows-1252", "\xe9?" },
        { L"text", L"windows-1250", "\xe9\x9b" },
        { L"text", L"iso8859-1", "\xe9?" },
        { L"html", L"windows-1250", "<p a=\"\xe9\x9b&#65308;\">\xe9\x9b&#65308;b&gt;</p>" },
        { L"html", L"windows-1251", "<p a=\"&#233;&#8594;&#65308;\">&#233;&#8594;&#65308;b&gt;</p>" },
        { L"html", L"windows-1252", "<p a=\"\xe9&#8594;&#65308;\">\xe9&#8594;&#65308;b&gt;</p>" },
        { L"html", L"iso8859-1", "<p a=\"\xe9&#8594;&#65308;\">\xe9&#8594;&#65308;b&gt;</p>" },
        { L"html", L"iso-8859-1", "<p a=\"\xe9&#8594;&#65308;\">\xe9&#8594;&#65308;b&gt;</p>" },
        { L"html", L"gbk", "<p a=\"\xa8\xa6\xa1\xfa\xa3\xbc\">\xa8\xa6\xa1\xfa\xa3\xbc" "b&gt;</p>" },
        { L"xml", L"windows-1250", "<p a=\"\xe9\x9b&#65308;\">\xe9\x9b&#65308;b&gt;</p>" },
        { L"xml", L"windows-1252", "<p a=\"\xe9&#8594;&#65308;\">\xe9&#8594;&#65308;b&gt;</p>" },
        { L"xml", L"iso8859-1", "<p a=\"\xe9&#8594;&#65308;\">\xe9&#8594;&#65308;b&gt;</p>" },
    };
    IXMLDOMDocument2 *Doc, *Sheet;
    BOOL Plain, East;
    WCHAR Text[512];
    LARGE_INTEGER Zero;
    IStream *Stream;
    CHAR Buffer[128];
    ULONG Size;
    VARIANT Var;
    HRESULT hr;
    UINT i;

    Zero.QuadPart = 0;
    for (i = 0; i < _countof(Tests); i++)
    {
        winetest_push_context("%ls %ls", Tests[i].Method, Tests[i].Name);
        Plain = !lstrcmpW(Tests[i].Method, L"text");
        East = !lstrcmpW(Tests[i].Name, L"windows-1250");
        wsprintfW(Text, L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                        L"<xsl:output method='%s' encoding='%s' indent='no' omit-xml-declaration='yes'/>"
                        L"<xsl:template match='/'>%s</xsl:template></xsl:stylesheet>", Tests[i].Method, Tests[i].Name,
                  Plain ? L"<xsl:value-of select='r'/>" : L"<p a='{r}'><xsl:value-of select='r'/>b&gt;</p>");
        Sheet = NewDocument(ClsidOf(3), Text);
        /* U+203A is in windows-1250, U+2192 is not */
        Doc = NewDocument(ClsidOf(3), Plain ? East ? L"<r>\x00e9\x203a</r>" : L"<r>\x00e9\x2192</r>"
                                            : East ? L"<r>\x00e9\x203a\xff1c</r>" : L"<r>\x00e9\x2192\xff1c</r>");
        hr = CreateStreamOnHGlobal(NULL, TRUE, &Stream);
        ok(hr == S_OK, "CreateStreamOnHGlobal returned 0x%lx\n", hr);
        V_VT(&Var) = VT_UNKNOWN;
        V_UNKNOWN(&Var) = (IUnknown *)Stream;
        hr = IXMLDOMDocument2_transformNodeToObject(Doc, (IXMLDOMNode *)Sheet, Var);
        ok(hr == S_OK, "transformNodeToObject returned 0x%lx\n", hr);
        IStream_Seek(Stream, Zero, STREAM_SEEK_SET, NULL);
        Size = 0;
        IStream_Read(Stream, Buffer, sizeof(Buffer), &Size);
        ok(Size == strlen(Tests[i].Expected) && !memcmp(Buffer, Tests[i].Expected, Size), "%lu bytes, %.*s\n",
           Size, (int)Size, Buffer);
        IStream_Release(Stream);
        IXMLDOMDocument2_Release(Doc);
        IXMLDOMDocument2_Release(Sheet);
        winetest_pop_context();
    }
}

/* Imports with a long text in a code page: more than the parser converts at a time, and characters of two bytes at odd places */
static void TestLongInput(void)
{
    static const struct
    {
        PCWSTR Encoding;
        PCSTR Char;
        WCHAR Wide;
    } Tests[] =
    {
        { L"windows-1251", "\xc6", 0x0416 },
        { L"windows-1252", "\x80", 0x20ac },
        { L"gbk", "\xd6\xd0", 0x4e2d },
    };
    static const UINT Counts[] = { 100, 1500, 70000 };
    IXMLDOMDocument2 *Doc, *Sheet;
    WCHAR Text[1024], *Wide;
    PSTR File, Next;
    BSTR Result;
    HRESULT hr;
    UINT i, c, k, Shift;

    File = HeapAlloc(GetProcessHeap(), 0, 200000);
    Wide = HeapAlloc(GetProcessHeap(), 0, 100000 * sizeof(WCHAR));
    if (!File || !Wide)
    {
        skip("no memory\n");
        return;
    }
    for (i = 0; i < _countof(Tests) * _countof(Counts) * 2; i++)
    {
        k = i / 2 / _countof(Counts);
        c = Counts[i / 2 % _countof(Counts)];
        Shift = i % 2;
        winetest_push_context("%ls, %u, %u", Tests[k].Encoding, c, Shift);

        wsprintfA(File, "<?xml version='1.0' encoding='%S'?><xsl:stylesheet version='1.0' "
                        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'><xsl:output method='text'/>"
                        "<xsl:template match='/'>%s", Tests[k].Encoding, Shift ? "." : "");
        Next = File + strlen(File);
        Wide[0] = '.';
        while (c--)
        {
            Wide[Shift + c] = Tests[k].Wide;
            strcpy(Next, Tests[k].Char);
            Next += strlen(Next);
        }
        Wide[Shift + Counts[i / 2 % _countof(Counts)]] = 0;
        strcpy(Next, "</xsl:template></xsl:stylesheet>");
        WriteText(L"long.xsl", File);

        wsprintfW(Text, L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                        L"<xsl:import href='%s/long.xsl'/><xsl:output method='text'/></xsl:stylesheet>", s_Url);
        Sheet = NewDocument(&TEST_DOMDocument30, Text);
        Doc = NewDocument(&TEST_DOMDocument30, L"<r/>");
        Result = NULL;
        hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Result);
        ok(hr == S_OK, "transformNode returned 0x%lx\n", hr);
        ok(Result && !lstrcmpW(Result, Wide), "%d characters\n", Result ? lstrlenW(Result) : -1);
        SysFreeString(Result);
        IXMLDOMDocument2_Release(Doc);
        IXMLDOMDocument2_Release(Sheet);
        DeleteText(L"long.xsl");
        winetest_pop_context();
    }
    HeapFree(GetProcessHeap(), 0, Wide);
    HeapFree(GetProcessHeap(), 0, File);
}

/* HTML output with a head has a line with the encoding: added, or changed if it is there already */
static void TestHead(UINT Version)
{
#define LINE(Encoding) L"<meta http-equiv=\"Content-Type\" content=\"text/html; charset=" Encoding L"\">"
    static const struct
    {
        PCWSTR Output, Body, Expected;
    } Tests[] =
    {
        { L"", L"<html><head><title>t</title></head><body>b</body></html>",
          L"<html>\n<head>\n" LINE(L"UTF-16") L"\n<title>t</title>\n</head>\n<body>b</body>\n</html>" },
        { L"indent='no'", L"<html><head><title>t</title></head><body>b</body></html>",
          L"<html><head>" LINE(L"UTF-16") L"<title>t</title></head><body>b</body></html>" },
        { L"indent='no'", L"<HTML><HEAD></HEAD></HTML>",
          L"<HTML><HEAD>" LINE(L"UTF-16") L"</HEAD></HTML>" },
        { L"indent='no'", L"<head><title>t</title></head>",
          L"<head>" LINE(L"UTF-16") L"<title>t</title></head>" },
        { L"indent='no'", L"<html><body>b</body></html>",
          L"<html><body>b</body></html>" },
        /* The sheet has lines of its own */
        { L"indent='no'", L"<html><head><meta http-equiv='content-type' content='text/html; charset=utf-8'/><title>t</title></head></html>",
          L"<html><head><meta http-equiv=\"content-type\" content=\"text/html; charset=UTF-16\"><title>t</title></head></html>" },
        { L"indent='no'", L"<html><head><meta http-equiv='Content-Type' content='text/xhtml; charset=utf-16; x'/></head></html>",
          L"<html><head><meta http-equiv=\"Content-Type\" content=\"text/xhtml; charset=utf-16; x\"></head></html>" },
        { L"indent='no'", L"<html><head><meta name='a' content='c'/></head></html>",
          L"<html><head>" LINE(L"UTF-16") L"<meta name=\"a\" content=\"c\"></head></html>" },
        { L"indent='no'", L"<html><head><meta http-equiv='refresh' content='5'/></head></html>",
          L"<html><head>" LINE(L"UTF-16") L"<meta http-equiv=\"refresh\" content=\"5\"></head></html>" },
        { L"indent='no'", L"<html><head><meta charset='utf-8'/></head></html>",
          L"<html><head>" LINE(L"UTF-16") L"<meta charset=\"utf-8\"></head></html>" },
        { L"indent='no'", L"<html><meta name='a' content='c'/></html>",
          L"<html>" LINE(L"UTF-16") L"<meta name=\"a\" content=\"c\"></html>" },
    };
#undef LINE
    IXMLDOMDocument2 *Doc, *Sheet;
    WCHAR Text[1024], Wide[1024];
    LARGE_INTEGER Zero;
    CHAR Buffer[1024];
    IStream *Stream;
    PWSTR Encoding;
    VARIANT Var;
    ULONG Size;
    BSTR Out;
    HRESULT hr;
    UINT i, k;

    Zero.QuadPart = 0;
    Doc = NewDocument(ClsidOf(Version), L"<r/>");
    for (i = 0; i < _countof(Tests); i++)
    {
        winetest_push_context("%u.0, %u", Version, i);
        /* As text, and to a stream without and with a named encoding */
        for (k = 0; k < 3; k++)
        {
            wsprintfW(Text, L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                            L"<xsl:output method='html' %s %s/><xsl:template match='/'>%s</xsl:template></xsl:stylesheet>",
                      Tests[i].Output, k == 2 ? L"encoding='UTF-8'" : L"", Tests[i].Body);
            Sheet = NewDocument(ClsidOf(Version), Text);
            if (k == 0)
            {
                Out = NULL;
                hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Out);
                ok(hr == S_OK, "transformNode returned 0x%lx\n", hr);
                ok(Out && !wcscmp(Out, Tests[i].Expected), "%S\n", Out ? Out : L"no text");
                SysFreeString(Out);
                IXMLDOMDocument2_Release(Sheet);
                continue;
            }

            hr = CreateStreamOnHGlobal(NULL, TRUE, &Stream);
            ok(hr == S_OK, "CreateStreamOnHGlobal returned 0x%lx\n", hr);
            V_VT(&Var) = VT_UNKNOWN;
            V_UNKNOWN(&Var) = (IUnknown *)Stream;
            hr = IXMLDOMDocument2_transformNodeToObject(Doc, (IXMLDOMNode *)Sheet, Var);
            ok(hr == S_OK, "transformNodeToObject returned 0x%lx\n", hr);
            IStream_Seek(Stream, Zero, STREAM_SEEK_SET, NULL);
            Size = 0;
            memset(Buffer, 0, sizeof(Buffer));
            IStream_Read(Stream, Buffer, sizeof(Buffer) - 2, &Size);
            wcscpy(Text, Tests[i].Expected);
            if (k == 1)
            {
                /* It starts with a mark */
                ok(*(PWCHAR)Buffer == 0xFEFF, "0x%x\n", *(PWCHAR)Buffer);
                wcscpy(Wide, (PWCHAR)Buffer + 1);
            }
            else
            {
                MultiByteToWideChar(CP_UTF8, 0, Buffer, -1, Wide, _countof(Wide));
                if ((Encoding = wcsstr(Text, L"charset=UTF-16")))
                    memmove(Encoding + 12, Encoding + 13, (wcslen(Encoding + 13) + 1) * sizeof(WCHAR)), Encoding[12] = L'8';
                /* The third word is not UTF-8 */
                if (wcsstr(Text, L"text/xhtml"))
                    wcscpy(Text, L"<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=UTF-8\"></head></html>");
                /* The line says it already, in small letters */
                if (wcsstr(Text, L"\"content-type\""))
                    wcscpy(Text, L"<html><head><meta http-equiv=\"content-type\" content=\"text/html; charset=utf-8\"><title>t</title></head></html>");
            }
            ok(!wcscmp(Wide, Text), "to a stream, %u: %S\n", k, Wide);
            IStream_Release(Stream);
            IXMLDOMDocument2_Release(Sheet);
        }
        winetest_pop_context();
    }
    IXMLDOMDocument2_Release(Doc);
}

START_TEST(XsltPolicy)
{
    WCHAR Temp[MAX_PATH];
    IUnknown *Unknown;
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);

    hr = CoCreateInstance(&TEST_DOMDocument40, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&Unknown);
    s_Has40 = hr == S_OK;
    if (s_Has40)
        IUnknown_Release(Unknown);
    else
        skip("No 4.0 0x%lx\n", hr);

    /* A directory of its own, with / for the names in a stylesheet */
    GetTempPathW(_countof(Temp), Temp);
    GetLongPathNameW(Temp, Temp, _countof(Temp));
    wsprintfW(s_Dir, L"%sxslt%lu", Temp, GetCurrentProcessId());
    ok(CreateDirectoryW(s_Dir, NULL), "CreateDirectoryW failed %lu\n", GetLastError());
    for (i = 0; s_Dir[i]; i++)
    {
        if (s_Dir[i] == L'\\')
            s_Dir[i] = L'/';
    }
    wsprintfW(s_Url, L"file:///%s", s_Dir);

    TestProperties();
    TestOwner(3);
    if (s_Has40)
        TestOwner(4);
    TestOwner(6);
    TestScript();
    TestScriptObjects();
    TestScriptNodes();
    TestRequest();
    TestTemplate();
    TestEntities();
    TestWrite();
    TestRead();
    TestDefaults();
    TestView();
    TestEncoding();
    TestLongInput();
    TestHead(3);
    if (s_Has40)
        TestHead(4);
    TestHead(6);

    ok(CountEntries() == 0, "%d entries in the directory\n", CountEntries());
    ok(RemoveDirectoryW(s_Dir), "RemoveDirectoryW failed %lu\n", GetLastError());
    CoUninitialize();
}

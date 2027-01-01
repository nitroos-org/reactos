/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a document, a stylesheet, a request and a schema collection load and
 *              save when a page uses them:
 *              only from the scheme and the host of the page, also after a redirection, and no
 *              file is written. An object without safety options is not restricted.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE

#include <apitest.h>
#include <winsock2.h>
#include <stdio.h>
#include <ole2.h>
#include <oleauto.h>
#include <objsafe.h>
#include <servprov.h>
#include <mshtml.h>
#include <urlmon.h>
#include <msxml6.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_XMLHTTP60, 0x88D96A0A, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_CLSID(TEST_XMLHTTP30, 0xF5078F35, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);

DEFINE_CLSID(TEST_XMLSchemaCache30, 0xF5078F34, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_XMLSchemaCache60, 0x88D96A07, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);

#define SCHEMA(Inner) "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' xmlns:s='urn:s' targetNamespace='urn:s'>" \
                      Inner "</xs:schema>"
#define SCHEMA_TEXT SCHEMA("<xs:simpleType name='t'><xs:restriction base='xs:string'/></xs:simpleType>")

#define CALLER  INTERFACESAFE_FOR_UNTRUSTED_CALLER
#define DATA    INTERFACESAFE_FOR_UNTRUSTED_DATA
#define MANAGER INTERFACE_USES_SECURITY_MANAGER

static USHORT g_Port;
static LONG g_Subset;    /* requests for the external subset */
static LONG g_OtherHost; /* requests that came to the other name of this machine */
static LONG g_Requests;  /* all requests */
static const char *g_Location; /* where /dir/elsewhere sends the client */
static LONG g_Delay;     /* before the server redirects, in ms */
static LONG g_Waiting;   /* requests that have no answer yet */
static WCHAR g_PageUrl[100], g_File[MAX_PATH], g_FileUrl[MAX_PATH + 10];
static WCHAR g_SchemaFile[MAX_PATH], g_SchemaUrl[MAX_PATH + 10];

/* A server with a few answers, for as long as the test runs */
static DWORD WINAPI Server(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Client;
    char Request[2048], Answer[1024], Location[MAX_PATH + 60], Path[64];
    const char *Body;
    char Schema[512];
    int Length, Got;
    char Method[16], Echo[200];
    const char *Status, *Size;
    BOOL Unauthorized;

    while ((Client = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        InterlockedIncrement(&g_Waiting);
        InterlockedIncrement(&g_Requests);
        Length = 0;
        while (Length < (int)sizeof(Request) - 1
               && (Got = recv(Client, Request + Length, sizeof(Request) - 1 - Length, 0)) > 0)
        {
            Length += Got;
            Request[Length] = 0;
            if (strstr(Request, "\r\n\r\n"))
                break;
        }
        Request[Length] = 0;
        if (strstr(Request, "/subset.dtd"))
            InterlockedIncrement(&g_Subset);
        if (strstr(Request, "Host: localhost"))
            InterlockedIncrement(&g_OtherHost);

        Path[0] = Method[0] = 0;
        sscanf(Request, "%15s %63s", Method, Path);
        Status = "302 Found";
        Unauthorized = FALSE;
        Body = "<d/>";
        Location[0] = 0;
        if (!strcmp(Path, "/dir/same"))
            sprintf(Location, "http://127.0.0.1:%u/data.xml", g_Port);
        else if (!strcmp(Path, "/dir/other"))
            sprintf(Location, "http://localhost:%u/data.xml", g_Port);
        else if (!strcmp(Path, "/dir/twice"))
            strcpy(Location, "/dir/other");
        else if (!strcmp(Path, "/dir/relative"))
            strcpy(Location, "same");
        else if (!strcmp(Path, "/dir/loop"))
            strcpy(Location, "loop");
        else if (!strcmp(Path, "/dir/to-echo"))
            strcpy(Location, "echo");
        else if (!strcmp(Path, "/dir/keep"))
        {
            strcpy(Location, "echo");
            Status = "307 Temporary Redirect";
        }
        else if (!strcmp(Path, "/dir/echo"))
        {
            /* What the client asks for */
            Size = strstr(Request, "Content-Length: ");
            sprintf(Echo, "<d>%s, size %d,%s%s%s</d>", Method, Size ? atoi(Size + 16) : 0, strstr(Request, "Content-Type: ") ? " type" : "",
                    strstr(Request, "X-Test: one") ? " header" : "", strstr(Request, "Referer: ") ? " referer" : "");
            Body = Echo;
        }
        else if (!strcmp(Path, "/dir/keep-secret") || !strcmp(Path, "/dir/keep-secret-other")
                 || !strcmp(Path, "/dir/keep-locked") || !strcmp(Path, "/dir/to-secret-other"))
        {
            sprintf(Location, "http://%s:%u/dir/%s", strstr(Path, "-other") ? "localhost" : "127.0.0.1", g_Port,
                    strstr(Path, "locked") ? "locked" : "secret");
            if (strstr(Path, "keep"))
                Status = "307 Temporary Redirect";
        }
        else if (!strcmp(Path, "/dir/elsewhere"))
        {
            strcpy(Location, g_Location);
            Status = "307 Temporary Redirect";
        }
        else if (!strcmp(Path, "/dir/locked") && !strstr(Request, "Authorization: Basic "))
            Unauthorized = TRUE;
        else if (!strcmp(Path, "/dir/secret") || !strcmp(Path, "/dir/locked"))
        {
            /* What came with the request that is for one server only */
            Size = strstr(Request, "Content-Length: ");
            sprintf(Echo, "<d>%s%s%s%s%s%s</d>", Method, Size && atoi(Size + 16) ? " data" : "",
                    strstr(Request, "Content-Type: ") ? " type" : "", strstr(Request, "Authorization: ") ? " authorization" : "",
                    strstr(Request, "Cookie: own=1") ? " cookie" : "", strstr(Request, "X-Test: one") ? " header" : "");
            Body = Echo;
        }
        else if (!strcmp(Path, "/dir/file"))
            sprintf(Location, "%S", g_FileUrl);
        else if (!strcmp(Path, "/dir/other.xdr") || !strcmp(Path, "/dir/other.xsd"))
            sprintf(Location, "http://localhost:%u/dir/schema.%s", g_Port, Path + 11);
        else if (!strcmp(Path, "/dir/schema.xdr"))
            Body = "<Schema xmlns='urn:schemas-microsoft-com:xml-data'><ElementType name='s'/></Schema>";
        else if (!strcmp(Path, "/dir/schema.xsd"))
            Body = SCHEMA_TEXT;
        else if (!strcmp(Path, "/dir/include-same.xsd"))
            Body = SCHEMA("<xs:include schemaLocation='schema.xsd'/><xs:element name='i' type='s:t'/>");
        else if (!strcmp(Path, "/dir/needs-other.xsd") || !strcmp(Path, "/dir/include-other.xsd"))
        {
            sprintf(Schema, SCHEMA("<xs:include schemaLocation='http://localhost:%u/dir/schema.xsd'/><xs:element name='i' type='%s'/>"),
                    g_Port, Path[5] == 'n' ? "s:t" : "xs:string");
            Body = Schema;
        }
        else if (!strcmp(Path, "/dir/sheet.xsl"))
            Body = "<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                   "<xsl:template match='/'><imported/></xsl:template></xsl:stylesheet>";

        if (Location[0])
            Sleep(g_Delay);
        if (Location[0])
            sprintf(Answer, "HTTP/1.0 %s\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Status, Location);
        else if (Unauthorized)
            strcpy(Answer, "HTTP/1.0 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\nContent-Length: 0\r\n"
                           "Connection: close\r\n\r\n");
        else
            sprintf(Answer, "HTTP/1.0 200 OK\r\nContent-Type: text/xml\r\nContent-Length: %u\r\nConnection: close\r\n\r\n%s",
                    (UINT)strlen(Body), Body);
        send(Client, Answer, (int)strlen(Answer), 0);
        InterlockedDecrement(&g_Waiting);
        shutdown(Client, SD_SEND);
        while (recv(Client, Request, sizeof(Request), 0) > 0)
            ;
        closesocket(Client);
    }
    return 0;
}

/* The page: a site that gives an HTML document, which says nothing but its address */
static HRESULT WINAPI Page_QueryInterface(IHTMLDocument2 *This, REFIID Iid, void **Object)
{
    *Object = This;
    return S_OK;
}

static ULONG WINAPI Page_AddRef(IHTMLDocument2 *This)
{
    return 2;
}

static HRESULT WINAPI Page_get_URL(IHTMLDocument2 *This, BSTR *Url)
{
    *Url = SysAllocString(g_PageUrl);
    return S_OK;
}

static const IHTMLDocument2Vtbl g_PageVtbl =
{
    .QueryInterface = Page_QueryInterface,
    .AddRef = Page_AddRef,
    .Release = Page_AddRef,
    .get_URL = Page_get_URL,
};
static IHTMLDocument2 g_Page = { (IHTMLDocument2Vtbl *)&g_PageVtbl };

static HRESULT WINAPI Site_QueryInterface(IServiceProvider *This, REFIID Iid, void **Object)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IServiceProvider))
    {
        *Object = This;
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Site_AddRef(IServiceProvider *This)
{
    return 2;
}

static HRESULT WINAPI Site_QueryService(IServiceProvider *This, REFGUID Service, REFIID Iid, void **Object)
{
    if (IsEqualIID(Iid, &IID_IHTMLDocument2))
    {
        *Object = &g_Page;
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static const IServiceProviderVtbl g_SiteVtbl = { Site_QueryInterface, Site_AddRef, Site_AddRef, Site_QueryService };
static IServiceProvider g_Site = { (IServiceProviderVtbl *)&g_SiteVtbl };

static void Restrict(IUnknown *Object, DWORD Options, BOOL WithSite)
{
    IObjectWithSite *Site;
    IObjectSafety *Safety;
    HRESULT hr;

    hr = IUnknown_QueryInterface(Object, &IID_IObjectSafety, (void **)&Safety);
    ok(hr == S_OK, "no IObjectSafety, 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IObjectSafety_SetInterfaceSafetyOptions(Safety, &IID_IDispatch, Options, Options);
        ok(hr == S_OK, "SetInterfaceSafetyOptions(%lu) returned 0x%lx\n", Options, hr);
        IObjectSafety_Release(Safety);
    }
    if (!WithSite)
        return;
    hr = IUnknown_QueryInterface(Object, &IID_IObjectWithSite, (void **)&Site);
    ok(hr == S_OK, "no IObjectWithSite, 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IObjectWithSite_SetSite(Site, (IUnknown *)&g_Site);
        ok(hr == S_OK, "SetSite returned 0x%lx\n", hr);
        IObjectWithSite_Release(Site);
    }
}

static IXMLDOMDocument2 *CreateDocument(REFCLSID Clsid, DWORD Options, BOOL WithSite)
{
    IXMLDOMDocument2 *Doc = NULL;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return NULL;
    IXMLDOMDocument2_put_async(Doc, VARIANT_FALSE);
    if (Options || WithSite)
        Restrict((IUnknown *)Doc, Options, WithSite);
    return Doc;
}

/* A name of the test: P is the page's server, O the same server with another name, F a file */
static void MakeUrl(WCHAR *Url, PCWSTR Name)
{
    if (Name[0] == 'P')
        wsprintfW(Url, L"http://127.0.0.1:%u%s", g_Port, Name + 1);
    else if (Name[0] == 'O')
        wsprintfW(Url, L"http://localhost:%u%s", g_Port, Name + 1);
    else if (Name[0] == 'F')
        wcscpy(Url, Name[1] ? g_File : g_FileUrl);
    else
        wcscpy(Url, Name);
}

static HRESULT Load(IXMLDOMDocument *Doc, PCWSTR Name, BOOL *Loaded)
{
    IXMLDOMElement *Root = NULL;
    VARIANT_BOOL Success = 5;
    WCHAR Url[MAX_PATH + 20];
    VARIANT Source;
    HRESULT hr;

    MakeUrl(Url, Name);
    V_VT(&Source) = VT_BSTR;
    V_BSTR(&Source) = SysAllocString(Url);
    hr = IXMLDOMDocument_load(Doc, Source, &Success);
    VariantClear(&Source);

    *Loaded = IXMLDOMDocument_get_documentElement(Doc, &Root) == S_OK && Root;
    if (Root)
        IXMLDOMElement_Release(Root);
    ok(Success == (*Loaded ? VARIANT_TRUE : VARIANT_FALSE), "%S: result %d, loaded %d\n", Name, Success, *Loaded);
    return hr;
}

#define ExpectLoad(Doc, What, Name, Allowed) ExpectLoad_(__LINE__, (IXMLDOMDocument *)(Doc), What, Name, Allowed)
static void ExpectLoad_(int Line, IXMLDOMDocument *Doc, const char *What, PCWSTR Name, BOOL Allowed)
{
    IXMLDOMParseError *Error;
    BOOL Loaded;
    LONG Code = -1;
    HRESULT hr;

    hr = Load(Doc, Name, &Loaded);
    ok_(__FILE__, Line)(Loaded == Allowed, "%s: %S is %sloaded\n", What, Name, Loaded ? "" : "not ");
    ok_(__FILE__, Line)(hr == (Allowed ? S_OK : E_ACCESSDENIED), "%s: %S returned 0x%lx\n", What, Name, hr);

    hr = IXMLDOMDocument_get_parseError(Doc, &Error);
    ok(hr == S_OK, "get_parseError returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        IXMLDOMParseError_get_errorCode(Error, &Code);
        ok_(__FILE__, Line)(Code == (Allowed ? S_OK : E_ACCESSDENIED), "%s: %S, error code 0x%lx\n", What, Name, Code);
        IXMLDOMParseError_Release(Error);
    }
}

static void TestLoad(REFCLSID Clsid, const char *Class)
{
    static const struct
    {
        PCWSTR Name;
        BOOL Page;       /* a page with a known address */
    } Tests[] =
    {
        { L"P/data.xml", TRUE },
        { L"data.xml", TRUE },
        { L"/data.xml", TRUE },
        { L"P/dir/same", TRUE },
        { L"P/dir/relative", TRUE },
        { L"O/data.xml", FALSE },
        { L"P/dir/other", FALSE },
        { L"P/dir/twice", FALSE },
        { L"F", FALSE },
        { L"FN", FALSE },
    };
    static const DWORD Options[] = { CALLER, DATA, CALLER | MANAGER, CALLER | DATA | MANAGER };
    IXMLDOMDocument2 *Doc;
    char What[100];
    BOOL Loaded;
    HRESULT hr;
    UINT i, j;

    for (j = 0; j < RTL_NUMBER_OF(Options); j++)
    {
        sprintf(What, "%s, options %lu, page", Class, Options[j]);
        /* The same document for all: what is refused leaves the restriction in place */
        if ((Doc = CreateDocument(Clsid, Options[j], TRUE)))
        {
            for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
            {
                g_OtherHost = 0;
                ExpectLoad(Doc, What, Tests[i].Name, Tests[i].Page);
                ok(!g_OtherHost, "%s: %S asked the other host\n", What, Tests[i].Name);
            }

            ExpectLoad(Doc, What, L"P/dir/file", FALSE);
            hr = Load((IXMLDOMDocument *)Doc, L"P/dir/loop", &Loaded);
            ok(!Loaded && hr != S_OK, "%s: redirected without an end, returned 0x%lx\n", What, hr);
            IXMLDOMDocument2_Release(Doc);
        }

        sprintf(What, "%s, options %lu, no page", Class, Options[j]);
        if ((Doc = CreateDocument(Clsid, Options[j], FALSE)))
        {
            ExpectLoad(Doc, What, L"P/data.xml", FALSE);
            ExpectLoad(Doc, What, L"O/data.xml", FALSE);
            ExpectLoad(Doc, What, L"F", FALSE);
            IXMLDOMDocument2_Release(Doc);
        }
    }

    /* Nobody restricted it, with a page or without */
    for (j = 0; j < 2; j++)
    {
        sprintf(What, "%s, no options, %s page", Class, j ? "a" : "no");
        if (!(Doc = CreateDocument(Clsid, 0, FALSE)))
            continue;
        if (j)
            Restrict((IUnknown *)Doc, 0, TRUE);
        for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
        {
            if (Tests[i].Name[0] != 'P' && Tests[i].Name[0] != 'O' && Tests[i].Name[0] != 'F')
                continue;
            /* No redirection goes to a file */
            if (!wcscmp(Tests[i].Name, L"P/dir/file"))
            {
                hr = Load((IXMLDOMDocument *)Doc, Tests[i].Name, &Loaded);
                ok(hr == S_FALSE && !Loaded, "%s: returned 0x%lx\n", What, hr);
                continue;
            }
            ExpectLoad(Doc, What, Tests[i].Name, TRUE);
        }
        IXMLDOMDocument2_Release(Doc);
    }
}

/* A page with a scheme that only its program knows. Nobody has registered it here, so what is allowed fails later */
static void TestOwnScheme(REFCLSID Clsid, const char *Class)
{
    static const struct
    {
        PCWSTR Page, Name;
        BOOL Allowed;
    } Tests[] =
    {
        { L"x-pagetest://one/page.html", L"x-pagetest://one/data.xml", TRUE },
        { L"x-pagetest://one/page.html", L"X-PAGETEST://ONE/data.xml", TRUE },
        { L"x-pagetest://one/page.html", L"x-pagetest://two/data.xml", FALSE },
        { L"x-pagetest://one/page.html", L"x-pageother://one/data.xml", FALSE },
        { L"x-pagetest://one/page.html", L"x-pagetest:data.xml", FALSE },
        { L"x-pagetest:page.html", L"x-pagetest:data.xml", FALSE },
        { L"x-pagetest:page.html", L"x-pagetest://one/data.xml", FALSE },
        { L"x-pagetest://one/page.html", L"P/data.xml", FALSE },
        { L"x-pagetest://one/page.html", L"F", FALSE },
    };
    WCHAR PageUrl[RTL_NUMBER_OF(g_PageUrl)];
    IXMLDOMParseError *Error;
    IXMLDOMDocument2 *Doc;
    BOOL Loaded;
    LONG Code;
    HRESULT hr;
    UINT i;

    wcscpy(PageUrl, g_PageUrl);
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        wcscpy(g_PageUrl, Tests[i].Page);
        if (!(Doc = CreateDocument(Clsid, CALLER | DATA, TRUE)))
            break;
        hr = Load((IXMLDOMDocument *)Doc, Tests[i].Name, &Loaded);
        ok(!Loaded && FAILED(hr) == !Tests[i].Allowed, "%s, %u: loaded %d, returned 0x%lx\n", Class, i, Loaded, hr);
        Code = 0;
        if (IXMLDOMDocument2_get_parseError(Doc, &Error) == S_OK)
        {
            IXMLDOMParseError_get_errorCode(Error, &Code);
            IXMLDOMParseError_Release(Error);
        }
        ok(Code && (Code != E_ACCESSDENIED) == Tests[i].Allowed, "%s, %u: error code 0x%lx\n", Class, i, Code);
        IXMLDOMDocument2_Release(Doc);
    }
    wcscpy(g_PageUrl, PageUrl);
}

static void LoadText(IXMLDOMDocument2 *Doc, PCWSTR Text)
{
    BSTR Str = SysAllocString(Text);
    VARIANT_BOOL Success;
    HRESULT hr;

    hr = IXMLDOMDocument2_loadXML(Doc, Str, &Success);
    ok(hr == S_OK, "loadXML returned 0x%lx for %S\n", hr, Text);
    SysFreeString(Str);
}

/* Every way to a document from a document gives one that is as restricted */
static void TestOtherObjects(REFCLSID Clsid, const char *Class)
{
    IXMLDOMDocument *Owner = NULL, *Clone = NULL;
    IXMLDOMElement *Root = NULL;
    IXMLDOMDocument2 *Doc;
    IXMLDOMNode *Node = NULL;
    char What[100];

    if (!(Doc = CreateDocument(Clsid, CALLER | MANAGER, TRUE)))
        return;
    LoadText(Doc, L"<r/>");

    IXMLDOMDocument2_get_documentElement(Doc, &Root);
    if (Root)
    {
        IXMLDOMElement_get_ownerDocument(Root, &Owner);
        IXMLDOMElement_Release(Root);
    }
    ok(Owner != NULL, "%s: no owner document\n", Class);
    if (Owner)
    {
        sprintf(What, "%s, owner document", Class);
        ExpectLoad(Owner, What, L"F", FALSE);
        ExpectLoad(Owner, What, L"O/data.xml", FALSE);
        ExpectLoad(Owner, What, L"P/data.xml", TRUE);
        IXMLDOMDocument_Release(Owner);
    }

    IXMLDOMDocument2_cloneNode(Doc, VARIANT_TRUE, &Node);
    if (Node)
    {
        IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument, (void **)&Clone);
        IXMLDOMNode_Release(Node);
    }
    ok(Clone != NULL, "%s: no clone\n", Class);
    if (Clone)
    {
        sprintf(What, "%s, clone", Class);
        ExpectLoad(Clone, What, L"F", FALSE);
        ExpectLoad(Clone, What, L"O/data.xml", FALSE);
        ExpectLoad(Clone, What, L"P/data.xml", TRUE);
        IXMLDOMDocument_Release(Clone);
    }
    IXMLDOMDocument2_Release(Doc);
}

static void TestSave(REFCLSID Clsid, const char *Class)
{
    static const DWORD Options[] = { 0, CALLER, DATA, CALLER | MANAGER };
    WCHAR Path[MAX_PATH];
    IXMLDOMDocument2 *Doc;
    VARIANT Target;
    BSTR Name;
    HRESULT hr;
    BOOL Written;
    UINT i;

    GetTempPathW(MAX_PATH - 20, Path);
    wcscat(Path, L"loadorigin-save.xml");
    for (i = 0; i < RTL_NUMBER_OF(Options); i++)
    {
        if (!(Doc = CreateDocument(Clsid, Options[i], TRUE)))
            continue;
        LoadText(Doc, L"<r/>");
        DeleteFileW(Path);
        Name = SysAllocString(Path);
        V_VT(&Target) = (i & 1) ? VT_BSTR | VT_BYREF : VT_BSTR;
        if (i & 1)
            V_BSTRREF(&Target) = &Name;
        else
            V_BSTR(&Target) = Name;
        hr = IXMLDOMDocument2_save(Doc, Target);
        Written = GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
        ok(hr == (Options[i] ? E_ACCESSDENIED : S_OK), "%s, options %lu: save returned 0x%lx\n", Class, Options[i], hr);
        ok(Written == !Options[i], "%s, options %lu: the file is %swritten\n", Class, Options[i], Written ? "" : "not ");
        SysFreeString(Name);
        IXMLDOMDocument2_Release(Doc);
    }
    DeleteFileW(Path);
}

static void TestRequest(void)
{
    static const struct
    {
        DWORD Options;
        BOOL Page;
        PCWSTR Name;
        HRESULT Open, Send;
    } Tests[] =
    {
        { CALLER | MANAGER, TRUE, L"P/data.xml", S_OK, S_OK },
        { CALLER | MANAGER, TRUE, L"/data.xml", S_OK, S_OK },
        { CALLER | MANAGER, TRUE, L"P/dir/same", S_OK, S_OK },
        { CALLER | MANAGER, TRUE, L"O/data.xml", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"F", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"P/dir/other", S_OK, E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"P/dir/twice", S_OK, E_ACCESSDENIED },
        { CALLER | MANAGER, FALSE, L"P/data.xml", E_ACCESSDENIED },
        { DATA, TRUE, L"P/data.xml", S_OK, S_OK },
        { DATA, TRUE, L"O/data.xml", E_ACCESSDENIED },
        { DATA, TRUE, L"P/dir/other", S_OK, E_ACCESSDENIED },
        { 0, FALSE, L"O/data.xml", S_OK, S_OK },
        { 0, FALSE, L"P/dir/other", S_OK, S_OK },
        { 0, TRUE, L"O/data.xml", S_OK, S_OK },
    };
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    IDispatch *Answer;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str, Text;
    HRESULT hr;
    UINT i;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_BOOL(&Async) = VARIANT_FALSE;
    Method = SysAllocString(L"GET");
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        Restrict((IUnknown *)Request, Tests[i].Options, Tests[i].Page);
        MakeUrl(Url, Tests[i].Name);
        Str = SysAllocString(Url);
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == Tests[i].Open, "%u, %S: open returned 0x%lx\n", i, Tests[i].Name, hr);
        SysFreeString(Str);
        if (hr == S_OK)
        {
            g_OtherHost = 0;
            hr = IXMLHTTPRequest_send(Request, Empty);
            ok(hr == Tests[i].Send, "%u, %S: send returned 0x%lx\n", i, Tests[i].Name, hr);
            ok(!g_OtherHost || Tests[i].Send == S_OK, "%u, %S: asked the other host\n", i, Tests[i].Name);
            Text = NULL;
            hr = IXMLHTTPRequest_get_responseText(Request, &Text);
            if (Tests[i].Send == S_OK)
                ok(hr == S_OK && Text && !wcscmp(Text, L"<d/>"), "%u, %S: text 0x%lx %S\n", i, Tests[i].Name, hr, Text);
            else
                ok(FAILED(hr) || !SysStringLen(Text), "%u, %S: text 0x%lx %S\n", i, Tests[i].Name, hr, Text);
            SysFreeString(Text);

            /* The document of the answer belongs to the same page */
            Answer = NULL;
            if (Tests[i].Send == S_OK && Tests[i].Options
                && IXMLHTTPRequest_get_responseXML(Request, &Answer) == S_OK && Answer)
            {
                IXMLDOMDocument *Doc = NULL;

                IDispatch_QueryInterface(Answer, &IID_IXMLDOMDocument, (void **)&Doc);
                if (Doc)
                {
                    ExpectLoad(Doc, "document of the answer", L"F", FALSE);
                    ExpectLoad(Doc, "document of the answer", L"O/data.xml", FALSE);
                    ExpectLoad(Doc, "document of the answer", L"P/data.xml", TRUE);
                    IXMLDOMDocument_Release(Doc);
                }
                IDispatch_Release(Answer);
            }
        }
        IXMLHTTPRequest_Release(Request);
    }
    SysFreeString(Method);
}

/* The request after a redirection, without a page and with one */
static void TestRedirectedRequest(void)
{
    static const struct
    {
        PCWSTR Method, Name, Text;
        PCWSTR Free; /* without a page if it is not the same, empty: no answer */
    } Tests[] =
    {
        { L"POST", L"P/dir/echo", L"<d>POST, size 5, type header referer</d>" },
        { L"POST", L"P/dir/to-echo", L"<d>GET, size 0, header referer</d>" },
        { L"POST", L"P/dir/keep", L"<d>POST, size 0, header referer</d>", L"<d>POST, size 5, type header referer</d>" },
        { L"PUT", L"P/dir/to-echo", L"<d>GET, size 0, header referer</d>", L"" },
        { L"PUT", L"P/dir/keep", L"<d>PUT, size 0, header referer</d>", L"" },
        { L"DELETE", L"P/dir/to-echo", L"<d>GET, size 0, header referer</d>", L"<d>DELETE, size 0, header referer</d>" },
        { L"DELETE", L"P/dir/keep", L"<d>DELETE, size 0, header referer</d>" },
        { L"GET", L"P/dir/to-echo", L"<d>GET, size 0, header referer</d>" },
        { L"GET", L"P/dir/other", NULL },
        { L"POST", L"P/dir/other", NULL },
        { L"GET", L"P/dir/loop", NULL },
    };
    PCWSTR Expected;
    BSTR Method, Str, Text, Header, Value, Type, TypeValue;
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty, Body;
    WCHAR Url[MAX_PATH + 20];
    DWORD Start;
    LONG State, Status;
    HRESULT hr;
    UINT i, j;
    MSG Msg;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_VT(&Body) = VT_BSTR;
    V_BSTR(&Body) = SysAllocString(L"<b/>\n");
    Header = SysAllocString(L"X-Test");
    Value = SysAllocString(L"one");
    Type = SysAllocString(L"Content-Type");
    TypeValue = SysAllocString(L"text/xml");
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        /* 0 and 2 without a restriction, 2 and 3 asynchronous */
        for (j = 0; j < 4; j++)
        {
            /* These do not end or are allowed without a restriction */
            if (!Tests[i].Text && !(j & 1))
                continue;
            Expected = !(j & 1) && Tests[i].Free ? Tests[i].Free : Tests[i].Text;
            hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
            ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
            if (hr != S_OK)
                break;
            Restrict((IUnknown *)Request, (j & 1) ? CALLER | MANAGER : 0, TRUE);
            MakeUrl(Url, Tests[i].Name);
            Str = SysAllocString(Url);
            Method = SysAllocString(Tests[i].Method);
            V_BOOL(&Async) = (j & 2) ? VARIANT_TRUE : VARIANT_FALSE;
            hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
            ok(hr == S_OK, "%u, %u: open returned 0x%lx\n", i, j, hr);
            SysFreeString(Method);
            SysFreeString(Str);
            IXMLHTTPRequest_setRequestHeader(Request, Header, Value);
            if (Tests[i].Method[0] == 'P')
                IXMLHTTPRequest_setRequestHeader(Request, Type, TypeValue);

            g_OtherHost = 0;
            hr = IXMLHTTPRequest_send(Request, Tests[i].Method[0] == 'P' ? Body : Empty);
            /* The caller of an asynchronous request hears of a refusal by the state */
            if ((Expected && Expected[0]) || (j & 2))
                ok(SUCCEEDED(hr), "%u, %u: send returned 0x%lx\n", i, j, hr);
            else
                ok(FAILED(hr), "%u, %u: send returned 0x%lx\n", i, j, hr);

            State = 0;
            Start = GetTickCount();
            while ((j & 2) && GetTickCount() - Start < (Expected && !Expected[0] ? 500 : 5000))
            {
                while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                    DispatchMessageW(&Msg);
                if (IXMLHTTPRequest_get_readyState(Request, &State) == S_OK && State == 4)
                    break;
                MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
            }
            if (Expected && !Expected[0])
            {
                hr = IXMLHTTPRequest_get_status(Request, &Status);
                ok(FAILED(hr), "%u, %u: status 0x%lx\n", i, j, hr);
                IXMLHTTPRequest_Release(Request);
                continue;
            }
            hr = IXMLHTTPRequest_get_readyState(Request, &State);
            ok(hr == S_OK && State == 4, "%u, %u: state 0x%lx %ld\n", i, j, hr, State);

            Text = NULL;
            Status = -1;
            hr = IXMLHTTPRequest_get_responseText(Request, &Text);
            if (Expected)
            {
                ok(hr == S_OK && Text && !wcscmp(Text, Expected), "%u, %u: text 0x%lx %S\n", i, j, hr, Text);
                hr = IXMLHTTPRequest_get_status(Request, &Status);
                ok(hr == S_OK && Status == 200, "%u, %u: status 0x%lx %ld\n", i, j, hr, Status);
            }
            else
            {
                ok(hr == S_OK && !SysStringLen(Text), "%u, %u: text 0x%lx %S\n", i, j, hr, Text);
                hr = IXMLHTTPRequest_get_status(Request, &Status);
                ok(hr == S_OK && Status == 0, "%u, %u: status 0x%lx %ld\n", i, j, hr, Status);
                ok(!g_OtherHost, "%u, %u: asked the other host\n", i, j);
            }
            SysFreeString(Text);
            IXMLHTTPRequest_Release(Request);
        }
    }
    SysFreeString(Header);
    SysFreeString(Value);
    SysFreeString(Type);
    SysFreeString(TypeValue);
    VariantClear(&Body);
}

/* Without a restriction a request is repeated at another server too, but what is for the first server stays there */
static void TestRedirectedSecrets(void)
{
    static const struct
    {
        PCWSTR Method, Name, Text;
        BOOL Login;
    } Tests[] =
    {
        { L"PUT", L"P/dir/secret", L"<d>PUT data type authorization cookie header</d>" },
        { L"POST", L"P/dir/keep-secret", L"<d>POST data type cookie header</d>" },
        { L"DELETE", L"P/dir/keep-secret", L"<d>DELETE cookie header</d>" },
        { L"POST", L"P/dir/keep-secret-other", L"<d>POST header</d>" },
        { L"DELETE", L"P/dir/keep-secret-other", L"<d>DELETE header</d>" },
        { L"DELETE", L"P/dir/to-secret-other", L"<d>GET header</d>" },
        /* The login of open() is still for the same server */
        { L"POST", L"P/dir/keep-locked", L"<d>POST data type authorization cookie header</d>", TRUE },
    };
    static const PCWSTR Headers[][2] = { { L"X-Test", L"one" }, { L"Cookie", L"own=1" }, { L"Content-Type", L"text/xml" }, { L"Authorization", L"Test dGVzdA==" } };
    BSTR Method, Str, Value, Text;
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty, Body, User, Password;
    WCHAR Url[MAX_PATH + 20];
    DWORD Start;
    LONG State;
    HRESULT hr;
    UINT i, j, k;
    MSG Msg;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_VT(&Body) = VT_BSTR;
    V_BSTR(&Body) = SysAllocString(L"12345");
    V_VT(&User) = V_VT(&Password) = VT_BSTR;
    V_BSTR(&User) = SysAllocString(L"someone");
    V_BSTR(&Password) = SysAllocString(L"something");
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        for (j = 0; j < 2; j++)
        {
            hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
            ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
            if (hr != S_OK)
                break;
            MakeUrl(Url, Tests[i].Name);
            Str = SysAllocString(Url);
            Method = SysAllocString(Tests[i].Method);
            V_BOOL(&Async) = j ? VARIANT_TRUE : VARIANT_FALSE;
            hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Tests[i].Login ? User : Empty, Tests[i].Login ? Password : Empty);
            ok(hr == S_OK, "%u, %u: open returned 0x%lx\n", i, j, hr);
            SysFreeString(Method);
            SysFreeString(Str);
            /* The login makes its own Authorization */
            for (k = 0; k < RTL_NUMBER_OF(Headers) - (Tests[i].Login ? 1 : 0); k++)
            {
                if (Tests[i].Method[0] != 'P' && !wcscmp(Headers[k][0], L"Content-Type"))
                    continue;
                Str = SysAllocString(Headers[k][0]);
                Value = SysAllocString(Headers[k][1]);
                hr = IXMLHTTPRequest_setRequestHeader(Request, Str, Value);
                ok(hr == S_OK, "%u, %u: setRequestHeader %u returned 0x%lx\n", i, j, k, hr);
                SysFreeString(Str);
                SysFreeString(Value);
            }

            hr = IXMLHTTPRequest_send(Request, Tests[i].Method[0] == 'P' ? Body : Empty);
            ok(SUCCEEDED(hr), "%u, %u: send returned 0x%lx\n", i, j, hr);
            State = 0;
            Start = GetTickCount();
            while (j && GetTickCount() - Start < 5000)
            {
                while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                    DispatchMessageW(&Msg);
                if (IXMLHTTPRequest_get_readyState(Request, &State) == S_OK && State == 4)
                    break;
                MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
            }

            Text = NULL;
            hr = IXMLHTTPRequest_get_responseText(Request, &Text);
            ok(hr == S_OK && Text && !wcscmp(Text, Tests[i].Text), "%u, %u: text 0x%lx %S\n", i, j, hr, Text);
            SysFreeString(Text);
            IXMLHTTPRequest_Release(Request);
        }
    }
    VariantClear(&Body);
    VariantClear(&User);
    VariantClear(&Password);
}

/* A request without a restriction is repeated with http and https only. Nothing else is opened, and nobody is asked again. */
static void TestRedirectedElsewhere(void)
{
    static const PCWSTR Methods[] = { L"DELETE", L"POST", L"PUT" };
    static const struct
    {
        const char *Location; /* %s: the address of the file, %u: the port */
        HRESULT Send;
        LONG Status;
        LONG Requests;
    } Tests[] =
    {
        /* Not followed by wininet: the redirection is the answer */
        { "%s", S_OK, 307, 1 },
        { "file://127.0.0.1/share/data.xml", S_OK, 307, 1 },
        { "ftp://127.0.0.1/data.xml", S_OK, 307, 1 },
        { "res://msxml3.dll/data.xml", S_OK, 307, 1 },
        { "c:\\data.xml", S_OK, 307, 1 },
        { "nothing:data.xml", S_OK, 307, 1 },
        /* The tab is not in the address that wininet makes of it */
        { "file://[::1]\t/share/data.xml", INET_E_SECURITY_PROBLEM, 0, 1 },
        { "res://[::1]\t/data.xml", S_OK, 307, 1 },
        { "ht://127.0.0.1:%u/dir/secret", INET_E_SECURITY_PROBLEM, 0, 1 },
        { "://127.0.0.1:%u/dir/secret", INET_E_SECURITY_PROBLEM, 0, 1 },
        { "http:///dir/secret", INET_E_DOWNLOAD_FAILURE, 0, 1 },
        /* These are addresses of an http server */
        { "//127.0.0.1:%u/dir/secret", S_OK, 200, 2 },
        { "\\\\127.0.0.1:%u\\dir\\secret", S_OK, 200, 2 },
        { "secret", S_OK, 200, 2 },
    };
    WCHAR Url[MAX_PATH + 20], Expected[40];
    char Location[MAX_PATH + 60], File[MAX_PATH + 10];
    IXMLHTTPRequest *Request;
    BSTR Method, Str, Text;
    VARIANT Async, Empty;
    LONG Status, Answer, Requests;
    HRESULT hr, Send;
    UINT i, j;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_BOOL(&Async) = VARIANT_FALSE;
    sprintf(File, "%S", g_FileUrl);
    MakeUrl(Url, L"P/dir/elsewhere");
    for (i = 0; i < RTL_NUMBER_OF(Tests) * RTL_NUMBER_OF(Methods); i++)
    {
        j = i / RTL_NUMBER_OF(Methods);
        if (strstr(Tests[j].Location, "%s"))
            sprintf(Location, Tests[j].Location, File);
        else
            sprintf(Location, Tests[j].Location, g_Port);
        g_Location = Location;
        Send = Tests[j].Send;
        Answer = Tests[j].Status;
        Requests = Tests[j].Requests;
        /* A PUT is not repeated at all */
        if (Requests == 2 && i % RTL_NUMBER_OF(Methods) == 2)
        {
            Send = INET_E_SECURITY_PROBLEM;
            Answer = 0;
            Requests = 1;
        }
        hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        Method = SysAllocString(Methods[i % RTL_NUMBER_OF(Methods)]);
        Str = SysAllocString(Url);
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%S to %s: open returned 0x%lx\n", Method, Location, hr);
        SysFreeString(Str);

        g_Requests = 0;
        hr = IXMLHTTPRequest_send(Request, Empty);
        ok(hr == Send, "%S to %s: send returned 0x%lx\n", Method, Location, hr);
        ok(g_Requests == Requests, "%S to %s: %ld requests\n", Method, Location, g_Requests);
        Status = 0;
        hr = IXMLHTTPRequest_get_status(Request, &Status);
        ok((Answer ? hr == S_OK : FAILED(hr)) && Status == Answer, "%S to %s: status 0x%lx %ld\n", Method, Location, hr, Status);
        Text = NULL;
        IXMLHTTPRequest_get_responseText(Request, &Text);
        Expected[0] = 0;
        if (Requests == 2)
            wsprintfW(Expected, L"<d>%s</d>", Method);
        ok(!wcscmp(Text ? Text : L"", Expected), "%S to %s: text %S\n", Method, Location, Text);
        SysFreeString(Text);
        SysFreeString(Method);
        IXMLHTTPRequest_Release(Request);
    }
}

/* An asynchronous request can go away at any time before its answer, and nothing of it is used after that */
static void TestReleasedRequest(void)
{
    static const PCWSTR Names[] = { L"P/dir/echo", L"P/dir/to-echo", L"P/dir/loop", L"P/dir/other" };
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str;
    DWORD Start;
    HRESULT hr;
    UINT i;
    MSG Msg;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_BOOL(&Async) = VARIANT_TRUE;
    Method = SysAllocString(L"GET");
    for (i = 0; i < 40; i++)
    {
        hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        Restrict((IUnknown *)Request, CALLER | MANAGER, TRUE);
        MakeUrl(Url, Names[i % 4]);
        Str = SysAllocString(Url);
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%u: open returned 0x%lx\n", i, hr);
        SysFreeString(Str);
        hr = IXMLHTTPRequest_send(Request, Empty);
        ok(SUCCEEDED(hr), "%u: send returned 0x%lx\n", i, hr);
        for (Start = GetTickCount(); GetTickCount() - Start < i / 4 * 3; Sleep(1))
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        ok(IXMLHTTPRequest_Release(Request) == 0, "%u: still used\n", i);
    }
    for (Start = GetTickCount(); GetTickCount() - Start < 300; Sleep(5))
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    SysFreeString(Method);
}

/* A handler that lets the request go when it comes to a state */
static IXMLHTTPRequest *g_Request;
static LONG g_ReleaseState; /* -1: not now */
static LONG g_Completed;    /* how often it came to state 4 */
static LONG g_Empty;        /* ... and had no status then */

static HRESULT WINAPI Handler_QueryInterface(IDispatch *This, REFIID Iid, void **Object)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IDispatch))
    {
        *Object = This;
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Handler_AddRef(IDispatch *This)
{
    return 2;
}

static HRESULT WINAPI Handler_Invoke(IDispatch *This, DISPID Id, REFIID Iid, LCID Lcid, WORD Flags, DISPPARAMS *Params,
                                     VARIANT *Result, EXCEPINFO *Exception, UINT *Error)
{
    IXMLHTTPRequest *Request = g_Request;
    LONG State = -2, Status = 0;
    ULONG Refs;

    if (Request && IXMLHTTPRequest_get_readyState(Request, &State) == S_OK && State == 4)
    {
        g_Completed++;
        if (IXMLHTTPRequest_get_status(Request, &Status) != S_OK || !Status)
            g_Empty++;
    }
    if (Request && State == g_ReleaseState)
    {
        g_Request = NULL;
        Refs = IXMLHTTPRequest_Release(Request);
        ok(Refs == 0, "state %ld: %lu references\n", State, Refs);
    }
    return S_OK;
}

static const IDispatchVtbl g_HandlerVtbl =
{
    .QueryInterface = Handler_QueryInterface,
    .AddRef = Handler_AddRef,
    .Release = Handler_AddRef,
    .Invoke = Handler_Invoke,
};
static IDispatch g_Handler = { (IDispatchVtbl *)&g_HandlerVtbl };

/* The handler releases the request, also when the caller of send() has no reference of its own */
static void TestReleasedByHandler(void)
{
    static const struct
    {
        PCWSTR Name;
        BOOL Async;
        LONG State;
    } Tests[] =
    {
        { L"P/dir/to-echo", TRUE, 2 },
        { L"P/dir/to-echo", TRUE, 3 },
        { L"P/dir/to-echo", TRUE, 4 },
        { L"P/dir/echo", FALSE, 2 },
        { L"P/dir/echo", FALSE, 3 },
        { L"P/dir/echo", FALSE, 4 },
        { L"P/dir/to-echo", FALSE, 2 },
        { L"P/dir/to-echo", FALSE, 3 },
        { L"P/dir/to-echo", FALSE, 4 },
        /* Refused for a page */
        { L"P/dir/other", TRUE, 4 },
        { L"P/dir/other", FALSE, 4 },
    };
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str;
    DWORD Start;
    HRESULT hr;
    UINT i, j;
    MSG Msg;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    Method = SysAllocString(L"GET");
    for (i = 0; i < RTL_NUMBER_OF(Tests) * 2; i++)
    {
        /* First without a restriction, then for a page */
        j = i % RTL_NUMBER_OF(Tests);
        hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        Restrict((IUnknown *)Request, i == j ? 0 : CALLER | MANAGER, TRUE);
        MakeUrl(Url, Tests[j].Name);
        Str = SysAllocString(Url);
        V_BOOL(&Async) = Tests[j].Async ? VARIANT_TRUE : VARIANT_FALSE;
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%u: open returned 0x%lx\n", i, hr);
        SysFreeString(Str);
        hr = IXMLHTTPRequest_put_onreadystatechange(Request, &g_Handler);
        ok(hr == S_OK, "%u: put_onreadystatechange returned 0x%lx\n", i, hr);

        g_OtherHost = 0;
        g_Request = Request;
        g_ReleaseState = Tests[j].State;
        IXMLHTTPRequest_send(Request, Empty);
        for (Start = GetTickCount(); g_Request && GetTickCount() - Start < 1000; Sleep(1))
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        ok(!g_Request, "%u: %S did not come to state %ld\n", i, Tests[j].Name, Tests[j].State);

        /* What still comes finds no request */
        for (Start = GetTickCount(); GetTickCount() - Start < 50; Sleep(5))
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        ok(!g_OtherHost || i == j, "%u: asked the other host\n", i);
        if (g_Request)
        {
            g_Request = NULL;
            IXMLHTTPRequest_Release(Request);
        }
    }
    SysFreeString(Method);
}

/* A handler that writes down the states, and calls abort() or releases the request in one of them */
static char g_Heard[64];
static LONG g_AbortState;

static HRESULT WINAPI Listener_Invoke(IDispatch *This, DISPID Id, REFIID Iid, LCID Lcid, WORD Flags, DISPPARAMS *Params,
                                      VARIANT *Result, EXCEPINFO *Exception, UINT *Error)
{
    IXMLHTTPRequest *Request = g_Request;
    LONG State = -1;
    BSTR Text = NULL;
    HRESULT hr;
    size_t Length = strlen(g_Heard);

    if (!Request || IXMLHTTPRequest_get_readyState(Request, &State) != S_OK)
        return S_OK;
    if (Length < sizeof(g_Heard) - 1)
        g_Heard[Length] = (char)('0' + State);
    if (State == 4)
    {
        /* Whatever it says for a request that was given up, it can be asked */
        IXMLHTTPRequest_get_responseText(Request, &Text);
        SysFreeString(Text);
    }
    if (State == g_AbortState)
    {
        g_AbortState = -1;
        hr = IXMLHTTPRequest_abort(Request);
        ok(hr == S_OK, "abort in state %ld returned 0x%lx\n", State, hr);
        ok(strlen(g_Heard) == Length + 1, "heard %s in abort\n", g_Heard);
        IXMLHTTPRequest_get_readyState(Request, &State);
        ok(State == 0, "state %ld after abort\n", State);
    }
    if (State == g_ReleaseState)
    {
        g_Request = NULL;
        IXMLHTTPRequest_Release(Request);
    }
    return S_OK;
}

static const IDispatchVtbl g_ListenerVtbl =
{
    .QueryInterface = Handler_QueryInterface,
    .AddRef = Handler_AddRef,
    .Release = Handler_AddRef,
    .Invoke = Listener_Invoke,
};
static IDispatch g_Listener = { (IDispatchVtbl *)&g_ListenerVtbl };

static void PumpFor(DWORD Time)
{
    DWORD Start;
    MSG Msg;

    for (Start = GetTickCount(); GetTickCount() - Start < Time; Sleep(1))
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
}

/* Until the request comes to a state, or for a while if it should not, and until the server has answered all it was asked */
static void PumpUntilAnswered(IXMLHTTPRequest *Request, LONG Expected)
{
    DWORD Start = GetTickCount();
    LONG State;

    while (Expected == 4 && GetTickCount() - Start < 5000
           && IXMLHTTPRequest_get_readyState(Request, &State) == S_OK && State != 4)
        PumpFor(5);
    PumpFor(30);
    while (g_Waiting && GetTickCount() - Start < 5000)
        PumpFor(5);
    /* An answer that nobody should hear has come by then */
    PumpFor(50);
}

/* abort() and open() give up what was sent, nothing of it comes to the object any more */
static void TestRequestGivenUp(REFCLSID Clsid, BOOL Version6)
{
    static const struct
    {
        /* o: open, the answer takes a while; f, F: open, answered at once, F synchronous; s: send; S: send that fails; a: abort; w: wait */
        PCSTR Calls;
        LONG AbortState;     /* the handler calls abort() then */
        PCSTR Heard, Heard6; /* the states that the handler hears in the last abort() and in the last open() */
        LONG State;          /* at the end */
        PCWSTR Text;
    } Tests[] =
    {
        { "oa", -1, "/1", "/1", 0 },
        { "osa", -1, "4/1", "/1", 0 },
        { "fswa", -1, "/1", "/1", 0 },
        { "osaS", -1, "4/1", "/1", 0 },
        { "oaS", -1, "/1", "/1", 0 },
        { "osf", -1, "/41", "/41", 1 },
        { "osfs", -1, "/41", "/41", 4, L"<d/>" },
        { "osFs", -1, "/41", "/41", 4, L"<d/>" },
        { "osafs", -1, "4/1", "/1", 4, L"<d/>" },
        { "osaFs", -1, "4/1", "/1", 4, L"<d/>" },
        { "osS", -1, "/1", "/1", 4, L"<d>GET, size 0,</d>" },
        { "oS", 1, "/1", "/1", 0 },
        { "os", 2, "/1", "/1", 0 },
        { "os", 3, "/1", "/1", 0 },
        { "fs", 2, "/1", "/1", 0 },
        { "fs", 3, "/1", "/1", 0 },
        { "Fs", 2, "/1", "/1", 0 },
        { "Fs", 3, "/1", "/1", 0 },
    };
    CHAR InAbort[8], InOpen[8], Heard[20];
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str, Text;
    LONG State;
    HRESULT hr;
    PCSTR Call;
    UINT i;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    Method = SysAllocString(L"GET");
    g_ReleaseState = -1;
    g_Delay = 50;
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        hr = IXMLHTTPRequest_put_onreadystatechange(Request, &g_Listener);
        ok(hr == S_OK, "%u: put_onreadystatechange returned 0x%lx\n", i, hr);
        g_Request = Request;
        g_AbortState = Tests[i].AbortState;
        InAbort[0] = InOpen[0] = 0;
        for (Call = Tests[i].Calls; *Call; Call++)
        {
            ZeroMemory(g_Heard, sizeof(g_Heard));
            switch (*Call)
            {
                case 'o':
                case 'f':
                case 'F':
                    MakeUrl(Url, *Call == 'o' ? L"P/dir/to-echo" : L"P/data.xml");
                    Str = SysAllocString(Url);
                    V_BOOL(&Async) = *Call == 'F' ? VARIANT_FALSE : VARIANT_TRUE;
                    hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
                    ok(hr == S_OK, "%d, %u: open returned 0x%lx\n", Version6, i, hr);
                    SysFreeString(Str);
                    lstrcpynA(InOpen, g_Heard, sizeof(InOpen));
                    break;
                case 's':
                    hr = IXMLHTTPRequest_send(Request, Empty);
                    ok(SUCCEEDED(hr), "%d, %u: send returned 0x%lx\n", Version6, i, hr);
                    break;
                case 'S':
                    hr = IXMLHTTPRequest_send(Request, Empty);
                    ok(FAILED(hr), "%d, %u: send returned 0x%lx\n", Version6, i, hr);
                    break;
                case 'a':
                    hr = IXMLHTTPRequest_abort(Request);
                    ok(hr == S_OK, "%d, %u: abort returned 0x%lx\n", Version6, i, hr);
                    lstrcpynA(InAbort, g_Heard, sizeof(InAbort));
                    break;
                case 'w':
                    PumpUntilAnswered(Request, 4);
                    break;
            }
        }
        sprintf(Heard, "%s/%s", InAbort, InOpen);
        ok(!strcmp(Heard, Version6 ? Tests[i].Heard6 : Tests[i].Heard), "%d, %u: heard %s\n", Version6, i, Heard);

        /* What was given up has its answer after this */
        ZeroMemory(g_Heard, sizeof(g_Heard));
        PumpUntilAnswered(Request, Tests[i].State);
        if (Tests[i].State != 4 && Tests[i].AbortState == -1)
            ok(!g_Heard[0], "%d, %u: heard %s later\n", Version6, i, g_Heard);
        ok(g_AbortState == -1, "%d, %u: state %ld did not come\n", Version6, i, g_AbortState);
        State = -1;
        IXMLHTTPRequest_get_readyState(Request, &State);
        ok(State == Tests[i].State, "%d, %u: state %ld\n", Version6, i, State);
        Text = NULL;
        hr = IXMLHTTPRequest_get_responseText(Request, &Text);
        if (Tests[i].Text)
            ok(hr == S_OK && Text && !wcscmp(Text, Tests[i].Text), "%d, %u: text 0x%lx %S\n", Version6, i, hr, Text ? Text : L"(null)");
        else
            ok(FAILED(hr), "%d, %u: text 0x%lx\n", Version6, i, hr);
        SysFreeString(Text);
        g_Request = NULL;
        ok(IXMLHTTPRequest_Release(Request) == 0, "%d, %u: still used\n", Version6, i);
    }

    /* The handler releases the request inside abort() and open() */
    for (i = 0; i < 2; i++)
    {
        hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        g_ReleaseState = -1;
        g_AbortState = -1;
        g_Request = Request;
        IXMLHTTPRequest_put_onreadystatechange(Request, &g_Listener);
        MakeUrl(Url, L"P/dir/to-echo");
        Str = SysAllocString(Url);
        V_BOOL(&Async) = VARIANT_TRUE;
        IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        IXMLHTTPRequest_send(Request, Empty);
        g_ReleaseState = 4;
        hr = i ? IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty) : IXMLHTTPRequest_abort(Request);
        ok(hr == S_OK, "%d, released %u: returned 0x%lx\n", Version6, i, hr);
        SysFreeString(Str);
        ok(!g_Request || (Version6 && !i), "%d, released %u: state 4 did not come\n", Version6, i);
        if (g_Request)
        {
            g_Request = NULL;
            IXMLHTTPRequest_Release(Request);
        }
        PumpFor(100);
    }
    g_ReleaseState = -1;
    g_Delay = 0;
    SysFreeString(Method);
}

/* A handler that opens the request again as soon as it hears that it is opened */
static BOOL g_AbortFirst;
static LONG g_Inside, g_Refused;

static HRESULT WINAPI Opener_Invoke(IDispatch *This, DISPID Id, REFIID Iid, LCID Lcid, WORD Flags, DISPPARAMS *Params,
                                    VARIANT *Result, EXCEPINFO *Exception, UINT *Error)
{
    IXMLHTTPRequest *Request = g_Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str;
    LONG State = -1;
    HRESULT hr;

    /* The limit is for a system that does not refuse it */
    if (!Request || g_Inside > 3 || IXMLHTTPRequest_get_readyState(Request, &State) != S_OK || State != 1)
        return S_OK;

    g_Inside++;
    if (g_AbortFirst)
        IXMLHTTPRequest_abort(Request);
    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    V_BOOL(&Async) = VARIANT_TRUE;
    MakeUrl(Url, L"P/data.xml");
    Method = SysAllocString(L"GET");
    Str = SysAllocString(Url);
    hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
    if (hr == E_FAIL)
        g_Refused++;
    IXMLHTTPRequest_get_readyState(Request, &State);
    ok(State == 0, "state %ld after open in the handler\n", State);
    hr = IXMLHTTPRequest_send(Request, Empty);
    ok(FAILED(hr), "send in the handler returned 0x%lx\n", hr);
    SysFreeString(Method);
    SysFreeString(Str);
    return S_OK;
}

static const IDispatchVtbl g_OpenerVtbl =
{
    .QueryInterface = Handler_QueryInterface,
    .AddRef = Handler_AddRef,
    .Release = Handler_AddRef,
    .Invoke = Opener_Invoke,
};
static IDispatch g_Opener = { (IDispatchVtbl *)&g_OpenerVtbl };

static void TestOpenedByHandler(REFCLSID Clsid, BOOL Version6)
{
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str, Text;
    LONG State;
    HRESULT hr;
    UINT i;

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    MakeUrl(Url, L"P/data.xml");
    Method = SysAllocString(L"GET");
    Str = SysAllocString(Url);
    for (i = 0; i < 4; i++)
    {
        hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        g_Request = Request;
        g_AbortFirst = i & 1;
        g_Inside = g_Refused = 0;
        V_BOOL(&Async) = (i & 2) ? VARIANT_TRUE : VARIANT_FALSE;
        IXMLHTTPRequest_put_onreadystatechange(Request, &g_Opener);
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%d, %u: open returned 0x%lx\n", Version6, i, hr);
        ok(g_Inside == 1 && g_Refused == 1, "%d, %u: opened %ld times, %ld refused\n", Version6, i, g_Inside, g_Refused);
        State = -1;
        IXMLHTTPRequest_get_readyState(Request, &State);
        ok(State == 0, "%d, %u: state %ld\n", Version6, i, State);
        hr = IXMLHTTPRequest_send(Request, Empty);
        ok(FAILED(hr), "%d, %u: send returned 0x%lx\n", Version6, i, hr);

        /* The object can be used again when the handler lets it */
        g_Request = NULL;
        V_BOOL(&Async) = VARIANT_FALSE;
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%d, %u: second open returned 0x%lx\n", Version6, i, hr);
        hr = IXMLHTTPRequest_send(Request, Empty);
        ok(hr == S_OK, "%d, %u: second send returned 0x%lx\n", Version6, i, hr);
        Text = NULL;
        hr = IXMLHTTPRequest_get_responseText(Request, &Text);
        ok(hr == S_OK && Text && !wcscmp(Text, L"<d/>"), "%d, %u: text 0x%lx %S\n", Version6, i, hr, Text ? Text : L"(null)");
        SysFreeString(Text);
        ok(IXMLHTTPRequest_Release(Request) == 0, "%d, %u: still used\n", Version6, i);
    }
    SysFreeString(Method);
    SysFreeString(Str);
}

/* A request that is refused after the caller has given it up says nothing any more */
static void TestRefusedRequestGivenUp(SOCKET Listener)
{
    static const struct
    {
        BOOL Abort, Open;  /* what comes after the first send() */
        PCWSTR Name;       /* the second request: answered at once, or redirected and so after the refusal */
        BOOL Async;
    } Tests[] =
    {
        { TRUE, TRUE, L"P/data.xml", TRUE },
        { FALSE, TRUE, L"P/data.xml", TRUE },
        { TRUE, TRUE, L"P/data.xml", FALSE },
        { FALSE, TRUE, L"P/data.xml", FALSE },
        { TRUE, TRUE, L"P/dir/same", TRUE },
        { FALSE, TRUE, L"P/dir/same", TRUE },
        { TRUE, TRUE, L"P/dir/same", FALSE },
        { FALSE, TRUE, L"P/dir/same", FALSE },
        { FALSE, TRUE },
        { TRUE, FALSE },
    };
    IXMLHTTPRequest *Request;
    VARIANT Async, Empty;
    WCHAR Url[MAX_PATH + 20];
    BSTR Method, Str, Text;
    LONG State, Status;
    HANDLE Thread;
    HRESULT hr;
    UINT i;

    /* The second request must not wait for the answer of the first one. This ends with the listener */
    Thread = CreateThread(NULL, 0, Server, (void *)Listener, 0, NULL);
    ok(Thread != NULL, "no second thread for the server\n");
    if (Thread)
        CloseHandle(Thread);

    VariantInit(&Empty);
    V_VT(&Async) = VT_BOOL;
    Method = SysAllocString(L"GET");
    g_ReleaseState = -1;
    g_Delay = 50;
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        hr = CoCreateInstance(&TEST_XMLHTTP30, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLHTTPRequest, (void **)&Request);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr != S_OK)
            break;
        Restrict((IUnknown *)Request, CALLER | MANAGER, TRUE);
        hr = IXMLHTTPRequest_put_onreadystatechange(Request, &g_Handler);
        ok(hr == S_OK, "%u: put_onreadystatechange returned 0x%lx\n", i, hr);
        g_Request = Request;
        g_OtherHost = g_Completed = g_Empty = 0;

        MakeUrl(Url, L"P/dir/other");
        Str = SysAllocString(Url);
        V_BOOL(&Async) = VARIANT_TRUE;
        hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
        ok(hr == S_OK, "%u: open returned 0x%lx\n", i, hr);
        SysFreeString(Str);
        hr = IXMLHTTPRequest_send(Request, Empty);
        ok(SUCCEEDED(hr), "%u: send returned 0x%lx\n", i, hr);

        if (Tests[i].Abort)
        {
            hr = IXMLHTTPRequest_abort(Request);
            ok(hr == S_OK, "%u: abort returned 0x%lx\n", i, hr);
        }
        if (Tests[i].Open)
        {
            MakeUrl(Url, Tests[i].Name ? Tests[i].Name : L"P/data.xml");
            Str = SysAllocString(Url);
            V_BOOL(&Async) = Tests[i].Async ? VARIANT_TRUE : VARIANT_FALSE;
            hr = IXMLHTTPRequest_open(Request, Method, Str, Async, Empty, Empty);
            ok(hr == S_OK, "%u: second open returned 0x%lx\n", i, hr);
            SysFreeString(Str);
        }
        if (Tests[i].Name)
        {
            hr = IXMLHTTPRequest_send(Request, Empty);
            ok(SUCCEEDED(hr), "%u: second send returned 0x%lx\n", i, hr);
        }

        /* Both have come to their end after this */
        PumpUntilAnswered(Request, Tests[i].Name ? 4 : 0);
        g_Request = NULL;

        State = Status = -1;
        Text = NULL;
        IXMLHTTPRequest_get_readyState(Request, &State);
        /* Once without a status in the call that gives it up */
        ok(g_Completed == (Tests[i].Name ? 2 : 1), "%u: came to state 4 %ld times\n", i, g_Completed);
        ok(g_Empty == 1, "%u: came to state 4 without a status %ld times\n", i, g_Empty);
        if (Tests[i].Name)
        {
            ok(State == 4, "%u: state %ld\n", i, State);
            hr = IXMLHTTPRequest_get_status(Request, &Status);
            ok(hr == S_OK && Status == 200, "%u: status 0x%lx %ld\n", i, hr, Status);
            hr = IXMLHTTPRequest_get_responseText(Request, &Text);
            ok(hr == S_OK && Text && !wcscmp(Text, L"<d/>"), "%u: text 0x%lx %S\n", i, hr, Text);
            SysFreeString(Text);
        }
        else
            ok(State != 4, "%u: state %ld\n", i, State);
        ok(!g_OtherHost, "%u: asked the other host\n", i);
        ok(IXMLHTTPRequest_Release(Request) == 0, "%u: still used\n", i);
    }
    g_Delay = 0;
    SysFreeString(Method);
}

/* What a stylesheet of a page loads itself: xsl:import and document() */
static void TestTransform(REFCLSID Clsid, BOOL Version6)
{
    static const WCHAR Import[] = L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
        L"<xsl:import href='%s'/></xsl:stylesheet>";
    static const WCHAR Function[] = L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
        L"<xsl:template match='/'><out><xsl:copy-of select=\"document('%s')\"/></out></xsl:template></xsl:stylesheet>";
    static const struct
    {
        const WCHAR *Sheet;
        DWORD Options;
        PCWSTR Name;
        PCWSTR Found; /* NULL: refused */
    } Tests[] =
    {
        { Import, CALLER | MANAGER, L"P/dir/sheet.xsl", L"<imported" },
        { Import, CALLER | MANAGER, L"O/dir/sheet.xsl", NULL },
        { Import, 0, L"O/dir/sheet.xsl", L"<imported" },
        { Function, CALLER | MANAGER, L"P/data.xml", L"<d" },
        { Function, CALLER | MANAGER, L"P/dir/same", L"<d" },
        { Function, CALLER | MANAGER, L"P/dir/other", NULL },
        { Function, CALLER | MANAGER, L"O/data.xml", NULL },
        { Function, CALLER | MANAGER, L"F", NULL },
        { Function, DATA, L"F", NULL },
        { Function, 0, L"O/data.xml", L"<d" },
        { Function, 0, L"F", L"<d" },
    };
    WCHAR Text[1100], Url[MAX_PATH + 20];
    IXMLDOMDocument2 *Doc, *Sheet;
    BSTR Result, Name;
    VARIANT True;
    HRESULT hr;
    UINT i;

    if (!(Doc = CreateDocument(Clsid, 0, FALSE)))
        return;
    LoadText(Doc, L"<r/>");
    V_VT(&True) = VT_BOOL;
    V_BOOL(&True) = VARIANT_TRUE;
    Name = SysAllocString(L"AllowDocumentFunction");
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!(Sheet = CreateDocument(Clsid, Tests[i].Options, Tests[i].Options != 0)))
            continue;
        if (Version6)
        {
            IXMLDOMDocument2_put_resolveExternals(Sheet, VARIANT_TRUE);
            IXMLDOMDocument2_setProperty(Sheet, Name, True);
        }
        MakeUrl(Url, Tests[i].Name);
        wsprintfW(Text, Tests[i].Sheet, Url);
        LoadText(Sheet, Text);
        Result = NULL;
        g_OtherHost = 0;
        hr = IXMLDOMDocument2_transformNode(Doc, (IXMLDOMNode *)Sheet, &Result);
        ok(!g_OtherHost || !Tests[i].Options, "%u, %S: asked the other host\n", i, Tests[i].Name);
        if (Tests[i].Found)
            ok(hr == S_OK && Result && wcsstr(Result, Tests[i].Found), "%u, %S: 0x%lx %S\n", i, Tests[i].Name, hr, Result);
        else
            ok(hr == (Version6 && Tests[i].Sheet == Import ? E_FAIL : E_ACCESSDENIED) && !SysStringLen(Result),
               "%u, %S: 0x%lx %S\n", i, Tests[i].Name, hr, Result);
        SysFreeString(Result);
        IXMLDOMDocument2_Release(Sheet);
    }
    SysFreeString(Name);
    IXMLDOMDocument2_Release(Doc);
}

/* The external subset of a document type is not loaded for a page, so nothing in the result comes from it */
static void TestValidate(REFCLSID Clsid, const char *Class)
{
    static const struct
    {
        DWORD Options;
        PCWSTR Name;
        HRESULT Expected;
    } Tests[] =
    {
        { 0, L"F", S_OK },
        { CALLER | MANAGER, L"F", S_FALSE },
        { DATA, L"F", S_FALSE },
        { CALLER | MANAGER, L"file:///C:/there/is/no/such.dtd", S_FALSE },
        { CALLER | MANAGER, L"P/subset.dtd", S_FALSE },
        { CALLER | MANAGER, L"O/subset.dtd", S_FALSE },
        { CALLER | MANAGER, NULL, S_OK },
    };
    IXMLDOMParseError *Error;
    IXMLDOMDocument2 *Doc;
    WCHAR Text[600], Url[MAX_PATH + 20];
    VARIANT False;
    BSTR Name;
    HRESULT hr;
    UINT i;

    V_VT(&False) = VT_BOOL;
    V_BOOL(&False) = VARIANT_FALSE;
    Name = SysAllocString(L"ProhibitDTD");
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!(Doc = CreateDocument(Clsid, Tests[i].Options, TRUE)))
            continue;
        IXMLDOMDocument2_setProperty(Doc, Name, False);
        if (Tests[i].Name)
        {
            MakeUrl(Url, Tests[i].Name);
            if (!wcscmp(Tests[i].Name, L"F"))
                wcscpy(Url + wcslen(Url) - 3, L"dtd");
            wsprintfW(Text, L"<!DOCTYPE d SYSTEM '%s' [<!ELEMENT d EMPTY>]><d/>", Url);
        }
        else
            wcscpy(Text, L"<!DOCTYPE d [<!ELEMENT d EMPTY>]><d/>");
        LoadText(Doc, Text);
        g_Subset = 0;
        Error = NULL;
        hr = IXMLDOMDocument2_validate(Doc, &Error);
        ok(hr == Tests[i].Expected, "%s, %u: validate returned 0x%lx\n", Class, i, hr);
        ok(!g_Subset, "%s, %u: asked for the subset\n", Class, i);
        if (Error)
            IXMLDOMParseError_Release(Error);
        IXMLDOMDocument2_Release(Doc);
    }
    SysFreeString(Name);
}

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

static IXMLDOMSchemaCollection *CreateCollection(REFCLSID Clsid, DWORD Options, BOOL WithSite)
{
    IXMLDOMSchemaCollection *Schemas = NULL;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMSchemaCollection, (void **)&Schemas);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return NULL;
    Restrict((IUnknown *)Schemas, Options, WithSite);
    return Schemas;
}

/* S is the file with a schema */
static HRESULT AddUrl(IXMLDOMSchemaCollection *Schemas, PCWSTR Name)
{
    WCHAR Url[MAX_PATH + 20];
    VARIANT Source;
    LONG Length = -1;
    HRESULT hr;
    BSTR Str;

    if (Name[0] == 'S')
        wcscpy(Url, g_SchemaUrl);
    else
        MakeUrl(Url, Name);
    Str = SysAllocString(L"urn:s");
    V_VT(&Source) = VT_BSTR;
    V_BSTR(&Source) = SysAllocString(Url);
    hr = IXMLDOMSchemaCollection_add(Schemas, Str, Source);
    VariantClear(&Source);
    SysFreeString(Str);
    IXMLDOMSchemaCollection_get_length(Schemas, &Length);
    ok(Length == (hr == S_OK), "%S: returned 0x%lx, length %ld\n", Name, hr, Length);
    return hr;
}

static HRESULT AddText(IXMLDOMSchemaCollection *Schemas, PCWSTR Namespace, PCWSTR Text)
{
    IXMLDOMDocument2 *Doc = CreateDocument(&TEST_DOMDocument60, 0, FALSE);
    VARIANT Source;
    HRESULT hr;
    BSTR Str;

    if (!Doc)
        return E_OUTOFMEMORY;
    LoadText(Doc, Text);
    V_VT(&Source) = VT_DISPATCH;
    V_DISPATCH(&Source) = (IDispatch *)Doc;
    Str = SysAllocString(Namespace);
    hr = IXMLDOMSchemaCollection_add(Schemas, Str, Source);
    SysFreeString(Str);
    IXMLDOMDocument2_Release(Doc);
    return hr;
}

static void TestSchemas30(void)
{
    static const struct
    {
        DWORD Options;
        BOOL Page;
        PCWSTR Name;
        HRESULT Expected;
    } Tests[] =
    {
        { CALLER | MANAGER, TRUE, L"P/dir/schema.xdr", S_OK },
        { CALLER | MANAGER, TRUE, L"schema.xdr", S_OK },
        { CALLER | MANAGER, TRUE, L"O/dir/schema.xdr", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"P/dir/other.xdr", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"S", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"P/dir/schema.xsd", E_FAIL },
        { CALLER | MANAGER, FALSE, L"P/dir/schema.xdr", E_ACCESSDENIED },
        { DATA, TRUE, L"P/dir/schema.xdr", S_OK },
        { DATA, TRUE, L"O/dir/schema.xdr", E_ACCESSDENIED },
        { 0, FALSE, L"O/dir/schema.xdr", S_OK },
        { 0, FALSE, L"P/dir/other.xdr", S_OK },
        { 0, FALSE, L"P/dir/schema.xsd", E_FAIL },
    };
    IXMLDOMSchemaCollection *Schemas;
    IXMLDOMDocument *Doc;
    IXMLDOMNode *Node;
    char What[100];
    BSTR Str;
    HRESULT hr;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!(Schemas = CreateCollection(&TEST_XMLSchemaCache30, Tests[i].Options, Tests[i].Page)))
            return;
        hr = AddUrl(Schemas, Tests[i].Name);
        ok(hr == Tests[i].Expected, "%u, %S: add returned 0x%lx\n", i, Tests[i].Name, hr);

        /* The document that the collection gives out is as restricted */
        Node = NULL;
        Doc = NULL;
        Str = SysAllocString(L"urn:s");
        IXMLDOMSchemaCollection_get(Schemas, Str, &Node);
        SysFreeString(Str);
        ok(!Node == FAILED(Tests[i].Expected), "%u: node %p\n", i, Node);
        if (Node)
        {
            IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMDocument, (void **)&Doc);
            IXMLDOMNode_Release(Node);
        }
        if (Doc)
        {
            sprintf(What, "%u, get", i);
            ExpectLoad(Doc, What, L"F", !Tests[i].Options);
            ExpectLoad(Doc, What, L"O/data.xml", !Tests[i].Options);
            ExpectLoad(Doc, What, L"P/data.xml", TRUE);
            IXMLDOMDocument_Release(Doc);
        }
        IXMLDOMSchemaCollection_Release(Schemas);
    }
}

static void TestSchemas60(void)
{
    static const struct
    {
        DWORD Options;
        BOOL Page;
        PCWSTR Name;
        HRESULT Expected;
        BOOL Contacted; /* the other name may be asked, the answer is not used */
    } Tests[] =
    {
        { CALLER | MANAGER, TRUE, L"P/dir/schema.xsd", S_OK },
        { CALLER | MANAGER, TRUE, L"schema.xsd", S_OK },
        { CALLER | MANAGER, TRUE, L"O/dir/schema.xsd", E_ACCESSDENIED },
        { CALLER | MANAGER, TRUE, L"P/dir/other.xsd", E_ACCESSDENIED, TRUE },
        { CALLER | MANAGER, TRUE, L"S", E_ACCESSDENIED },
        { CALLER | MANAGER, FALSE, L"P/dir/schema.xsd", E_ACCESSDENIED },
        { DATA, TRUE, L"P/dir/schema.xsd", S_OK },
        { DATA, TRUE, L"O/dir/schema.xsd", E_ACCESSDENIED },
        { DATA, FALSE, L"S", E_ACCESSDENIED },
        { 0, FALSE, L"O/dir/schema.xsd", S_OK },
        { 0, FALSE, L"P/dir/other.xsd", S_OK },
        { 0, TRUE, L"S", S_OK },
        /* The first two use what they include, so they need it. The last one does not */
        { CALLER | MANAGER, TRUE, L"P/dir/include-same.xsd", S_OK },
        { CALLER | MANAGER, TRUE, L"P/dir/needs-other.xsd", E_FAIL },
        { CALLER | MANAGER, TRUE, L"P/dir/include-other.xsd", S_OK },
    };
    static const WCHAR Include[] = L"<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' xmlns:s='urn:s' targetNamespace='urn:s'>"
        L"<xs:include schemaLocation='%s'/><xs:element name='i' type='s:t'/></xs:schema>";
    static const WCHAR Import[] = L"<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' xmlns:s='urn:s' targetNamespace='urn:i'>"
        L"<xs:import namespace='urn:s'/><xs:element name='i' type='s:t'/></xs:schema>";
    IXMLDOMSchemaCollection *Schemas;
    WCHAR Text[1100];
    HRESULT hr;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!(Schemas = CreateCollection(&TEST_XMLSchemaCache60, Tests[i].Options, Tests[i].Page)))
            return;
        g_OtherHost = 0;
        hr = AddUrl(Schemas, Tests[i].Name);
        ok(hr == Tests[i].Expected, "%u, %S: add returned 0x%lx\n", i, Tests[i].Name, hr);
        ok(!Tests[i].Options || Tests[i].Contacted || !g_OtherHost, "%u, %S: asked the other host\n", i, Tests[i].Name);

        /* A schema of the collection is there for another one, whoever uses it */
        if (hr == S_OK && !wcsstr(Tests[i].Name, L"include"))
        {
            hr = AddText(Schemas, L"urn:i", Import);
            ok(hr == S_OK, "%u: a schema that imports from the collection returned 0x%lx\n", i, hr);
        }

        /* A schema that needs the file */
        wsprintfW(Text, Include, g_SchemaUrl);
        hr = AddText(Schemas, L"urn:s", Text);
        ok(hr == (Tests[i].Options ? E_FAIL : S_OK), "%u: a schema that includes a file returned 0x%lx\n", i, hr);
        IXMLDOMSchemaCollection_Release(Schemas);
    }
}

START_TEST(UntrustedLoad)
{
    struct sockaddr_in Address = { AF_INET };
    int Size = sizeof(Address);
    HANDLE Thread;
    SOCKET Listener;
    WSADATA Data;
    DWORD Id;
    WCHAR Subset[MAX_PATH], SubsetUrl[MAX_PATH + 10];

    if (WSAStartup(MAKEWORD(2, 2), &Data))
    {
        skip("no sockets\n");
        return;
    }
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Listener == INVALID_SOCKET || bind(Listener, (struct sockaddr *)&Address, sizeof(Address))
        || listen(Listener, 5) || getsockname(Listener, (struct sockaddr *)&Address, &Size))
    {
        skip("no listener, %d\n", WSAGetLastError());
        return;
    }
    g_Port = ntohs(Address.sin_port);
    wsprintfW(g_PageUrl, L"http://127.0.0.1:%u/dir/page.html", g_Port);
    /* A relative name is one of the page's directory; the server has the same document there */

    GetTempPathW(MAX_PATH - 20, g_File);
    wcscpy(Subset, g_File);
    wcscpy(g_SchemaFile, g_File);
    wcscat(g_File, L"loadorigin.xml");
    wcscat(Subset, L"loadorigin.dtd");
    wcscat(g_SchemaFile, L"loadorigin.xsd");
    /* A document type that says nothing about the element of the test */
    WriteOwnFile(Subset, SubsetUrl, "<!ELEMENT e EMPTY>");
    WriteOwnFile(g_File, g_FileUrl, "<d/>");
    WriteOwnFile(g_SchemaFile, g_SchemaUrl, SCHEMA_TEXT);

    Thread = CreateThread(NULL, 0, Server, (void *)Listener, 0, &Id);
    CoInitialize(NULL);

    TestLoad(&TEST_DOMDocument30, "3.0");
    TestLoad(&TEST_DOMDocument60, "6.0");
    TestOwnScheme(&TEST_DOMDocument30, "3.0");
    TestOwnScheme(&TEST_DOMDocument60, "6.0");
    TestOtherObjects(&TEST_DOMDocument30, "3.0");
    TestOtherObjects(&TEST_DOMDocument60, "6.0");
    TestSave(&TEST_DOMDocument30, "3.0");
    TestSave(&TEST_DOMDocument60, "6.0");
    TestValidate(&TEST_DOMDocument30, "3.0");
    TestValidate(&TEST_DOMDocument60, "6.0");
    TestRequest();
    TestRedirectedRequest();
    TestRedirectedElsewhere();
    TestRedirectedSecrets(); /* after this wininet knows a login for the server */
    TestReleasedRequest();
    TestReleasedByHandler();
    TestRefusedRequestGivenUp(Listener);
    TestRequestGivenUp(&TEST_XMLHTTP30, FALSE);
    TestRequestGivenUp(&TEST_XMLHTTP60, TRUE);
    TestOpenedByHandler(&TEST_XMLHTTP30, FALSE);
    TestOpenedByHandler(&TEST_XMLHTTP60, TRUE);
    TestTransform(&TEST_DOMDocument30, FALSE);
    TestTransform(&TEST_DOMDocument60, TRUE);
    TestSchemas30();
    TestSchemas60();

    CoUninitialize();
    closesocket(Listener);
    if (Thread)
    {
        WaitForSingleObject(Thread, 5000);
        CloseHandle(Thread);
    }
    DeleteFileW(g_File);
    DeleteFileW(Subset);
    DeleteFileW(g_SchemaFile);
    WSACleanup();
}

/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The namespace manager for scripts, and nodes of the caller given to a document
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml6.h>

#define DEFINE_ID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    static const GUID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_ID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_ID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_ID(TEST_MXNamespaceManager60, 0x88D96A11, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);
DEFINE_ID(TEST_IXMLDOMNode, 0x2933BF80, 0x7B36, 0x11D2, 0xB2, 0x0E, 0x00, 0xC0, 0x4F, 0x98, 0x3E, 0x60);
DEFINE_ID(TEST_IXMLDOMDocument, 0x2933BF81, 0x7B36, 0x11D2, 0xB2, 0x0E, 0x00, 0xC0, 0x4F, 0x98, 0x3E, 0x60);
DEFINE_ID(TEST_IVBMXNamespaceManager, 0xC90352F5, 0x643C, 0x4FBC, 0xBB, 0x23, 0xE9, 0x96, 0xEB, 0x2D, 0x51, 0xFD);
DEFINE_ID(TEST_IMXNamespaceManager, 0xC90352F6, 0x643C, 0x4FBC, 0xBB, 0x23, 0xE9, 0x96, 0xEB, 0x2D, 0x51, 0xFD);

static IXMLDOMDocument *LoadDocument(REFCLSID Clsid, PCWSTR Text)
{
    BSTR Source = SysAllocString(Text);
    IXMLDOMDocument *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    HRESULT hr;

    hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, &TEST_IXMLDOMDocument, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IXMLDOMDocument_loadXML(Doc, Source, &Loaded);
        ok(hr == S_OK && Loaded == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
    }
    SysFreeString(Source);
    return Doc;
}

/* The names of a collection, one after the other with a blank behind each, by index and by the enumerator */
static void CheckPrefixes(int Line, HRESULT hr, IMXNamespacePrefixes *Prefixes, PCWSTR Expected)
{
    WCHAR Names[64] = L"", Listed[64] = L"";
    IEnumVARIANT *Enum = NULL;
    LONG Length = -1, i;
    IUnknown *Unk = NULL;
    VARIANT Value;
    BSTR Name;

    ok_(__FILE__, Line)(hr == S_OK && Prefixes, "returned 0x%lx\n", hr);
    if (hr != S_OK || !Prefixes)
        return;

    hr = IMXNamespacePrefixes_get_length(Prefixes, &Length);
    ok_(__FILE__, Line)(hr == S_OK, "get_length returned 0x%lx\n", hr);
    for (i = 0; i < Length; i++)
    {
        Name = NULL;
        hr = IMXNamespacePrefixes_get_item(Prefixes, i, &Name);
        ok_(__FILE__, Line)(hr == S_OK && Name, "get_item returned 0x%lx\n", hr);
        lstrcatW(Names, Name ? Name : L"?");
        lstrcatW(Names, L" ");
        SysFreeString(Name);
    }
    ok_(__FILE__, Line)(!lstrcmpW(Names, Expected), "items '%ls'\n", Names);
    ok_(__FILE__, Line)(IMXNamespacePrefixes_get_item(Prefixes, -1, &Name) == E_FAIL && !Name, "an item before the first\n");
    ok_(__FILE__, Line)(IMXNamespacePrefixes_get_item(Prefixes, Length, &Name) == E_FAIL && !Name, "an item after the last\n");

    hr = IMXNamespacePrefixes_get__newEnum(Prefixes, &Unk);
    ok_(__FILE__, Line)(hr == S_OK && Unk, "get__newEnum returned 0x%lx\n", hr);
    if (Unk && IUnknown_QueryInterface(Unk, &IID_IEnumVARIANT, (void **)&Enum) == S_OK)
    {
        VariantInit(&Value);
        while (IEnumVARIANT_Next(Enum, 1, &Value, NULL) == S_OK)
        {
            lstrcatW(Listed, V_VT(&Value) == VT_BSTR ? V_BSTR(&Value) : L"?");
            lstrcatW(Listed, L" ");
            VariantClear(&Value);
        }
        IEnumVARIANT_Release(Enum);
    }
    if (Unk)
        IUnknown_Release(Unk);
    ok_(__FILE__, Line)(!lstrcmpW(Listed, Expected), "listed '%ls'\n", Listed);
    IMXNamespacePrefixes_Release(Prefixes);
}

static void CheckDeclared(int Line, IVBMXNamespaceManager *Manager, PCWSTR Expected)
{
    IMXNamespacePrefixes *Prefixes = NULL;
    HRESULT hr = IVBMXNamespaceManager_getDeclaredPrefixes(Manager, &Prefixes);

    CheckPrefixes(Line, hr, Prefixes, Expected);
}

static void CheckOf(int Line, IVBMXNamespaceManager *Manager, PCWSTR Uri, PCWSTR Expected)
{
    IMXNamespacePrefixes *Prefixes = NULL;
    BSTR Text = SysAllocString(Uri);
    HRESULT hr = IVBMXNamespaceManager_getPrefixes(Manager, Text, &Prefixes);

    CheckPrefixes(Line, hr, Prefixes, Expected);
    SysFreeString(Text);
}

/* Without a node the manager is asked. Expected NULL: the prefix is not known */
static void CheckUri(int Line, IVBMXNamespaceManager *Manager, IXMLDOMNode *Node, PCWSTR Prefix, PCWSTR Expected)
{
    BSTR Text = SysAllocString(Prefix);
    VARIANT Uri;
    HRESULT hr;

    VariantInit(&Uri);
    if (Node)
        hr = IVBMXNamespaceManager_getURIFromNode(Manager, Text, Node, &Uri);
    else
        hr = IVBMXNamespaceManager_getURI(Manager, Text, &Uri);
    if (Expected)
        ok_(__FILE__, Line)(hr == S_OK && V_VT(&Uri) == VT_BSTR && !lstrcmpW(V_BSTR(&Uri), Expected),
                            "'%ls': 0x%lx, type %d\n", Prefix, hr, V_VT(&Uri));
    else
        ok_(__FILE__, Line)(hr == S_FALSE && V_VT(&Uri) == VT_NULL, "'%ls': 0x%lx, type %d\n", Prefix, hr, V_VT(&Uri));
    VariantClear(&Uri);
    SysFreeString(Text);
}

static void Declare(IVBMXNamespaceManager *Manager, PCWSTR Prefix, PCWSTR Uri)
{
    BSTR Name = SysAllocString(Prefix), Text = SysAllocString(Uri);
    HRESULT hr = IVBMXNamespaceManager_declarePrefix(Manager, Name, Text);

    ok(hr == S_OK, "declarePrefix '%ls' returned 0x%lx\n", Prefix, hr);
    SysFreeString(Name);
    SysFreeString(Text);
}

#define XML_URI L"http://www.w3.org/XML/1998/namespace"

static void TestManager(void)
{
    IVBMXNamespaceManager *Manager = NULL;
    IMXNamespacePrefixes *Before = NULL;
    IXMLDOMNode *Root = NULL, *Middle = NULL, *Inner = NULL;
    IMXNamespaceManager *Native = NULL;
    IXMLDOMDocument *Doc;
    WCHAR Buffer[64];
    HRESULT hr;
    int Length;

    hr = CoCreateInstance(&TEST_MXNamespaceManager60, NULL, CLSCTX_INPROC_SERVER, &TEST_IVBMXNamespaceManager, (void **)&Manager);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;

    CheckDeclared(__LINE__, Manager, L"xml ");
    CheckOf(__LINE__, Manager, XML_URI, L"xml ");
    CheckOf(__LINE__, Manager, L"u1", L"");
    CheckUri(__LINE__, Manager, NULL, L"xml", XML_URI);
    CheckUri(__LINE__, Manager, NULL, L"xmlns", NULL);
    CheckUri(__LINE__, Manager, NULL, L"", NULL);

    Declare(Manager, L"a", L"u1");
    Declare(Manager, L"b", L"u1");
    Declare(Manager, L"", L"u2");
    CheckDeclared(__LINE__, Manager, L"a b  xml ");
    CheckOf(__LINE__, Manager, L"u1", L"a b ");
    CheckOf(__LINE__, Manager, L"u2", L" ");
    CheckUri(__LINE__, Manager, NULL, L"", L"u2");
    CheckUri(__LINE__, Manager, NULL, L"none", NULL);
    hr = IVBMXNamespaceManager_getDeclaredPrefixes(Manager, &Before);
    ok(hr == S_OK, "getDeclaredPrefixes returned 0x%lx\n", hr);

    /* What is declared outside is seen inside. A prefix that is declared again takes its new place */
    ok(IVBMXNamespaceManager_pushContext(Manager) == S_OK, "pushContext failed\n");
    CheckDeclared(__LINE__, Manager, L"a b  xml ");
    Declare(Manager, L"a", L"u3");
    CheckDeclared(__LINE__, Manager, L"b  a xml ");
    CheckOf(__LINE__, Manager, L"u1", L"a b ");
    CheckOf(__LINE__, Manager, L"u3", L"a ");
    CheckUri(__LINE__, Manager, NULL, L"a", L"u3");
    CheckUri(__LINE__, Manager, NULL, L"b", L"u1");
    ok(IVBMXNamespaceManager_popContext(Manager) == S_OK, "popContext failed\n");
    Declare(Manager, L"c", L"u3");
    CheckDeclared(__LINE__, Manager, L"a b  c xml ");
    CheckUri(__LINE__, Manager, NULL, L"a", L"u1");
    CheckPrefixes(__LINE__, Before ? S_OK : E_FAIL, Before, L"a b  xml ");

    ok(IVBMXNamespaceManager_pushContext(Manager) == S_OK, "pushContext failed\n");
    ok(IVBMXNamespaceManager_reset(Manager) == S_OK, "reset failed\n");
    CheckDeclared(__LINE__, Manager, L"xml ");
    CheckUri(__LINE__, Manager, NULL, L"a", NULL);
    ok(IVBMXNamespaceManager_popContext(Manager) == E_FAIL, "popContext worked after reset\n");

    /* The declarations of an element, with or without the ones around it */
    Doc = LoadDocument(&TEST_DOMDocument60, L"<r xmlns='u2' xmlns:a='u1' xmlns:b='u1'><m xmlns:b='u3'><i/></m></r>");
    IXMLDOMDocument_get_lastChild(Doc, &Root);
    IXMLDOMNode_get_firstChild(Root, &Middle);
    IXMLDOMNode_get_firstChild(Middle, &Inner);
    CheckUri(__LINE__, Manager, Inner, L"a", L"u1");
    CheckUri(__LINE__, Manager, Inner, L"b", L"u3");
    CheckUri(__LINE__, Manager, Inner, L"", L"u2");
    CheckUri(__LINE__, Manager, Inner, L"xml", XML_URI);
    CheckUri(__LINE__, Manager, Inner, L"none", NULL);

    Declare(Manager, L"d", L"u1");
    ok(IVBMXNamespaceManager_pushNodeContext(Manager, Middle, VARIANT_FALSE) == S_OK, "pushNodeContext failed\n");
    CheckDeclared(__LINE__, Manager, L"d b xml ");
    CheckUri(__LINE__, Manager, NULL, L"b", L"u3");
    CheckUri(__LINE__, Manager, NULL, L"a", NULL);
    ok(IVBMXNamespaceManager_popContext(Manager) == S_OK, "popContext failed\n");
    ok(IVBMXNamespaceManager_pushNodeContext(Manager, Middle, VARIANT_TRUE) == S_OK, "pushNodeContext failed\n");
    CheckOf(__LINE__, Manager, L"u1", L"d a ");
    CheckOf(__LINE__, Manager, L"u3", L"b ");
    CheckUri(__LINE__, Manager, NULL, L"", L"u2");
    ok(IVBMXNamespaceManager_popContext(Manager) == S_OK, "popContext failed\n");
    CheckDeclared(__LINE__, Manager, L"d xml ");

    /* The interface without automation asks a node too */
    hr = IVBMXNamespaceManager_QueryInterface(Manager, &TEST_IMXNamespaceManager, (void **)&Native);
    ok(hr == S_OK, "QueryInterface returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        Length = _countof(Buffer);
        hr = IMXNamespaceManager_getURI(Native, L"b", Inner, Buffer, &Length);
        ok(hr == S_OK && Length == 2 && !lstrcmpW(Buffer, L"u3"), "getURI returned 0x%lx, %d\n", hr, Length);
        IMXNamespaceManager_Release(Native);
    }

    IXMLDOMNode_Release(Inner);
    IXMLDOMNode_Release(Middle);
    IXMLDOMNode_Release(Root);
    IXMLDOMDocument_Release(Doc);
    IVBMXNamespaceManager_Release(Manager);
}

/* A node of the caller around an element. It answers other interfaces from the element, or not at all */
typedef struct
{
    IXMLDOMNode Iface;
    IXMLDOMNode *Inside;
    BOOL Answers;
} CALLER_NODE;

static HRESULT WINAPI CallerNode_QueryInterface(IXMLDOMNode *Iface, REFIID Iid, void **Out)
{
    CALLER_NODE *This = CONTAINING_RECORD(Iface, CALLER_NODE, Iface);

    *Out = NULL;
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IDispatch) || IsEqualIID(Iid, &TEST_IXMLDOMNode))
    {
        *Out = Iface;
        return S_OK;
    }
    return This->Answers ? IXMLDOMNode_QueryInterface(This->Inside, Iid, Out) : E_NOINTERFACE;
}

static ULONG WINAPI CallerNode_AddRef(IXMLDOMNode *Iface)
{
    return 2;
}

static ULONG WINAPI CallerNode_Release(IXMLDOMNode *Iface)
{
    return 1;
}

static void TestCallerNode(REFCLSID Clsid, BOOL Answers)
{
    static IXMLDOMNodeVtbl Vtbl = { CallerNode_QueryInterface, CallerNode_AddRef, CallerNode_Release };
    const HRESULT hrExpected = Answers ? S_OK : E_INVALIDARG;
    IXMLDOMNode *Root = NULL, *First = NULL, *Other = NULL, *Result;
    CALLER_NODE Node = { { &Vtbl }, NULL, Answers };
    BSTR Name = SysAllocString(L"n");
    IXMLDOMElement *Element = NULL;
    IXMLDOMDocument *Doc;
    VARIANT Before;
    HRESULT hr;

    winetest_push_context("%s, %s", Clsid == &TEST_DOMDocument60 ? "6.0" : "3.0", Answers ? "answers" : "refuses");
    Doc = LoadDocument(Clsid, L"<r><a/></r>");
    IXMLDOMDocument_get_lastChild(Doc, &Root);
    IXMLDOMNode_get_firstChild(Root, &First);
    hr = IXMLDOMDocument_createElement(Doc, Name, &Element);
    ok(hr == S_OK, "createElement returned 0x%lx\n", hr);
    Node.Inside = (IXMLDOMNode *)Element;

    Result = NULL;
    hr = IXMLDOMNode_appendChild(Root, &Node.Iface, &Result);
    ok(hr == hrExpected, "appendChild returned 0x%lx\n", hr);
    ok(Result == (Answers ? &Node.Iface : NULL), "appendChild gave %p\n", Result);

    Result = NULL;
    hr = IXMLDOMNode_removeChild(Root, &Node.Iface, &Result);
    ok(hr == hrExpected, "removeChild returned 0x%lx\n", hr);
    ok(Result == (Answers ? &Node.Iface : NULL), "removeChild gave %p\n", Result);

    V_VT(&Before) = VT_UNKNOWN;
    V_UNKNOWN(&Before) = (IUnknown *)First;
    Result = NULL;
    hr = IXMLDOMNode_insertBefore(Root, &Node.Iface, Before, &Result);
    ok(hr == hrExpected, "insertBefore returned 0x%lx\n", hr);
    ok(Result == (Answers ? &Node.Iface : NULL), "insertBefore gave %p\n", Result);

    /* As the one behind the new node */
    hr = IXMLDOMNode_appendChild(Root, (IXMLDOMNode *)Element, NULL);
    ok(hr == S_OK, "appendChild returned 0x%lx\n", hr);
    V_UNKNOWN(&Before) = (IUnknown *)&Node.Iface;
    hr = IXMLDOMNode_cloneNode(First, VARIANT_TRUE, &Other);
    ok(hr == S_OK, "cloneNode returned 0x%lx\n", hr);
    Result = NULL;
    hr = IXMLDOMNode_insertBefore(Root, Other, Before, &Result);
    ok(hr == hrExpected, "insertBefore returned 0x%lx\n", hr);
    ok(Result == (Answers ? Other : NULL), "insertBefore gave %p\n", Result);
    if (Result)
        IXMLDOMNode_Release(Result);
    IXMLDOMNode_Release(Other);

    hr = IXMLDOMNode_removeChild(Root, (IXMLDOMNode *)Element, NULL);
    ok(hr == S_OK, "removeChild returned 0x%lx\n", hr);
    Result = NULL;
    hr = IXMLDOMNode_replaceChild(Root, &Node.Iface, First, &Result);
    ok(hr == hrExpected, "replaceChild returned 0x%lx\n", hr);
    ok(!!Result == Answers, "replaceChild gave %p\n", Result);
    if (Result)
        IXMLDOMNode_Release(Result);

    IXMLDOMElement_Release(Element);
    IXMLDOMNode_Release(First);
    IXMLDOMNode_Release(Root);
    IXMLDOMDocument_Release(Doc);
    SysFreeString(Name);
    winetest_pop_context();
}

START_TEST(NamespaceManager)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    TestManager();
    TestCallerNode(&TEST_DOMDocument30, TRUE);
    TestCallerNode(&TEST_DOMDocument60, TRUE);
    TestCallerNode(&TEST_DOMDocument30, FALSE);
    TestCallerNode(&TEST_DOMDocument60, FALSE);
    CoUninitialize();
}

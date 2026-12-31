/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A node of a document cannot become a child of itself or of a node below it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml2.h>

static const CLSID s_Classes[] =
{
    { 0xF5078F32, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } }, /* 3.0 */
    { 0x88D96A05, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } }, /* 6.0 */
};

typedef enum { APPEND, INSERT, REPLACE, ROOT } METHOD;

/* The nodes are given by their XPath, "" is a fragment that has the elements x and y */
static const struct
{
    PCSTR Name;
    METHOD Method;
    PCWSTR Parent, New, Child;
    BOOL Works;
    PCWSTR Text;    /* of the document afterwards */
} s_Calls[] =
{
    { "append, itself", APPEND, L"//a", L"//a", NULL, FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "append, the parent", APPEND, L"//b", L"//a", NULL, FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "append, the root", APPEND, L"//c", L"/r", NULL, FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "append, fragment to itself", APPEND, L"", L"", NULL, FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "insert, itself", INSERT, L"//a", L"//a", L"//b", FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "insert, the root", INSERT, L"//a", L"/r", L"//d", FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "replace, itself", REPLACE, L"//a", L"//a", L"//b", FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "replace, the root", REPLACE, L"//a", L"/r", L"//d", FALSE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    /* A node next to itself stays where it is */
    { "insert, before itself", INSERT, L"//a", L"//b", L"//b", TRUE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "replace, by itself", REPLACE, L"//a", L"//d", L"//d", TRUE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    { "documentElement, the root again", ROOT, L"/r", L"/r", NULL, TRUE, L"<r><a><b><c/></b><d/></a><e/></r>" },
    /* Other nodes move */
    { "append, a child again", APPEND, L"//a", L"//b", NULL, TRUE, L"<r><a><d/><b><c/></b></a><e/></r>" },
    { "append, a node from below", APPEND, L"/r", L"//d", NULL, TRUE, L"<r><a><b><c/></b></a><e/><d/></r>" },
    { "append, fragment", APPEND, L"//b", L"", NULL, TRUE, L"<r><a><b><c/><x/><y/></b><d/></a><e/></r>" },
    { "insert, the last one first", INSERT, L"//a", L"//d", L"//b", TRUE, L"<r><a><d/><b><c/></b></a><e/></r>" },
    { "replace, by a node beside it", REPLACE, L"/r", L"//e", L"//a", TRUE, L"<r><e/></r>" },
};

static IXMLDOMNode *GetNode(IXMLDOMDocument *Document, IXMLDOMNode *Fragment, PCWSTR Path)
{
    IXMLDOMNode *Node = NULL;
    BSTR Text;

    if (!Path)
        return NULL;
    if (!*Path)
    {
        IXMLDOMNode_AddRef(Fragment);
        return Fragment;
    }
    Text = SysAllocString(Path);
    IXMLDOMDocument_selectSingleNode(Document, Text, &Node);
    SysFreeString(Text);
    ok(Node != NULL, "no node %S\n", Path);
    return Node;
}

static void AddElement(IXMLDOMDocument *Document, IXMLDOMNode *Parent, PCWSTR Name)
{
    IXMLDOMElement *Element = NULL;
    BSTR Text = SysAllocString(Name);
    HRESULT hr;

    IXMLDOMDocument_createElement(Document, Text, &Element);
    SysFreeString(Text);
    hr = IXMLDOMNode_appendChild(Parent, (IXMLDOMNode *)Element, NULL);
    ok(hr == S_OK, "appendChild gave 0x%lx\n", hr);
    IXMLDOMElement_Release(Element);
}

static void Test_Call(UINT Version, UINT Call)
{
    IXMLDOMNode *Fragment = NULL, *Parent, *New, *Child, *Result = NULL;
    IXMLDOMDocument *Document = NULL;
    IXMLDOMElement *Root = NULL, *Element;
    VARIANT_BOOL Loaded;
    HRESULT hr = E_FAIL;
    VARIANT Before;
    BSTR Text;

    hr = CoCreateInstance(&s_Classes[Version], NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (FAILED(hr))
        return;
    Text = SysAllocString(L"<r><a><b><c/></b><d/></a><e/></r>");
    IXMLDOMDocument_loadXML(Document, Text, &Loaded);
    SysFreeString(Text);
    IXMLDOMDocument_get_documentElement(Document, &Root);
    IXMLDOMDocument_createDocumentFragment(Document, (IXMLDOMDocumentFragment **)&Fragment);
    AddElement(Document, Fragment, L"x");
    AddElement(Document, Fragment, L"y");

    Parent = GetNode(Document, Fragment, s_Calls[Call].Parent);
    New = GetNode(Document, Fragment, s_Calls[Call].New);
    Child = GetNode(Document, Fragment, s_Calls[Call].Child);
    switch (s_Calls[Call].Method)
    {
        case APPEND:
            hr = IXMLDOMNode_appendChild(Parent, New, &Result);
            break;
        case INSERT:
            V_VT(&Before) = VT_UNKNOWN;
            V_UNKNOWN(&Before) = (IUnknown *)Child;
            hr = IXMLDOMNode_insertBefore(Parent, New, Before, &Result);
            break;
        case REPLACE:
            hr = IXMLDOMNode_replaceChild(Parent, New, Child, &Result);
            break;
        case ROOT:
            /* That one has no result */
            IXMLDOMNode_QueryInterface(New, &IID_IXMLDOMElement, (void **)&Element);
            hr = IXMLDOMDocument_putref_documentElement(Document, Element);
            IXMLDOMElement_Release(Element);
            Result = New;
            IXMLDOMNode_AddRef(Result);
            break;
    }
    ok(hr == (s_Calls[Call].Works ? S_OK : E_FAIL), "%u, %s: 0x%lx\n", Version, s_Calls[Call].Name, hr);
    ok(Result == (!s_Calls[Call].Works ? NULL : s_Calls[Call].Method == REPLACE ? Child : New),
       "%u, %s: wrong node\n", Version, s_Calls[Call].Name);
    if (Result)
        IXMLDOMNode_Release(Result);

    if (Child)
        IXMLDOMNode_Release(Child);
    IXMLDOMNode_Release(New);
    IXMLDOMNode_Release(Parent);
    Text = NULL;
    IXMLDOMElement_get_xml(Root, &Text);
    ok(Text && !lstrcmpW(Text, s_Calls[Call].Text), "%u, %s: %S\n", Version, s_Calls[Call].Name, Text);
    SysFreeString(Text);

    IXMLDOMNode_Release(Fragment);
    IXMLDOMElement_Release(Root);
    ok(IXMLDOMDocument_Release(Document) == 0, "%u, %s: the document is still there\n", Version, s_Calls[Call].Name);
}

typedef enum { NEW, BELOW, OTHER, TWO } SOURCE;

/* Another element for the root of <?p i?><r><a/></r><!--c-->: a new one, one from below the root, the root of
   another document, or a fragment with two elements */
static const struct
{
    PCSTR Name;
    METHOD Method;
    SOURCE Source;
    BOOL Works;
    PCWSTR Text, OldRoot, Other;
} s_Roots[] =
{
    { "documentElement, new", ROOT, NEW, TRUE, L"<?p i?><n/><!--c-->", L"<r><a/></r>", L"<o><i/></o>" },
    { "documentElement, from below", ROOT, BELOW, TRUE, L"<?p i?><a/><!--c-->", L"<r/>", L"<o><i/></o>" },
    { "documentElement, from another document", ROOT, OTHER, TRUE, L"<?p i?><o><i/></o><!--c-->", L"<r><a/></r>", L"" },
    { "replaceChild, new", REPLACE, NEW, TRUE, L"<?p i?><n/><!--c-->", L"<r><a/></r>", L"<o><i/></o>" },
    { "replaceChild, from below", REPLACE, BELOW, TRUE, L"<?p i?><a/><!--c-->", L"<r/>", L"<o><i/></o>" },
    { "replaceChild, two elements", REPLACE, TWO, FALSE, L"<?p i?><r><a/></r><!--c-->", L"<r><a/></r>", L"<o><i/></o>" },
    { "appendChild, new", APPEND, NEW, FALSE, L"<?p i?><r><a/></r><!--c-->", L"<r><a/></r>", L"<o><i/></o>" },
    { "insertBefore, new", INSERT, NEW, FALSE, L"<?p i?><r><a/></r><!--c-->", L"<r><a/></r>", L"<o><i/></o>" },
};

static IXMLDOMDocument *LoadDocument(UINT Version, PCWSTR Xml)
{
    IXMLDOMDocument *Document = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(&s_Classes[Version], NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (hr != S_OK)
        return NULL;
    Text = SysAllocString(Xml);
    IXMLDOMDocument_loadXML(Document, Text, &Loaded);
    SysFreeString(Text);
    ok(Loaded == VARIANT_TRUE, "%S is not loaded\n", Xml);
    return Document;
}

/* Without the ends of lines */
static void CheckXml(UINT Version, UINT Call, PCSTR What, IXMLDOMNode *Node, PCWSTR Expected)
{
    BSTR Text = NULL;
    UINT i, Length = 0;

    IXMLDOMNode_get_xml(Node, &Text);
    for (i = 0; i < SysStringLen(Text); i++)
        if (Text[i] != L'\r' && Text[i] != L'\n')
            Text[Length++] = Text[i];
    if (Text)
        Text[Length] = UNICODE_NULL;
    ok(!lstrcmpW(Text ? Text : L"", Expected), "%u, %s: %s %S\n", Version, s_Roots[Call].Name, What, Text ? Text : L"");
    SysFreeString(Text);
}

static void Test_Root(UINT Version, UINT Call)
{
    IXMLDOMDocument *Document = LoadDocument(Version, L"<?p i?><r><a/></r><!--c-->"), *Other = LoadDocument(Version, L"<o><i/></o>");
    IXMLDOMNode *New = NULL, *Result = NULL, *Parent = NULL;
    IXMLDOMElement *Root = NULL, *Element = NULL;
    VARIANT Before;
    HRESULT hr = E_FAIL;
    BSTR Text;

    if (!Document || !Other)
        return;
    IXMLDOMDocument_get_documentElement(Document, &Root);
    switch (s_Roots[Call].Source)
    {
        case NEW:
            Text = SysAllocString(L"n");
            IXMLDOMDocument_createElement(Document, Text, &Element);
            SysFreeString(Text);
            break;
        case BELOW:
            IXMLDOMElement_get_firstChild(Root, &New);
            IXMLDOMNode_QueryInterface(New, &IID_IXMLDOMElement, (void **)&Element);
            IXMLDOMNode_Release(New);
            break;
        case OTHER:
            IXMLDOMDocument_get_documentElement(Other, &Element);
            break;
        case TWO:
            IXMLDOMDocument_createDocumentFragment(Document, (IXMLDOMDocumentFragment **)&New);
            AddElement(Document, New, L"x");
            AddElement(Document, New, L"y");
            break;
    }
    if (Element)
        IXMLDOMElement_QueryInterface(Element, &IID_IXMLDOMNode, (void **)&New);

    switch (s_Roots[Call].Method)
    {
        case ROOT:
            hr = IXMLDOMDocument_putref_documentElement(Document, Element);
            break;
        case REPLACE:
            hr = IXMLDOMDocument_replaceChild(Document, New, (IXMLDOMNode *)Root, &Result);
            break;
        case APPEND:
            hr = IXMLDOMDocument_appendChild(Document, New, &Result);
            break;
        case INSERT:
            V_VT(&Before) = VT_DISPATCH;
            V_DISPATCH(&Before) = (IDispatch *)Root;
            hr = IXMLDOMDocument_insertBefore(Document, New, Before, &Result);
            break;
    }
    ok(hr == (s_Roots[Call].Works ? S_OK : E_FAIL), "%u, %s: 0x%lx\n", Version, s_Roots[Call].Name, hr);
    ok(!!Result == (s_Roots[Call].Works && s_Roots[Call].Method == REPLACE), "%u, %s: result %p\n", Version, s_Roots[Call].Name, Result);
    if (Result)
        IXMLDOMNode_Release(Result);

    CheckXml(Version, Call, "document", (IXMLDOMNode *)Document, s_Roots[Call].Text);
    CheckXml(Version, Call, "other document", (IXMLDOMNode *)Other, s_Roots[Call].Other);
    /* An element that was read with children and has none now is written with an end tag */
    todo_if(s_Roots[Call].Source == BELOW)
        CheckXml(Version, Call, "old root", (IXMLDOMNode *)Root, s_Roots[Call].OldRoot);
    hr = IXMLDOMElement_get_parentNode(Root, &Parent);
    ok(hr == (s_Roots[Call].Works ? S_FALSE : S_OK) && (Parent == NULL) == s_Roots[Call].Works, "%u, %s: parent of the old root 0x%lx %p\n",
       Version, s_Roots[Call].Name, hr, Parent);
    if (Parent)
        IXMLDOMNode_Release(Parent);

    if (Element)
        IXMLDOMElement_Release(Element);
    IXMLDOMNode_Release(New);
    IXMLDOMElement_Release(Root);
    ok(IXMLDOMDocument_Release(Document) == 0, "%u, %s: the document is still there\n", Version, s_Roots[Call].Name);
    ok(IXMLDOMDocument_Release(Other) == 0, "%u, %s: the other document is still there\n", Version, s_Roots[Call].Name);
}

START_TEST(AppendChild)
{
    UINT Version, Call;

    CoInitialize(NULL);
    for (Version = 0; Version < _countof(s_Classes); Version++)
        for (Call = 0; Call < _countof(s_Calls); Call++)
            Test_Call(Version, Call);
    for (Version = 0; Version < _countof(s_Classes); Version++)
        for (Call = 0; Call < _countof(s_Roots); Call++)
            Test_Root(Version, Call);
    CoUninitialize();
}

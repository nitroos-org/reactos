/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the methods of the selection object of MSXML 3.0 and 6.0
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <initguid.h>
#include <msxml6.h>

DEFINE_GUID(TEST_Document30, 0xf5078f32, 0xc551, 0x11d3, 0x89, 0xb9, 0x00, 0x00, 0xf8, 0x1f, 0xe2, 0x21);
DEFINE_GUID(TEST_Document60, 0x88d96a05, 0xf192, 0x11d4, 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5);

/* The number is a name for the element */
static const WCHAR s_Tree[] = L"<r n='0'><e n='1'><f n='2' a='x'>t</f></e><e n='3'/><g n='4'><e n='5'/></g><!--c--></r>";

static BOOL SetText(IXMLDOMDocument2 *Doc, const WCHAR *Property, const WCHAR *Value)
{
    BSTR Name = SysAllocString(Property);
    VARIANT Text;
    HRESULT hr;

    V_VT(&Text) = VT_BSTR;
    V_BSTR(&Text) = SysAllocString(Value);
    hr = IXMLDOMDocument2_setProperty(Doc, Name, Text);
    VariantClear(&Text);
    SysFreeString(Name);
    return hr == S_OK;
}

static IXMLDOMDocument2 *Load(UINT Version, const WCHAR *Xml)
{
    IXMLDOMDocument2 *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(Version == 3 ? &TEST_Document30 : &TEST_Document60, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok_hex(hr, S_OK);
    if (hr != S_OK)
        return NULL;
    IXMLDOMDocument2_put_async(Doc, VARIANT_FALSE);
    Text = SysAllocString(Xml);
    IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    SysFreeString(Text);
    ok(Loaded == VARIANT_TRUE, "The document is not loaded\n");
    ok(SetText(Doc, L"SelectionLanguage", L"XPath"), "No XPath\n");
    return Doc;
}

/* "#document", "#text" and the like, the name of an attribute, or the name and the number of an element. Releases the node */
static const char *Name(IXMLDOMNode *Node)
{
    static char Buffers[4][40];
    static UINT Index;
    char *Buffer = Buffers[Index++ % 4];
    IXMLDOMElement *Element;
    VARIANT Number;
    BSTR Text = NULL;

    if (!Node)
        return "none";
    IXMLDOMNode_get_nodeName(Node, &Text);
    WideCharToMultiByte(CP_ACP, 0, Text ? Text : L"?", -1, Buffer, 30, NULL, NULL);
    SysFreeString(Text);
    if (IXMLDOMNode_QueryInterface(Node, &IID_IXMLDOMElement, (void **)&Element) == S_OK)
    {
        Text = SysAllocString(L"n");
        VariantInit(&Number);
        if (IXMLDOMElement_getAttribute(Element, Text, &Number) == S_OK && V_VT(&Number) == VT_BSTR)
            WideCharToMultiByte(CP_ACP, 0, V_BSTR(&Number), -1, Buffer + strlen(Buffer), 5, NULL, NULL);
        VariantClear(&Number);
        SysFreeString(Text);
        IXMLDOMElement_Release(Element);
    }
    IXMLDOMNode_Release(Node);
    return Buffer;
}

static IXMLDOMSelection *Select(IXMLDOMNode *From, const WCHAR *Query)
{
    IXMLDOMSelection *Selection = NULL;
    IXMLDOMNodeList *List = NULL;
    BSTR Text = SysAllocString(Query);
    HRESULT hr;

    hr = IXMLDOMNode_selectNodes(From, Text, &List);
    SysFreeString(Text);
    ok(hr == S_OK, "selectNodes %ls: %08lx\n", Query, hr);
    if (hr != S_OK)
        return NULL;
    hr = IXMLDOMNodeList_QueryInterface(List, &IID_IXMLDOMSelection, (void **)&Selection);
    ok_hex(hr, S_OK);
    IXMLDOMNodeList_Release(List);
    return Selection;
}

static IXMLDOMNode *Single(IXMLDOMDocument2 *Doc, const WCHAR *Path)
{
    IXMLDOMNode *Node = NULL;
    BSTR Text = SysAllocString(Path);

    IXMLDOMDocument2_selectSingleNode(Doc, Text, &Node);
    SysFreeString(Text);
    ok(Node != NULL, "%ls is not there\n", Path);
    return Node;
}

/* What matches gives for a node: from where the expression finds it */
static void Matches(UINT Version)
{
    static const WCHAR *const Nodes[] = { L"/", L"/r", L"/r/e[1]", L"/r/e[1]/f", L"/r/e[1]/f/@a", L"/r/e[1]/f/text()", L"/r/e[2]", L"/r/g/e", L"/r/comment()" };
    static const struct { const WCHAR *Query; const char *Names; const char *Names60; } Tests[] =
    {
        { L"/r", "none #document none none none none none none none" },
        { L"/r/e", "none none #document none none none #document none none" },
        { L"r/e", "none none #document none none none #document none none" },
        { L"e", "none none r0 none none none r0 g4 none" },
        { L"*", "none #document r0 e1 none none r0 g4 none" },
        { L"//e", "none none #document none none none #document #document none", "none none r0 none none none r0 g4 none" },
        { L"r//e", "none none #document none none none #document #document none" },
        { L"@a", "none none none none f2 none none none none" },
        { L"f/@a", "none none none none e1 none none none none" },
        { L"//@a", "none none none none #document none none none none", "none none none none f2 none none none none" },
        { L"f/text()", "none none none none none e1 none none none" },
        { L"node()", "none #document r0 e1 none f2 r0 g4 r0" },
        { L"e[1]", "none none r0 none none none none g4 none" },
        { L"e[last()]", "none none none none none none r0 g4 none" },
        { L"e[@n = 3]", "none none none none none none r0 none none" },
        { L"/r/e[f]", "none none #document none none none none none none" },
        { L"e | g", "none none r0 none none none r0 g4 none", "none none e1 none none none e3 e5 none" },
        { L"none", "none none none none none none none none none" },
        { L"/", "#document none none none none none none none none" },
    };
    IXMLDOMDocument2 *Doc = Load(Version, s_Tree);
    IXMLDOMSelection *Selection;
    IXMLDOMNode *Node, *Result;
    char Names[200];
    HRESULT hr;
    UINT i, j;

    if (!Doc)
        return;
    for (i = 0; i < _countof(Tests); i++)
    {
        const char *Expected = Version == 6 && Tests[i].Names60 ? Tests[i].Names60 : Tests[i].Names;

        if (!(Selection = Select((IXMLDOMNode *)Doc, Tests[i].Query)))
            continue;
        Names[0] = 0;
        for (j = 0; j < _countof(Nodes); j++)
        {
            Result = NULL;
            hr = E_FAIL;
            if ((Node = Single(Doc, Nodes[j])))
            {
                hr = IXMLDOMSelection_matches(Selection, Node, &Result);
                IXMLDOMNode_Release(Node);
            }
            ok(hr == S_OK, "%ls, %ls: %08lx\n", Tests[i].Query, Nodes[j], hr);
            if (j)
                strcat(Names, " ");
            strcat(Names, Name(Result));
        }
        ok(!strcmp(Names, Expected), "%ls: %s, expected %s\n", Tests[i].Query, Names, Expected);
        IXMLDOMSelection_Release(Selection);
    }

    /* These are no patterns */
    if (Version == 6 && (Node = Single(Doc, L"/r/e[1]")))
    {
        static const WCHAR *const Others[] = { L".", L"..", L".//e", L"../e", L"ancestor::r", L"descendant::f" };

        for (i = 0; i < _countof(Others); i++)
        {
            if (!(Selection = Select((IXMLDOMNode *)Doc, Others[i])))
                continue;
            Result = NULL;
            hr = IXMLDOMSelection_matches(Selection, Node, &Result);
            ok(hr == E_FAIL && !Result, "%ls: %08lx\n", Others[i], hr);
            if (Result)
                IXMLDOMNode_Release(Result);
            IXMLDOMSelection_Release(Selection);
        }
        IXMLDOMNode_Release(Node);
    }
    IXMLDOMDocument2_Release(Doc);
}

/* An expression with a prefix still works when the document has forgotten the prefix */
static void Prefixes(UINT Version)
{
    IXMLDOMDocument2 *Doc = Load(Version, L"<r xmlns='urn:t'><e/></r>");
    IXMLDOMSelection *Selection;
    IXMLDOMNode *Node, *Result = NULL;
    HRESULT hr;

    if (!Doc)
        return;
    SetText(Doc, L"SelectionNamespaces", L"xmlns:p='urn:t'");
    Node = Single(Doc, L"/p:r/p:e");
    Selection = Select((IXMLDOMNode *)Doc, L"p:r/p:e");
    SetText(Doc, L"SelectionNamespaces", L"");
    if (Node && Selection)
    {
        hr = IXMLDOMSelection_matches(Selection, Node, &Result);
        ok(hr == S_OK && Result, "matches %08lx\n", hr);
        if (Result)
            IXMLDOMNode_Release(Result);
    }
    if (Node)
        IXMLDOMNode_Release(Node);
    if (Selection)
        IXMLDOMSelection_Release(Selection);
    IXMLDOMDocument2_Release(Doc);
}

typedef HRESULT (STDMETHODCALLTYPE *STEP)(IXMLDOMSelection *, IXMLDOMNode **);

static void Step_(int Line, IXMLDOMSelection *Selection, const char *What, HRESULT Expected, const char *ExpectedName)
{
    STEP Method = !strcmp(What, "peekNode") ? (STEP)Selection->lpVtbl->peekNode : !strcmp(What, "removeNext") ? (STEP)Selection->lpVtbl->removeNext :
                  !strcmp(What, "get_context") ? (STEP)Selection->lpVtbl->get_context : (STEP)Selection->lpVtbl->nextNode;
    IXMLDOMNode *Node = NULL;
    const char *Got;
    HRESULT hr;

    hr = Method(Selection, &Node);
    Got = Name(Node);
    ok_(__FILE__, Line)(hr == Expected && !strcmp(Got, ExpectedName), "%s: %08lx %s, expected %08lx %s\n", What, hr, Got, Expected, ExpectedName);
}
#define Step(Selection, What, Expected, Name) Step_(__LINE__, Selection, What, Expected, Name)

static void Length_(int Line, IXMLDOMSelection *Selection, LONG Expected)
{
    LONG Length = -1;
    HRESULT hr = IXMLDOMSelection_get_length(Selection, &Length);

    ok_(__FILE__, Line)(hr == S_OK && Length == Expected, "length %08lx %ld, expected %ld\n", hr, Length, Expected);
}
#define Length(Selection, Expected) Length_(__LINE__, Selection, Expected)

static void Expression_(int Line, IXMLDOMSelection *Selection, const WCHAR *Expected)
{
    BSTR Text = NULL;
    HRESULT hr = IXMLDOMSelection_get_expr(Selection, &Text);

    ok_(__FILE__, Line)(hr == S_OK && Text && !wcscmp(Text, Expected), "expr %08lx %ls, expected %ls\n", hr, Text ? Text : L"none", Expected);
    SysFreeString(Text);
}
#define Expression(Selection, Expected) Expression_(__LINE__, Selection, Expected)

static HRESULT PutExpression(IXMLDOMSelection *Selection, const WCHAR *Query)
{
    BSTR Text = SysAllocString(Query);
    HRESULT hr = IXMLDOMSelection_put_expr(Selection, Text);

    SysFreeString(Text);
    return hr;
}

static void Reading(UINT Version)
{
    static const struct { const WCHAR *Name; HRESULT hr; const WCHAR *Value; } Properties[] =
    {
        { L"SelectionLanguage", S_OK, L"XPath" }, { L"SelectionNamespaces", S_OK, L"" }, { L"ProhibitDTD", E_FAIL }, { L"NothingLikeThis", E_FAIL },
    };
    IXMLDOMDocument2 *Doc = Load(Version, s_Tree);
    IXMLDOMSelection *Selection, *Clone = NULL;
    VARIANT Value;
    BSTR Text;
    HRESULT hr;
    UINT i;

    if (!Doc)
        return;
    if (!(Selection = Select((IXMLDOMNode *)Doc, L"r//e")))
    {
        IXMLDOMDocument2_Release(Doc);
        return;
    }
    Expression(Selection, L"r//e");
    Step(Selection, "get_context", S_OK, "#document");
    for (i = 0; i < _countof(Properties); i++)
    {
        Text = SysAllocString(Properties[i].Name);
        VariantInit(&Value);
        hr = IXMLDOMSelection_getProperty(Selection, Text, &Value);
        ok(hr == Properties[i].hr, "%ls: %08lx\n", Properties[i].Name, hr);
        if (hr == S_OK)
            ok(V_VT(&Value) == VT_BSTR && !wcscmp(V_BSTR(&Value) ? V_BSTR(&Value) : L"", Properties[i].Value), "%ls: type %u\n", Properties[i].Name, V_VT(&Value));
        VariantClear(&Value);
        SysFreeString(Text);
    }
    Step(Selection, "peekNode", S_OK, "e1");
    Step(Selection, "nextNode", S_OK, "e1");
    Step(Selection, "peekNode", S_OK, "e3");
    Step(Selection, "peekNode", S_OK, "e3");

    /* The clone goes on where the first one is, and by itself */
    hr = IXMLDOMSelection_clone(Selection, &Clone);
    ok_hex(hr, S_OK);
    if (Clone)
    {
        Expression(Clone, L"r//e");
        Step(Clone, "get_context", S_OK, "#document");
        Length(Clone, 3);
        Step(Clone, "nextNode", S_OK, "e3");
        Step(Clone, "nextNode", S_OK, "e5");
        IXMLDOMSelection_Release(Clone);
    }
    Step(Selection, "nextNode", S_OK, "e3");
    Step(Selection, "nextNode", S_OK, "e5");
    Step(Selection, "peekNode", S_FALSE, "none");
    Step(Selection, "nextNode", S_FALSE, "none");
    hr = IXMLDOMSelection_reset(Selection);
    ok_hex(hr, S_OK);
    Step(Selection, "peekNode", S_OK, "e1");
    IXMLDOMSelection_Release(Selection);
    IXMLDOMDocument2_Release(Doc);
}

static void Changing(UINT Version)
{
    IXMLDOMDocument2 *Doc = Load(Version, s_Tree);
    IXMLDOMSelection *Selection;
    IXMLDOMNode *Node;
    LONG Count;
    HRESULT hr;

    if (!Doc)
        return;
    if ((Selection = Select((IXMLDOMNode *)Doc, L"r/e")))
    {
        Step(Selection, "nextNode", S_OK, "e1");
        ok_hex(PutExpression(Selection, L"r/g/e"), S_OK);
        Expression(Selection, L"r/g/e");
        Length(Selection, 1);
        Step(Selection, "nextNode", S_OK, "e5");
        ok_hex(PutExpression(Selection, L"none"), S_OK);
        Length(Selection, 0);
        Step(Selection, "nextNode", S_FALSE, "none");

        /* 3.0 refuses what cannot be read; 6.0 takes it, and has no result */
        hr = PutExpression(Selection, L"e[");
        ok_hex(hr, Version == 3 ? E_FAIL : S_OK);
        Expression(Selection, Version == 3 ? L"none" : L"e[");
        if (Version == 3)
            Length(Selection, 0);
        else
            ok_hex(IXMLDOMSelection_get_length(Selection, &Count), E_FAIL);
        Step(Selection, "nextNode", Version == 3 ? S_FALSE : E_FAIL, "none");

        ok_hex(PutExpression(Selection, L"e"), S_OK);
        Length(Selection, 0);
        if ((Node = Single(Doc, L"/r")))
        {
            hr = IXMLDOMSelection_putref_context(Selection, Node);
            ok_hex(hr, S_OK);
            IXMLDOMNode_Release(Node);
            Step(Selection, "get_context", S_OK, "r0");
            Length(Selection, 2);
            Step(Selection, "nextNode", S_OK, "e1");
        }
        IXMLDOMSelection_Release(Selection);
    }

    if ((Selection = Select((IXMLDOMNode *)Doc, L"r//e")))
    {
        Step(Selection, "nextNode", S_OK, "e1");
        Step(Selection, "removeNext", S_OK, "e3");
        Length(Selection, 2);
        Step(Selection, "nextNode", S_OK, "e5");
        Step(Selection, "removeNext", S_FALSE, "none");
        IXMLDOMSelection_reset(Selection);
        Length(Selection, 2);
        hr = IXMLDOMSelection_removeAll(Selection);
        ok_hex(hr, S_OK);
        Length(Selection, 0);
        hr = IXMLDOMSelection_removeAll(Selection);
        ok_hex(hr, S_OK);
        IXMLDOMSelection_Release(Selection);
        if ((Selection = Select((IXMLDOMNode *)Doc, L"//*")))
        {
            Length(Selection, 2);
            Step(Selection, "nextNode", S_OK, "r0");
            Step(Selection, "nextNode", S_OK, "g4");
            IXMLDOMSelection_Release(Selection);
        }
    }
    IXMLDOMDocument2_Release(Doc);
}

START_TEST(DOMSelection)
{
    UINT Version;

    CoInitialize(NULL);
    for (Version = 3; Version <= 6; Version += 3)
    {
        Matches(Version);
        Prefixes(Version);
        Reading(Version);
        Changing(Version);
    }
    CoUninitialize();
}

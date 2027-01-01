/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service that nodes of MSXML 6.0 have, and objects of an application around a node
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <servprov.h>
#include <msxml2.h>

static const CLSID CLSID_Document60 = { 0x88D96A05, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
static const CLSID CLSID_Document30 = { 0xF5078F32, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID CLSID_FreeThreaded60 = { 0x88D96A06, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
static const CLSID CLSID_FreeThreaded30 = { 0xF5078F33, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID CLSID_Template30 = { 0xF5078F36, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID CLSID_Template60 = { 0x88D96A08, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
/* made for this test, nobody has it */
static const GUID SID_Nobody = { 0x5B0F3C61, 0x7D2E, 0x4A95, { 0x8E, 0x13, 0x42, 0xC7, 0x90, 0x6A, 0x1F, 0xD8 } };

enum
{
    NO_PROVIDER,        /* no IServiceProvider */
    REFUSES,            /* QueryService() fails */
    HANDS_ON,           /* QueryService() returns the stream of the node inside */
    HANDS_READ_ON,      /* QueryService() asks the node inside, and returns a stream of its own that hands Read() on */
    OWN_STREAM,         /* the same, but Read() fails and hands nothing on */
    DOES_NOT_ASK,       /* QueryService() returns a stream of its own, and asks nobody */
    LETS_GO,            /* QueryService() asks a node that is gone when it returns */
    MODES
};
static const PCSTR s_Modes[] = { "no provider", "refuses", "hands on", "hands Read on", "own stream", "does not ask", "lets go" };

/* An object around a node. Only the methods of IUnknown are there, nobody may call another one */
typedef struct WRAPPER
{
    IXMLDOMNode IXMLDOMNode_iface;
    IServiceProvider IServiceProvider_iface;
    ISequentialStream ISequentialStream_iface;
    LONG Refs;
    LONG Asked;
    UINT Mode;
    IXMLDOMNode *Inside;
    ISequentialStream *Inner;   /* the stream of the node inside */
    IXMLDOMDocument *Document;
    IXMLDOMNode *Later;         /* the node inside after the first question, if there is one */
    struct WRAPPER *LetsGo;     /* an object whose node is released by the question, if there is one */
    IXMLDOMSelection *Selection;/* gets another context when the object refuses an interface for the first time, if there is one */
    IXSLTemplate *Template;     /* gets another stylesheet then, if there is one */
    IXMLDOMNode *Other;         /* the other context or stylesheet */
} WRAPPER;

static WRAPPER *FromProvider(IServiceProvider *This)
{
    return CONTAINING_RECORD(This, WRAPPER, IServiceProvider_iface);
}

static WRAPPER *FromStream(ISequentialStream *This)
{
    return CONTAINING_RECORD(This, WRAPPER, ISequentialStream_iface);
}

static HRESULT WINAPI Wrapper_QueryInterface(IXMLDOMNode *This, REFIID Iid, void **Out)
{
    WRAPPER *Wrapper = (WRAPPER *)This;
    IXMLDOMSelection *Selection = Wrapper->Selection;
    IXSLTemplate *Template = Wrapper->Template;
    HRESULT hr = S_OK;

    *Out = NULL;
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IDispatch) || IsEqualIID(Iid, &IID_IXMLDOMNode))
        *Out = This;
    else if (IsEqualIID(Iid, &IID_IServiceProvider) && Wrapper->Mode != NO_PROVIDER)
        *Out = &Wrapper->IServiceProvider_iface;
    else
        hr = E_NOINTERFACE;
    if (hr == S_OK)
    {
        Wrapper->Refs++;
        return S_OK;
    }

    Wrapper->Selection = NULL;
    Wrapper->Template = NULL;
    if (Selection)
    {
        hr = IXMLDOMSelection_putref_context(Selection, Wrapper->Other);
        ok(hr == S_OK, "the other context gave 0x%lx\n", hr);
    }
    if (Template)
    {
        hr = IXSLTemplate_putref_stylesheet(Template, Wrapper->Other);
        ok(hr == S_OK, "the other stylesheet gave 0x%lx\n", hr);
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI Wrapper_AddRef(IXMLDOMNode *This)
{
    return ++((WRAPPER *)This)->Refs;
}

static ULONG WINAPI Wrapper_Release(IXMLDOMNode *This)
{
    return --((WRAPPER *)This)->Refs;
}

static IXMLDOMNodeVtbl s_WrapperVtbl = { Wrapper_QueryInterface, Wrapper_AddRef, Wrapper_Release };

static HRESULT WINAPI Provider_QueryInterface(IServiceProvider *This, REFIID Iid, void **Out)
{
    return Wrapper_QueryInterface(&FromProvider(This)->IXMLDOMNode_iface, Iid, Out);
}

static ULONG WINAPI Provider_AddRef(IServiceProvider *This)
{
    return ++FromProvider(This)->Refs;
}

static ULONG WINAPI Provider_Release(IServiceProvider *This)
{
    return --FromProvider(This)->Refs;
}

static HRESULT AskNode(IXMLDOMNode *Node, REFGUID Service, REFIID Iid, void **Out)
{
    IServiceProvider *Provider;
    HRESULT hr;

    *Out = NULL;
    hr = IXMLDOMNode_QueryInterface(Node, &IID_IServiceProvider, (void **)&Provider);
    if (FAILED(hr))
        return hr;
    hr = IServiceProvider_QueryService(Provider, Service, Iid, Out);
    IServiceProvider_Release(Provider);
    return hr;
}

static HRESULT WINAPI Provider_QueryService(IServiceProvider *This, REFGUID Service, REFIID Iid, void **Out)
{
    WRAPPER *Wrapper = FromProvider(This);
    IXMLDOMElement *Other;
    IUnknown *Stream;
    HRESULT hr;
    BSTR Name;

    Wrapper->Asked++;
    *Out = NULL;
    switch (Wrapper->Mode)
    {
        case HANDS_ON:
            return AskNode(Wrapper->Inside, Service, Iid, Out);

        case HANDS_READ_ON:
        case OWN_STREAM:
            hr = AskNode(Wrapper->Inside, Service, Iid, (void **)&Stream);
            if (FAILED(hr))
                return hr;
            if (Wrapper->Mode == HANDS_READ_ON && !Wrapper->Inner && IsEqualIID(Iid, &IID_ISequentialStream))
                Wrapper->Inner = (ISequentialStream *)Stream;
            else
                IUnknown_Release(Stream);
            if (Wrapper->Later)
                Wrapper->Inside = Wrapper->Later;
            if (Wrapper->LetsGo && Wrapper->LetsGo->Inside)
            {
                IXMLDOMNode_Release(Wrapper->LetsGo->Inside);
                Wrapper->LetsGo->Inside = NULL;
            }
            break;

        case LETS_GO:
            Name = SysAllocString(L"gone");
            hr = IXMLDOMDocument_createElement(Wrapper->Document, Name, &Other);
            SysFreeString(Name);
            if (FAILED(hr))
                return hr;
            hr = AskNode((IXMLDOMNode *)Other, Service, Iid, (void **)&Stream);
            IXMLDOMElement_Release(Other);
            if (FAILED(hr))
                return hr;
            IUnknown_Release(Stream);
            break;

        case DOES_NOT_ASK:
            break;

        default:
            return E_NOINTERFACE;
    }
    if (!IsEqualIID(Iid, &IID_ISequentialStream))
        return E_NOINTERFACE;
    *Out = &Wrapper->ISequentialStream_iface;
    Wrapper->Refs++;
    return S_OK;
}

static IServiceProviderVtbl s_ProviderVtbl =
{
    Provider_QueryInterface, Provider_AddRef, Provider_Release, Provider_QueryService
};

static HRESULT WINAPI Stream_QueryInterface(ISequentialStream *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_ISequentialStream))
        return E_NOINTERFACE;
    *Out = This;
    FromStream(This)->Refs++;
    return S_OK;
}

static ULONG WINAPI Stream_AddRef(ISequentialStream *This)
{
    return ++FromStream(This)->Refs;
}

static ULONG WINAPI Stream_Release(ISequentialStream *This)
{
    WRAPPER *Wrapper = FromStream(This);

    /* Nobody here keeps the stream, so this is the last reference to it */
    if (Wrapper->Inner)
        ISequentialStream_Release(Wrapper->Inner);
    Wrapper->Inner = NULL;
    return --Wrapper->Refs;
}

static HRESULT WINAPI Stream_Read(ISequentialStream *This, void *Data, ULONG Size, ULONG *Done)
{
    if (FromStream(This)->Inner)
        return ISequentialStream_Read(FromStream(This)->Inner, Data, Size, Done);
    if (Done)
        *Done = 0;
    return E_FAIL;
}

static HRESULT WINAPI Stream_Write(ISequentialStream *This, const void *Data, ULONG Size, ULONG *Done)
{
    return E_FAIL;
}

static ISequentialStreamVtbl s_StreamVtbl =
{
    Stream_QueryInterface, Stream_AddRef, Stream_Release, Stream_Read, Stream_Write
};

static IXMLDOMDocument *NewDocument(REFCLSID Class, PCWSTR Xml)
{
    IXMLDOMDocument *Document = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    HRESULT hr;
    BSTR Text;

    hr = CoCreateInstance(Class, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (FAILED(hr))
        return NULL;
    Text = SysAllocString(Xml);
    hr = IXMLDOMDocument_loadXML(Document, Text, &Loaded);
    SysFreeString(Text);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "loadXML gave 0x%lx\n", hr);
    return Document;
}

/* Takes the reference of the caller. The stream is there for every service, and gives nothing */
static void CheckProvider(PCSTR Name, IUnknown *Node)
{
    static const IID *const Others[] = { &IID_IStream, &IID_IUnknown, &IID_IXMLDOMNode };
    static const GUID *const Services[] = { &CLSID_Document60, &SID_Nobody };
    IServiceProvider *Provider = NULL;
    IUnknown *Identity, *Same;
    ISequentialStream *Stream;
    BYTE Data[16];
    ULONG Done;
    HRESULT hr;
    UINT i, j;

    ok(Node != NULL, "%s: no node\n", Name);
    if (!Node)
        return;
    hr = IUnknown_QueryInterface(Node, &IID_IServiceProvider, (void **)&Provider);
    ok(hr == S_OK && Provider, "%s: IServiceProvider gave 0x%lx\n", Name, hr);
    if (hr != S_OK)
    {
        IUnknown_Release(Node);
        return;
    }

    IUnknown_QueryInterface(Node, &IID_IUnknown, (void **)&Identity);
    IServiceProvider_QueryInterface(Provider, &IID_IUnknown, (void **)&Same);
    ok(Same == Identity, "%s: another object\n", Name);
    IUnknown_Release(Same);
    IUnknown_Release(Identity);

    for (i = 0; i < _countof(Services); i++)
    {
        for (j = 0; j < _countof(Others); j++)
        {
            Same = (IUnknown *)0xdeadbeef;
            hr = IServiceProvider_QueryService(Provider, Services[i], Others[j], (void **)&Same);
            ok(hr == E_NOINTERFACE && !Same, "%s, service %u, interface %u: 0x%lx, %p\n", Name, i, j, hr, Same);
        }

        Stream = NULL;
        hr = IServiceProvider_QueryService(Provider, Services[i], &IID_ISequentialStream, (void **)&Stream);
        ok(hr == S_OK && Stream, "%s, service %u: 0x%lx\n", Name, i, hr);
        if (hr != S_OK)
            continue;
        FillMemory(Data, sizeof(Data), 0x55);
        Done = 77;
        hr = ISequentialStream_Read(Stream, Data, sizeof(Data), &Done);
        ok(hr == E_FAIL && Done == 0, "%s, service %u: Read gave 0x%lx, %lu bytes\n", Name, i, hr, Done);
        for (j = 0; j < sizeof(Data) && Data[j] == 0x55; j++);
        ok(j == sizeof(Data), "%s, service %u: byte %u is written\n", Name, i, j);
        ISequentialStream_Release(Stream);
    }

    IServiceProvider_Release(Provider);
    IUnknown_Release(Node);
}

static void Test_Provider(void)
{
    static const PCSTR Names[] = { "text", "comment", "processing instruction", "CDATA section" };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r a=\"1\">x<!--c--><?p i?><![CDATA[d]]></r>");
    IXMLDOMElement *Root = NULL;
    IXMLDOMNamedNodeMap *Map = NULL;
    IXMLDOMNodeList *List = NULL;
    IUnknown *Node;
    BSTR Name;
    LONG i;

    if (!Document)
        return;
    IXMLDOMDocument_get_documentElement(Document, &Root);
    IXMLDOMElement_get_attributes(Root, &Map);
    IXMLDOMElement_get_childNodes(Root, &List);

    IXMLDOMDocument_AddRef(Document);
    CheckProvider("document", (IUnknown *)Document);
    Node = NULL;
    IXMLDOMNamedNodeMap_get_item(Map, 0, (IXMLDOMNode **)&Node);
    CheckProvider("attribute", Node);
    for (i = 0; i < (LONG)_countof(Names); i++)
    {
        Node = NULL;
        IXMLDOMNodeList_get_item(List, i, (IXMLDOMNode **)&Node);
        CheckProvider(Names[i], Node);
    }
    Node = NULL;
    IXMLDOMDocument_createDocumentFragment(Document, (IXMLDOMDocumentFragment **)&Node);
    CheckProvider("fragment", Node);
    Node = NULL;
    Name = SysAllocString(L"e");
    IXMLDOMDocument_createEntityReference(Document, Name, (IXMLDOMEntityReference **)&Node);
    SysFreeString(Name);
    CheckProvider("entity reference", Node);

    IXMLDOMNodeList_Release(List);
    IXMLDOMNamedNodeMap_Release(Map);
    CheckProvider("element", (IUnknown *)Root);
    IXMLDOMDocument_Release(Document);
}

static const struct
{
    PCSTR Name;
    PCWSTR Text;    /* of the document when it worked */
} s_Calls[] =
{
    { "appendChild", L"<r><a/><b/><n/></r>" },
    { "insertBefore, the new node", L"<r><n/><a/><b/></r>" },
    { "insertBefore, the node behind it", L"<r><m/><a/><b/></r>" },
    { "removeChild", L"<r><b/></r>" },
    { "replaceChild, the new node", L"<r><n/><b/></r>" },
    { "replaceChild, the old node", L"<r><m/><b/></r>" },
};

static void Test_Call(UINT Mode, UINT Call)
{
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, Mode };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r><a/><b/></r>");
    IXMLDOMNode *Wrapped = &Wrapper.IXMLDOMNode_iface, *First = NULL, *Result = NULL;
    IXMLDOMElement *Root = NULL, *New = NULL;
    HRESULT hr = E_NOTIMPL;
    VARIANT Before;
    BSTR Text;

    if (!Document)
        return;
    IXMLDOMDocument_get_documentElement(Document, &Root);
    IXMLDOMElement_get_firstChild(Root, &First);
    Text = SysAllocString(Call == 0 || Call == 1 || Call == 4 ? L"n" : L"m");
    IXMLDOMDocument_createElement(Document, Text, &New);
    SysFreeString(Text);

    Wrapper.Document = Document;
    /* The object is around the new node or around the first one */
    Wrapper.Inside = Call == 0 || Call == 1 || Call == 4 ? (IXMLDOMNode *)New : First;
    switch (Call)
    {
        case 0:
            hr = IXMLDOMElement_appendChild(Root, Wrapped, &Result);
            break;
        case 1:
            V_VT(&Before) = VT_UNKNOWN;
            V_UNKNOWN(&Before) = (IUnknown *)First;
            hr = IXMLDOMElement_insertBefore(Root, Wrapped, Before, &Result);
            break;
        case 2:
            V_VT(&Before) = VT_UNKNOWN;
            V_UNKNOWN(&Before) = (IUnknown *)Wrapped;
            hr = IXMLDOMElement_insertBefore(Root, (IXMLDOMNode *)New, Before, &Result);
            break;
        case 3:
            hr = IXMLDOMElement_removeChild(Root, Wrapped, &Result);
            break;
        case 4:
            hr = IXMLDOMElement_replaceChild(Root, Wrapped, First, &Result);
            break;
        case 5:
            hr = IXMLDOMElement_replaceChild(Root, (IXMLDOMNode *)New, Wrapped, &Result);
            break;
    }
    ok(Mode == HANDS_READ_ON ? hr == S_OK : FAILED(hr), "%s, %s: 0x%lx\n", s_Modes[Mode], s_Calls[Call].Name, hr);
    ok(Wrapper.Asked == (Mode != NO_PROVIDER), "%s, %s: asked %ld times\n", s_Modes[Mode], s_Calls[Call].Name, Wrapper.Asked);
    if (Result)
        IXMLDOMNode_Release(Result);

    Text = NULL;
    IXMLDOMElement_get_xml(Root, &Text);
    ok(Text && !lstrcmpW(Text, Mode == HANDS_READ_ON ? s_Calls[Call].Text : L"<r><a/><b/></r>"),
       "%s, %s: %S\n", s_Modes[Mode], s_Calls[Call].Name, Text);
    SysFreeString(Text);

    IXMLDOMElement_Release(New);
    IXMLDOMNode_Release(First);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument_Release(Document);
    ok(Wrapper.Refs == 1, "%s, %s: %ld references are left\n", s_Modes[Mode], s_Calls[Call].Name, Wrapper.Refs);
}

/* The answer is the one for the node inside. An object that hands the question on is not checked, version 6.0 of
   Windows takes it here, and only here */
static void Test_Validate(UINT Mode)
{
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, Mode };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r><a/><b/></r>");
    IXMLDOMDocument3 *Document3 = NULL;
    IXMLDOMParseError *Error = NULL;
    HRESULT hr;

    if (!Document)
        return;
    Wrapper.Document = Document;
    IXMLDOMDocument_get_documentElement(Document, (IXMLDOMElement **)&Wrapper.Inside);
    hr = IXMLDOMDocument_QueryInterface(Document, &IID_IXMLDOMDocument3, (void **)&Document3);
    ok(hr == S_OK, "no IXMLDOMDocument3, 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IXMLDOMDocument3_validateNode(Document3, Wrapper.Inside, &Error);
        ok(hr == S_FALSE, "validateNode gave 0x%lx\n", hr);
        if (Error)
            IXMLDOMParseError_Release(Error);
        Error = NULL;
        hr = IXMLDOMDocument3_validateNode(Document3, &Wrapper.IXMLDOMNode_iface, &Error);
        ok(Mode == HANDS_READ_ON ? hr == S_FALSE : FAILED(hr), "%s, validateNode: 0x%lx\n", s_Modes[Mode], hr);
        ok(Wrapper.Asked == (Mode != NO_PROVIDER), "%s, validateNode: asked %ld times\n", s_Modes[Mode], Wrapper.Asked);
        if (Error)
            IXMLDOMParseError_Release(Error);
        IXMLDOMDocument3_Release(Document3);
    }
    IXMLDOMNode_Release(Wrapper.Inside);
    IXMLDOMDocument_Release(Document);
    ok(Wrapper.Refs == 1, "%s, validateNode: %ld references are left\n", s_Modes[Mode], Wrapper.Refs);
}

static IXMLDOMNode *NewElement(IXMLDOMDocument *Document, PCWSTR Name)
{
    IXMLDOMElement *Element = NULL;
    BSTR Text = SysAllocString(Name);

    IXMLDOMDocument_createElement(Document, Text, &Element);
    SysFreeString(Text);
    return (IXMLDOMNode *)Element;
}

static void CheckText(PCSTR Name, IXMLDOMElement *Root, PCWSTR Expected)
{
    BSTR Text = NULL;

    IXMLDOMElement_get_xml(Root, &Text);
    ok(Text && !lstrcmpW(Text, Expected), "%s: %S\n", Name, Text);
    SysFreeString(Text);
}

/* The object would have the root of the tree inside for a second question */
static void Test_OtherNodeLater(void)
{
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r><a/><b/></r>");
    IXMLDOMNode *First = NULL, *New;
    IXMLDOMElement *Root = NULL;
    HRESULT hr;

    if (!Document)
        return;
    IXMLDOMDocument_get_documentElement(Document, &Root);
    IXMLDOMElement_get_firstChild(Root, &First);
    New = NewElement(Document, L"n");
    Wrapper.Inside = New;
    Wrapper.Later = (IXMLDOMNode *)Root;

    hr = IXMLDOMElement_replaceChild(Root, &Wrapper.IXMLDOMNode_iface, First, NULL);
    ok(hr == S_OK, "replaceChild gave 0x%lx\n", hr);
    ok(Wrapper.Asked == 1, "asked %ld times\n", Wrapper.Asked);
    CheckText("other node later", Root, L"<r><n/><b/></r>");

    IXMLDOMNode_Release(New);
    IXMLDOMNode_Release(First);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument_Release(Document);
    ok(Wrapper.Refs == 1, "%ld references are left\n", Wrapper.Refs);
}

/* The question to the second object releases the node of the first one */
static void Test_NodeReleasedMeanwhile(BOOL Replace)
{
    WRAPPER NewNode = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    WRAPPER OldNode = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r><a/><b/></r>");
    IXMLDOMElement *Root = NULL;
    IXMLDOMNode *First = NULL;
    VARIANT Before;
    HRESULT hr;

    if (!Document)
        return;
    IXMLDOMDocument_get_documentElement(Document, &Root);
    IXMLDOMElement_get_firstChild(Root, &First);
    NewNode.Inside = NewElement(Document, L"n");
    OldNode.Inside = First;
    OldNode.LetsGo = &NewNode;

    if (Replace)
    {
        hr = IXMLDOMElement_replaceChild(Root, &NewNode.IXMLDOMNode_iface, &OldNode.IXMLDOMNode_iface, NULL);
    }
    else
    {
        V_VT(&Before) = VT_UNKNOWN;
        V_UNKNOWN(&Before) = (IUnknown *)&OldNode.IXMLDOMNode_iface;
        hr = IXMLDOMElement_insertBefore(Root, &NewNode.IXMLDOMNode_iface, Before, NULL);
    }
    ok(hr == S_OK, "replace %d: 0x%lx\n", Replace, hr);
    ok(!NewNode.Inside, "replace %d: the node was not released\n", Replace);
    ok(NewNode.Asked == 1 && OldNode.Asked == 1, "replace %d: asked %ld and %ld times\n", Replace, NewNode.Asked, OldNode.Asked);
    CheckText("node released", Root, Replace ? L"<r><n/><b/></r>" : L"<r><n/><a/><b/></r>");

    IXMLDOMNode_Release(First);
    IXMLDOMElement_Release(Root);
    IXMLDOMDocument_Release(Document);
    ok(NewNode.Refs == 1 && OldNode.Refs == 1, "replace %d: %ld and %ld references are left\n", Replace, NewNode.Refs, OldNode.Refs);
}

/* A document of version 3.0 does not ask for the service of version 6.0 */
static void Test_Document30(void)
{
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document30, L"<r><a/><b/></r>");
    IXMLDOMDocument *Other = NewDocument(&CLSID_Document60, L"<r/>");
    IXMLDOMElement *Root = NULL;
    HRESULT hr;

    if (Document && Other)
    {
        IXMLDOMDocument_get_documentElement(Document, &Root);
        Wrapper.Inside = NewElement(Other, L"n");
        hr = IXMLDOMElement_appendChild(Root, &Wrapper.IXMLDOMNode_iface, NULL);
        ok(FAILED(hr), "appendChild gave 0x%lx\n", hr);
        ok(Wrapper.Asked == 0, "asked %ld times\n", Wrapper.Asked);
        CheckText("version 3.0", Root, L"<r><a/><b/></r>");
        IXMLDOMNode_Release(Wrapper.Inside);
        IXMLDOMElement_Release(Root);
        ok(Wrapper.Refs == 1, "%ld references are left\n", Wrapper.Refs);
    }
    if (Other)
        IXMLDOMDocument_Release(Other);
    if (Document)
        IXMLDOMDocument_Release(Document);
}

/* The context and the node that is matched are found as the nodes that change the tree. Version 3.0 asks nobody */
static void Test_Selection(UINT Mode, BOOL Version3)
{
    WRAPPER Context = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, Mode };
    WRAPPER Matched = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, Mode };
    IXMLDOMDocument *Document = NewDocument(Version3 ? &CLSID_Document30 : &CLSID_Document60, L"<r><a/><b><c/><c/><c/></b></r>");
    BOOL Taken = Mode == HANDS_READ_ON && !Version3, Asks = Mode != NO_PROVIDER && !Version3;
    IXMLDOMNode *Root = NULL, *Result = NULL, *Node = NULL;
    IXMLDOMSelection *Selection = NULL;
    IXMLDOMDocument2 *Document2 = NULL;
    IXMLDOMNodeList *List = NULL;
    LONG Length = -1;
    VARIANT Value;
    BSTR Text;
    HRESULT hr;

    if (!Document)
        return;
    IXMLDOMDocument_get_documentElement(Document, (IXMLDOMElement **)&Root);
    Context.Document = Matched.Document = Document;
    IXMLDOMNode_get_lastChild(Root, &Context.Inside);
    IXMLDOMNode_get_firstChild(Context.Inside, &Matched.Inside);
    hr = IXMLDOMDocument_QueryInterface(Document, &IID_IXMLDOMDocument2, (void **)&Document2);
    ok(hr == S_OK, "no IXMLDOMDocument2, 0x%lx\n", hr);
    if (hr == S_OK)
    {
        /* Version 3.0 has another language if nothing is said */
        Text = SysAllocString(L"SelectionLanguage");
        V_VT(&Value) = VT_BSTR;
        V_BSTR(&Value) = SysAllocString(L"XPath");
        hr = IXMLDOMDocument2_setProperty(Document2, Text, Value);
        ok(hr == S_OK, "setProperty gave 0x%lx\n", hr);
        VariantClear(&Value);
        SysFreeString(Text);
        IXMLDOMDocument2_Release(Document2);
    }
    Text = SysAllocString(L"*");
    hr = IXMLDOMNode_selectNodes(Root, Text, &List);
    SysFreeString(Text);
    ok(hr == S_OK, "selectNodes gave 0x%lx\n", hr);
    hr = IXMLDOMNodeList_QueryInterface(List, &IID_IXMLDOMSelection, (void **)&Selection);
    ok(hr == S_OK, "no IXMLDOMSelection, 0x%lx\n", hr);
    IXMLDOMNodeList_Release(List);
    if (hr == S_OK)
    {
        hr = IXMLDOMSelection_matches(Selection, &Matched.IXMLDOMNode_iface, &Result);
        ok(Taken ? hr == S_OK && Result : FAILED(hr) && !Result, "%s, %d, matches: 0x%lx, %p\n", s_Modes[Mode], Version3, hr, Result);
        if (!Taken)
            ok(hr == E_INVALIDARG, "%s, %d, matches: 0x%lx\n", s_Modes[Mode], Version3, hr);
        ok(Matched.Asked == Asks, "%s, %d, matches: asked %ld times\n", s_Modes[Mode], Version3, Matched.Asked);
        if (Result)
            IXMLDOMNode_Release(Result);

        hr = IXMLDOMSelection_putref_context(Selection, &Context.IXMLDOMNode_iface);
        ok(Taken ? hr == S_OK : FAILED(hr), "%s, %d, context: 0x%lx\n", s_Modes[Mode], Version3, hr);
        if (!Taken)
            ok(hr == E_INVALIDARG, "%s, %d, context: 0x%lx\n", s_Modes[Mode], Version3, hr);
        ok(Context.Asked == Asks, "%s, %d, context: asked %ld times\n", s_Modes[Mode], Version3, Context.Asked);

        /* An object that is refused changes nothing */
        IXMLDOMSelection_get_length(Selection, &Length);
        ok(Length == (Taken ? 3 : 2), "%s, %d, context: %ld nodes\n", s_Modes[Mode], Version3, Length);
        hr = IXMLDOMSelection_get_context(Selection, &Node);
        ok(hr == S_OK && Node, "%s, %d, get_context gave 0x%lx\n", s_Modes[Mode], Version3, hr);
        if (Node)
        {
            IXMLDOMNode_get_nodeName(Node, &Text);
            ok(!lstrcmpW(Text, Taken ? L"b" : L"r"), "%s, %d, the context is %S\n", s_Modes[Mode], Version3, Text);
            SysFreeString(Text);
            IXMLDOMNode_Release(Node);
        }
        IXMLDOMSelection_Release(Selection);
    }
    IXMLDOMNode_Release(Matched.Inside);
    IXMLDOMNode_Release(Context.Inside);
    IXMLDOMNode_Release(Root);
    ok(IXMLDOMDocument_Release(Document) == 0, "%s, %d, selection: the document is still there\n", s_Modes[Mode], Version3);
    ok(Context.Refs == 1 && Matched.Refs == 1, "%s, %d, selection: %ld and %ld references are left\n",
       s_Modes[Mode], Version3, Context.Refs, Matched.Refs);
}

/* For a stylesheet: node() returns the object, drop() releases the node inside, name() reads the first node of its argument */
typedef struct
{
    IDispatch IDispatch_iface;
    LONG Refs;
    WRAPPER *Wrapper;
} FUNCTIONS;

static HRESULT WINAPI Functions_QueryInterface(IDispatch *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_IDispatch))
        return E_NOINTERFACE;
    *Out = This;
    ((FUNCTIONS *)This)->Refs++;
    return S_OK;
}

static ULONG WINAPI Functions_AddRef(IDispatch *This)
{
    return ++((FUNCTIONS *)This)->Refs;
}

static ULONG WINAPI Functions_Release(IDispatch *This)
{
    return --((FUNCTIONS *)This)->Refs;
}

static HRESULT WINAPI Functions_GetTypeInfoCount(IDispatch *This, UINT *Count)
{
    *Count = 0;
    return S_OK;
}

static HRESULT WINAPI Functions_GetTypeInfo(IDispatch *This, UINT Index, LCID Lcid, ITypeInfo **Info)
{
    *Info = NULL;
    return DISP_E_BADINDEX;
}

static HRESULT WINAPI Functions_GetIDsOfNames(IDispatch *This, REFIID Iid, LPOLESTR *Names, UINT Count, LCID Lcid, DISPID *Ids)
{
    static const PCWSTR Known[] = { L"node", L"drop", L"name" };
    UINT i;

    for (i = 0; i < _countof(Known) && Count == 1; i++)
    {
        if (!lstrcmpW(Names[0], Known[i]))
        {
            Ids[0] = i + 1;
            return S_OK;
        }
    }
    Ids[0] = DISPID_UNKNOWN;
    return DISP_E_UNKNOWNNAME;
}

static HRESULT WINAPI Functions_Invoke(IDispatch *This, DISPID Id, REFIID Iid, LCID Lcid, WORD Flags, DISPPARAMS *Params,
                                       VARIANT *Result, EXCEPINFO *Info, UINT *Error)
{
    WRAPPER *Wrapper = ((FUNCTIONS *)This)->Wrapper;
    IXMLDOMNodeList *List = NULL;
    IXMLDOMNode *Node = NULL;

    if (!Result)
        return S_OK;
    V_VT(Result) = VT_BSTR;
    V_BSTR(Result) = NULL;
    switch (Id)
    {
        case 1:
            V_VT(Result) = VT_DISPATCH;
            V_DISPATCH(Result) = (IDispatch *)&Wrapper->IXMLDOMNode_iface;
            Wrapper->Refs++;
            break;
        case 2:
            if (Wrapper->Inside)
                IXMLDOMNode_Release(Wrapper->Inside);
            Wrapper->Inside = NULL;
            break;
        case 3:
            if (Params->cArgs == 1 && V_VT(&Params->rgvarg[0]) == VT_DISPATCH)
                IDispatch_QueryInterface(V_DISPATCH(&Params->rgvarg[0]), &IID_IXMLDOMNodeList, (void **)&List);
            if (List)
            {
                IXMLDOMNodeList_get_item(List, 0, &Node);
                IXMLDOMNodeList_Release(List);
            }
            if (Node)
            {
                IXMLDOMNode_get_nodeName(Node, &V_BSTR(Result));
                IXMLDOMNode_Release(Node);
            }
            break;
    }
    return S_OK;
}

static IDispatchVtbl s_FunctionsVtbl =
{
    Functions_QueryInterface, Functions_AddRef, Functions_Release, Functions_GetTypeInfoCount, Functions_GetTypeInfo,
    Functions_GetIDsOfNames, Functions_Invoke
};

/* The object is the input of a processor, or what a function of a stylesheet returns. Version 3.0 asks nobody */
static void Test_Processor(UINT Mode, BOOL Returned, BOOL Version3)
{
    static const WCHAR Sheet[] =
        L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform' xmlns:o='urn:o' exclude-result-prefixes='o'>"
        L"<xsl:output omit-xml-declaration='yes'/><xsl:param name='returned'/>"
        L"<xsl:template match='/'><xsl:choose><xsl:when test='$returned'><xsl:variable name='v' select='o:node()'/>"
        L"<t><xsl:copy-of select='$v'/><xsl:value-of select='o:drop()'/><xsl:value-of select='o:name($v)'/></t></xsl:when>"
        L"<xsl:otherwise><t><xsl:value-of select='count(//a)'/></t></xsl:otherwise></xsl:choose></xsl:template></xsl:stylesheet>";
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, Mode };
    FUNCTIONS Functions = { { &s_FunctionsVtbl }, 1, &Wrapper };
    IXMLDOMDocument *Style = NewDocument(Version3 ? &CLSID_FreeThreaded30 : &CLSID_FreeThreaded60, Sheet);
    const CLSID *Class = Version3 ? &CLSID_Document30 : &CLSID_Document60;
    IXMLDOMDocument *Document = NewDocument(Class, L"<r><a/><a/></r>"), *Other;
    BOOL Taken = Mode == HANDS_READ_ON && !Version3, Asks = Mode != NO_PROVIDER && !Version3;
    IXSLTemplate *Template = NULL;
    IXSLProcessor *Processor = NULL;
    VARIANT_BOOL Done = VARIANT_FALSE;
    PCSTR Name = Returned ? "returned" : "input";
    BSTR Text, Uri;
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(Version3 ? &CLSID_Template30 : &CLSID_Template60, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (!Style || !Document || hr != S_OK)
        return;
    hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Style);
    ok(hr == S_OK, "putref_stylesheet gave 0x%lx\n", hr);
    hr = IXSLTemplate_createProcessor(Template, &Processor);
    ok(hr == S_OK, "createProcessor gave 0x%lx\n", hr);

    Wrapper.Document = Document;
    if (Returned)
    {
        /* Only the object keeps this node and its document */
        Other = NewDocument(Class, L"<n/>");
        IXMLDOMDocument_get_documentElement(Other, (IXMLDOMElement **)&Wrapper.Inside);
        IXMLDOMDocument_Release(Other);
    }
    else
    {
        Wrapper.Inside = (IXMLDOMNode *)Document;
        IXMLDOMNode_AddRef(Wrapper.Inside);
    }
    V_VT(&Value) = VT_UNKNOWN;
    V_UNKNOWN(&Value) = Returned ? (IUnknown *)Document : (IUnknown *)&Wrapper.IXMLDOMNode_iface;
    hr = IXSLProcessor_put_input(Processor, Value);
    ok(hr == (Taken || Returned ? S_OK : E_INVALIDARG), "%s, %d, %s: put_input gave 0x%lx\n", s_Modes[Mode], Version3, Name, hr);
    Uri = SysAllocString(L"urn:o");
    hr = IXSLProcessor_addObject(Processor, &Functions.IDispatch_iface, Uri);
    ok(hr == S_OK, "addObject gave 0x%lx\n", hr);
    SysFreeString(Uri);
    if (Returned)
    {
        Text = SysAllocString(L"returned");
        V_VT(&Value) = VT_BSTR;
        V_BSTR(&Value) = SysAllocString(L"1");
        hr = IXSLProcessor_addParameter(Processor, Text, Value, NULL);
        ok(hr == S_OK, "addParameter gave 0x%lx\n", hr);
        VariantClear(&Value);
        SysFreeString(Text);
    }

    hr = IXSLProcessor_transform(Processor, &Done);
    /* A returned object that is refused ends the transform in version 3.0 of Windows with E_INVALIDARG */
    ok(Returned && Version3 ? FAILED(hr) : hr == (Taken ? S_OK : E_FAIL),
       "%s, %d, %s: transform gave 0x%lx\n", s_Modes[Mode], Version3, Name, hr);
    ok(Wrapper.Asked == Asks, "%s, %d, %s: asked %ld times\n", s_Modes[Mode], Version3, Name, Wrapper.Asked);
    if (hr == S_OK)
    {
        VariantInit(&Value);
        IXSLProcessor_get_output(Processor, &Value);
        ok(V_VT(&Value) == VT_BSTR && V_BSTR(&Value) &&
           !lstrcmpW(V_BSTR(&Value), Returned ? L"<t><n/>n</t>" : L"<t>2</t>"),
           "%s, %d, %s: output %S\n", s_Modes[Mode], Version3, Name, V_VT(&Value) == VT_BSTR ? V_BSTR(&Value) : L"none");
        VariantClear(&Value);
    }

    IXSLProcessor_Release(Processor);
    IXSLTemplate_Release(Template);
    IXMLDOMDocument_Release(Style);
    if (Wrapper.Inside)
        IXMLDOMNode_Release(Wrapper.Inside);
    ok(IXMLDOMDocument_Release(Document) == 0, "%s, %d, %s: the document is still there\n", s_Modes[Mode], Version3, Name);
    ok(Wrapper.Refs == 1 && Functions.Refs == 1, "%s, %d, %s: %ld and %ld references are left\n",
       s_Modes[Mode], Version3, Name, Wrapper.Refs, Functions.Refs);
}

/* A processor without an input */
static void Test_NoInput(BOOL Version3)
{
    IXMLDOMDocument *Style = NewDocument(Version3 ? &CLSID_FreeThreaded30 : &CLSID_FreeThreaded60,
        L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'><xsl:template match='/'><t/></xsl:template></xsl:stylesheet>");
    IXSLTemplate *Template = NULL;
    IXSLProcessor *Processor = NULL;
    VARIANT_BOOL Done = VARIANT_TRUE;
    LONG State = -1;
    HRESULT hr;

    hr = CoCreateInstance(Version3 ? &CLSID_Template30 : &CLSID_Template60, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (!Style || hr != S_OK)
        return;
    IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Style);
    hr = IXSLTemplate_createProcessor(Template, &Processor);
    ok(hr == S_OK, "createProcessor gave 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IXSLProcessor_get_readyState(Processor, &State);
        ok(hr == S_OK && State == 0, "no input, %d: readyState 0x%lx, %ld\n", Version3, hr, State);
        hr = IXSLProcessor_transform(Processor, &Done);
        ok(hr == E_FAIL && Done == VARIANT_FALSE, "no input, %d: transform gave 0x%lx, %d\n", Version3, hr, Done);
        State = -1;
        hr = IXSLProcessor_get_readyState(Processor, &State);
        ok(hr == S_OK && State == 0, "no input, %d: readyState behind it 0x%lx, %ld\n", Version3, hr, State);
        IXSLProcessor_Release(Processor);
    }
    IXSLTemplate_Release(Template);
    IXMLDOMDocument_Release(Style);
}

/* The object gives the selection another context while it is asked. Nobody else has the document of the old one */
static void Test_ContextChanges(BOOL Matches)
{
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    IXMLDOMDocument *Old = NewDocument(&CLSID_Document60, L"<r><a/><b/></r>");
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r><a/><b><c/><c/><c/></b></r>");
    IXMLDOMNode *Root = NULL, *Result = NULL;
    IXMLDOMSelection *Selection = NULL;
    IXMLDOMNodeList *List = NULL;
    LONG Length = -1;
    HRESULT hr;
    BSTR Text;

    if (!Old || !Document)
        return;
    IXMLDOMDocument_get_documentElement(Old, (IXMLDOMElement **)&Root);
    Text = SysAllocString(L"*");
    hr = IXMLDOMNode_selectNodes(Root, Text, &List);
    SysFreeString(Text);
    ok(hr == S_OK, "selectNodes gave 0x%lx\n", hr);
    hr = IXMLDOMNodeList_QueryInterface(List, &IID_IXMLDOMSelection, (void **)&Selection);
    ok(hr == S_OK, "no IXMLDOMSelection, 0x%lx\n", hr);
    IXMLDOMNodeList_Release(List);
    IXMLDOMNode_Release(Root);
    IXMLDOMDocument_Release(Old);

    Wrapper.Document = Document;
    IXMLDOMDocument_get_documentElement(Document, (IXMLDOMElement **)&Wrapper.Other);
    IXMLDOMNode_get_lastChild(Wrapper.Other, &Wrapper.Inside);
    Wrapper.Selection = Selection;
    if (Matches)
    {
        hr = IXMLDOMSelection_matches(Selection, &Wrapper.IXMLDOMNode_iface, &Result);
        ok(hr == S_OK && Result, "other context, matches: 0x%lx, %p\n", hr, Result);
        if (Result)
            IXMLDOMNode_Release(Result);
    }
    else
    {
        hr = IXMLDOMSelection_putref_context(Selection, &Wrapper.IXMLDOMNode_iface);
        ok(hr == S_OK, "other context, context: 0x%lx\n", hr);
    }
    ok(!Wrapper.Selection && Wrapper.Asked == 1, "other context, %d: asked %ld times\n", Matches, Wrapper.Asked);
    IXMLDOMSelection_get_length(Selection, &Length);
    ok(Length == (Matches ? 2 : 3), "other context, %d: %ld nodes\n", Matches, Length);

    IXMLDOMSelection_Release(Selection);
    IXMLDOMNode_Release(Wrapper.Inside);
    IXMLDOMNode_Release(Wrapper.Other);
    ok(IXMLDOMDocument_Release(Document) == 0, "other context, %d: the document is still there\n", Matches);
    ok(Wrapper.Refs == 1, "other context, %d: %ld references are left\n", Matches, Wrapper.Refs);
}

/* The input gives the template another stylesheet while it is asked. Nobody else has the old one */
static void Test_StylesheetChanges(void)
{
#define SHEET(Name) L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>" \
                    L"<xsl:output omit-xml-declaration='yes'/><xsl:template match='/'><" Name L"/></xsl:template></xsl:stylesheet>"
    WRAPPER Wrapper = { { &s_WrapperVtbl }, { &s_ProviderVtbl }, { &s_StreamVtbl }, 1, 0, HANDS_READ_ON };
    IXMLDOMDocument *Old = NewDocument(&CLSID_FreeThreaded60, SHEET(L"old"));
    IXMLDOMDocument *New = NewDocument(&CLSID_FreeThreaded60, SHEET(L"new"));
    IXMLDOMDocument *Document = NewDocument(&CLSID_Document60, L"<r/>");
#undef SHEET
    IXSLTemplate *Template = NULL;
    IXSLProcessor *Processor = NULL;
    VARIANT_BOOL Done = VARIANT_FALSE;
    VARIANT Value;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_Template60, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok(hr == S_OK, "CoCreateInstance gave 0x%lx\n", hr);
    if (!Old || !New || !Document || hr != S_OK)
        return;
    hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Old);
    ok(hr == S_OK, "putref_stylesheet gave 0x%lx\n", hr);
    IXMLDOMDocument_Release(Old);
    hr = IXSLTemplate_createProcessor(Template, &Processor);
    ok(hr == S_OK, "createProcessor gave 0x%lx\n", hr);

    Wrapper.Document = Document;
    Wrapper.Inside = (IXMLDOMNode *)Document;
    Wrapper.Other = (IXMLDOMNode *)New;
    Wrapper.Template = Template;
    V_VT(&Value) = VT_UNKNOWN;
    V_UNKNOWN(&Value) = (IUnknown *)&Wrapper.IXMLDOMNode_iface;
    hr = IXSLProcessor_put_input(Processor, Value);
    ok(hr == S_OK, "other stylesheet: put_input gave 0x%lx\n", hr);
    hr = IXSLProcessor_transform(Processor, &Done);
    ok(hr == S_OK, "other stylesheet: transform gave 0x%lx\n", hr);
    ok(!Wrapper.Template && Wrapper.Asked == 1, "other stylesheet: asked %ld times\n", Wrapper.Asked);
    if (hr == S_OK)
    {
        /* Which of the two it is does not matter here */
        VariantInit(&Value);
        IXSLProcessor_get_output(Processor, &Value);
        ok(V_VT(&Value) == VT_BSTR && V_BSTR(&Value) && (!lstrcmpW(V_BSTR(&Value), L"<new/>") || !lstrcmpW(V_BSTR(&Value), L"<old/>")),
           "other stylesheet: output %S\n", V_VT(&Value) == VT_BSTR ? V_BSTR(&Value) : L"none");
        VariantClear(&Value);
    }

    IXSLProcessor_Release(Processor);
    IXSLTemplate_Release(Template);
    ok(IXMLDOMDocument_Release(New) == 0, "other stylesheet: it is still there\n");
    ok(IXMLDOMDocument_Release(Document) == 0, "other stylesheet: the document is still there\n");
    ok(Wrapper.Refs == 1, "other stylesheet: %ld references are left\n", Wrapper.Refs);
}

START_TEST(NodeOfCaller)
{
    UINT Mode, Call;
    BOOL Version3;

    CoInitialize(NULL);
    Test_Provider();
    for (Mode = 0; Mode < MODES; Mode++)
        for (Call = 0; Call < _countof(s_Calls); Call++)
            Test_Call(Mode, Call);
    for (Mode = 0; Mode < MODES; Mode++)
        if (Mode != HANDS_ON)
            Test_Validate(Mode);
    for (Mode = 0; Mode < MODES; Mode++)
    {
        for (Version3 = FALSE; Version3 <= TRUE; Version3++)
        {
            /* Version 3.0 of Windows takes this one, but not by the service of version 6.0 */
            if (Mode == HANDS_ON && Version3)
                continue;
            Test_Selection(Mode, Version3);
            Test_Processor(Mode, TRUE, Version3);
            Test_Processor(Mode, FALSE, Version3);
        }
    }
    Test_NoInput(FALSE);
    Test_NoInput(TRUE);
    Test_ContextChanges(FALSE);
    Test_ContextChanges(TRUE);
    Test_StylesheetChanges();
    Test_OtherNodeLater();
    Test_NodeReleasedMeanwhile(FALSE);
    Test_NodeReleasedMeanwhile(TRUE);
    Test_Document30();
    CoUninitialize();
}

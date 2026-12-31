/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An interface applications ask MSXML 6.0 nodes for: the nodes of a 6.0 document have it,
 *              its pointer is the one for IUnknown, but for the document. Node lists, attribute maps
 *              and everything of 3.0 do not have it.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml2.h>

static const CLSID CLSID_Document30 = { 0xF5078F32, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID CLSID_Document60 = { 0x88D96A05, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
static const IID IID_Asked = { 0x88D96A02, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
/* made for this test, nobody has it */
static const IID IID_Nobody = { 0x5B0F3C61, 0x7D2E, 0x4A95, { 0x8E, 0x13, 0x42, 0xC7, 0x90, 0x6A, 0x1F, 0xD8 } };

static ULONG References(IUnknown *Object)
{
    IUnknown_AddRef(Object);
    return IUnknown_Release(Object);
}

/* Takes the reference of the caller */
static void Ask(PCSTR Version, PCSTR Name, IUnknown *Object, BOOL Has, BOOL IsIdentity)
{
    IUnknown *Asked, *Identity, *Again, *Other;
    ULONG Before;
    HRESULT hr;

    ok(Object != NULL, "%s, %s: no object\n", Version, Name);
    if (!Object)
        return;

    Before = References(Object);

    Other = (IUnknown *)0xdeadbeef;
    hr = IUnknown_QueryInterface(Object, &IID_Nobody, (void **)&Other);
    ok(hr == E_NOINTERFACE && !Other, "%s, %s: unknown id gave 0x%lx, %p\n", Version, Name, hr, Other);

    Asked = (IUnknown *)0xdeadbeef;
    hr = IUnknown_QueryInterface(Object, &IID_Asked, (void **)&Asked);
    ok(hr == (Has ? S_OK : E_NOINTERFACE), "%s, %s: asked id gave 0x%lx\n", Version, Name, hr);
    if (FAILED(hr))
    {
        ok(Asked == NULL, "%s, %s: pointer %p\n", Version, Name, Asked);
    }
    else
    {
        ok(References(Object) == Before + 1, "%s, %s: %lu references, before %lu\n", Version, Name, References(Object), Before);

        hr = IUnknown_QueryInterface(Object, &IID_IUnknown, (void **)&Identity);
        ok(hr == S_OK, "%s, %s: IUnknown gave 0x%lx\n", Version, Name, hr);
        ok((Asked == Identity) == IsIdentity, "%s, %s: pointer %p, IUnknown %p\n", Version, Name, Asked, Identity);

        /* It belongs to the same object */
        hr = IUnknown_QueryInterface(Asked, &IID_IUnknown, (void **)&Again);
        ok(hr == S_OK && Again == Identity, "%s, %s: 0x%lx, %p instead of %p\n", Version, Name, hr, Again, Identity);
        IUnknown_Release(Again);
        IUnknown_Release(Identity);

        IUnknown_AddRef(Asked);
        ok(References(Object) == Before + 2, "%s, %s: %lu references, before %lu\n", Version, Name, References(Object), Before);
        IUnknown_Release(Asked);
        IUnknown_Release(Asked);
    }
    ok(References(Object) == Before, "%s, %s: %lu references at the end, before %lu\n", Version, Name, References(Object), Before);
    IUnknown_Release(Object);
}

/* The IUnknown of a node is always the same, and not the pointer of its other interfaces */
static void CheckIdentity(PCSTR Version, PCSTR Name, IXMLDOMNode *Node)
{
    IUnknown *Unknown = NULL, *Again = NULL, *Dispatch = NULL, *Back = NULL;
    HRESULT hr;

    if (!Node)
        return;

    hr = IXMLDOMNode_QueryInterface(Node, &IID_IUnknown, (void **)&Unknown);
    ok(hr == S_OK && Unknown != (IUnknown *)Node, "%s, %s: IUnknown 0x%lx, %p, node %p\n", Version, Name, hr, Unknown, Node);
    hr = IXMLDOMNode_QueryInterface(Node, &IID_IDispatch, (void **)&Dispatch);
    ok(hr == S_OK && Dispatch == (IUnknown *)Node, "%s, %s: IDispatch 0x%lx, %p, node %p\n", Version, Name, hr, Dispatch, Node);
    if (Unknown && Dispatch)
    {
        hr = IUnknown_QueryInterface(Dispatch, &IID_IUnknown, (void **)&Again);
        ok(hr == S_OK && Again == Unknown, "%s, %s: IUnknown 0x%lx, %p, before %p\n", Version, Name, hr, Again, Unknown);
        hr = IUnknown_QueryInterface(Unknown, &IID_IXMLDOMNode, (void **)&Back);
        ok(hr == S_OK && Back == (IUnknown *)Node, "%s, %s: IXMLDOMNode 0x%lx, %p, node %p\n", Version, Name, hr, Back, Node);
    }
    if (Back)
        IUnknown_Release(Back);
    if (Again)
        IUnknown_Release(Again);
    if (Dispatch)
        IUnknown_Release(Dispatch);
    if (Unknown)
        IUnknown_Release(Unknown);
}

static void TestVersion(PCSTR Version, const CLSID *Class, BOOL Has)
{
    static const PCSTR Names[] = { "text", "comment", "processing instruction", "CDATA section" };
    IXMLDOMDocument *Document;
    IXMLDOMElement *Element = NULL;
    IXMLDOMNamedNodeMap *Map = NULL;
    IXMLDOMNodeList *List = NULL;
    IXMLDOMDocumentFragment *Fragment = NULL;
    IXMLDOMEntityReference *Reference = NULL;
    IXMLDOMNode *Node;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    HRESULT hr;
    BSTR Text;
    LONG i;

    hr = CoCreateInstance(Class, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Document);
    ok(hr == S_OK, "%s: CoCreateInstance gave 0x%lx\n", Version, hr);
    if (FAILED(hr))
        return;

    Text = SysAllocString(L"<r a=\"1\">x<!--c--><?p i?><![CDATA[d]]></r>");
    hr = IXMLDOMDocument_loadXML(Document, Text, &Loaded);
    SysFreeString(Text);
    ok(hr == S_OK && Loaded == VARIANT_TRUE, "%s: loadXML gave 0x%lx\n", Version, hr);

    IXMLDOMDocument_AddRef(Document);
    Ask(Version, "document", (IUnknown *)Document, Has, FALSE);

    hr = IXMLDOMDocument_get_documentElement(Document, &Element);
    ok(hr == S_OK && Element, "%s: get_documentElement gave 0x%lx\n", Version, hr);
    if (Element)
    {
        IXMLDOMElement_get_attributes(Element, &Map);
        Node = NULL;
        if (Map)
            IXMLDOMNamedNodeMap_get_item(Map, 0, &Node);
        CheckIdentity(Version, "attribute", Node);
        Ask(Version, "attribute", (IUnknown *)Node, Has, TRUE);
        Ask(Version, "attribute map", (IUnknown *)Map, FALSE, FALSE);

        IXMLDOMElement_get_childNodes(Element, &List);
        for (i = 0; i < (LONG)_countof(Names); i++)
        {
            Node = NULL;
            if (List)
                IXMLDOMNodeList_get_item(List, i, &Node);
            CheckIdentity(Version, Names[i], Node);
            Ask(Version, Names[i], (IUnknown *)Node, Has, TRUE);
        }
        Ask(Version, "node list", (IUnknown *)List, FALSE, FALSE);
        CheckIdentity(Version, "element", (IXMLDOMNode *)Element);
        Ask(Version, "element", (IUnknown *)Element, Has, TRUE);
    }

    IXMLDOMDocument_createDocumentFragment(Document, &Fragment);
    CheckIdentity(Version, "fragment", (IXMLDOMNode *)Fragment);
    Ask(Version, "fragment", (IUnknown *)Fragment, Has, TRUE);

    Text = SysAllocString(L"e");
    IXMLDOMDocument_createEntityReference(Document, Text, &Reference);
    SysFreeString(Text);
    CheckIdentity(Version, "entity reference", (IXMLDOMNode *)Reference);
    ok(Reference != NULL, "%s: no entity reference\n", Version);
    if (Reference)
        IXMLDOMEntityReference_Release(Reference);

    IXMLDOMDocument_Release(Document);
}

START_TEST(NodeInterface)
{
    CoInitialize(NULL);
    TestVersion("6.0", &CLSID_Document60, TRUE);
    TestVersion("3.0", &CLSID_Document30, FALSE);
    CoUninitialize();
}

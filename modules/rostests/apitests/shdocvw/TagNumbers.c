/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The numbers and names of HTML tags of IMarkupServices
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <mshtml.h>
#include <shlwapi.h>

/* By number, from TAGID_NULL on */
static const PCWSTR s_Names[] =
{
    L"", L"", L"A", L"ACRONYM", L"ADDRESS", L"APPLET", L"AREA", L"B", L"BASE", L"BASEFONT", L"BDO", L"BGSOUND", L"BIG", L"BLINK",
    L"BLOCKQUOTE", L"BODY", L"BR", L"BUTTON", L"CAPTION", L"CENTER", L"CITE", L"CODE", L"COL", L"COLGROUP", L"COMMENT", L"!", L"DD", L"DEL",
    L"DFN", L"DIR", L"DIV", L"DL", L"DT", L"EM", L"EMBED", L"FIELDSET", L"FONT", L"FORM", L"FRAME", L"FRAMESET", L"", L"H1", L"H2", L"H3",
    L"H4", L"H5", L"H6", L"HEAD", L"HR", L"HTML", L"I", L"IFRAME", L"IMG", L"INPUT", L"INS", L"KBD", L"LABEL", L"LEGEND", L"LI", L"LINK",
    L"LISTING", L"MAP", L"MARQUEE", L"MENU", L"META", L"NEXTID", L"NOBR", L"NOEMBED", L"NOFRAMES", L"NOSCRIPT", L"OBJECT", L"OL", L"OPTION",
    L"P", L"PARAM", L"PLAINTEXT", L"PRE", L"Q", L"RP", L"RT", L"RUBY", L"S", L"SAMP", L"SCRIPT", L"SELECT", L"SMALL", L"SPAN", L"STRIKE",
    L"STRONG", L"STYLE", L"SUB", L"SUP", L"TABLE", L"TBODY", L"", L"TD", L"TEXTAREA", L"TFOOT", L"TH", L"THEAD", L"TITLE", L"TR", L"TT",
    L"U", L"UL", L"VAR", L"WBR", L"XMP", L"", L"OPTGROUP", L"ABBR"
};

/* Without the engine the document would ask to download one and wait for a click */
static BOOL IsEngineMissing(void)
{
    WCHAR szPath[MAX_PATH];

    if (!is_reactos())
        return FALSE;
    GetSystemDirectoryW(szPath, _countof(szPath));
    PathAppendW(szPath, L"gecko\\2.47.4\\wine_gecko\\VERSION");
    return GetFileAttributesW(szPath) == INVALID_FILE_ATTRIBUTES;
}

static BOOL WaitForDocument(IHTMLDocument2 *Doc)
{
    DWORD dwStart = GetTickCount();
    BOOL bComplete = FALSE;
    BSTR State;
    MSG msg;

    while (!bComplete && GetTickCount() - dwStart < 20000)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (IHTMLDocument2_get_readyState(Doc, &State) == S_OK && State)
        {
            bComplete = !wcscmp(State, L"complete");
            SysFreeString(State);
        }
        if (!bComplete)
            MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }
    return bComplete;
}

static IHTMLElement *GetElement(IHTMLDocument2 *Doc, PCWSTR Name)
{
    BSTR Id = SysAllocString(Name);
    IHTMLElement *Element = NULL;
    IHTMLDocument3 *Doc3;

    IHTMLDocument2_QueryInterface(Doc, &IID_IHTMLDocument3, (void **)&Doc3);
    IHTMLDocument3_getElementById(Doc3, Id, &Element);
    IHTMLDocument3_Release(Doc3);
    SysFreeString(Id);
    ok(Element != NULL, "no element %S\n", Name);
    return Element;
}

static void TestTags(IHTMLDocument2 *Doc)
{
    static const struct { PCWSTR Name; ELEMENT_TAG_ID Id; } s_Ids[] =
    {
        { L"p", TAGID_P }, { L"P", TAGID_P }, { L"body", TAGID_BODY }, { L"html", TAGID_HTML },
        { L"!", TAGID_NULL }, { L"own", TAGID_NULL }, { L"x:own", TAGID_NULL }, { L"", TAGID_NULL },
    };
    IMarkupServices *Services;
    IHTMLElement *Element;
    ELEMENT_TAG_ID Id;
    BSTR Name;
    HRESULT hr;
    UINT i;

    IHTMLDocument2_QueryInterface(Doc, &IID_IMarkupServices, (void **)&Services);
    for (i = 0; i < _countof(s_Names); i++)
    {
        Name = NULL;
        hr = IMarkupServices_GetNameForTagID(Services, i, &Name);
        ok(hr == S_OK && !wcscmp(Name ? Name : L"", s_Names[i]), "%u: GetNameForTagID 0x%lx %S\n", i, hr, Name ? Name : L"(null)");
        SysFreeString(Name);
        if (!s_Names[i][0])
            continue;

        Element = NULL;
        hr = IMarkupServices_CreateElement(Services, i, NULL, &Element);
        if (i == TAGID_COMMENT_RAW && hr == E_NOTIMPL && is_reactos())
            continue;
        ok(hr == S_OK && Element, "%u: CreateElement returned 0x%lx\n", i, hr);
        if (!Element)
            continue;
        Name = NULL;
        hr = IHTMLElement_get_tagName(Element, &Name);
        ok(hr == S_OK && Name && !wcscmp(Name, s_Names[i]), "%u: the element is 0x%lx %S\n", i, hr, Name ? Name : L"(null)");
        SysFreeString(Name);
        Id = TAGID_COUNT;
        hr = IMarkupServices_GetElementTagId(Services, Element, &Id);
        ok(hr == S_OK && Id == i, "%u: GetElementTagId 0x%lx %d\n", i, hr, Id);
        IHTMLElement_Release(Element);
    }

    for (i = 0; i < _countof(s_Ids); i++)
    {
        Name = SysAllocString(s_Ids[i].Name);
        Id = TAGID_COUNT;
        hr = IMarkupServices_GetTagIDForName(Services, Name, &Id);
        ok(hr == S_OK && Id == s_Ids[i].Id, "%S: GetTagIDForName 0x%lx %d\n", s_Ids[i].Name, hr, Id);
        SysFreeString(Name);
    }

    Element = GetElement(Doc, L"x");
    if (Element)
    {
        Id = TAGID_COUNT;
        hr = IMarkupServices_GetElementTagId(Services, Element, &Id);
        ok(hr == S_OK && Id == TAGID_SPAN, "element of the page: GetElementTagId 0x%lx %d\n", hr, Id);
        IHTMLElement_Release(Element);
    }
    IMarkupServices_Release(Services);
}

START_TEST(TagNumbers)
{
    IPersistStreamInit *Init;
    IHTMLElement *Body = NULL;
    IHTMLDocument2 *Doc;
    BSTR Html;
    HRESULT hr;

    if (IsEngineMissing())
    {
        skip("No HTML engine\n");
        return;
    }
    OleInitialize(NULL);
    hr = CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER, &IID_IHTMLDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        IHTMLDocument2_QueryInterface(Doc, &IID_IPersistStreamInit, (void **)&Init);
        hr = IPersistStreamInit_InitNew(Init);
        ok(hr == S_OK, "InitNew returned 0x%lx\n", hr);
        ok(WaitForDocument(Doc), "the empty page is not complete\n");
        IPersistStreamInit_Release(Init);

        IHTMLDocument2_get_body(Doc, &Body);
        ok(Body != NULL, "no body\n");
        if (Body)
        {
            Html = SysAllocString(L"<p>one <span id=\"x\">two</span></p>");
            hr = IHTMLElement_put_innerHTML(Body, Html);
            ok(hr == S_OK, "put_innerHTML returned 0x%lx\n", hr);
            SysFreeString(Html);
            IHTMLElement_Release(Body);
            TestTags(Doc);
        }
        IHTMLDocument2_Release(Doc);
    }
    OleUninitialize();
}

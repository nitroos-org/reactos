/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A style sheet takes a text with several rules
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <mshtml.h>
#include <shlwapi.h>

static const struct
{
    PCWSTR Text;
    LONG Rules;    /* -1: not asked, this system counts in another way */
    PCWSTR Last;   /* The element of the last rule */
    PCWSTR Margin; /* and its margin */
    BOOL Own;      /* What this system answers; not known for others */
} s_Texts[] =
{
    { L".a { margin-right: 1px; }", 1, L"a", L"1px" },
    { L".a { margin-right: 1px; }\n.b { margin-right: 2px; }", 2, L"b", L"2px" },
    { L".a{margin-right:1px}.b{margin-right:2px}.c{margin-right:3px}", 3, L"c", L"3px" },
    { L"/* .x{} */ .a { margin-right: 1px; } /* } */ .b { margin-right: 2px; } /* end */ \r\n", 2, L"b", L"2px" },
    { L".a { /* } */ margin-right: 1px; } .b { margin-right: 2px; }", 2, L"b", L"2px" },
    { L".a { font-family: \"}\"; } .b { font-family: 'x\\'}'; } .c { margin-right: 3px; }", 3, L"c", L"3px" },
    { L".a { unknown__name:1; } .b { unknown__name:1; margin-right: 2px; }", 2, L"b", L"2px" },
    { L".a { margin-right: 1px; } .b { margin-right: 2px;", 2, L"b", L"2px" },
    { L".a { font-family: \"x\\\r\n}\"; margin-right: 1px; }", 1, L"a", L"1px" },
    { L".a { font-family: \"x\\\r\n}\"; } .b { font-family: 'x\\\n}'; margin-right: 2px; }", 2, L"b", L"2px" },
    { L"", 0 },
    { L".a{background:url(x}y);margin-right:1px}", 1, L"a", L"1px", TRUE },
    { L".a{background:url(x}y)}.b{background:URL( /*\\)}{ );margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L".a{background:url( \"x)}\" )}.b{margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L"@media all { .a { margin-right: 1px; } .b { margin-right: 2px; } } .c { margin-right: 3px; }", -1, L"c", L"3px" },
    { L"@import url(about:blank);.a{margin-right:1px}.b{margin-right:2px}", 3, L"b", L"2px", TRUE },
    /* What cannot be read is left out, the rules before and after it stay */
    { L" ", 0 },
    { L"/* only this */", 0 },
    { L"}", 0 },
    { L"{", -1 },
    { L"nonsense", 0 },
    { L".a{margin-right:1px} } .b{margin-right:2px}", 2, L"b", L"2px" },
    { L"} .a{margin-right:1px} .b{margin-right:2px}", 2, L"a", L"1px" },
    { L".a{margin-right:1px} .b,,{margin-right:2px} .c{margin-right:3px}", -1, L"c", L"3px" },
    { L".a{margin-right:1px}; .b{margin-right:2px}", 2, L"b", L"2px" },
    { L".a{margin-right:1px} .b{margin-right:2px} nonsense", 2, L"a", L"1px" },
    { L"<!-- .a{margin-right:1px} .b{margin-right:2px} -->", 2, L"b", L"2px" },
    /* A brace inside parentheses or brackets belongs to them */
    { L".a{x:(});margin-right:1px}", 1, L"a", L"1px", TRUE },
    { L".a{x:[}];margin-right:1px}", 1, L"a", L"1px", TRUE },
    { L".a{x:f(1;2}3);margin-right:1px} .b{margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L".a{x:([)}]);margin-right:1px} .b{margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L"@media all { .a{background:url(x}y.png);margin-right:1px} }", 1, L"a", L"1px", TRUE },
    /* The name url with escaped letters */
    { L".a{background:u\\72l(x\"y)} .b{margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L".a{background:\\75 \\000052\\l(x'}y);margin-right:1px} .b{margin-right:2px}", 2, L"a", L"1px", TRUE },
    { L".a{background:u\\72 l( \"x)}\" )} .b{margin-right:2px}", 2, L"b", L"2px", TRUE },
    { L".a{x:u\\72lx(\")}\");margin-right:1px} .b{margin-right:2px}", 2, L"a", L"1px", TRUE },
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

static HRESULT PutText(IHTMLStyleSheet *Sheet, PCWSTR Text)
{
    BSTR bstr = SysAllocString(Text);
    HRESULT hr = IHTMLStyleSheet_put_cssText(Sheet, bstr);

    SysFreeString(bstr);
    return hr;
}

static LONG CountRules(IHTMLStyleSheet *Sheet)
{
    IHTMLStyleSheetRulesCollection *Rules = NULL;
    LONG cRules = -1;

    if (IHTMLStyleSheet_get_rules(Sheet, &Rules) != S_OK || !Rules)
        return -1;
    IHTMLStyleSheetRulesCollection_get_length(Rules, &cRules);
    IHTMLStyleSheetRulesCollection_Release(Rules);
    return cRules;
}

static void CheckMargin(IHTMLDocument2 *Doc, UINT i)
{
    BSTR Id = SysAllocString(s_Texts[i].Last);
    IHTMLCurrentStyle *Style = NULL;
    IHTMLElement2 *Element2;
    IHTMLElement *Element = NULL;
    IHTMLDocument3 *Doc3;
    VARIANT Margin;

    VariantInit(&Margin);
    IHTMLDocument2_QueryInterface(Doc, &IID_IHTMLDocument3, (void **)&Doc3);
    IHTMLDocument3_getElementById(Doc3, Id, &Element);
    IHTMLDocument3_Release(Doc3);
    SysFreeString(Id);
    if (Element)
    {
        IHTMLElement_QueryInterface(Element, &IID_IHTMLElement2, (void **)&Element2);
        IHTMLElement2_get_currentStyle(Element2, &Style);
        IHTMLElement2_Release(Element2);
        IHTMLElement_Release(Element);
    }
    if (Style)
    {
        IHTMLCurrentStyle_get_marginRight(Style, &Margin);
        IHTMLCurrentStyle_Release(Style);
    }
    ok(V_VT(&Margin) == VT_BSTR && V_BSTR(&Margin) && !wcscmp(V_BSTR(&Margin), s_Texts[i].Margin),
       "%u: the margin of %S is %S\n", i, s_Texts[i].Last, V_VT(&Margin) == VT_BSTR && V_BSTR(&Margin) ? V_BSTR(&Margin) : L"(null)");
    VariantClear(&Margin);
}

static void TestTexts(IHTMLDocument2 *Doc, IHTMLStyleSheet *Sheet)
{
    LONG cRules;
    HRESULT hr;
    UINT i;

    for (i = 0; i < _countof(s_Texts); i++)
    {
        if (s_Texts[i].Own && !is_reactos())
            continue;
        hr = PutText(Sheet, s_Texts[i].Text);
        ok(hr == S_OK, "%u: put_cssText returned 0x%lx\n", i, hr);
        cRules = CountRules(Sheet);
        ok(cRules == s_Texts[i].Rules || s_Texts[i].Rules == -1, "%u: %ld rules\n", i, cRules);
        if (s_Texts[i].Last)
            CheckMargin(Doc, i);
    }
}

START_TEST(StyleSheetText)
{
    IPersistStreamInit *Init;
    IHTMLStyleSheet *Sheet = NULL;
    IHTMLElement *Body = NULL;
    IHTMLDocument2 *Doc;
    BSTR Address, Html;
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
            Html = SysAllocString(L"<p id=\"a\" class=\"a\">a</p><p id=\"b\" class=\"b\">b</p><p id=\"c\" class=\"c\">c</p>");
            hr = IHTMLElement_put_innerHTML(Body, Html);
            ok(hr == S_OK, "put_innerHTML returned 0x%lx\n", hr);
            SysFreeString(Html);
            IHTMLElement_Release(Body);
        }

        Address = SysAllocString(L"");
        hr = IHTMLDocument2_createStyleSheet(Doc, Address, -1, &Sheet);
        SysFreeString(Address);
        ok(hr == S_OK && Sheet, "createStyleSheet returned 0x%lx\n", hr);
        if (hr == S_OK && Sheet)
        {
            TestTexts(Doc, Sheet);
            IHTMLStyleSheet_Release(Sheet);
        }
        IHTMLDocument2_Release(Doc);
    }
    OleUninitialize();
}

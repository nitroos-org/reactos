/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Attributes of a style with names of the page's own
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <mshtml.h>
#include <shlwapi.h>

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

static void Put(IHTMLStyle *Style, PCWSTR Name, PCWSTR Text)
{
    BSTR bstr = SysAllocString(Name);
    VARIANT Value;
    HRESULT hr;

    V_VT(&Value) = VT_BSTR;
    V_BSTR(&Value) = SysAllocString(Text);
    hr = IHTMLStyle_setAttribute(Style, bstr, Value, 1);
    ok(hr == S_OK, "setAttribute %S returned 0x%lx\n", Name, hr);
    VariantClear(&Value);
    SysFreeString(bstr);
}

#define CHECK(Style, Interface, Name, Flags, Text) \
    do { \
        BSTR bstr = SysAllocString(Name); \
        VARIANT Value; \
        HRESULT hr; \
        V_VT(&Value) = VT_ERROR; \
        hr = Interface##_getAttribute(Style, bstr, Flags, &Value); \
        CheckValue(__LINE__, hr, &Value, Text); \
        SysFreeString(bstr); \
    } while (0)

static void CheckValue(int Line, HRESULT hr, VARIANT *Value, PCWSTR Text)
{
    ok_(__FILE__, Line)(hr == S_OK, "getAttribute returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    if (Text)
        ok_(__FILE__, Line)(V_VT(Value) == VT_BSTR && !wcscmp(V_BSTR(Value), Text), "type %u\n", V_VT(Value));
    else
        ok_(__FILE__, Line)(V_VT(Value) == VT_NULL, "type %u\n", V_VT(Value));
    VariantClear(Value);
}

static void TestNames(IHTMLDocument2 *Doc)
{
    IHTMLStyle *Style = NULL, *Runtime = NULL;
    IHTMLCurrentStyle *Current = NULL;
    IHTMLElement2 *Element2;
    IHTMLElement *Element;

    Element = GetElement(Doc, L"x");
    if (!Element)
        return;
    IHTMLElement_get_style(Element, &Style);
    IHTMLElement_QueryInterface(Element, &IID_IHTMLElement2, (void **)&Element2);
    IHTMLElement2_get_runtimeStyle(Element2, &Runtime);
    IHTMLElement2_get_currentStyle(Element2, &Current);
    IHTMLElement2_Release(Element2);
    IHTMLElement_Release(Element);
    ok(Style && Runtime && Current, "a style is missing\n");
    if (Style && Runtime && Current)
    {
        CHECK(Style, IHTMLStyle, L"other__name", 0, NULL);
        CHECK(Style, IHTMLStyle, L"other__name", 1, NULL);
        CHECK(Runtime, IHTMLStyle, L"other__name", 0, NULL);
        CHECK(Runtime, IHTMLStyle, L"other__name", 1, NULL);

        Put(Style, L"style__name", L"value");
        CHECK(Style, IHTMLStyle, L"style__name", 0, L"value");
        CHECK(Style, IHTMLStyle, L"style__name", 1, L"value");
        CHECK(Runtime, IHTMLStyle, L"style__name", 0, NULL);
        CHECK(Current, IHTMLCurrentStyle, L"style__name", 0, L"value");
        CHECK(Current, IHTMLCurrentStyle, L"style__name", 1, L"value");

        Put(Runtime, L"runtime__name", L"value");
        CHECK(Style, IHTMLStyle, L"runtime__name", 0, NULL);
        CHECK(Runtime, IHTMLStyle, L"runtime__name", 0, L"value");
        CHECK(Runtime, IHTMLStyle, L"runtime__name", 1, L"value");
        CHECK(Runtime, IHTMLStyle, L"RUNTIME__NAME", 0, L"value");
        CHECK(Runtime, IHTMLStyle, L"RUNTIME__NAME", 1, NULL);
        CHECK(Current, IHTMLCurrentStyle, L"runtime__name", 0, L"value");

        /* A style is still a style */
        Put(Style, L"marginRight", L"3px");
        CHECK(Style, IHTMLStyle, L"marginright", 1, L"3px");

        /* The value of zoom is kept beside the other styles */
        Put(Style, L"zoom", L"2");
        CHECK(Style, IHTMLStyle, L"zoom", 0, L"2");
        CHECK(Style, IHTMLStyle, L"zoom", 1, L"2");
        Put(Style, L"zoom", L"150%");
        CHECK(Style, IHTMLStyle, L"ZOOM", 0, L"150%");
        CHECK(Style, IHTMLStyle, L"zoom", 1, L"150%");
        Put(Style, L"zoom", L"normal");
        CHECK(Style, IHTMLStyle, L"zoom", 0, L"normal");
        CHECK(Style, IHTMLStyle, L"zoom", 1, L"normal");
    }
    if (Current)
        IHTMLCurrentStyle_Release(Current);
    if (Runtime)
        IHTMLStyle_Release(Runtime);
    if (Style)
        IHTMLStyle_Release(Style);
}

START_TEST(StyleNames)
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
            Html = SysAllocString(L"<p id=\"x\">one</p>");
            hr = IHTMLElement_put_innerHTML(Body, Html);
            ok(hr == S_OK, "put_innerHTML returned 0x%lx\n", hr);
            SysFreeString(Html);
            IHTMLElement_Release(Body);
            TestNames(Doc);
        }
        IHTMLDocument2_Release(Doc);
    }
    OleUninitialize();
}

/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     attachEvent without a place for its result
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <mshtml.h>
#include <shlwapi.h>
#include <pseh/pseh2.h>

static LONG s_cCalls;

static HRESULT WINAPI Sink_QueryInterface(IDispatch *This, REFIID riid, void **ppv)
{
    *ppv = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IDispatch))
        return E_NOINTERFACE;
    *ppv = This;
    return S_OK;
}

static ULONG WINAPI Sink_AddRef(IDispatch *This)
{
    return 2;
}

static ULONG WINAPI Sink_Release(IDispatch *This)
{
    return 1;
}

static HRESULT WINAPI Sink_GetTypeInfoCount(IDispatch *This, UINT *pctinfo)
{
    *pctinfo = 0;
    return S_OK;
}

static HRESULT WINAPI Sink_GetTypeInfo(IDispatch *This, UINT iTInfo, LCID lcid, ITypeInfo **ppTInfo)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Sink_GetIDsOfNames(IDispatch *This, REFIID riid, LPOLESTR *rgszNames, UINT cNames, LCID lcid, DISPID *rgDispId)
{
    return DISP_E_UNKNOWNNAME;
}

static HRESULT WINAPI Sink_Invoke(IDispatch *This, DISPID dispId, REFIID riid, LCID lcid, WORD wFlags, DISPPARAMS *pDispParams,
                                  VARIANT *pVarResult, EXCEPINFO *pExcepInfo, UINT *puArgErr)
{
    if (dispId == DISPID_VALUE)
        s_cCalls++;
    return S_OK;
}

static IDispatchVtbl s_SinkVtbl =
{
    Sink_QueryInterface, Sink_AddRef, Sink_Release, Sink_GetTypeInfoCount, Sink_GetTypeInfo, Sink_GetIDsOfNames, Sink_Invoke
};
static IDispatch s_Sink = { &s_SinkVtbl };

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

/* An access violation is a failure of the test, not its end */
#define ATTACH(call) \
    do { \
        hr = E_UNEXPECTED; \
        _SEH2_TRY { hr = call; } \
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { hr = _SEH2_GetExceptionCode(); } \
        _SEH2_END; \
    } while (0)

static void TestElement(IHTMLElement *Body)
{
    BSTR Click = SysAllocString(L"onclick"), Unknown = SysAllocString(L"onnosuchevent");
    IHTMLElement2 *Element2;
    IHTMLElement3 *Element3;
    VARIANT_BOOL bResult;
    HRESULT hr;

    IHTMLElement_QueryInterface(Body, &IID_IHTMLElement2, (void **)&Element2);
    IHTMLElement_QueryInterface(Body, &IID_IHTMLElement3, (void **)&Element3);

    ATTACH(IHTMLElement2_attachEvent(Element2, Click, &s_Sink, NULL));
    ok(hr == S_OK, "element: attachEvent returned 0x%lx\n", hr);
    s_cCalls = 0;
    hr = IHTMLElement3_fireEvent(Element3, Click, NULL, &bResult);
    ok(hr == S_OK, "fireEvent returned 0x%lx\n", hr);
    ok(s_cCalls == 1, "the listener was called %ld times\n", s_cCalls);

    hr = IHTMLElement2_detachEvent(Element2, Click, &s_Sink);
    ok(hr == S_OK, "detachEvent returned 0x%lx\n", hr);
    s_cCalls = 0;
    IHTMLElement3_fireEvent(Element3, Click, NULL, &bResult);
    ok(s_cCalls == 0, "the removed listener was called %ld times\n", s_cCalls);

    ATTACH(IHTMLElement2_attachEvent(Element2, Unknown, &s_Sink, NULL));
    ok(hr == S_OK, "unknown event: attachEvent returned 0x%lx\n", hr);
    IHTMLElement2_detachEvent(Element2, Unknown, &s_Sink);

    IHTMLElement3_Release(Element3);
    IHTMLElement2_Release(Element2);
    SysFreeString(Unknown);
    SysFreeString(Click);
}

static void TestDocumentAndWindow(IHTMLDocument2 *Doc)
{
    BSTR Click = SysAllocString(L"onclick"), Load = SysAllocString(L"onload");
    IHTMLDocument3 *Doc3;
    IHTMLWindow2 *Window;
    IHTMLWindow3 *Window3;
    HRESULT hr;

    IHTMLDocument2_QueryInterface(Doc, &IID_IHTMLDocument3, (void **)&Doc3);
    ATTACH(IHTMLDocument3_attachEvent(Doc3, Click, &s_Sink, NULL));
    ok(hr == S_OK, "document: attachEvent returned 0x%lx\n", hr);
    IHTMLDocument3_detachEvent(Doc3, Click, &s_Sink);
    IHTMLDocument3_Release(Doc3);

    hr = IHTMLDocument2_get_parentWindow(Doc, &Window);
    ok(hr == S_OK, "get_parentWindow returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        IHTMLWindow2_QueryInterface(Window, &IID_IHTMLWindow3, (void **)&Window3);
        ATTACH(IHTMLWindow3_attachEvent(Window3, Load, &s_Sink, NULL));
        ok(hr == S_OK, "window: attachEvent returned 0x%lx\n", hr);
        IHTMLWindow3_detachEvent(Window3, Load, &s_Sink);
        IHTMLWindow3_Release(Window3);
        IHTMLWindow2_Release(Window);
    }
    SysFreeString(Load);
    SysFreeString(Click);
}

START_TEST(AttachEvent)
{
    IPersistStreamInit *Init;
    IHTMLDocument2 *Doc;
    IHTMLElement *Body = NULL;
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

        hr = IHTMLDocument2_get_body(Doc, &Body);
        ok(hr == S_OK && Body, "get_body returned 0x%lx\n", hr);
        if (hr == S_OK && Body)
        {
            TestElement(Body);
            IHTMLElement_Release(Body);
        }
        TestDocumentAndWindow(Doc);
        IHTMLDocument2_Release(Doc);
    }
    OleUninitialize();
}

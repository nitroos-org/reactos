/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The HTML document loads from a moniker that returns its stream at once
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <urlmon.h>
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

    while (!bComplete && GetTickCount() - dwStart < 10000)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        State = NULL;
        if (IHTMLDocument2_get_readyState(Doc, &State) == S_OK && State)
            bComplete = !lstrcmpW(State, L"complete");
        SysFreeString(State);
        if (!bComplete)
            Sleep(20);
    }
    return bComplete;
}

/* What BindToStorage calls before it returns, always without OnStartBinding */
enum
{
    NOTHING,
    STOP,           /* OnStopBinding */
    DATA_AND_STOP   /* OnDataAvailable with a stream of its own, and OnStopBinding */
};

static struct
{
    IMoniker IMoniker_iface;
    LONG Refs;
    PCSTR pszText;
    UINT cBind;         /* Calls of BindToStorage */
    UINT Calls;
    PCWSTR pszName;     /* The display name */
    UINT cNames;        /* Calls of GetDisplayName */
    UINT NoName;        /* The call of GetDisplayName that fails, 0 for none */
    HRESULT hrBind;     /* What BindToStorage fails with */
} s_Own;

static HRESULT STDMETHODCALLTYPE Own_QueryInterface(IMoniker *This, REFIID riid, void **ppv)
{
    *ppv = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IPersist) && !IsEqualIID(riid, &IID_IPersistStream) &&
        !IsEqualIID(riid, &IID_IMoniker))
    {
        return E_NOINTERFACE;
    }
    IMoniker_AddRef(This);
    *ppv = This;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE Own_AddRef(IMoniker *This)
{
    return InterlockedIncrement(&s_Own.Refs);
}

static ULONG STDMETHODCALLTYPE Own_Release(IMoniker *This)
{
    return InterlockedDecrement(&s_Own.Refs);
}

static HRESULT STDMETHODCALLTYPE Own_GetClassID(IMoniker *This, CLSID *pclsid)
{
    memset(pclsid, 0, sizeof(*pclsid));
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_IsDirty(IMoniker *This)
{
    return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE Own_Load(IMoniker *This, IStream *Stream)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_Save(IMoniker *This, IStream *Stream, BOOL bClearDirty)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_GetSizeMax(IMoniker *This, ULARGE_INTEGER *pcb)
{
    pcb->QuadPart = 0;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_BindToObject(IMoniker *This, IBindCtx *Bind, IMoniker *Left, REFIID riid, void **ppv)
{
    *ppv = NULL;
    return E_NOINTERFACE;
}

static void CallBack(IBindCtx *Bind)
{
    WCHAR szHolder[] = L"_BSCB_Holder_";
    FORMATETC Format = { 0, NULL, DVASPECT_CONTENT, -1, TYMED_ISTREAM };
    IBindStatusCallback *Callback = NULL;
    IUnknown *Holder = NULL;
    STGMEDIUM Medium = { TYMED_ISTREAM };
    HRESULT hr;

    hr = IBindCtx_GetObjectParam(Bind, szHolder, &Holder);
    ok(hr == S_OK, "GetObjectParam returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = IUnknown_QueryInterface(Holder, &IID_IBindStatusCallback, (void **)&Callback);
    ok(hr == S_OK, "no IBindStatusCallback, 0x%lx\n", hr);
    IUnknown_Release(Holder);
    if (hr != S_OK)
        return;

    if (s_Own.Calls == DATA_AND_STOP)
    {
        Medium.pstm = SHCreateMemStream((const BYTE *)s_Own.pszText, lstrlenA(s_Own.pszText));
        IBindStatusCallback_OnDataAvailable(Callback, BSCF_FIRSTDATANOTIFICATION | BSCF_LASTDATANOTIFICATION,
                                            lstrlenA(s_Own.pszText), &Format, &Medium);
        if (Medium.pstm)
            IStream_Release(Medium.pstm);
    }
    IBindStatusCallback_OnStopBinding(Callback, S_OK, NULL);
    IBindStatusCallback_Release(Callback);
}

static HRESULT STDMETHODCALLTYPE Own_BindToStorage(IMoniker *This, IBindCtx *Bind, IMoniker *Left, REFIID riid, void **ppv)
{
    IStream *Stream;
    HRESULT hr;

    s_Own.cBind++;
    *ppv = NULL;
    if (FAILED(s_Own.hrBind))
        return s_Own.hrBind;
    if (s_Own.Calls != NOTHING)
        CallBack(Bind);
    Stream = SHCreateMemStream((const BYTE *)s_Own.pszText, lstrlenA(s_Own.pszText));
    if (!Stream)
        return E_OUTOFMEMORY;
    hr = IStream_QueryInterface(Stream, riid, ppv);
    IStream_Release(Stream);
    return hr;
}

static HRESULT STDMETHODCALLTYPE Own_Reduce(IMoniker *This, IBindCtx *Bind, DWORD dwHow, IMoniker **Left, IMoniker **Reduced)
{
    IMoniker_AddRef(This);
    *Reduced = This;
    return MK_S_REDUCED_TO_SELF;
}

static HRESULT STDMETHODCALLTYPE Own_ComposeWith(IMoniker *This, IMoniker *Right, BOOL bNotGeneric, IMoniker **Composite)
{
    *Composite = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_Enum(IMoniker *This, BOOL bForward, IEnumMoniker **List)
{
    *List = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Own_IsEqual(IMoniker *This, IMoniker *Second)
{
    return Second == This ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE Own_Hash(IMoniker *This, DWORD *pdwHash)
{
    *pdwHash = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Own_IsRunning(IMoniker *This, IBindCtx *Bind, IMoniker *Left, IMoniker *Newly)
{
    return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE Own_GetTimeOfLastChange(IMoniker *This, IBindCtx *Bind, IMoniker *Left, FILETIME *pTime)
{
    memset(pTime, 0, sizeof(*pTime));
    return MK_E_UNAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE Own_Inverse(IMoniker *This, IMoniker **Inverse)
{
    *Inverse = NULL;
    return MK_E_NOINVERSE;
}

static HRESULT STDMETHODCALLTYPE Own_CommonPrefixWith(IMoniker *This, IMoniker *Second, IMoniker **Prefix)
{
    *Prefix = NULL;
    return MK_E_NOPREFIX;
}

static HRESULT STDMETHODCALLTYPE Own_RelativePathTo(IMoniker *This, IMoniker *Second, IMoniker **Path)
{
    *Path = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_GetDisplayName(IMoniker *This, IBindCtx *Bind, IMoniker *Left, LPOLESTR *ppszName)
{
    *ppszName = NULL;
    if (++s_Own.cNames == s_Own.NoName)
        return E_FAIL;
    return SHStrDupW(s_Own.pszName, ppszName);
}

static HRESULT STDMETHODCALLTYPE Own_ParseDisplayName(IMoniker *This, IBindCtx *Bind, IMoniker *Left, LPOLESTR pszName, ULONG *pcEaten, IMoniker **Out)
{
    *Out = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Own_IsSystemMoniker(IMoniker *This, DWORD *pdwType)
{
    *pdwType = MKSYS_NONE;
    return S_FALSE;
}

static IMonikerVtbl s_OwnVtbl =
{
    Own_QueryInterface, Own_AddRef, Own_Release,
    Own_GetClassID, Own_IsDirty, Own_Load, Own_Save, Own_GetSizeMax,
    Own_BindToObject, Own_BindToStorage, Own_Reduce, Own_ComposeWith, Own_Enum, Own_IsEqual, Own_Hash, Own_IsRunning,
    Own_GetTimeOfLastChange, Own_Inverse, Own_CommonPrefixWith, Own_RelativePathTo, Own_GetDisplayName, Own_ParseDisplayName, Own_IsSystemMoniker
};

static void CheckText(PCSTR pszName, PCSTR pszWhat, HRESULT hr, BSTR Text, PCWSTR pszExpected)
{
    ok(hr == S_OK && !lstrcmpW(Text ? Text : L"", pszExpected), "%s: %s 0x%lx %s\n", pszName, pszWhat, hr, wine_dbgstr_w(Text));
    SysFreeString(Text);
}

/* pszLast: the end of the text of the body */
static void TestPage(PCSTR pszName, UINT Calls, PCSTR pszText, BOOL bAvailable, PCWSTR pszTitle, UINT cchBody, PCWSTR pszLast)
{
    IPersistMoniker *Persist = NULL;
    IHTMLDocument2 *Doc = NULL;
    IHTMLElement *Body = NULL;
    IBindCtx *Bind = NULL;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER, &IID_IHTMLDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;

    s_Own.IMoniker_iface.lpVtbl = &s_OwnVtbl;
    s_Own.Refs = 1;
    s_Own.pszText = pszText;
    s_Own.cBind = 0;
    s_Own.Calls = Calls;
    s_Own.pszName = L"x-test://1/page.htm";
    hr = IHTMLDocument2_QueryInterface(Doc, &IID_IPersistMoniker, (void **)&Persist);
    ok(hr == S_OK, "no IPersistMoniker, 0x%lx\n", hr);
    hr = CreateBindCtx(0, &Bind);
    ok(hr == S_OK, "CreateBindCtx returned 0x%lx\n", hr);
    if (Persist && Bind)
    {
        hr = IPersistMoniker_Load(Persist, bAvailable, &s_Own.IMoniker_iface, Bind, STGM_READ);
        ok(hr == S_OK, "%s: Load returned 0x%lx\n", pszName, hr);
        Text = NULL;
        hr = IHTMLDocument2_get_readyState(Doc, &Text);
        CheckText(pszName, "readyState behind Load", hr, Text, L"loading");

        ok(WaitForDocument(Doc), "%s: the document is not complete\n", pszName);
        ok(s_Own.cBind == 1, "%s: %u calls of BindToStorage\n", pszName, s_Own.cBind);
        Text = NULL;
        hr = IHTMLDocument2_get_title(Doc, &Text);
        CheckText(pszName, "title", hr, Text, pszTitle);
        Text = NULL;
        hr = IHTMLDocument2_get_URL(Doc, &Text);
        CheckText(pszName, "URL", hr, Text, L"x-test://1/page.htm");

        hr = IHTMLDocument2_get_body(Doc, &Body);
        ok(hr == S_OK && Body, "%s: get_body returned 0x%lx\n", pszName, hr);
        if (Body)
        {
            Text = NULL;
            hr = IHTMLElement_get_innerText(Body, &Text);
            ok(hr == S_OK, "%s: get_innerText returned 0x%lx\n", pszName, hr);
            ok(SysStringLen(Text) == cchBody, "%s: %u characters\n", pszName, SysStringLen(Text));
            if (SysStringLen(Text) == cchBody)
                ok(!lstrcmpW(Text ? Text + cchBody - lstrlenW(pszLast) : L"", pszLast), "%s: the body is wrong\n", pszName);
            SysFreeString(Text);
            IHTMLElement_Release(Body);
        }
    }
    if (Bind)
        IBindCtx_Release(Bind);
    if (Persist)
        IPersistMoniker_Release(Persist);
    IHTMLDocument2_Release(Doc);
}

static void CheckAddress(PCSTR pszName, IHTMLDocument2 *Doc, PCWSTR pszUrl, PCWSTR pszTitle)
{
    BSTR Text = NULL;
    HRESULT hr;

    hr = IHTMLDocument2_get_URL(Doc, &Text);
    CheckText(pszName, "URL", hr, Text, pszUrl);
    Text = NULL;
    hr = IHTMLDocument2_get_title(Doc, &Text);
    CheckText(pszName, "title", hr, Text, pszTitle);
}

/* Several pages in the same document. The page before, with its address, stays until the next one starts */
static void TestSecondPage(void)
{
    static const struct
    {
        PCSTR Name;
        PCWSTR Url, Title, UrlBefore, TitleBefore;
        PCSTR Text;
        BOOL Wait;
        HRESULT hrBind;
    } Pages[] =
    {
        { "first page", L"x-test://1/first.htm", L"first", L"about:blank", L"",
          "<html><head><title>first</title></head><body>1</body></html>", TRUE },
        { "second page", L"x-test://2/second.htm", L"second", L"x-test://1/first.htm", L"first",
          "<html><head><title>second</title></head><body>2</body></html>", TRUE },
        { "refused page", L"x-test://5/refused.htm", L"", L"x-test://2/second.htm", L"second", "", FALSE, E_ACCESSDENIED },
        { "page that does not start", L"x-test://3/third.htm", L"third", L"x-test://2/second.htm", L"second",
          "<html><head><title>third</title></head><body>3</body></html>", FALSE },
        { "last page", L"x-test://4/last.htm", L"last", L"x-test://2/second.htm", L"second",
          "<html><head><title>last</title></head><body>4</body></html>", TRUE },
    };
    IPersistStreamInit *Init = NULL;
    IPersistMoniker *Persist = NULL;
    IHTMLDocument2 *Doc = NULL;
    IBindCtx *Bind;
    HRESULT hr;
    UINT i;

    hr = CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER, &IID_IHTMLDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    s_Own.IMoniker_iface.lpVtbl = &s_OwnVtbl;
    s_Own.Refs = 1;
    s_Own.Calls = NOTHING;
    IHTMLDocument2_QueryInterface(Doc, &IID_IPersistStreamInit, (void **)&Init);
    IHTMLDocument2_QueryInterface(Doc, &IID_IPersistMoniker, (void **)&Persist);
    hr = IPersistStreamInit_InitNew(Init);
    ok(hr == S_OK, "InitNew returned 0x%lx\n", hr);
    ok(WaitForDocument(Doc), "the empty page is not complete\n");
    CheckAddress("empty page", Doc, L"about:blank", L"");

    for (i = 0; i < _countof(Pages); i++)
    {
        s_Own.pszName = Pages[i].Url;
        s_Own.pszText = Pages[i].Text;
        s_Own.hrBind = Pages[i].hrBind;
        CreateBindCtx(0, &Bind);
        hr = IPersistMoniker_Load(Persist, FALSE, &s_Own.IMoniker_iface, Bind, STGM_READ);
        IBindCtx_Release(Bind);
        if (SUCCEEDED(Pages[i].hrBind))
            ok(hr == S_OK, "%s: Load returned 0x%lx\n", Pages[i].Name, hr);
        trace("%s\n", Pages[i].Name);
        CheckAddress("behind Load", Doc, Pages[i].UrlBefore, Pages[i].TitleBefore);
        if (!Pages[i].Wait)
            continue;
        ok(WaitForDocument(Doc), "%s: the document is not complete\n", Pages[i].Name);
        CheckAddress(Pages[i].Name, Doc, Pages[i].Url, Pages[i].Title);
    }
    /* The address of this page cannot be asked when it starts, it loads all the same */
    s_Own.hrBind = S_OK;
    s_Own.cNames = 0;
    s_Own.NoName = 2;
    CreateBindCtx(0, &Bind);
    hr = IPersistMoniker_Load(Persist, FALSE, &s_Own.IMoniker_iface, Bind, STGM_READ);
    IBindCtx_Release(Bind);
    ok(hr == S_OK, "no second name: Load returned 0x%lx\n", hr);
    ok(WaitForDocument(Doc), "no second name: the document is not complete\n");
    ok(s_Own.cNames >= 2, "GetDisplayName was called %u times\n", s_Own.cNames);
    s_Own.NoName = 0;

    IPersistMoniker_Release(Persist);
    IPersistStreamInit_Release(Init);
    IHTMLDocument2_Release(Doc);
}

START_TEST(HtmlMoniker)
{
    static const CHAR s_szPage[] = "<html><head><title>mine</title></head><body><p>hello</p></body></html>";
    static const CHAR s_szHead[] = "<html><head><title>long</title></head><body>";
    static CHAR s_szLong[20100];
    UINT cch = sizeof(s_szHead) - 1;

    if (IsEngineMissing())
    {
        skip("No HTML engine\n");
        return;
    }
    OleInitialize(NULL);

    TestPage("page", NOTHING, s_szPage, FALSE, L"mine", 5, L"hello");
    TestPage("page, fully available", NOTHING, s_szPage, TRUE, L"mine", 5, L"hello");
    /* The stream that BindToStorage returns is not read when the moniker called back */
    TestPage("stop", STOP, s_szPage, FALSE, L"", 0, L"");
    TestPage("data and stop", DATA_AND_STOP, s_szPage, FALSE, L"mine", 5, L"hello");
    TestPage("empty", NOTHING, "", FALSE, L"", 0, L"");
    /* More than what is read at once */
    memcpy(s_szLong, s_szHead, cch);
    memset(s_szLong + cch, 'x', 20000);
    s_szLong[cch + 19999] = 'y';
    TestPage("long", NOTHING, s_szLong, FALSE, L"long", 20000, L"xy");

    TestSecondPage();

    OleUninitialize();
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IPersistMoniker of the XML documents: a program loads a file through a moniker
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <ocidl.h>
#include <urlmon.h>
#include <msxml2.h>
#include <shlwapi.h>
#include <strsafe.h>

static const struct
{
    PCSTR pszName;
    CLSID clsid;
    CLSID clsidPersist; /* GetClassID of the persistence interfaces */
    HRESULT hrMissing;  /* Load of a file that is not there */
} s_Classes[] =
{
    { "DOMDocument.3.0", { 0xf5078f32, 0xc551, 0x11d3, { 0x89, 0xb9, 0x00, 0x00, 0xf8, 0x1f, 0xe2, 0x21 } },
      { 0xf6d90f11, 0x9c73, 0x11d3, { 0xb3, 0x2e, 0x00, 0xc0, 0x4f, 0x99, 0x0b, 0xb4 } }, INET_E_RESOURCE_NOT_FOUND },
    { "DOMDocument.6.0", { 0x88d96a05, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } },
      { 0x88d96a05, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } }, INET_E_OBJECT_NOT_FOUND },
    { "FreeThreadedDOMDocument.6.0", { 0x88d96a06, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } },
      { 0x88d96a06, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } }, INET_E_OBJECT_NOT_FOUND },
};

static const CHAR s_Good[] = "<?xml version=\"1.0\"?>\r\n<root><a/></root>\r\n";
/* An end tag that belongs to no start tag */
static const CHAR s_Bad[] = "<?xml version=\"1.0\"?>\r\n<root><a></root>\r\n";

/* A moniker of the test: it has a display name, returns its stream at once and calls no bind status callback */
static struct
{
    IMoniker IMoniker_iface;
    LONG Refs;
    PCWSTR pszName;
    PCSTR pszText;      /* NULL: BindToStorage gives no stream */
    HRESULT hrBind;     /* Of BindToStorage */
    BOOL bStart;        /* BindToStorage starts a binding and does not finish it */
    UINT cStarted;
    UINT cName;         /* Calls of GetDisplayName */
    UINT cBind;         /* Calls of BindToStorage for a stream, after a call of GetDisplayName */
    UINT cOther;
    IXMLDOMDocument *Doc; /* The document that is loaded, when it has the text <earlier/> */
    UINT cEarlier;      /* Calls of BindToStorage while the document has that text */
} s_Own;

static HRESULT Other(HRESULT hr)
{
    s_Own.cOther++;
    return hr;
}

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
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_IsDirty(IMoniker *This)
{
    return Other(S_FALSE);
}

static HRESULT STDMETHODCALLTYPE Own_Load(IMoniker *This, IStream *Stream)
{
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_Save(IMoniker *This, IStream *Stream, BOOL bClearDirty)
{
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_GetSizeMax(IMoniker *This, ULARGE_INTEGER *pcb)
{
    pcb->QuadPart = 0;
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_BindToObject(IMoniker *This, IBindCtx *Bind, IMoniker *Left, REFIID riid, void **ppv)
{
    *ppv = NULL;
    return Other(E_NOINTERFACE);
}

/* The binding that is not finished */
static HRESULT STDMETHODCALLTYPE Binding_QueryInterface(IBinding *This, REFIID riid, void **ppv)
{
    *ppv = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IBinding))
        return E_NOINTERFACE;
    *ppv = This;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE Binding_AddRef(IBinding *This)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE Binding_Release(IBinding *This)
{
    return 1;
}

static HRESULT STDMETHODCALLTYPE Binding_Control(IBinding *This)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Binding_SetPriority(IBinding *This, LONG nPriority)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Binding_GetPriority(IBinding *This, LONG *pnPriority)
{
    *pnPriority = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Binding_GetBindResult(IBinding *This, CLSID *pclsid, DWORD *pdwResult, LPOLESTR *ppszResult, DWORD *pdwReserved)
{
    return E_NOTIMPL;
}

static IBindingVtbl s_BindingVtbl =
{
    Binding_QueryInterface, Binding_AddRef, Binding_Release,
    Binding_Control, Binding_Control, Binding_Control, Binding_SetPriority, Binding_GetPriority, Binding_GetBindResult
};
static IBinding s_Binding = { &s_BindingVtbl };

static void StartBinding(IBindCtx *Bind)
{
    WCHAR szKey[] = L"_BSCB_Holder_";
    IBindStatusCallback *Callback;
    IUnknown *Holder;

    if (IBindCtx_GetObjectParam(Bind, szKey, &Holder) != S_OK)
        return;
    if (IUnknown_QueryInterface(Holder, &IID_IBindStatusCallback, (void **)&Callback) == S_OK)
    {
        if (IBindStatusCallback_OnStartBinding(Callback, 0, &s_Binding) == S_OK)
            s_Own.cStarted++;
        IBindStatusCallback_Release(Callback);
    }
    IUnknown_Release(Holder);
}

static HRESULT STDMETHODCALLTYPE Own_BindToStorage(IMoniker *This, IBindCtx *Bind, IMoniker *Left, REFIID riid, void **ppv)
{
    IXMLDOMElement *Root;
    IStream *Stream;
    HRESULT hr;

    *ppv = NULL;
    if (s_Own.Doc && IXMLDOMDocument_get_documentElement(s_Own.Doc, &Root) == S_OK)
    {
        s_Own.cEarlier++;
        IXMLDOMElement_Release(Root);
    }
    if (s_Own.cName && !Left && IsEqualIID(riid, &IID_IStream))
        s_Own.cBind++;
    if (s_Own.bStart)
        StartBinding(Bind);
    if (!s_Own.pszText)
        return s_Own.hrBind;
    Stream = SHCreateMemStream((const BYTE *)s_Own.pszText, lstrlenA(s_Own.pszText));
    if (!Stream)
        return E_OUTOFMEMORY;
    hr = IStream_QueryInterface(Stream, riid, ppv);
    IStream_Release(Stream);
    return hr == S_OK ? s_Own.hrBind : hr;
}

static HRESULT STDMETHODCALLTYPE Own_Reduce(IMoniker *This, IBindCtx *Bind, DWORD dwHow, IMoniker **Left, IMoniker **Reduced)
{
    IMoniker_AddRef(This);
    *Reduced = This;
    return Other(MK_S_REDUCED_TO_SELF);
}

static HRESULT STDMETHODCALLTYPE Own_ComposeWith(IMoniker *This, IMoniker *Right, BOOL bNotGeneric, IMoniker **Composite)
{
    *Composite = NULL;
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_Enum(IMoniker *This, BOOL bForward, IEnumMoniker **List)
{
    *List = NULL;
    return Other(S_OK);
}

static HRESULT STDMETHODCALLTYPE Own_IsEqual(IMoniker *This, IMoniker *Second)
{
    return Second == This ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE Own_Hash(IMoniker *This, DWORD *pdwHash)
{
    *pdwHash = 1;
    return Other(S_OK);
}

static HRESULT STDMETHODCALLTYPE Own_IsRunning(IMoniker *This, IBindCtx *Bind, IMoniker *Left, IMoniker *Newly)
{
    return Other(S_FALSE);
}

static HRESULT STDMETHODCALLTYPE Own_GetTimeOfLastChange(IMoniker *This, IBindCtx *Bind, IMoniker *Left, FILETIME *pTime)
{
    memset(pTime, 0, sizeof(*pTime));
    return Other(MK_E_UNAVAILABLE);
}

static HRESULT STDMETHODCALLTYPE Own_Inverse(IMoniker *This, IMoniker **Inverse)
{
    *Inverse = NULL;
    return Other(MK_E_NOINVERSE);
}

static HRESULT STDMETHODCALLTYPE Own_CommonPrefixWith(IMoniker *This, IMoniker *Second, IMoniker **Prefix)
{
    *Prefix = NULL;
    return Other(MK_E_NOPREFIX);
}

static HRESULT STDMETHODCALLTYPE Own_RelativePathTo(IMoniker *This, IMoniker *Second, IMoniker **Path)
{
    *Path = NULL;
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_GetDisplayName(IMoniker *This, IBindCtx *Bind, IMoniker *Left, LPOLESTR *ppszName)
{
    s_Own.cName++;
    return SHStrDupW(s_Own.pszName, ppszName);
}

static HRESULT STDMETHODCALLTYPE Own_ParseDisplayName(IMoniker *This, IBindCtx *Bind, IMoniker *Left, LPOLESTR pszName, ULONG *pcEaten, IMoniker **Out)
{
    *Out = NULL;
    return Other(E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE Own_IsSystemMoniker(IMoniker *This, DWORD *pdwType)
{
    *pdwType = MKSYS_NONE;
    return Other(S_FALSE);
}

static IMonikerVtbl s_OwnVtbl =
{
    Own_QueryInterface, Own_AddRef, Own_Release,
    Own_GetClassID, Own_IsDirty, Own_Load, Own_Save, Own_GetSizeMax,
    Own_BindToObject, Own_BindToStorage, Own_Reduce, Own_ComposeWith, Own_Enum, Own_IsEqual, Own_Hash, Own_IsRunning,
    Own_GetTimeOfLastChange, Own_Inverse, Own_CommonPrefixWith, Own_RelativePathTo, Own_GetDisplayName, Own_ParseDisplayName, Own_IsSystemMoniker
};

static BOOL WriteText(PCWSTR pszFile, PCSTR pszText)
{
    DWORD cb = 0;
    HANDLE hFile = CreateFileW(pszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(hFile, pszText, lstrlenA(pszText), &cb, NULL);
    CloseHandle(hFile);
    return cb == (DWORD)lstrlenA(pszText);
}

/* The moniker is loaded into a document, which holds something else before when bUsed is set */
static void TestMoniker(UINT Class, PCSTR pszWhat, IMoniker *Moniker, BOOL bAsync, BOOL bAvailable, BOOL bUsed, HRESULT hrExpected)
{
    PCSTR pszName = s_Classes[Class].pszName;
    IPersistStreamInit *PersistStream = NULL;
    IPersistMoniker *Persist = NULL;
    IMoniker *Current = NULL;
    IXMLDOMParseError *Error = NULL;
    IXMLDOMElement *Root = NULL;
    IXMLDOMDocument *Doc = NULL;
    IBindCtx *Bind = NULL;
    VARIANT_BOOL Success;
    BSTR Text;
    LONG Value;
    CLSID clsid;
    HRESULT hr;

    hr = CoCreateInstance(&s_Classes[Class].clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument, (void **)&Doc);
    ok(hr == S_OK, "%s: CoCreateInstance returned 0x%lx\n", pszName, hr);
    if (hr != S_OK)
        return;

    IXMLDOMDocument_put_async(Doc, bAsync ? VARIANT_TRUE : VARIANT_FALSE);
    hr = IXMLDOMDocument_QueryInterface(Doc, &IID_IPersistStreamInit, (void **)&PersistStream);
    ok(hr == S_OK, "%s: no IPersistStreamInit, 0x%lx\n", pszName, hr);
    if (hr == S_OK)
    {
        memset(&clsid, 0, sizeof(clsid));
        hr = IPersistStreamInit_GetClassID(PersistStream, &clsid);
        ok(hr == S_OK, "%s: GetClassID of IPersistStreamInit returned 0x%lx\n", pszName, hr);
        ok(IsEqualCLSID(&clsid, &s_Classes[Class].clsidPersist), "%s: IPersistStreamInit gave {%08lx-...}\n", pszName, clsid.Data1);
        IPersistStreamInit_Release(PersistStream);
    }

    hr = IXMLDOMDocument_QueryInterface(Doc, &IID_IPersistMoniker, (void **)&Persist);
    ok(hr == S_OK, "%s: no IPersistMoniker, 0x%lx\n", pszName, hr);
    if (hr != S_OK)
        goto Done;

    memset(&clsid, 0, sizeof(clsid));
    hr = IPersistMoniker_GetClassID(Persist, &clsid);
    ok(hr == S_OK, "%s: GetClassID returned 0x%lx\n", pszName, hr);
    ok(IsEqualCLSID(&clsid, &s_Classes[Class].clsidPersist), "%s: GetClassID gave {%08lx-...}\n", pszName, clsid.Data1);

    Current = (IMoniker *)&clsid;
    hr = IPersistMoniker_GetCurMoniker(Persist, &Current);
    ok(hr == S_OK && Current == NULL, "%s: GetCurMoniker before Load returned 0x%lx, %p\n", pszName, hr, Current);
    Current = NULL;

    if (bUsed)
    {
        Text = SysAllocString(L"<earlier/>");
        hr = IXMLDOMDocument_loadXML(Doc, Text, &Success);
        ok(hr == S_OK, "%s: loadXML returned 0x%lx\n", pszName, hr);
        SysFreeString(Text);
        if (Moniker == &s_Own.IMoniker_iface)
            s_Own.Doc = Doc;
    }

    hr = CreateBindCtx(0, &Bind);
    ok(hr == S_OK, "CreateBindCtx returned 0x%lx\n", hr);
    if (!Bind)
        goto Done;

    hr = IPersistMoniker_Load(Persist, bAvailable, Moniker, Bind, STGM_READ);
    ok(hr == hrExpected, "%s, %s: Load returned 0x%lx, expected 0x%lx\n", pszName, pszWhat, hr, hrExpected);

    Value = -1;
    hr = IXMLDOMDocument_get_readyState(Doc, &Value);
    ok(hr == S_OK && Value == 4, "%s, %s: ready state 0x%lx, %ld\n", pszName, pszWhat, hr, Value);

    hr = IXMLDOMDocument_get_documentElement(Doc, &Root);
    ok(hr == (hrExpected == S_OK ? S_OK : S_FALSE), "%s, %s: documentElement returned 0x%lx\n", pszName, pszWhat, hr);
    if (hr == S_OK)
    {
        Text = NULL;
        IXMLDOMElement_get_nodeName(Root, &Text);
        ok(Text && !lstrcmpW(Text, L"root"), "%s, %s: the root is %ls\n", pszName, pszWhat, Text ? Text : L"(none)");
        SysFreeString(Text);
        IXMLDOMElement_Release(Root);
    }

    Text = NULL;
    hr = IXMLDOMDocument_get_url(Doc, &Text);
    ok(hr == (hrExpected == S_OK ? S_OK : S_FALSE) && !Text == (hrExpected != S_OK), "%s, %s: url 0x%lx, %ls\n",
       pszName, pszWhat, hr, Text ? Text : L"(none)");
    if (Moniker == &s_Own.IMoniker_iface && Text)
        ok(!lstrcmpW(Text, s_Own.pszName), "%s, %s: url %ls\n", pszName, pszWhat, Text);
    SysFreeString(Text);

    hr = IXMLDOMDocument_get_parseError(Doc, &Error);
    ok(hr == S_OK, "%s, %s: parseError returned 0x%lx\n", pszName, pszWhat, hr);
    if (hr == S_OK)
    {
        Value = -1;
        IXMLDOMParseError_get_errorCode(Error, &Value);
        ok(Value == hrExpected, "%s, %s: error code 0x%lx, expected 0x%lx\n", pszName, pszWhat, Value, hrExpected);
        IXMLDOMParseError_Release(Error);
    }

    hr = IPersistMoniker_IsDirty(Persist);
    ok(hr == S_FALSE, "%s, %s: IsDirty returned 0x%lx\n", pszName, pszWhat, hr);
    hr = IPersistMoniker_GetCurMoniker(Persist, &Current);
    ok(hr == S_OK && Current != NULL, "%s, %s: GetCurMoniker returned 0x%lx\n", pszName, pszWhat, hr);
    if (hr == S_OK && Current)
    {
        ok(IMoniker_IsEqual(Current, Moniker) == S_OK, "%s, %s: another moniker\n", pszName, pszWhat);
        IMoniker_Release(Current);
    }

Done:
    if (Bind)
        IBindCtx_Release(Bind);
    if (Persist)
        IPersistMoniker_Release(Persist);
    IXMLDOMDocument_Release(Doc);
}

static void TestLoad(UINT Class, PCSTR pszWhat, PCWSTR pszFile, BOOL bAsync, BOOL bAvailable, BOOL bUsed, HRESULT hrExpected)
{
    IMoniker *Moniker = NULL;
    HRESULT hr;

    hr = CreateURLMoniker(NULL, pszFile, &Moniker);
    ok(hr == S_OK, "CreateURLMoniker returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    TestMoniker(Class, pszWhat, Moniker, bAsync, bAvailable, bUsed, hrExpected);
    IMoniker_Release(Moniker);
}

/* A pointer moniker has no display name */
static void TestNoName(UINT Class)
{
    IStream *Stream = SHCreateMemStream((const BYTE *)s_Good, sizeof(s_Good) - 1);
    IMoniker *Moniker = NULL;
    HRESULT hr;

    ok(Stream != NULL, "SHCreateMemStream failed\n");
    if (!Stream)
        return;
    hr = CreatePointerMoniker((IUnknown *)Stream, &Moniker);
    ok(hr == S_OK, "CreatePointerMoniker returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        TestMoniker(Class, "moniker without a name", Moniker, FALSE, FALSE, FALSE, E_NOTIMPL);
        IMoniker_Release(Moniker);
    }
    IStream_Release(Stream);
}

static void TestOwn(UINT Class, PCSTR pszWhat, PCWSTR pszName, PCSTR pszText, HRESULT hrBind, BOOL bStart, BOOL bAsync, BOOL bUsed, HRESULT hrExpected)
{
    memset(&s_Own, 0, sizeof(s_Own));
    s_Own.IMoniker_iface.lpVtbl = &s_OwnVtbl;
    s_Own.Refs = 1;
    s_Own.pszName = pszName;
    s_Own.pszText = pszText;
    s_Own.hrBind = hrBind;
    s_Own.bStart = bStart;
    TestMoniker(Class, pszWhat, &s_Own.IMoniker_iface, bAsync, TRUE, bUsed, hrExpected);
    ok(s_Own.cName == 1 && s_Own.cBind == 1 && s_Own.cOther == 0, "%s, %s: %u calls of GetDisplayName, then %u of BindToStorage, %u others\n",
       s_Classes[Class].pszName, pszWhat, s_Own.cName, s_Own.cBind, s_Own.cOther);
    if (is_reactos())
    {
        ok(s_Own.cEarlier == (bUsed ? 1 : 0), "%s, %s: the earlier text was there %u times\n", s_Classes[Class].pszName, pszWhat, s_Own.cEarlier);
        ok(s_Own.Refs == 1, "%s, %s: %ld references\n", s_Classes[Class].pszName, pszWhat, s_Own.Refs);
    }
}

START_TEST(PersistMoniker)
{
    WCHAR szDir[MAX_PATH], szGood[MAX_PATH], szBad[MAX_PATH], szMissing[MAX_PATH];
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);

    GetTempPathW(_countof(szDir), szDir);
    StringCchPrintfW(szGood, _countof(szGood), L"%spersistmoniker-%lu-good.xml", szDir, GetCurrentProcessId());
    StringCchPrintfW(szBad, _countof(szBad), L"%spersistmoniker-%lu-bad.xml", szDir, GetCurrentProcessId());
    StringCchPrintfW(szMissing, _countof(szMissing), L"%spersistmoniker-%lu-missing.xml", szDir, GetCurrentProcessId());
    ok(WriteText(szGood, s_Good) &&
       WriteText(szBad, s_Bad), "The files were not written\n");

    for (i = 0; i < _countof(s_Classes); i++)
    {
        TestLoad(i, "good file", szGood, FALSE, FALSE, FALSE, S_OK);
        TestLoad(i, "good file, available", szGood, FALSE, TRUE, FALSE, S_OK);
        TestLoad(i, "good file, async", szGood, TRUE, FALSE, FALSE, S_OK);
        TestLoad(i, "good file, used document", szGood, FALSE, FALSE, TRUE, S_OK);
        TestLoad(i, "file with an error", szBad, FALSE, FALSE, FALSE, 0xC00CE56D);
        /* Nothing of the earlier document stays */
        if (is_reactos())
            TestLoad(i, "file with an error, used document", szBad, FALSE, FALSE, TRUE, 0xC00CE56D);
        TestLoad(i, "no such file", szMissing, FALSE, FALSE, FALSE, s_Classes[i].hrMissing);
        TestNoName(i);

        TestOwn(i, "own moniker, good text", L"test:empty", s_Good, S_OK, FALSE, FALSE, FALSE, S_OK);
        TestOwn(i, "own moniker, name without a scheme", L"empty", s_Good, S_OK, FALSE, FALSE, FALSE, S_OK);
        TestOwn(i, "own moniker, async", L"test:empty", s_Good, S_OK, FALSE, TRUE, FALSE, S_OK);
        TestOwn(i, "own moniker, text with an error", L"test:empty", s_Bad, S_OK, FALSE, FALSE, FALSE, 0xC00CE56D);
        TestOwn(i, "own moniker, text with an error, used document", L"test:empty", s_Bad, S_OK, FALSE, FALSE, TRUE, 0xC00CE56D);
        TestOwn(i, "own moniker, BindToStorage fails", L"test:empty", NULL, STG_E_FILENOTFOUND, FALSE, FALSE, FALSE, STG_E_FILENOTFOUND);
        if (is_reactos())
        {
            TestOwn(i, "own moniker, no stream, used document", L"test:empty", NULL, S_OK, FALSE, FALSE, TRUE, INET_E_DATA_NOT_AVAILABLE);
            TestOwn(i, "own moniker, stream for later, used document", L"test:empty", s_Good, MK_S_ASYNCHRONOUS, FALSE, FALSE, TRUE, INET_E_DATA_NOT_AVAILABLE);
            TestOwn(i, "own moniker, binding not finished, used document", L"test:empty", s_Good, S_OK, TRUE, FALSE, TRUE, INET_E_DATA_NOT_AVAILABLE);
            ok(s_Own.cStarted == 1, "%u bindings started\n", s_Own.cStarted);
        }
    }

    DeleteFileW(szGood);
    DeleteFileW(szBad);
    CoUninitialize();
}

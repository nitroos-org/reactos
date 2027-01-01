/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which commands a page that is only shown supports and enables
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <docobj.h>
#include <mshtml.h>
#include <mshtmcid.h>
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

static const GUID CGID_Html = {0xde4ba900,0x59ca,0x11cf,{0x95,0x92,0x44,0x45,0x53,0x54,0x00,0x00}};

static void TestQueries(IHTMLDocument2 *Doc)
{
    static const struct
    {
        PCWSTR Name;
        VARIANT_BOOL Enabled;
    } Commands[] =
    {
        { L"cut", VARIANT_FALSE },
        { L"CUT", VARIANT_FALSE },
        { L"copy", VARIANT_FALSE },
        { L"paste", VARIANT_FALSE },
        { L"bold", VARIANT_FALSE },
        { L"undo", VARIANT_FALSE },
        { L"selectAll", VARIANT_TRUE },
        { L"FontName", VARIANT_FALSE },
        { L"InsertImage", VARIANT_FALSE },
        { L"EditMode", VARIANT_TRUE },
        { L"SaveAs", VARIANT_TRUE },
    };
    VARIANT_BOOL Answer;
    BSTR Name;
    HRESULT hr;
    UINT i;

    for (i = 0; i < _countof(Commands); i++)
    {
        Name = SysAllocString(Commands[i].Name);
        Answer = 7;
        hr = IHTMLDocument2_queryCommandSupported(Doc, Name, &Answer);
        ok(hr == S_OK && Answer == VARIANT_TRUE, "%S: supported returned 0x%lx, %d\n", Commands[i].Name, hr, Answer);
        Answer = 7;
        hr = IHTMLDocument2_queryCommandEnabled(Doc, Name, &Answer);
        ok(hr == S_OK && Answer == Commands[i].Enabled, "%S: enabled returned 0x%lx, %d\n", Commands[i].Name, hr, Answer);
        SysFreeString(Name);
    }

    Name = SysAllocString(L"own__name");
    Answer = 7;
    hr = IHTMLDocument2_queryCommandSupported(Doc, Name, &Answer);
    ok(hr == S_OK && Answer == VARIANT_FALSE, "own__name: supported returned 0x%lx, %d\n", hr, Answer);
    Answer = 7;
    hr = IHTMLDocument2_queryCommandEnabled(Doc, Name, &Answer);
    ok(hr == OLECMDERR_E_NOTSUPPORTED && Answer == VARIANT_FALSE, "own__name: enabled returned 0x%lx, %d\n", hr, Answer);
    SysFreeString(Name);
}

static void CheckBlock(int Line, IOleCommandTarget *Target, PCWSTR Tag)
{
    VARIANT Out;
    HRESULT hr;

    VariantInit(&Out);
    hr = IOleCommandTarget_Exec(Target, &CGID_Html, IDM_DEFAULTBLOCK, OLECMDEXECOPT_DONTPROMPTUSER, NULL, &Out);
    ok_(__FILE__, Line)(hr == S_OK && V_VT(&Out) == VT_BSTR && !wcscmp(V_BSTR(&Out), Tag), "returned 0x%lx, type %u\n", hr, V_VT(&Out));
    VariantClear(&Out);
}

static void SetBlock(int Line, IOleCommandTarget *Target, PCWSTR Tag, HRESULT Expected)
{
    VARIANT In;
    HRESULT hr;

    V_VT(&In) = VT_BSTR;
    V_BSTR(&In) = SysAllocString(Tag);
    hr = IOleCommandTarget_Exec(Target, &CGID_Html, IDM_DEFAULTBLOCK, OLECMDEXECOPT_DONTPROMPTUSER, &In, NULL);
    ok_(__FILE__, Line)(hr == Expected, "returned 0x%lx\n", hr);
    VariantClear(&In);
}

static void TestTarget(IHTMLDocument2 *Doc)
{
    static const DWORD Commands[] = { IDM_DEFAULTBLOCK, IDM_LIVERESIZE };
    IOleCommandTarget *Target;
    VARIANT In;
    OLECMD Cmd;
    HRESULT hr;
    UINT i;

    hr = IHTMLDocument2_QueryInterface(Doc, &IID_IOleCommandTarget, (void **)&Target);
    ok(hr == S_OK, "no command target, 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    for (i = 0; i < _countof(Commands); i++)
    {
        Cmd.cmdID = Commands[i];
        Cmd.cmdf = 0;
        hr = IOleCommandTarget_QueryStatus(Target, &CGID_Html, 1, &Cmd, NULL);
        ok(hr == S_OK && Cmd.cmdf == OLECMDF_SUPPORTED, "%lu: QueryStatus returned 0x%lx, %lu\n", Commands[i], hr, Cmd.cmdf);
    }

    CheckBlock(__LINE__, Target, L"P");
    SetBlock(__LINE__, Target, L"DIV", S_OK);
    CheckBlock(__LINE__, Target, L"DIV");
    SetBlock(__LINE__, Target, L"own__tag", E_INVALIDARG);
    CheckBlock(__LINE__, Target, L"DIV");
    SetBlock(__LINE__, Target, L"P", S_OK);
    CheckBlock(__LINE__, Target, L"P");

    V_VT(&In) = VT_BOOL;
    V_BOOL(&In) = VARIANT_TRUE;
    hr = IOleCommandTarget_Exec(Target, &CGID_Html, IDM_LIVERESIZE, OLECMDEXECOPT_DONTPROMPTUSER, &In, NULL);
    ok(hr == OLECMDERR_E_NOTSUPPORTED, "IDM_LIVERESIZE returned 0x%lx\n", hr);
    IOleCommandTarget_Release(Target);
}

START_TEST(CommandQueries)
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
            TestQueries(Doc);
            TestTarget(Doc);
        }
        IHTMLDocument2_Release(Doc);
    }
    OleUninitialize();
}

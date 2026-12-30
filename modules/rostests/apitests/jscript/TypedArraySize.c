/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the sizes that the constructors of typed arrays accept
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <activscp.h>

#ifdef _WIN64
#define ScriptParse                 IActiveScriptParse64
#define IID_ScriptParse             IID_IActiveScriptParse64
#define ScriptParse_InitNew         IActiveScriptParse64_InitNew
#define ScriptParse_ParseScriptText IActiveScriptParse64_ParseScriptText
#define ScriptParse_Release         IActiveScriptParse64_Release
#else
#define ScriptParse                 IActiveScriptParse32
#define IID_ScriptParse             IID_IActiveScriptParse32
#define ScriptParse_InitNew         IActiveScriptParse32_InitNew
#define ScriptParse_ParseScriptText IActiveScriptParse32_ParseScriptText
#define ScriptParse_Release         IActiveScriptParse32_Release
#endif

/* The versions that the HTML engine asks for in the document modes 9, 10 and 11 */
#define VERSION_HTML  0x400
#define VERSION_IE9   (VERSION_HTML | 0x102)
#define VERSION_IE10  (VERSION_HTML | 0x103)
#define VERSION_IE11  (VERSION_HTML | 0x104)

static const CLSID CLSID_JScriptEngine =
    { 0xf414c260, 0x6ac0, 0x11cf, { 0xb6, 0xd1, 0x00, 0xaa, 0x00, 0xbb, 0xbb, 0x58 } };

static HRESULT WINAPI Site_QueryInterface(IActiveScriptSite *This, REFIID Iid, void **Object)
{
    if (IsEqualGUID(Iid, &IID_IUnknown) || IsEqualGUID(Iid, &IID_IActiveScriptSite))
    {
        *Object = This;
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Site_AddRef(IActiveScriptSite *This)
{
    return 2;
}

static ULONG WINAPI Site_Release(IActiveScriptSite *This)
{
    return 1;
}

static HRESULT WINAPI Site_GetLCID(IActiveScriptSite *This, LCID *Lcid)
{
    *Lcid = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    return S_OK;
}

static HRESULT WINAPI Site_GetItemInfo(IActiveScriptSite *This, LPCOLESTR Name, DWORD Mask, IUnknown **Item, ITypeInfo **Info)
{
    return TYPE_E_ELEMENTNOTFOUND;
}

static HRESULT WINAPI Site_GetDocVersionString(IActiveScriptSite *This, BSTR *Version)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Site_OnScriptTerminate(IActiveScriptSite *This, const VARIANT *Result, const EXCEPINFO *Info)
{
    return S_OK;
}

static HRESULT WINAPI Site_OnStateChange(IActiveScriptSite *This, SCRIPTSTATE State)
{
    return S_OK;
}

static HRESULT WINAPI Site_OnScriptError(IActiveScriptSite *This, IActiveScriptError *Error)
{
    return S_OK;
}

static HRESULT WINAPI Site_OnEnterScript(IActiveScriptSite *This)
{
    return S_OK;
}

static HRESULT WINAPI Site_OnLeaveScript(IActiveScriptSite *This)
{
    return S_OK;
}

static IActiveScriptSiteVtbl SiteVtbl =
{
    Site_QueryInterface,
    Site_AddRef,
    Site_Release,
    Site_GetLCID,
    Site_GetItemInfo,
    Site_GetDocVersionString,
    Site_OnScriptTerminate,
    Site_OnStateChange,
    Site_OnScriptError,
    Site_OnEnterScript,
    Site_OnLeaveScript
};

static IActiveScriptSite Site = { &SiteVtbl };

/* Evaluates the expression in a new engine of the given version, 0 for the version of a plain script host */
static BOOL Evaluate(LONG Version, const WCHAR *Expression, WCHAR *Result, ULONG Size)
{
    IActiveScriptProperty *Property;
    IActiveScript *Engine;
    ScriptParse *Parse;
    VARIANT Value;
    HRESULT hr;

    Result[0] = 0;
    hr = CoCreateInstance(&CLSID_JScriptEngine, NULL, CLSCTX_INPROC_SERVER, &IID_IActiveScript, (void **)&Engine);
    ok(hr == S_OK, "CoCreateInstance: 0x%08lx\n", hr);
    if (hr != S_OK)
        return FALSE;
    if (Version)
    {
        hr = IActiveScript_QueryInterface(Engine, &IID_IActiveScriptProperty, (void **)&Property);
        if (hr == S_OK)
        {
            V_VT(&Value) = VT_I4;
            V_I4(&Value) = Version;
            hr = IActiveScriptProperty_SetProperty(Property, SCRIPTPROP_INVOKEVERSIONING, NULL, &Value);
            IActiveScriptProperty_Release(Property);
        }
        if (hr != S_OK)
        {
            skip("The engine has no version 0x%lx\n", Version);
            IActiveScript_Release(Engine);
            return FALSE;
        }
    }
    hr = IActiveScript_QueryInterface(Engine, &IID_ScriptParse, (void **)&Parse);
    ok(hr == S_OK, "QueryInterface: 0x%08lx\n", hr);
    hr = ScriptParse_InitNew(Parse);
    ok(hr == S_OK, "InitNew: 0x%08lx\n", hr);
    hr = IActiveScript_SetScriptSite(Engine, &Site);
    ok(hr == S_OK, "SetScriptSite: 0x%08lx\n", hr);
    hr = IActiveScript_SetScriptState(Engine, SCRIPTSTATE_STARTED);
    ok(hr == S_OK, "SetScriptState: 0x%08lx\n", hr);
    VariantInit(&Value);
    hr = ScriptParse_ParseScriptText(Parse, Expression, NULL, NULL, NULL, 0, 0, SCRIPTTEXT_ISEXPRESSION, &Value, NULL);
    ok(hr == S_OK, "ParseScriptText: 0x%08lx\n", hr);
    if (hr == S_OK && V_VT(&Value) == VT_BSTR)
        lstrcpynW(Result, V_BSTR(&Value), Size);
    VariantClear(&Value);
    ScriptParse_Release(Parse);
    IActiveScript_Close(Engine);
    IActiveScript_Release(Engine);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "The heap is damaged after %S\n", Expression);
    return hr == S_OK;
}

static void TestVersions(void)
{
    static const struct
    {
        LONG Version;
        const WCHAR *Type;
    } Tests[] =
    {
        { 0, L"undefined" },
        { 1, L"undefined" },
        { 2, L"undefined" },
        { VERSION_HTML | 2, L"undefined" },
        { VERSION_IE9, L"undefined" },
        { VERSION_IE10, L"function" },
        { VERSION_IE11, L"function" },
    };
    WCHAR Result[64];
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        if (Evaluate(Tests[i].Version, L"typeof Int32Array", Result, ARRAYSIZE(Result)))
            ok(!lstrcmpW(Result, Tests[i].Type), "Version 0x%lx: %S\n", Tests[i].Version, Result);
    }
}

/* The result is the length of the new object, or the error number of the constructor */
static void TestConstructors(LONG Version)
{
    static const WCHAR Source[] =
        L"(function(){"
        L"var b = new ArrayBuffer(16), s = { length: 0 };"
        L"Object.defineProperty(s, '0', { get: function() { throw new Error(1, 'read'); } });"
        L"function src(n) { s.length = n; return s; }"
        L"try { var o = %s; return '' + (o.length === undefined ? o.byteLength : o.length); }"
        L"catch(e) { return (e.number >>> 0).toString(16); }"
        L"})()";
    static const struct
    {
        const WCHAR *Expression;
        const WCHAR *Result;
    } Tests[] =
    {
        /* buffer, offset and length */
        { L"new Int8Array(b, 0, 16)", L"16" },
        { L"new Int8Array(b, 8, 8)", L"8" },
        { L"new Int8Array(b, 8, 9)", L"800a13dc" },
        { L"new Int8Array(b, 8, 0xfffffff8)", L"800a13dc" },
        { L"new Int8Array(b, 8, 0xffffffff)", L"800a13dc" },
        { L"new Int16Array(b, 0, 8)", L"8" },
        { L"new Int16Array(b, 0, 9)", L"800a13dc" },
        { L"new Int16Array(b, 0, 0x80000000)", L"800a13dc" },
        { L"new Uint16Array(b, 8, 0x80000004)", L"800a13dc" },
        { L"new Int32Array(b, 0, 4)", L"4" },
        { L"new Int32Array(b, 12, 1)", L"1" },
        { L"new Int32Array(b, 16, 0)", L"0" },
        { L"new Int32Array(b, 16, 1)", L"800a13dc" },
        { L"new Int32Array(b, 0, 0x40000000)", L"800a13dc" },
        { L"new Uint32Array(b, 0, 0x40000004)", L"800a13dc" },
        { L"new Uint32Array(b, 8, 0x3ffffffe)", L"800a13dc" },
        { L"new Float32Array(b, 0, 0xc0000001)", L"800a13dc" },
        { L"new Float64Array(b, 0, 2)", L"2" },
        { L"new Float64Array(b, 0, 0x20000000)", L"800a13dc" },
        { L"new Float64Array(b, 8, 0x20000001)", L"800a13dc" },
        { L"new Float64Array(b, 0, 0xffffffff)", L"800a13dc" },
        { L"new Float64Array(b, 0, 0x100000000)", L"800a13dc" },
        { L"new Float64Array(b, 0, Infinity)", L"800a13dc" },
        /* buffer and offset */
        { L"new Int32Array(b, 4)", L"3" },
        { L"new Int32Array(b, 20)", L"800a13dc" },
        { L"new Int32Array(b, 0x100000004)", L"800a13dc" },
        /* number */
        { L"new Int16Array(0x80000000)", L"8007000e" },
        { L"new Int32Array(0x40000001)", L"8007000e" },
        { L"new Float64Array(0x20000001)", L"8007000e" },
        { L"new Float64Array(Infinity)", L"8007000e" },
        { L"new ArrayBuffer(0xffffffff)", L"8007000e" },
        /* array-like object */
        { L"new Int16Array(src(0x80000001))", L"8007000e" },
        { L"new Int32Array(src(0x40000001))", L"8007000e" },
        { L"new Int32Array(src(0x55555556))", L"8007000e" },
        { L"new Float32Array(src(0xaaaaaaac))", L"8007000e" },
        { L"new Float64Array(src(0x20000001))", L"8007000e" },
        { L"new Float64Array(src(0x24924925))", L"8007000e" },
        { L"new Float64Array(src(0xffffffff))", L"8007000e" },
        { L"new Int32Array([1, 2, 3])", L"3" },
        { L"new Float64Array(new Int8Array(5))", L"5" },
        /* view */
        { L"new DataView(b, 4, 12)", L"12" },
        { L"new DataView(b, 4, 13)", L"800a13e2" },
        { L"new DataView(b, 4, 0xfffffffc)", L"800a13e2" },
        /* parts */
        { L"new Int32Array(b, 4).subarray(1, 0xffffffff)", L"2" },
        { L"new Int32Array(b, 4).subarray(0xffffffff)", L"0" },
        { L"b.slice(4, 0xffffffff)", L"12" },
        { L"b.slice(-0xffffffff)", L"0" },
        { L"new Int32Array(4).set(src(0x40000001))", L"800a13dc" },
        { L"new Int32Array(4).set(src(0xffffffff), 4)", L"800a13dc" },
    };
    WCHAR Expression[1024], Result[64];
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        _snwprintf(Expression, ARRAYSIZE(Expression), Source, Tests[i].Expression);
        if (!Evaluate(Version, Expression, Result, ARRAYSIZE(Result)))
            break;
        ok(!lstrcmpW(Result, Tests[i].Result), "0x%lx: %S: '%S', expected '%S'\n",
           Version, Tests[i].Expression, Result, Tests[i].Result);
    }
}

START_TEST(TypedArraySize)
{
    CoInitialize(NULL);
    TestVersions();
    TestConstructors(VERSION_IE10);
    TestConstructors(VERSION_IE11);
    CoUninitialize();
}

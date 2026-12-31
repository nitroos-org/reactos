/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     MSXML3 selectNodes: a prefixed function call (ms:string-compare from the MSXML
 *              extension namespace urn:schemas-microsoft-com:xslt) must parse and evaluate.
 *              Click-to-Run/App-V selects its opaque directories with it, and its failure made
 *              the App-V virtual process creation (and so every Office start) fail.
 *              Core functions, negative numbers and decimals.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>

#define DEFINE_CLSID(name, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)     static const CLSID name = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }

DEFINE_CLSID(TEST_DOMDocument30, 0xF5078F32, 0xC551, 0x11D3, 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21);
DEFINE_CLSID(TEST_DOMDocument60, 0x88D96A05, 0xF192, 0x11D4, 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5);

static HRESULT Invoke(IDispatch *Disp, PCWSTR Name, WORD Flags, VARIANT *Args, UINT ArgCount, VARIANT *Result)
{
    DISPID Id;
    DISPPARAMS Params = { Args, NULL, ArgCount, 0 };
    HRESULT hr;
    PWSTR Names[1];

    Names[0] = (PWSTR)Name;
    hr = Disp->lpVtbl->GetIDsOfNames(Disp, &IID_NULL, Names, 1, LOCALE_USER_DEFAULT, &Id);
    if (FAILED(hr))
        return hr;
    return Disp->lpVtbl->Invoke(Disp, Id, &IID_NULL, LOCALE_USER_DEFAULT, Flags, &Params, Result, NULL, NULL);
}

static const WCHAR DocText[] =
    L"<r xmlns=\"urn:t\">"
    L"<e Long=\"root\\VFS\\Common AppData\"/>"
    L"<e Long=\"Root\\vfs\\common appdata\\sub\"/>"
    L"<e Long=\"other\"/>"
    L"</r>";

/* returns the node count, or -1 when selectNodes failed */
static LONG Select(IDispatch *Doc, PCWSTR Query)
{
    VARIANT Arg, Result;
    IDispatch *List;
    HRESULT hr;
    LONG Count = -1;

    VariantInit(&Arg);
    V_VT(&Arg) = VT_BSTR;
    V_BSTR(&Arg) = SysAllocString(Query);
    VariantInit(&Result);
    hr = Invoke(Doc, L"selectNodes", DISPATCH_METHOD, &Arg, 1, &Result);
    SysFreeString(V_BSTR(&Arg));
    if (hr != S_OK || V_VT(&Result) != VT_DISPATCH)
    {
        VariantClear(&Result);
        return -1;
    }
    List = V_DISPATCH(&Result);
    VariantInit(&Arg);
    if (Invoke(List, L"length", DISPATCH_PROPERTYGET, NULL, 0, &Arg) == S_OK)
        Count = V_I4(&Arg);
    List->lpVtbl->Release(List);
    return Count;
}

static HRESULT SetText(IDispatch *Doc, PCWSTR Method, PCWSTR First, PCWSTR Second)
{
    VARIANT Args[2], Result;
    HRESULT hr;

    /* The arguments are reversed */
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(Second ? Second : First);
    V_VT(&Args[1]) = VT_BSTR;
    V_BSTR(&Args[1]) = Second ? SysAllocString(First) : NULL;
    VariantInit(&Result);
    hr = Invoke(Doc, Method, DISPATCH_METHOD, Args, Second ? 2 : 1, &Result);
    VariantClear(&Result);
    SysFreeString(V_BSTR(&Args[0]));
    SysFreeString(V_BSTR(&Args[1]));
    return hr;
}

/* The core functions and numbers, by the XPath 1.0 recommendation */
static void TestExpressions(IDispatch *Doc, UINT Version)
{
    static const struct
    {
        PCWSTR Condition;
        LONG Count, Count6;
    } Tests[] =
    {
        { L"string-length(.) > 1", 4 },
        { L"string-length(.) = 0", 1 },
        { L"string-length() = 2", 2 },
        { L"string-length(@n) = 1", 5 },
        { L"string-length(@none) = 0", 5 },
        { L"string-length('abc') = 3", 5 },
        { L"string-length(12) = 2", 5 },
        { L"string-length(.) > 1000", 0 },
        { L"number() = 12", 1 },
        { L"number(.) = 7", 1 },
        { L"number() = 0", 0 },
        { L"contains(., 'b')", 2 },
        { L"contains(., '')", 5 },
        { L"contains('', 'b')", 0 },
        { L"starts-with(., '')", 5 },
        { L"substring(., 2, 1) = 'b'", 2 },
        { L"substring('12345', 2, 3) = '234'", 5 },
        { L"substring('12345', 1.5, 2.6) = '234'", 5 },
        { L"substring('12345', 0, 3) = '12'", 5 },
        { L"substring('12345', 2) = '2345'", 5 },
        { L"substring('12345', 4, 9) = '45'", 5 },
        { L"-1 = 1 - 2", 5 },
        { L"-(-2) = 2", 5 },
        { L"--2 = 2", -1, 5 },
        { L"- -2 = 2", -1, 5 },
        { L"-@n = -2", 1 },
        { L"@n > -1", 5 },
        { L"5 mod -2 = 1", 5 },
        { L"-5 mod 2 = -1", 5 },
        { L"floor(-1.5) = -2", 5 },
        { L"ceiling(-1.5) = -1", 5 },
        { L"round(-2.5) = -2", 5 },
        { L"string(-7) = '-7'", 5 },
        { L"string(-0.0) = '0'", 5 },
        { L"string(12.50) = '12.5'", 5 },
        { L"string(-1.5) = '-1.5'", 5 },
        { L"string(0.25) = '0.25'", 5 },
        { L"string(100) = '100'", 5 },
        { L"string(0.1) = '0.1'", 5 },
        { L"string(1.1) = '1.1'", 5 },
        { L"string(-123.456) = '-123.456'", 5 },
        { L"string(0.001) = '0.001'", 5 },
        { L"string(1234567890123) = '1234567890123'", 5 },
        { L"string(-1234567890.5) = '-1234567890.5'", 5 },
        { L"string(100000000000000000000) = '100000000000000000000'", 5 },
        { L"string(0.000001) = '0.000001'", 5 },
        { L"string(-0.00000125) = '-0.00000125'", 5 },
        { L"number('1e3') = 1000", 0 },
        { L"number('1000') = 1000", 5 },
        { L"string-length(.) = 3", 2 },
        { L"lang('en')", 4 },
        { L"lang('EN')", 4 },
        { L"lang('en-us')", 1 },
        { L"lang('e')", 0 },
        { L"lang('de')", 1 },
        { L"lang('')", 0 },
        { L"concat(1.5, 'x') = '1.5x'", 5 },
    };
    WCHAR Query[128];
    LONG Count;
    HRESULT hr;
    UINT i;

    hr = SetText(Doc, L"loadXML", L"<r xml:lang='en'><e n='1'>ab</e><e n='2'>12</e><e n='3'/><e n='4' xml:lang='en-US'>abc</e>"
                                L"<e n='5' xml:lang='de'> 7 </e></r>", NULL);
    ok(hr == S_OK, "loadXML returned 0x%lx\n", hr);
    hr = SetText(Doc, L"setProperty", L"SelectionLanguage", L"XPath");
    ok(hr == S_OK, "setProperty returned 0x%lx\n", hr);

    for (i = 0; i < _countof(Tests); i++)
    {
        lstrcpyW(Query, L"/r/e[");
        lstrcatW(Query, Tests[i].Condition);
        lstrcatW(Query, L"]");
        Count = Select(Doc, Query);
        ok(Count == (Version == 6 && Tests[i].Count6 ? Tests[i].Count6 : Tests[i].Count), "%u.0, %S: %ld\n", Version, Tests[i].Condition, Count);
    }
}

START_TEST(XPathFunc)
{
    IDispatch *Doc = NULL;
    VARIANT Args[2], Result;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);

    hr = CoCreateInstance(&TEST_DOMDocument30, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance(DOMDocument30) returned 0x%lx\n", hr);
    if (!Doc)
    {
        CoUninitialize();
        return;
    }

    VariantInit(&Args[0]);
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(DocText);
    VariantInit(&Result);
    hr = Invoke(Doc, L"loadXML", DISPATCH_METHOD, Args, 1, &Result);
    ok(hr == S_OK && V_BOOL(&Result) == VARIANT_TRUE, "loadXML returned 0x%lx\n", hr);
    SysFreeString(V_BSTR(&Args[0]));

    /* setProperty("SelectionLanguage", "XPath") and the two namespaces; arguments are reversed */
    V_VT(&Args[1]) = VT_BSTR;
    V_BSTR(&Args[1]) = SysAllocString(L"SelectionLanguage");
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(L"XPath");
    hr = Invoke(Doc, L"setProperty", DISPATCH_METHOD, Args, 2, NULL);
    ok(hr == S_OK, "setProperty(SelectionLanguage) returned 0x%lx\n", hr);
    SysFreeString(V_BSTR(&Args[1]));
    SysFreeString(V_BSTR(&Args[0]));

    V_VT(&Args[1]) = VT_BSTR;
    V_BSTR(&Args[1]) = SysAllocString(L"SelectionNamespaces");
    V_VT(&Args[0]) = VT_BSTR;
    V_BSTR(&Args[0]) = SysAllocString(L"xmlns:t='urn:t' xmlns:ms='urn:schemas-microsoft-com:xslt'");
    hr = Invoke(Doc, L"setProperty", DISPATCH_METHOD, Args, 2, NULL);
    ok(hr == S_OK, "setProperty(SelectionNamespaces) returned 0x%lx\n", hr);
    SysFreeString(V_BSTR(&Args[1]));
    SysFreeString(V_BSTR(&Args[0]));

    ok(Select(Doc, L"/t:r/t:e[ms:string-compare(@Long, \"root\\VFS\\Common AppData\", \"\", \"i\") = 0]") == 1,
       "case-insensitive ms:string-compare, exact text\n");
    ok(Select(Doc, L"/t:r/t:e[ms:string-compare(@Long, \"ROOT\\vfs\\COMMON appdata\", \"\", \"i\") = 0]") == 1,
       "case-insensitive ms:string-compare, other case\n");
    ok(Select(Doc, L"/t:r/t:e[ms:string-compare(@Long, \"ROOT\\vfs\\COMMON appdata\") = 0]") == 0,
       "case-sensitive ms:string-compare, other case\n");
    ok(Select(Doc, L"/t:r/t:e[ms:string-compare(@Long, \"zzz\") < 0]") == 3,
       "ms:string-compare orders strings\n");
    ok(Select(Doc, L"/t:r/t:e[(ms:string-compare(@Long, \"root\\VFS\\Common AppData\", \"\", \"i\") = 0) or "
                    L"(ms:string-compare(\"root\\VFS\\Common AppData\\\", substring(@Long, 1, 24), \"\", \"i\") = 0)]") == 2,
       "App-V opaque directory query\n");

    TestExpressions(Doc, 3);
    Doc->lpVtbl->Release(Doc);

    hr = CoCreateInstance(&TEST_DOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance(DOMDocument60) returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        TestExpressions(Doc, 6);
        Doc->lpVtbl->Release(Doc);
    }
    CoUninitialize();
}

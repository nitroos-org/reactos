/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for SHGetPropertyStoreForWindow
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <propsys.h>

typedef HRESULT (WINAPI *FN_SHGetPropertyStoreForWindow)(HWND, REFIID, void **);
static FN_SHGetPropertyStoreForWindow s_pGet;

/* System.AppUserModel.ID and System.AppUserModel.RelaunchCommand */
static const PROPERTYKEY s_KeyId =
    { { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };
static const PROPERTYKEY s_KeyRelaunch =
    { { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 2 };

/* A property that no system knows */
static const PROPERTYKEY s_KeyOwn =
    { { 0x5b1c0f3e, 0x2d64, 0x4a0b, { 0x91, 0x77, 0x0c, 0x3a, 0x5e, 0x21, 0x84, 0xd6 } }, 10 };

static HWND MakeWindow(HWND hwndParent)
{
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"SHGetPropertyStoreForWindow",
                                hwndParent ? WS_CHILD : WS_OVERLAPPEDWINDOW,
                                0, 0, 100, 100, hwndParent, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    return hwnd;
}

static IPropertyStore *GetStore(int line, HWND hwnd)
{
    IPropertyStore *pStore = (IPropertyStore *)(ULONG_PTR)0xdeadbeef;
    HRESULT hr = s_pGet(hwnd, IID_IPropertyStore, (void **)&pStore);
    ok_(__FILE__, line)(hr == S_OK, "hr = 0x%lx\n", hr);
    ok_(__FILE__, line)(pStore != NULL, "No store\n");
    return SUCCEEDED(hr) ? pStore : NULL;
}

static void SetString(int line, HWND hwnd, REFPROPERTYKEY key, PCWSTR psz)
{
    IPropertyStore *pStore = GetStore(line, hwnd);
    PROPVARIANT pv;
    HRESULT hr;

    if (!pStore)
        return;
    PropVariantInit(&pv);
    if (psz)
    {
        pv.vt = VT_LPWSTR;
        pv.pwszVal = const_cast<PWSTR>(psz);
    }
    hr = pStore->SetValue(key, pv);
    ok_(__FILE__, line)(hr == S_OK, "SetValue: 0x%lx\n", hr);
    /* No Commit: the value is on the window at once */
    pStore->Release();
}

/* psz NULL: the window has no such value */
static void ExpectStringEx(int line, HWND hwnd, REFPROPERTYKEY key, PCWSTR psz, HRESULT hrExpected)
{
    IPropertyStore *pStore = GetStore(line, hwnd);
    PROPVARIANT pv;
    HRESULT hr;

    if (!pStore)
        return;
    PropVariantInit(&pv);
    hr = pStore->GetValue(key, &pv);
    ok_(__FILE__, line)(hr == hrExpected, "GetValue: 0x%lx\n", hr);
    if (psz)
    {
        ok_(__FILE__, line)(pv.vt == VT_LPWSTR, "vt = %u\n", pv.vt);
        if (pv.vt == VT_LPWSTR)
            ok_(__FILE__, line)(!wcscmp(pv.pwszVal, psz), "Got %S, expected %S\n", pv.pwszVal, psz);
    }
    else
    {
        ok_(__FILE__, line)(pv.vt == VT_EMPTY, "vt = %u\n", pv.vt);
    }
    PropVariantClear(&pv);
    pStore->Release();
}

static void ExpectString(int line, HWND hwnd, REFPROPERTYKEY key, PCWSTR psz)
{
    ExpectStringEx(line, hwnd, key, psz, S_OK);
}

static void ExpectCount(int line, HWND hwnd, DWORD Expected)
{
    IPropertyStore *pStore = GetStore(line, hwnd);
    DWORD Count = 12345;
    HRESULT hr;

    if (!pStore)
        return;
    hr = pStore->GetCount(&Count);
    ok_(__FILE__, line)(hr == (Expected ? S_OK : E_FAIL), "GetCount: 0x%lx\n", hr);
    ok_(__FILE__, line)(Count == Expected, "Count = %lu, expected %lu\n", Count, Expected);
    pStore->Release();
}

static DWORD WINAPI PlainThread(LPVOID pParam)
{
    /* Without COM the type of the property is not known: the text and S_FALSE. Writing works. */
    ExpectStringEx(__LINE__, (HWND)pParam, s_KeyId, L"Test.One", S_FALSE);
    SetString(__LINE__, (HWND)pParam, s_KeyId, L"Test.Thread");
    return 0;
}

static void WaitFor(HANDLE hObject)
{
    /* Do not block a message to the window */
    while (MsgWaitForMultipleObjects(1, &hObject, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
}

static void Test_Values(void)
{
    HWND hwnd1 = MakeWindow(NULL), hwnd2 = MakeWindow(NULL), hwndChild = MakeWindow(hwnd1);
    HANDLE hThread;

    ExpectString(__LINE__, hwnd1, s_KeyId, NULL);
    ExpectCount(__LINE__, hwnd1, 0);

    /* The value stays on the window after the store was released */
    SetString(__LINE__, hwnd1, s_KeyId, L"Test.One");
    ExpectString(__LINE__, hwnd1, s_KeyId, L"Test.One");
    ExpectString(__LINE__, hwnd1, s_KeyRelaunch, NULL);
    ExpectCount(__LINE__, hwnd1, 1);

    /* Each window has its own */
    ExpectString(__LINE__, hwnd2, s_KeyId, NULL);
    ExpectString(__LINE__, hwndChild, s_KeyId, NULL);
    SetString(__LINE__, hwnd2, s_KeyId, L"Test.Two");
    SetString(__LINE__, hwndChild, s_KeyId, L"Test.Child");
    SetString(__LINE__, hwnd1, s_KeyRelaunch, L"test.exe /again");
    ExpectString(__LINE__, hwnd1, s_KeyId, L"Test.One");
    ExpectString(__LINE__, hwnd1, s_KeyRelaunch, L"test.exe /again");
    ExpectString(__LINE__, hwnd2, s_KeyId, L"Test.Two");
    ExpectString(__LINE__, hwndChild, s_KeyId, L"Test.Child");
    ExpectCount(__LINE__, hwnd1, 2);

    hThread = CreateThread(NULL, 0, PlainThread, hwnd1, 0, NULL);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (hThread)
    {
        WaitFor(hThread);
        CloseHandle(hThread);
    }
    ExpectString(__LINE__, hwnd1, s_KeyId, L"Test.Thread");

    /* VT_EMPTY takes the value away */
    SetString(__LINE__, hwnd1, s_KeyId, NULL);
    ExpectString(__LINE__, hwnd1, s_KeyId, NULL);
    ExpectString(__LINE__, hwnd1, s_KeyRelaunch, L"test.exe /again");
    ExpectString(__LINE__, hwnd2, s_KeyId, L"Test.Two");
    ExpectCount(__LINE__, hwnd1, 1);

    /* Taking away what is not there works too */
    SetString(__LINE__, hwnd1, s_KeyId, NULL);

    SetString(__LINE__, hwnd1, s_KeyRelaunch, NULL);
    SetString(__LINE__, hwnd2, s_KeyId, NULL);
    SetString(__LINE__, hwndChild, s_KeyId, NULL);
    ExpectCount(__LINE__, hwnd1, 0);
    DestroyWindow(hwnd1);
    DestroyWindow(hwnd2);
}

/* What a store answers that was made before its window went; psz NULL: no value */
static void ExpectKept(int line, IPropertyStore *pStore, REFPROPERTYKEY key, PCWSTR psz, DWORD Expected)
{
    PROPVARIANT pv;
    DWORD Count = 12345;
    HRESULT hr;

    hr = pStore->GetCount(&Count);
    ok_(__FILE__, line)(hr == (Expected ? S_OK : E_FAIL), "GetCount: 0x%lx\n", hr);
    ok_(__FILE__, line)(Count == Expected, "Count = %lu, expected %lu\n", Count, Expected);
    PropVariantInit(&pv);
    hr = pStore->GetValue(key, &pv);
    ok_(__FILE__, line)(hr == S_OK, "GetValue: 0x%lx\n", hr);
    ok_(__FILE__, line)(pv.vt == (psz ? VT_LPWSTR : VT_EMPTY), "vt = %u\n", pv.vt);
    if (psz && pv.vt == VT_LPWSTR)
        ok_(__FILE__, line)(!wcscmp(pv.pwszVal, psz), "Got %S, expected %S\n", pv.pwszVal, psz);
    PropVariantClear(&pv);
}

static void Test_MessageWindow(void)
{
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"message", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);

    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    SetString(__LINE__, hwnd, s_KeyId, L"Test.Message");
    ExpectString(__LINE__, hwnd, s_KeyId, L"Test.Message");
    SetString(__LINE__, hwnd, s_KeyId, NULL);
    ExpectCount(__LINE__, hwnd, 0);
    DestroyWindow(hwnd);
}

static void Test_Interfaces(void)
{
    static const struct
    {
        const IID *piid;
        HRESULT hr;
    } s_Interfaces[] =
    {
        { &IID_IUnknown, S_OK },
        { &IID_IPropertyStore, S_OK },
        { &IID_IPropertyStoreCache, E_NOINTERFACE },
        { &IID_IPropertyStoreCapabilities, E_NOINTERFACE },
        { &IID_INamedPropertyStore, E_NOINTERFACE },
        { &IID_IPersistStream, E_NOINTERFACE },
        { &s_KeyOwn.fmtid, E_NOINTERFACE }, /* nobody has this one */
    };
    HWND hwnd = MakeWindow(NULL);
    IUnknown *pUnk;
    HRESULT hr;

    for (UINT i = 0; i < _countof(s_Interfaces); ++i)
    {
        pUnk = (IUnknown *)(ULONG_PTR)0xdeadbeef;
        hr = s_pGet(hwnd, *s_Interfaces[i].piid, (void **)&pUnk);
        ok(hr == s_Interfaces[i].hr, "Interface %u: 0x%lx\n", i, hr);
        ok((pUnk != NULL) == (s_Interfaces[i].hr == S_OK), "Interface %u: %p\n", i, pUnk);
        if (SUCCEEDED(hr))
            pUnk->Release();
    }
    DestroyWindow(hwnd);
}

/* Only no handle at all is refused */
static void Test_Handles(void)
{
    static const ULONG s_Handles[] = { 1, 0x7ff0fff0 };
    IUnknown *pUnk = (IUnknown *)(ULONG_PTR)0xdeadbeef;
    HRESULT hr;

    hr = s_pGet(NULL, IID_IPropertyStore, (void **)&pUnk);
    ok(hr == E_INVALIDARG, "hr = 0x%lx\n", hr);
    ok(pUnk == NULL, "pUnk = %p\n", pUnk);
    for (UINT i = 0; i < _countof(s_Handles); ++i)
    {
        IPropertyStore *pStore = GetStore(__LINE__, (HWND)UlongToHandle(s_Handles[i]));
        if (pStore)
            pStore->Release();
    }
}

static const PROPERTYKEY s_KeyIcon = { s_KeyId.fmtid, 3 };
static const PROPERTYKEY s_KeySeparator = { s_KeyId.fmtid, 6 };
static const PROPERTYKEY s_KeyPinning = { s_KeyId.fmtid, 9 };
static const PROPERTYKEY s_KeyPinOption = { s_KeyId.fmtid, 12 };
static const PROPERTYKEY s_KeyUnused = { s_KeyId.fmtid, 200 };
static const PROPERTYKEY s_KeyTitle =
    { { 0xf29f85e0, 0x4ff9, 0x1068, { 0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9 } }, 2 };
static const PROPERTYKEY s_KeyAuthor =
    { { 0xf29f85e0, 0x4ff9, 0x1068, { 0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9 } }, 4 };
static const PROPERTYKEY s_KeyRating =
    { { 0x64440492, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } }, 9 };

/* Sets the value where an old one is, and reads it. pvGet and what it points to are the caller's to clear. */
static void SetAndGet(int line, IPropertyStore *pStore, REFPROPERTYKEY key, const PROPVARIANT &pvSet, HRESULT hrSet,
                      PROPVARIANT *pvGet, HRESULT hrGet, VARTYPE vt)
{
    PROPVARIANT pvOld;
    HRESULT hr;

    PropVariantInit(&pvOld);
    pvOld.vt = VT_LPWSTR;
    pvOld.pwszVal = const_cast<PWSTR>(L"old value");
    hr = pStore->SetValue(key, pvOld);
    ok_(__FILE__, line)(hr == S_OK, "Old value: 0x%lx\n", hr);
    hr = pStore->SetValue(key, pvSet);
    ok_(__FILE__, line)(hr == hrSet, "SetValue: 0x%lx, expected 0x%lx\n", hr, hrSet);
    PropVariantInit(pvGet);
    hr = pStore->GetValue(key, pvGet);
    ok_(__FILE__, line)(hr == hrGet, "GetValue: 0x%lx, expected 0x%lx\n", hr, hrGet);
    ok_(__FILE__, line)(pvGet->vt == vt, "vt = %u, expected %u\n", pvGet->vt, vt);
    PropVariantInit(&pvOld);
    hr = pStore->SetValue(key, pvOld);
    ok_(__FILE__, line)(hr == S_OK, "Taking away: 0x%lx\n", hr);
}

static void SetAndGetText(int line, IPropertyStore *pStore, REFPROPERTYKEY key, const PROPVARIANT &pvSet, HRESULT hrGet, PCWSTR psz)
{
    PROPVARIANT pv;

    SetAndGet(line, pStore, key, pvSet, S_OK, &pv, hrGet, VT_LPWSTR);
    if (pv.vt == VT_LPWSTR)
        ok_(__FILE__, line)(!wcscmp(pv.pwszVal, psz), "Got %S, expected %S\n", pv.pwszVal, psz);
    PropVariantClear(&pv);
}

/* A value is kept as text and comes back in the type of its property */
static void Test_Properties(void)
{
    HWND hwnd = MakeWindow(NULL);
    IPropertyStore *pStore = GetStore(__LINE__, hwnd);
    PROPVARIANT pvSet, pv;

    if (!pStore)
        return;

    PropVariantInit(&pvSet);
    pvSet.vt = VT_LPWSTR;
    pvSet.pwszVal = const_cast<PWSTR>(L"some text");
    SetAndGetText(__LINE__, pStore, s_KeyTitle, pvSet, S_OK, L"some text");
    SetAndGetText(__LINE__, pStore, s_KeyUnused, pvSet, S_FALSE, L"some text");
    SetAndGet(__LINE__, pStore, s_KeyAuthor, pvSet, S_OK, &pv, S_OK, VT_VECTOR | VT_LPWSTR);
    if (pv.vt == (VT_VECTOR | VT_LPWSTR))
    {
        ok(pv.calpwstr.cElems == 1, "%lu elements\n", pv.calpwstr.cElems);
        if (pv.calpwstr.cElems == 1)
            ok(!wcscmp(pv.calpwstr.pElems[0], L"some text"), "Got %S\n", pv.calpwstr.pElems[0]);
    }
    PropVariantClear(&pv);
    SetAndGet(__LINE__, pStore, s_KeyRating, pvSet, S_OK, &pv, TYPE_E_TYPEMISMATCH, VT_EMPTY);
    SetAndGet(__LINE__, pStore, s_KeyPinning, pvSet, S_OK, &pv, TYPE_E_TYPEMISMATCH, VT_EMPTY);

    pvSet.vt = VT_UI4;
    pvSet.ulVal = 50;
    SetAndGet(__LINE__, pStore, s_KeyRating, pvSet, S_OK, &pv, S_OK, VT_UI4);
    ok(pv.ulVal == 50, "Got %lu\n", pv.ulVal);
    SetAndGet(__LINE__, pStore, s_KeyPinOption, pvSet, S_OK, &pv, INPLACE_S_TRUNCATED, VT_EMPTY);
    SetAndGetText(__LINE__, pStore, s_KeyId, pvSet, S_OK, L"50");

    pvSet.vt = VT_BOOL;
    pvSet.boolVal = VARIANT_TRUE;
    SetAndGet(__LINE__, pStore, s_KeyPinning, pvSet, S_OK, &pv, S_OK, VT_BOOL);
    ok(pv.boolVal == VARIANT_TRUE, "Got %d\n", pv.boolVal);
    SetAndGet(__LINE__, pStore, s_KeySeparator, pvSet, S_OK, &pv, S_OK, VT_BOOL);
    ok(pv.boolVal == VARIANT_TRUE, "Got %d\n", pv.boolVal);
    SetAndGetText(__LINE__, pStore, s_KeyId, pvSet, S_OK, L"-1");
    pvSet.boolVal = VARIANT_FALSE;
    SetAndGet(__LINE__, pStore, s_KeyPinning, pvSet, S_OK, &pv, S_OK, VT_BOOL);
    ok(pv.boolVal == VARIANT_FALSE, "Got %d\n", pv.boolVal);

    pStore->Release();
    DestroyWindow(hwnd);
}

static void Test_Types(void)
{
    HWND hwnd = MakeWindow(NULL);
    IPropertyStore *pStore = GetStore(__LINE__, hwnd);
    PWSTR pszTexts[] = { const_cast<PWSTR>(L"first"), const_cast<PWSTR>(L"second") };
    WCHAR szText[300];
    PROPVARIANT pvSet, pv;

    if (!pStore)
        return;

#define TEST_TYPE(type, member, value, text) \
    do \
    { \
        PropVariantInit(&pvSet); \
        pvSet.vt = type; \
        pvSet.member = value; \
        SetAndGetText(__LINE__, pStore, s_KeyOwn, pvSet, S_FALSE, text); \
    } while (0)

    TEST_TYPE(VT_I1, cVal, -5, L"-5");
    TEST_TYPE(VT_UI1, bVal, 200, L"200");
    TEST_TYPE(VT_I2, iVal, -300, L"-300");
    TEST_TYPE(VT_UI2, uiVal, 60000, L"60000");
    TEST_TYPE(VT_I4, lVal, -7, L"-7");
    TEST_TYPE(VT_UI4, ulVal, 4000000000u, L"4000000000");
    TEST_TYPE(VT_I8, hVal.QuadPart, -5000000000ll, L"-5000000000");
    TEST_TYPE(VT_UI8, uhVal.QuadPart, 5000000000ull, L"5000000000");
    TEST_TYPE(VT_INT, lVal, -70000, L"-70000");
    TEST_TYPE(VT_UINT, ulVal, 70000, L"70000");
    TEST_TYPE(VT_R4, fltVal, 1.5f, L"1.5");
    TEST_TYPE(VT_R8, dblVal, 0.1, L"0.1");
    TEST_TYPE(VT_R8, dblVal, 1e20, L"1E+20");
    TEST_TYPE(VT_BOOL, boolVal, VARIANT_TRUE, L"-1");
    TEST_TYPE(VT_BOOL, boolVal, VARIANT_FALSE, L"0");
#undef TEST_TYPE

    PropVariantInit(&pvSet);
    pvSet.vt = VT_LPSTR;
    pvSet.pszVal = const_cast<PSTR>("Test.Ansi");
    SetAndGetText(__LINE__, pStore, s_KeyId, pvSet, S_OK, L"Test.Ansi");
    pvSet.vt = VT_CLSID;
    pvSet.puuid = const_cast<GUID *>(&s_KeyOwn.fmtid);
    SetAndGetText(__LINE__, pStore, s_KeyId, pvSet, S_OK, L"{5B1C0F3E-2D64-4A0B-9177-0C3A5E2184D6}");

    /* The day and the time, with 23 characters */
    pvSet.vt = VT_FILETIME;
    pvSet.filetime.dwLowDateTime = 0x5e7b4000;
    pvSet.filetime.dwHighDateTime = 0x01d5c037;
    SetAndGet(__LINE__, pStore, s_KeyOwn, pvSet, S_OK, &pv, S_FALSE, VT_LPWSTR);
    if (pv.vt == VT_LPWSTR)
        ok(!wcsncmp(pv.pwszVal, L"2020/01/01:00:06:51.", 20) && wcslen(pv.pwszVal) == 23, "Got %S\n", pv.pwszVal);
    PropVariantClear(&pv);

    PropVariantInit(&pvSet);
    pvSet.vt = VT_VECTOR | VT_LPWSTR;
    pvSet.calpwstr.cElems = 2;
    pvSet.calpwstr.pElems = pszTexts;
    SetAndGetText(__LINE__, pStore, s_KeyOwn, pvSet, S_FALSE, L"first; second");
    pvSet.calpwstr.cElems = 1;
    SetAndGetText(__LINE__, pStore, s_KeyOwn, pvSet, S_FALSE, L"first");

    PropVariantInit(&pvSet);
    pvSet.vt = VT_NULL;
    SetAndGet(__LINE__, pStore, s_KeyId, pvSet, S_OK, &pv, S_OK, VT_NULL);

    /* An atom has 255 characters at most; a much longer text leaves the old value */
    static const struct
    {
        UINT cch;
        HRESULT hr;
    } s_Lengths[] =
    {
        { 253, S_OK }, { 254, S_OK }, { 255, S_OK }, { 256, E_INVALIDARG }, { 257, E_INVALIDARG },
        { 299, HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) },
    };
    PropVariantInit(&pvSet);
    pvSet.vt = VT_LPWSTR;
    pvSet.pwszVal = szText;
    for (UINT i = 0; i < _countof(s_Lengths); ++i)
    {
        for (UINT k = 0; k < s_Lengths[i].cch; ++k)
            szText[k] = L'b';
        szText[s_Lengths[i].cch] = UNICODE_NULL;
        SetAndGet(__LINE__, pStore, s_KeyId, pvSet, s_Lengths[i].hr, &pv, S_OK, s_Lengths[i].hr == E_INVALIDARG ? VT_EMPTY : VT_LPWSTR);
        if (pv.vt == VT_LPWSTR)
            ok(!wcscmp(pv.pwszVal, s_Lengths[i].hr == S_OK ? szText : L"old value"), "%u: got %S\n", s_Lengths[i].cch, pv.pwszVal);
        PropVariantClear(&pv);
    }

    pStore->Release();
    DestroyWindow(hwnd);
}

static void Test_GetAt(void)
{
    HWND hwnd = MakeWindow(NULL);
    IPropertyStore *pStore = GetStore(__LINE__, hwnd);
    const PROPERTYKEY *Keys[] = { &s_KeyOwn, &s_KeyId, &s_KeyRelaunch, &s_KeyIcon };
    PROPERTYKEY key, keyNone;
    HRESULT hr;
    UINT i;

    if (!pStore)
        return;

    memset(&keyNone, 0xee, sizeof(keyNone));
    key = keyNone;
    hr = pStore->GetAt(0, &key);
    ok(hr == E_FAIL, "hr = 0x%lx\n", hr);
    ok(!memcmp(&key, &keyNone, sizeof(key)), "The key was written\n");

    for (i = 0; i < _countof(Keys); ++i)
        SetString(__LINE__, hwnd, *Keys[i], L"value");
    for (i = 0; i < _countof(Keys); ++i)
    {
        hr = pStore->GetAt(i, &key);
        ok(hr == S_OK, "%u: hr = 0x%lx\n", i, hr);
        ok(!memcmp(&key, Keys[i], sizeof(key)), "%u: another key, pid %lu\n", i, key.pid);
    }
    key = keyNone;
    hr = pStore->GetAt(i, &key);
    ok(hr == E_INVALIDARG, "hr = 0x%lx\n", hr);
    ok(!memcmp(&key, &keyNone, sizeof(key)), "The key was written\n");

    for (i = 0; i < _countof(Keys); ++i)
        SetString(__LINE__, hwnd, *Keys[i], NULL);
    pStore->Release();
    DestroyWindow(hwnd);
}

static void Test_Store(void)
{
    HWND hwnd = MakeWindow(NULL);
    IPropertyStore *pStore1 = GetStore(__LINE__, hwnd), *pStore2 = GetStore(__LINE__, hwnd);
    PROPERTYKEY key;
    PROPVARIANT pv;
    WCHAR szText[301];
    HRESULT hr;

    if (!pStore1 || !pStore2)
        return;
    ok(pStore1 != pStore2, "The same store\n");

    /* What is set through one is there for the other at once */
    PropVariantInit(&pv);
    pv.vt = VT_LPWSTR;
    pv.pwszVal = const_cast<PWSTR>(L"Test.One");
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    ExpectKept(__LINE__, pStore1, s_KeyId, L"Test.One", 1);
    ExpectKept(__LINE__, pStore2, s_KeyId, L"Test.One", 1);

    SetString(__LINE__, hwnd, s_KeyId, L"Test With Spaces");
    ExpectString(__LINE__, hwnd, s_KeyId, L"Test With Spaces");
    hr = pStore1->GetAt(0, &key);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    ok(IsEqualGUID(key.fmtid, s_KeyId.fmtid) && key.pid == s_KeyId.pid, "Another key, pid %lu\n", key.pid);
    hr = pStore1->GetAt(100, &key);
    ok(hr == E_INVALIDARG, "hr = 0x%lx\n", hr);
    hr = pStore1->Commit();
    ok(hr == S_OK, "hr = 0x%lx\n", hr);

    /* A text that cannot be kept takes the old value away */
    PropVariantInit(&pv);
    pv.vt = VT_LPWSTR;
    szText[0] = UNICODE_NULL;
    pv.pwszVal = szText;
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "hr = 0x%lx\n", hr);
    ExpectString(__LINE__, hwnd, s_KeyId, NULL);
    for (int i = 0; i < 300; ++i)
        szText[i] = L'a';
    szText[300] = UNICODE_NULL;
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER), "hr = 0x%lx\n", hr);
    ExpectString(__LINE__, hwnd, s_KeyId, NULL);

    /* Every type comes back as text */
    pv.vt = VT_BSTR;
    pv.bstrVal = SysAllocString(L"Test.Bstr");
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    PropVariantClear(&pv);
    ExpectString(__LINE__, hwnd, s_KeyId, L"Test.Bstr");
    SetString(__LINE__, hwnd, s_KeyOwn, L"free text");
    ExpectStringEx(__LINE__, hwnd, s_KeyOwn, L"free text", S_FALSE);
    pv.vt = VT_UI4;
    pv.ulVal = 7;
    hr = pStore1->SetValue(s_KeyOwn, pv);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    ExpectStringEx(__LINE__, hwnd, s_KeyOwn, L"7", S_FALSE);
    pv.vt = VT_I4;
    pv.lVal = -7;
    hr = pStore1->SetValue(s_KeyOwn, pv);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    ExpectStringEx(__LINE__, hwnd, s_KeyOwn, L"-7", S_FALSE);
    pv.vt = VT_BOOL;
    pv.boolVal = VARIANT_TRUE;
    hr = pStore1->SetValue(s_KeyOwn, pv);
    ok(hr == S_OK, "hr = 0x%lx\n", hr);
    ExpectStringEx(__LINE__, hwnd, s_KeyOwn, L"-1", S_FALSE);
    SetString(__LINE__, hwnd, s_KeyOwn, NULL);
    SetString(__LINE__, hwnd, s_KeyId, NULL);

    /* A store does not notice that its window goes, only a change fails */
    DestroyWindow(hwnd);
    ExpectKept(__LINE__, pStore1, s_KeyId, NULL, 0);
    pv.vt = VT_LPWSTR;
    pv.pwszVal = const_cast<PWSTR>(L"Test.Late");
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE), "hr = 0x%lx\n", hr);
    PropVariantInit(&pv);
    hr = pStore1->SetValue(s_KeyId, pv);
    ok(hr == S_OK, "Taking away: 0x%lx\n", hr);
    ExpectKept(__LINE__, pStore1, s_KeyId, NULL, 0);

    /* The handle of the destroyed window still gets a store */
    ExpectCount(__LINE__, hwnd, 0);
    ExpectString(__LINE__, hwnd, s_KeyId, NULL);

    ok(pStore1->Release() == 0, "The store stays\n");
    ok(pStore2->Release() == 0, "The store stays\n");
}

/* Each text on a window of its own, all at the same time */
static void Test_Texts(void)
{
    static const struct
    {
        PCWSTR pszText, pszExpected; /* NULL: refused */
    } s_Texts[] =
    {
        /* The first spelling counts */
        { L"test.case", L"test.case" }, { L"Test.case", L"test.case" }, { L"TEST.CASE", L"test.case" },
        /* Numbers of atoms */
        { L"#7", L"#7" }, { L"#007", L"#7" }, { L"#49153", NULL }, { L"#0", NULL }, { L"7", L"7" },
        /* Control characters */
        { L"ab\x0001" L"cd", L"ab\x0001" L"cd" }, { L"\x0001" L"ab", L"\x0001" L"ab" }, { L"ab\tcd", L"ab\tcd" },
    };
    HWND hwnd[_countof(s_Texts)];
    UINT i;

    for (i = 0; i < _countof(s_Texts); ++i)
    {
        IPropertyStore *pStore;
        PROPVARIANT pv;
        HRESULT hr;

        hwnd[i] = MakeWindow(NULL);
        pStore = GetStore(__LINE__, hwnd[i]);
        if (!pStore)
            continue;
        PropVariantInit(&pv);
        pv.vt = VT_LPWSTR;
        pv.pwszVal = const_cast<PWSTR>(s_Texts[i].pszText);
        hr = pStore->SetValue(s_KeyId, pv);
        ok(hr == (s_Texts[i].pszExpected ? S_OK : E_INVALIDARG), "Text %u: 0x%lx\n", i, hr);
        pStore->Release();
    }
    for (i = 0; i < _countof(s_Texts); ++i)
    {
        ExpectString(__LINE__, hwnd[i], s_KeyId, s_Texts[i].pszExpected);
        SetString(__LINE__, hwnd[i], s_KeyId, NULL);
        ExpectCount(__LINE__, hwnd[i], 0);
        DestroyWindow(hwnd[i]);
    }
}

/* Every new window starts without values */
static void Test_ManyWindows(void)
{
    WCHAR szId[32];
    HWND hwnd;
    UINT i;

    for (i = 0; i < 100; ++i)
    {
        hwnd = MakeWindow(NULL);
        ExpectString(__LINE__, hwnd, s_KeyId, NULL);
        wsprintfW(szId, L"Test.%u", i);
        SetString(__LINE__, hwnd, s_KeyId, szId);
        ExpectString(__LINE__, hwnd, s_KeyId, szId);
        DestroyWindow(hwnd);
    }
}

/* Runs in the other process */
static void Test_InOtherProcess(HWND hwnd)
{
    ExpectString(__LINE__, hwnd, s_KeyId, L"Test.Parent");
    ExpectCount(__LINE__, hwnd, 1);
    SetString(__LINE__, hwnd, s_KeyRelaunch, L"other.exe");
    ExpectString(__LINE__, hwnd, s_KeyRelaunch, L"other.exe");
}

static void Test_OtherProcess(void)
{
    HWND hwnd = MakeWindow(NULL);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    CHAR szCommand[MAX_PATH + 100];
    char **argv;
    BOOL ret;

    SetString(__LINE__, hwnd, s_KeyId, L"Test.Parent");
    winetest_get_mainargs(&argv);
    sprintf(szCommand, "\"%s\" SHGetPropertyStoreForWindow %lu", argv[0], (ULONG)(ULONG_PTR)hwnd);
    ret = CreateProcessA(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "CreateProcess failed: %lu\n", GetLastError());
    if (ret)
    {
        DWORD dwExit = 12345;
        WaitFor(pi.hProcess);
        GetExitCodeProcess(pi.hProcess, &dwExit);
        ok(dwExit == 0, "%lu failures in the other process\n", dwExit);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    ExpectCount(__LINE__, hwnd, 2);
    ExpectString(__LINE__, hwnd, s_KeyId, L"Test.Parent");
    ExpectString(__LINE__, hwnd, s_KeyRelaunch, L"other.exe");
    SetString(__LINE__, hwnd, s_KeyId, NULL);
    SetString(__LINE__, hwnd, s_KeyRelaunch, NULL);
    DestroyWindow(hwnd);
}

START_TEST(SHGetPropertyStoreForWindow)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    s_pGet = (FN_SHGetPropertyStoreForWindow)GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHGetPropertyStoreForWindow");
    if (!s_pGet && is_reactos() && !GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32EnumProcesses"))
    {
        skip("No NT 6.1 exports\n");
        return;
    }
    ok(s_pGet != NULL, "SHGetPropertyStoreForWindow is not exported\n");
    if (!s_pGet)
        return;

    CoInitialize(NULL);
    if (argc >= 3)
    {
        Test_InOtherProcess((HWND)(ULONG_PTR)strtoul(argv[2], NULL, 10));
    }
    else
    {
        Test_Values();
        Test_Store();
        Test_MessageWindow();
        Test_Interfaces();
        Test_Handles();
        Test_Properties();
        Test_Types();
        Test_GetAt();
        Test_Texts();
        Test_ManyWindows();
        Test_OtherProcess();
    }
    CoUninitialize();
}

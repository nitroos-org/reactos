/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for AssocQueryString ASSOCSTR_PROGID, ASSOCSTR_DELEGATEEXECUTE and ASSOCSTR_APPID
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations were measured on Windows 10 (10.0.19045) with keys owned by the test.
 */

#include "shelltest.h"
#include <shlwapi.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <shellutils.h>

#define K_ASSOCSTR_DELEGATEEXECUTE ((ASSOCSTR)18)
#define K_ASSOCSTR_PROGID ((ASSOCSTR)20)
#define K_ASSOCSTR_APPID ((ASSOCSTR)21)
#define CLS L"Software\\Classes\\"
#define PROTO L"rostestprogid31"
#define EXT L".rostestprogid31"
#define PROGID L"RosTestProgId31.File"
#define DELEGATE L"{A56A841F-E974-45C1-8001-7E3F8A085917}"
#define AUMID L"RosTest.ProgId31!App"

static void SetStr(LPCWSTR pszKey, LPCWSTR pszName, LPCWSTR pszValue)
{
    HKEY hKey;
    LONG err = RegCreateKeyExW(HKEY_CURRENT_USER, pszKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    ok(err == ERROR_SUCCESS, "RegCreateKeyEx %ls: %ld\n", pszKey, err);
    if (err)
        return;
    RegSetValueExW(hKey, pszName, 0, REG_SZ, (const BYTE *)pszValue, (lstrlenW(pszValue) + 1) * sizeof(WCHAR));
    RegCloseKey(hKey);
}

static void Check(int line, ASSOCF flags, ASSOCSTR str, LPCWSTR pszAssoc, LPCWSTR pszExtra, HRESULT hrExp, LPCWSTR pszExp)
{
    WCHAR sz[MAX_PATH] = L"";
    DWORD cch = _countof(sz);
    HRESULT hr = AssocQueryStringW(flags, str, pszAssoc, pszExtra, sz, &cch);
    ok(hr == hrExp, "line %d: %ls str %d: hr 0x%lx, expected 0x%lx\n", line, pszAssoc, (int)str, hr, hrExp);
    if (hrExp == S_OK && hr == S_OK)
        ok(!lstrcmpW(sz, pszExp), "line %d: %ls str %d: got %ls, expected %ls\n", line, pszAssoc, (int)str, sz, pszExp);
}

// QueryCurrentDefault at the effective level of a URL protocol is the ProgID, not the command line (Windows 10)
static void CheckQCD(int line, IApplicationAssociationRegistration *pAAR, LPCWSTR pszQuery, HRESULT hrExp, LPCWSTR pszExp)
{
    LPWSTR psz = NULL;
    HRESULT hr = pAAR->QueryCurrentDefault(pszQuery, AT_URLPROTOCOL, AL_EFFECTIVE, &psz);
    ok(hr == hrExp, "line %d: %ls: hr 0x%lx, expected 0x%lx\n", line, pszQuery, hr, hrExp);
    if (hrExp == S_OK && hr == S_OK)
        ok(psz && !lstrcmpW(psz, pszExp), "line %d: %ls: got %ls, expected %ls\n", line, pszQuery, psz, pszExp);
    if (psz)
        CoTaskMemFree(psz);
}

static void TestQCD(void)
{
    IApplicationAssociationRegistration *pAAR = NULL;
    HRESULT hr = CoCreateInstance(CLSID_ApplicationAssociationRegistration, NULL, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARG(IApplicationAssociationRegistration, &pAAR));
    if (FAILED(hr))
    {
        skip("IApplicationAssociationRegistration is not available\n");
        return;
    }
    CheckQCD(__LINE__, pAAR, PROTO, S_OK, PROTO);
    CheckQCD(__LINE__, pAAR, PROTO L"\\shell", S_OK, PROTO L"\\shell");
    CheckQCD(__LINE__, pAAR, L"rostestprogid31nosuch", HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION), NULL);
    pAAR->Release();
}

START_TEST(AssocQueryStringProgId)
{
    CoInitialize(NULL);
    SetStr(CLS PROTO, NULL, L"URL:RosTest");
    SetStr(CLS PROTO, L"URL Protocol", L"");
    SetStr(CLS PROTO L"\\shell\\open\\command", NULL, L"C:\\rostest.exe \"%1\"");
    SetStr(CLS PROTO L"\\shell\\open\\command", L"DelegateExecute", DELEGATE);
    SetStr(CLS PROTO L"\\Application", L"AppUserModelID", AUMID);

    SetStr(CLS EXT, NULL, PROGID);
    SetStr(CLS PROGID, NULL, L"Ros test file");

    Check(__LINE__, 0, K_ASSOCSTR_PROGID, PROTO, NULL, S_OK, PROTO);
    Check(__LINE__, 0, K_ASSOCSTR_PROGID, EXT, NULL, S_OK, PROGID);
    Check(__LINE__, 0, K_ASSOCSTR_DELEGATEEXECUTE, PROTO, NULL, S_OK, DELEGATE);
    Check(__LINE__, 0, K_ASSOCSTR_APPID, PROTO, NULL, S_OK, AUMID);

    TestQCD();

    // a name longer than MAX_PATH is answered in full or not at all, never cut
    {
        WCHAR szLong[400], szOut[500] = L"";
        DWORD cch = _countof(szOut);
        for (int i = 0; i < 399; i++)
            szLong[i] = L'q';
        szLong[399] = 0;
        HRESULT hr = AssocQueryStringW(0, K_ASSOCSTR_PROGID, szLong, NULL, szOut, &cch);
        ok(FAILED(hr) || wcscmp(szOut, szLong) == 0, "Long name: hr=0x%lx, answer length %u\n", hr, (UINT)wcslen(szOut));
    }

    SHDeleteKeyW(HKEY_CURRENT_USER, CLS PROTO);
    SHDeleteKeyW(HKEY_CURRENT_USER, CLS EXT);
    SHDeleteKeyW(HKEY_CURRENT_USER, CLS PROGID);
    CoUninitialize();
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for IApplicationActivationManager
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The class and the answer for an app that is not installed (measured on Windows 10 22H2: ShellExecute
 * of shell:AppsFolder\<unknown> is 2, no window). The applications of an installed package are tested
 * in appxsvc_apitest (AppxStage) with a package added through the service. What Windows answers for
 * an application that is registered but cannot be started is VERIFY ON ORACLE.
 */

#include "shelltest.h"
#include <shellutils.h>

#define PKG_FAMILY  L"Nitro.ShellTest_nitrotest0001"

static const LPCWSTR s_Bad[] =
{
    PKG_FAMILY L"!Missing", PKG_FAMILY, PKG_FAMILY L"!", L"!App", PKG_FAMILY L"!..\\App",
    PKG_FAMILY L"!App\\x", PKG_FAMILY L"!Escape", PKG_FAMILY L"!Abs",
};

/* Whether the application of a package is registered for the user is the deployment service's record of the caller: the rows that start
 * an installed package are in appxsvc_apitest (AppxStage), where a real package is added through the service. Here: what is answered for
 * names that no package has, and that nothing a user writes in its own registry key registers a package. */
static void TestPackagedApps(IApplicationActivationManager *pAAM)
{
    DWORD dwPid;
    HRESULT hr;
    SHELLEXECUTEINFOW sei;
    HKEY hUser;

    /* a value in the user's own key, the way the first version recorded a registration, does not make a package known */
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Nitro\\Appx\\Registrations", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hUser, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hUser, L"Nitro.ShellTest_1.0.0.0_x64__nitrotest0001", 0, REG_MULTI_SZ, (const BYTE *)L"\0", 2 * sizeof(WCHAR));
        dwPid = 0x1234;
        hr = pAAM->ActivateApplication(PKG_FAMILY L"!App", L"/c exit 5", AO_NONE, &dwPid);
        ok(hr == (HRESULT)0x80073CF1L || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED), "got 0x%lx\n", hr);
        ok(dwPid == 0, "got %lu\n", dwPid);
        RegDeleteValueW(hUser, L"Nitro.ShellTest_1.0.0.0_x64__nitrotest0001");
        RegCloseKey(hUser);
    }

    /* names that are not an application: nothing is started, no folder is shown */
    for (UINT i = 0; i < _countof(s_Bad); i++)
    {
        dwPid = 0x1234;
        hr = pAAM->ActivateApplication(s_Bad[i], L"/c exit 5", AO_NONE, &dwPid);
        ok(FAILED(hr), "%u: got 0x%lx\n", i, hr);
        ok(dwPid == 0, "%u: got %lu\n", i, dwPid);

        WCHAR szName[300];
        wsprintfW(szName, L"shell:AppsFolder\\%s", s_Bad[i]);
        ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpFile = szName;
        sei.nShow = SW_HIDE;
        SetLastError(0);
        ok(!ShellExecuteExW(&sei), "%u: started\n", i);
        ok(sei.hProcess == NULL, "%u: process\n", i);
        /* measured on Windows 10: a name that is not installed is 2, no window */
        ok((DWORD_PTR)sei.hInstApp == 2 || GetLastError() == ERROR_ACCESS_DENIED, "%u: hInstApp %lu error %lu\n", i, (DWORD)(DWORD_PTR)sei.hInstApp, GetLastError());
        if (sei.hProcess)
            CloseHandle(sei.hProcess);
    }

    /* a name that is installed under no family: 2 and ERROR_FILE_NOT_FOUND */
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpFile = L"shell:AppsFolder\\Contoso.NoSuchApp_8wekyb3d8bbwe!App";
    sei.nShow = SW_HIDE;
    SetLastError(0);
    ok(!ShellExecuteExW(&sei), "started\n");
    ok((DWORD_PTR)sei.hInstApp == 2 && GetLastError() == ERROR_FILE_NOT_FOUND, "hInstApp %lu error %lu\n", (DWORD)(DWORD_PTR)sei.hInstApp, GetLastError());
}

START_TEST(ApplicationActivationManager)
{
    CComPtr<IApplicationActivationManager> pAAM;
    DWORD dwPid;
    HRESULT hrInit = CoInitialize(NULL);
    HRESULT hr = CoCreateInstance(CLSID_ApplicationActivationManager, NULL, CLSCTX_ALL,
                                  IID_PPV_ARG(IApplicationActivationManager, &pAAM));
    if (FAILED(hr))
    {
        skip("IApplicationActivationManager is not available (0x%lx)\n", hr);
        goto Quit;
    }

    dwPid = 0x1234;
    hr = pAAM->ActivateApplication(L"Contoso.NoSuchApp_8wekyb3d8bbwe!App", NULL, AO_NONE, &dwPid);
    ok(hr == (HRESULT)0x80073CF1L, "got 0x%lx\n", hr);
    ok(dwPid == 0, "got %lu\n", dwPid);

    TestPackagedApps(pAAM);

Quit:
    pAAM.Release();
    if (SUCCEEDED(hrInit))
        CoUninitialize();
}

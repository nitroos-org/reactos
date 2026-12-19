/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: DLL entry points and registration
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testsnap.h"

HINSTANCE g_hInstance;

static const MMCCLASSENTRY g_Classes[] =
{
    { &CLSID_MmcTestSnap, CreateTestComponentData },
    { &CLSID_MmcTestSnapAbout, CreateTestAbout },
    { &CLSID_MmcTestControl, CreateTestControl },
};

static const MMCSNAPIN_NODETYPE g_NodeTypes[] =
{
    { &NODETYPE_MmcTestRoot, L"MMC test snap-in root" },
    { &NODETYPE_MmcTestFolder, L"MMC test snap-in folder" },
    { &NODETYPE_MmcTestItem, L"MMC test snap-in item" },
};

static void FillRegInfo(MMCSNAPIN_REGINFO *pInfo)
{
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->cbSize = sizeof(*pInfo);
    pInfo->pClsid = &CLSID_MmcTestSnap;
    pInfo->pszNameString = MMCTESTSNAP_NAME;
    pInfo->pAboutClsid = &CLSID_MmcTestSnapAbout;
    pInfo->pszProvider = L"NitroOS tests";
    pInfo->pszVersion = L"1.0";
    pInfo->bStandAlone = TRUE;
    pInfo->cNodeTypes = _countof(g_NodeTypes);
    pInfo->pNodeTypes = g_NodeTypes;
}

static HRESULT GetOwnPath(WCHAR *pszPath, UINT cch)
{
    DWORD n = GetModuleFileNameW(g_hInstance, pszPath, cch);
    return (n && n < cch) ? S_OK : HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    else if (dwReason == DLL_PROCESS_DETACH)
    {
        UnregisterControlClass();
    }
    return TRUE;
}

STDAPI DllCanUnloadNow()
{
    return MmcCanUnloadNow();
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    return MmcGetClassObject(g_Classes, _countof(g_Classes), rclsid, riid, ppv);
}

STDAPI DllRegisterServer()
{
    WCHAR szPath[MAX_PATH];
    HRESULT hr = GetOwnPath(szPath, _countof(szPath));
    if (FAILED(hr))
        return hr;

    UINT done = 0;
    for (; done < _countof(g_Classes); done++)
    {
        hr = MmcRegisterComClass(HKEY_LOCAL_MACHINE, *g_Classes[done].pClsid, L"NitroOS MMC test snap-in class",
                                 szPath, NULL);
        if (FAILED(hr))
            break;
    }
    if (SUCCEEDED(hr))
    {
        MMCSNAPIN_REGINFO info;
        FillRegInfo(&info);
        hr = MmcRegisterSnapin(HKEY_LOCAL_MACHINE, &info);
    }
    if (FAILED(hr))
    {
        while (done--)
            MmcUnregisterComClass(HKEY_LOCAL_MACHINE, *g_Classes[done].pClsid);
    }
    return hr;
}

STDAPI DllUnregisterServer()
{
    MMCSNAPIN_REGINFO info;
    FillRegInfo(&info);
    HRESULT hr = MmcUnregisterSnapin(HKEY_LOCAL_MACHINE, &info);
    for (UINT i = 0; i < _countof(g_Classes); i++)
    {
        HRESULT hr2 = MmcUnregisterComClass(HKEY_LOCAL_MACHINE, *g_Classes[i].pClsid);
        if (SUCCEEDED(hr) && FAILED(hr2))
            hr = hr2;
    }
    return hr;
}

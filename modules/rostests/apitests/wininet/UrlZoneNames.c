/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the security zone of servers that are named without a dot
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <objbase.h>
#include <urlmon.h>

typedef HRESULT (WINAPI *FN_CreateSecurityManager)(IServiceProvider *, IInternetSecurityManager **, DWORD);

#define ZONEMAP_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\ZoneMap"

static const struct
{
    LPCWSTR Url;
    DWORD Zone;
} Tests[] =
{
    { L"http://intra/", URLZONE_INTRANET },
    { L"http://INTRA/a/b?c=d", URLZONE_INTRANET },
    { L"http://intra:8080/", URLZONE_INTRANET },
    { L"http://user@intra/", URLZONE_INTRANET },
    { L"http://intra./", URLZONE_INTERNET },
    { L"http://a-b/", URLZONE_INTRANET },
    { L"http://a_b/", URLZONE_INTRANET },
    { L"http://a%62/", URLZONE_INTRANET },
    { L"https://intra/", URLZONE_INTRANET },
    { L"ftp://intra/", URLZONE_INTRANET },
    { L"file://intra/share/a.txt", URLZONE_INTRANET },
    { L"\\\\intra\\share\\a.txt", URLZONE_INTRANET },
    { L"file:///C:/a.txt", URLZONE_LOCAL_MACHINE },
    { L"gopher://intra/", URLZONE_INTERNET },
    { L"telnet://intra/", URLZONE_INTRANET },
    { L"news://intra/", URLZONE_INTRANET },
    { L"unknown://intra/", URLZONE_INTERNET },
    { L"unknown:intra", URLZONE_INTERNET },
    { L"mailto:intra", URLZONE_INTERNET },
    { L"http://localhost/", URLZONE_INTRANET },
    { L"https://localhost/", URLZONE_INTRANET },
    { L"http://127.0.0.1/", URLZONE_INTERNET },
    { L"http://127.1/", URLZONE_INTERNET },
    { L"http://2130706433/", URLZONE_INTERNET },
    { L"http://10.1.2.3/", URLZONE_INTERNET },
    { L"http://[::1]/", URLZONE_INTERNET },
    { L"http://1/", URLZONE_INTERNET },
    { L"http://1a/", URLZONE_INTRANET },
    { L"http://name.example.test/", URLZONE_INTERNET },
    { L"http://test./", URLZONE_INTERNET },
    { L"http://.test/", URLZONE_INTERNET },
};

static BOOL IsValueSet(LPCWSTR Name)
{
    DWORD Value = 0, Size = sizeof(Value);

    if (RegGetValueW(HKEY_CURRENT_USER, ZONEMAP_KEY, Name, RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS)
    {
        Size = sizeof(Value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, ZONEMAP_KEY, Name, RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS)
            return FALSE;
    }
    return Value != 0;
}

START_TEST(UrlZoneNames)
{
    FN_CreateSecurityManager pCreateSecurityManager;
    IInternetSecurityManager *Manager;
    HRESULT hr;
    DWORD Zone;
    ULONG i;

    if (!IsValueSet(L"IntranetName") || !IsValueSet(L"UNCAsIntranet"))
    {
        skip("The intranet rules of the zone map are turned off\n");
        return;
    }

    pCreateSecurityManager = (FN_CreateSecurityManager)GetProcAddress(LoadLibraryW(L"urlmon.dll"),
                                                                      "CoInternetCreateSecurityManager");
    if (!pCreateSecurityManager)
    {
        skip("No CoInternetCreateSecurityManager\n");
        return;
    }

    hr = pCreateSecurityManager(NULL, &Manager, 0);
    ok(hr == S_OK, "hr 0x%08lx\n", hr);
    if (FAILED(hr))
        return;

    for (i = 0; i < _countof(Tests); i++)
    {
        Zone = 0xdeadbeef;
        hr = IInternetSecurityManager_MapUrlToZone(Manager, Tests[i].Url, &Zone, 0);
        ok(hr == S_OK, "%ls: hr 0x%08lx\n", Tests[i].Url, hr);
        ok(Zone == Tests[i].Zone, "%ls: zone %lu, expected %lu\n", Tests[i].Url, Zone, Tests[i].Zone);
    }
    IInternetSecurityManager_Release(Manager);
}

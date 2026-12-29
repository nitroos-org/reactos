/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the items of the network connections folder
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <shlobj.h>
#include <shlwapi.h>

static const CLSID CLSID_Connections =
    { 0x7007ACC7, 0x3202, 0x11D1, { 0xAA, 0xD2, 0x00, 0x80, 0x5F, 0xC1, 0x27, 0x0E } };

/* The first column is the name on every version; the others have moved */
static void TestItem(IShellFolder2 *Folder, LPCITEMIDLIST Item, LPCITEMIDLIST Copy)
{
    SHELLDETAILS Details;
    STRRET Name;
    WCHAR DisplayName[MAX_PATH] = L"", Text[MAX_PATH];
    HRESULT hr;
    UINT Column;

    hr = IShellFolder2_GetDisplayNameOf(Folder, Item, SHGDN_NORMAL, &Name);
    ok(hr == S_OK, "GetDisplayNameOf returned %lx\n", hr);
    if (hr == S_OK)
        StrRetToBufW(&Name, Item, DisplayName, _countof(DisplayName));
    ok(DisplayName[0] != UNICODE_NULL, "no display name\n");

    for (Column = 0; Column < 4; ++Column)
    {
        Text[0] = UNICODE_NULL;
        hr = IShellFolder2_GetDetailsOf(Folder, Item, Column, &Details);
        ok(hr == S_OK, "'%S' column %u: %lx\n", DisplayName, Column, hr);
        if (hr != S_OK)
            continue;
        StrRetToBufW(&Details.str, Item, Text, _countof(Text));
        trace("'%S' column %u: '%S'\n", DisplayName, Column, Text);
        if (Column == 0)
            ok(!lstrcmpW(Text, DisplayName), "the name column of '%S' is '%S'\n", DisplayName, Text);
        /* the name of the device */
        if (Column == 3 && is_reactos())
            ok(Text[0] != UNICODE_NULL, "'%S' has no device name\n", DisplayName);
    }

    hr = IShellFolder2_CompareIDs(Folder, 0, Item, Copy);
    ok(hr == S_OK, "'%S' and its copy: %lx\n", DisplayName, hr);
}

START_TEST(ConnectionItems)
{
    IShellFolder2 *Folder = NULL;
    IEnumIDList *Items = NULL;
    LPITEMIDLIST Item, Copy;
    ULONG Count = 0;
    BOOL Wow64 = FALSE;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %lx\n", hr);

    hr = CoCreateInstance(&CLSID_Connections, NULL, CLSCTX_INPROC_SERVER, &IID_IShellFolder2, (void **)&Folder);
    /* The folder may be registered for 64-bit programs only */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    ok(hr == S_OK || (Wow64 && hr == REGDB_E_CLASSNOTREG), "no network connections folder: %lx\n", hr);
    if (hr == S_OK)
    {
        hr = IShellFolder2_EnumObjects(Folder, NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &Items);
        ok(hr == S_OK || hr == S_FALSE, "EnumObjects returned %lx\n", hr);
        while (Items && IEnumIDList_Next(Items, 1, &Item, NULL) == S_OK)
        {
            ++Count;
            Copy = ILClone(Item);
            TestItem(Folder, Item, Copy);
            ILFree(Copy);
            ILFree(Item);
        }
        if (Items)
            IEnumIDList_Release(Items);
        IShellFolder2_Release(Folder);
    }
    if (!Count)
        skip("no connections\n");

    CoUninitialize();
}

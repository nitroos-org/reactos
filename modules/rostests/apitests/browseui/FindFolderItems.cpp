/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the items of the search results folder
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define _UNICODE
#define UNICODE
#include <apitest.h>
#include <shlobj.h>
#include <atlbase.h>
#include <atlcom.h>
#include <shlwapi.h>
#include <strsafe.h>

static const CLSID CLSID_FindFolder_ =
    { 0xE17D4FC0, 0x5564, 0x11D1, { 0x83, 0xF2, 0x00, 0xA0, 0xC9, 0x0D, 0xC8, 0x49 } };

/* The columns of the search results folder before those of the file system */
#define COL_NAME        0
#define COL_LOCATION    1

static WCHAR g_szDir[MAX_PATH];

/* An item of the folder as ReactOS makes it: the path of the folder and the item in that folder */
static LPITEMIDLIST MakeItem(LPCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", g_szDir, pszName);
    CComHeapPtr<ITEMIDLIST> pidlFile(ILCreateFromPathW(szPath));
    if (!pidlFile)
        return NULL;

    LPCITEMIDLIST pidlLast = ILFindLastID(pidlFile);
    SIZE_T cbDir = (wcslen(g_szDir) + 1) * sizeof(WCHAR), cb = sizeof(WORD) + cbDir + pidlLast->mkid.cb;
    LPITEMIDLIST pidl = (LPITEMIDLIST)SHAlloc(cb + sizeof(WORD));
    if (!pidl)
        return NULL;
    ZeroMemory(pidl, cb + sizeof(WORD));
    pidl->mkid.cb = (USHORT)cb;
    CopyMemory(pidl->mkid.abID, g_szDir, cbDir);
    CopyMemory(pidl->mkid.abID + cbDir, pidlLast, pidlLast->mkid.cb);
    return pidl;
}

static void MakeFile(LPCWSTR pszName, BOOL bCreate)
{
    WCHAR szPath[MAX_PATH];
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", g_szDir, pszName);
    if (!bCreate)
    {
        DeleteFileW(szPath);
        return;
    }
    HANDLE hFile = CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "%S was not made, error %lu\n", szPath, GetLastError());
    CloseHandle(hFile);
}

static void CheckName(IShellFolder2 *pFolder, LPCITEMIDLIST pidl, SHGDNF Flags, LPCWSTR pszExpected)
{
    STRRET sr;
    WCHAR szText[MAX_PATH] = L"";
    HRESULT hr = pFolder->GetDisplayNameOf(pidl, Flags, &sr);
    ok(hr == S_OK, "GetDisplayNameOf %lx returned %lx\n", Flags, hr);
    if (hr != S_OK)
        return;
    StrRetToBufW(&sr, pidl, szText, _countof(szText));
    ok(!lstrcmpiW(szText, pszExpected), "GetDisplayNameOf %lx: '%S', expected '%S'\n", Flags, szText, pszExpected);
}

static void CheckColumn(IShellFolder2 *pFolder, LPCITEMIDLIST pidl, UINT iColumn, LPCWSTR pszExpected)
{
    SHELLDETAILS sd;
    WCHAR szText[MAX_PATH] = L"";
    HRESULT hr = pFolder->GetDetailsOf(pidl, iColumn, &sd);
    ok(hr == S_OK, "GetDetailsOf %u returned %lx\n", iColumn, hr);
    if (hr != S_OK)
        return;
    StrRetToBufW(&sd.str, pidl, szText, _countof(szText));
    ok(!lstrcmpiW(szText, pszExpected), "GetDetailsOf %u: '%S', expected '%S'\n", iColumn, szText, pszExpected);
}

static void TestItems(IShellFolder2 *pFolder, LPCITEMIDLIST pidlA, LPCITEMIDLIST pidlB)
{
    WCHAR szPath[MAX_PATH];
    HRESULT hr;

    CheckName(pFolder, pidlA, SHGDN_INFOLDER | SHGDN_FORPARSING, L"a.txt");
    CheckName(pFolder, pidlB, SHGDN_INFOLDER | SHGDN_FORPARSING, L"b.txt");
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\a.txt", g_szDir);
    CheckName(pFolder, pidlA, SHGDN_FORPARSING, szPath);
    CheckColumn(pFolder, pidlA, COL_LOCATION, g_szDir);

    hr = pFolder->CompareIDs(COL_NAME, pidlA, pidlA);
    ok(hr == S_OK, "a and a by name: %lx\n", hr);
    hr = pFolder->CompareIDs(COL_NAME, pidlA, pidlB);
    ok(SUCCEEDED(hr) && (SHORT)HRESULT_CODE(hr) < 0, "a and b by name: %lx\n", hr);
    hr = pFolder->CompareIDs(COL_NAME, pidlB, pidlA);
    ok(SUCCEEDED(hr) && (SHORT)HRESULT_CODE(hr) > 0, "b and a by name: %lx\n", hr);
    hr = pFolder->CompareIDs(COL_LOCATION, pidlA, pidlB);
    ok(hr == S_OK, "a and b by location: %lx\n", hr);
    hr = pFolder->CompareIDs(SHCIDS_CANONICALONLY | COL_NAME, pidlA, pidlA);
    ok(hr == S_OK, "a and a, canonical: %lx\n", hr);

    SFGAOF Attributes = SFGAO_FOLDER | SFGAO_FILESYSTEM;
    hr = pFolder->GetAttributesOf(1, &pidlA, &Attributes);
    ok(hr == S_OK, "GetAttributesOf returned %lx\n", hr);
    ok((Attributes & (SFGAO_FOLDER | SFGAO_FILESYSTEM)) == SFGAO_FILESYSTEM, "attributes %lx\n", Attributes);

    LPCITEMIDLIST Both[] = { pidlA, pidlB };
    CComPtr<IDataObject> pData;
    hr = pFolder->GetUIObjectOf(NULL, 1, Both, IID_IDataObject, NULL, (void **)&pData);
    ok(hr == S_OK && pData, "a data object of one item: %lx\n", hr);
}

START_TEST(FindFolderItems)
{
    WCHAR szTemp[MAX_PATH];
    HRESULT hr;

    if (!is_reactos())
    {
        skip("The layout of the items is that of ReactOS\n");
        return;
    }

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %lx\n", hr);

    GetTempPathW(_countof(szTemp), szTemp);
    GetLongPathNameW(szTemp, szTemp, _countof(szTemp));
    StringCchPrintfW(g_szDir, _countof(g_szDir), L"%sFindFolderItems%lu", szTemp, GetCurrentProcessId());
    ok(CreateDirectoryW(g_szDir, NULL), "no directory, error %lu\n", GetLastError());
    MakeFile(L"a.txt", TRUE);
    MakeFile(L"b.txt", TRUE);

    {
        CComPtr<IShellFolder2> pFolder;
        hr = CoCreateInstance(CLSID_FindFolder_, NULL, CLSCTX_INPROC_SERVER, IID_IShellFolder2, (void **)&pFolder);
        ok(hr == S_OK, "no search results folder: %lx\n", hr);
        if (pFolder)
        {
            CComPtr<IPersistFolder> pPersist;
            ITEMIDLIST Root = { { 0 } };
            hr = pFolder->QueryInterface(IID_IPersistFolder, (void **)&pPersist);
            ok(hr == S_OK, "no IPersistFolder: %lx\n", hr);
            if (pPersist)
            {
                hr = pPersist->Initialize(&Root);
                ok(hr == S_OK, "Initialize returned %lx\n", hr);
            }

            CComHeapPtr<ITEMIDLIST> pidlA(MakeItem(L"a.txt")), pidlB(MakeItem(L"b.txt"));
            ok(pidlA && pidlB, "no items\n");
            if (pidlA && pidlB)
                TestItems(pFolder, pidlA, pidlB);
        }
    }

    MakeFile(L"a.txt", FALSE);
    MakeFile(L"b.txt", FALSE);
    RemoveDirectoryW(g_szDir);
    CoUninitialize();
}

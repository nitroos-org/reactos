/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the applications folder (FOLDERID_AppsFolder, shell:AppsFolder)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "shelltest.h"
#include <knownfolders.h>
#include <shobjidl.h>
#include <propkey.h>
#include <strsafe.h>

static const PROPERTYKEY s_TargetParsingPath =
    { { 0xb9b4b3fc, 0x2b51, 0x4a42, { 0xb5, 0xd8, 0x32, 0x41, 0x46, 0xaf, 0xcf, 0x25 } }, 2 };

static const PROPERTYKEY s_AumidKey =
    { { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };

#define IID_PPV_ARG(Itype, ppType) IID_##Itype, reinterpret_cast<void**>(static_cast<Itype**>(ppType))
#define TEST_AUMID L"NitroOS.AppsFolderTest.App"

static BOOL MakeLink(LPCWSTR path, LPCWSTR aumid)
{
    CComPtr<IShellLinkW> psl;
    CComPtr<IPersistFile> ppf;
    WCHAR cmd[MAX_PATH];

    GetSystemDirectoryW(cmd, _countof(cmd));
    StringCchCatW(cmd, _countof(cmd), L"\\cmd.exe");
    if (FAILED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellLinkW, &psl))))
        return FALSE;
    psl->SetPath(cmd);
    psl->SetArguments(L"/c exit 0");
    if (aumid)
    {
        CComPtr<IPropertyStore> pps;
        PROPVARIANT pv;
        if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARG(IPropertyStore, &pps))))
        {
            pv.vt = VT_LPWSTR;
            pv.pwszVal = (LPWSTR)aumid;
            pps->SetValue(s_AumidKey, pv);
            pps->Commit();
        }
    }
    return SUCCEEDED(psl->QueryInterface(IID_PPV_ARG(IPersistFile, &ppf))) && SUCCEEDED(ppf->Save(path, TRUE));
}

static void TestLaunch(LPCWSTR id)
{
    WCHAR url[MAX_PATH + 32];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    if (wcschr(id, L'\\')) StringCchCopyW(url, _countof(url), id); else
    StringCchPrintfW(url, _countof(url), L"shell:AppsFolder\\%s", id);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = url;
    sei.nShow = SW_HIDE;
    SetLastError(0xDEADBEEF);
    BOOL ret = ShellExecuteExW(&sei);
    ok(ret, "ShellExecuteEx(%ls) failed, error %lu\n", url, GetLastError());
    if (ret && sei.hProcess)
    {
        DWORD dwWait = WaitForSingleObject(sei.hProcess, 8000);
        ok(dwWait == WAIT_OBJECT_0, "the started process did not end (%lu, pid %lu, self %lu)\n", dwWait, GetProcessId(sei.hProcess), GetCurrentProcessId());
        CloseHandle(sei.hProcess);
    }
}

START_TEST(AppsFolder)
{
    HRESULT hr;
    WCHAR dir[MAX_PATH], lnkPlain[MAX_PATH], lnkAumid[MAX_PATH];
    CComPtr<IShellItem> folder;
    CComPtr<IEnumShellItems> en;
    PIDLIST_ABSOLUTE pidl = NULL;
    int count = 0, withName = 0, withId = 0, withTarget = 0, pkgItems = 0, pkgBad = 0;
    WCHAR plainId[MAX_PATH] = L"", aumidName[MAX_PATH] = L"";
    BOOL sawAumid = FALSE;

    CoInitialize(NULL);

    ok_hex(SHGetFolderPathW(NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, NULL, 0, dir), S_OK);
    StringCchPrintfW(lnkPlain, _countof(lnkPlain), L"%s\\NitroAppsFolderTestPlain.lnk", dir);
    StringCchPrintfW(lnkAumid, _countof(lnkAumid), L"%s\\NitroAppsFolderTestAumid.lnk", dir);
    ok(MakeLink(lnkPlain, NULL), "cannot create the test shortcut\n");
    ok(MakeLink(lnkAumid, TEST_AUMID), "cannot create the test shortcut with an application id\n");

    hr = SHGetKnownFolderIDList(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, NULL, &pidl);
    ok_hex(hr, S_OK);
    if (pidl)
        CoTaskMemFree(pidl);
    hr = SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, NULL, IID_PPV_ARG(IShellItem, &folder));
    ok_hex(hr, S_OK);
    if (folder)
    {
        hr = folder->BindToHandler(NULL, BHID_EnumItems, IID_PPV_ARG(IEnumShellItems, &en));
        ok_hex(hr, S_OK);
    }
    pidl = NULL;
    hr = SHParseDisplayName(L"shell:AppsFolder", NULL, &pidl, 0, NULL);
    ok_hex(hr, S_OK);
    if (pidl)
        CoTaskMemFree(pidl);

    while (en)
    {
        CComPtr<IShellItem> item;
        CComPtr<IShellItem2> item2;
        ULONG got = 0;
        LPWSTR name = NULL, id = NULL, target = NULL;

        hr = en->Next(1, &item, &got);
        if (hr != S_OK || !got)
        {
            ok(hr == S_FALSE, "Next at the end returned 0x%lx\n", hr);
            break;
        }
        count++;
        if (FAILED(item->QueryInterface(IID_PPV_ARG(IShellItem2, &item2))))
            continue;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name && *name)
            withName++;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &id)) && id && *id)
            withId++;
        if (SUCCEEDED(item2->GetString(s_TargetParsingPath, &target)) && target && *target)
            withTarget++;
        if (id && wcschr(id, L'!')) /* a packaged app: PackageFamilyName!AppId, its executable is the target */
        {
            pkgItems++;
            if (!target || GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES)
                pkgBad++;
        }
        if (name && id && !wcscmp(name, L"NitroAppsFolderTestPlain"))
            StringCchCopyW(plainId, _countof(plainId), id);
        if (name && id && !wcscmp(name, L"NitroAppsFolderTestAumid"))
        {
            sawAumid = TRUE;
            ok(!wcscmp(id, TEST_AUMID), "id of a shortcut with its own application id is %ls\n", id);
            StringCchCopyW(aumidName, _countof(aumidName), id);
        }
        CoTaskMemFree(name);
        CoTaskMemFree(id);
        CoTaskMemFree(target);
    }

    ok(count > 0, "the folder has no items\n");
    ok(count == withName, "%d items, %d with a name\n", count, withName);
    ok(count == withId, "%d items, %d with a parsing name\n", count, withId);
    ok(withTarget > 0, "no item has a target (%d items)\n", count);
    ok(pkgBad == 0, "%d of %d packaged apps have no executable as target\n", pkgBad, pkgItems);
    trace("%d packaged apps listed\n", pkgItems);
    ok(sawAumid, "the shortcut with an application id is not listed\n");
    ok(!wcsncmp(plainId, L"Microsoft.AutoGenerated.{", 25), "id of a plain shortcut is [%ls]\n", plainId);

    TestLaunch(lnkPlain);
    if (plainId[0])
    {
        WCHAR url[MAX_PATH + 32];
        CComPtr<IShellItem> item;
        LPWSTR name = NULL;

        StringCchPrintfW(url, _countof(url), L"shell:AppsFolder\\%s", plainId);
        hr = SHCreateItemFromParsingName(url, NULL, IID_PPV_ARG(IShellItem, &item));
        ok_hex(hr, S_OK);
        if (item)
        {
            hr = item->GetDisplayName(SIGDN_NORMALDISPLAY, &name);
            ok_hex(hr, S_OK);
            ok(name && !wcscmp(name, L"NitroAppsFolderTestPlain"), "round trip name [%ls]\n", name);
            CoTaskMemFree(name);
        }
        if (item)
        {
            CComPtr<IExtractIconW> pei;
            WCHAR szIcon[MAX_PATH] = L"";
            int iIcon = 0;
            UINT flags = 0;
            hr = item->BindToHandler(NULL, BHID_SFUIObject, IID_PPV_ARG(IExtractIconW, &pei));
            ok_hex(hr, S_OK);
            if (pei)
            {
                hr = pei->GetIconLocation(0, szIcon, _countof(szIcon), &iIcon, &flags);
                ok(SUCCEEDED(hr), "GetIconLocation returned 0x%lx\n", hr);
            }
        }
        TestLaunch(plainId);
    }

    /* a folder object that was never initialized has no current folder: an error and a NULL result */
    {
        static const GUID clsidApps =
            { 0x4234D49B, 0x0245, 0x4DF3, { 0xB7, 0x80, 0x38, 0x93, 0x94, 0x34, 0x56, 0xE1 } };
        CComPtr<IPersistFolder2> ppf2;
        PIDLIST_ABSOLUTE pidlCur = (PIDLIST_ABSOLUTE)(SIZE_T)1;
        hr = CoCreateInstance(clsidApps, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IPersistFolder2, &ppf2));
        ok_hex(hr, S_OK);
        if (ppf2)
        {
            hr = ppf2->GetCurFolder(&pidlCur);
            ok(FAILED(hr) && !pidlCur, "GetCurFolder of an uninitialized folder returned 0x%lx, pidl %p\n", hr, pidlCur);
        }
    }
    if (aumidName[0])
        TestLaunch(aumidName);

    pidl = NULL;
    hr = SHParseDisplayName(L"shell:AppsFolder\\No.Such.Application.Id", NULL, &pidl, 0, NULL);
    ok(FAILED(hr), "parsing an unknown id returned 0x%lx\n", hr);
    if (pidl)
        CoTaskMemFree(pidl);

    DeleteFileW(lnkPlain);
    DeleteFileW(lnkAumid);
    CoUninitialize();
}

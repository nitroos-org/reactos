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

#define MAX_LISTED 256
static WCHAR s_Listed[MAX_LISTED][400];
static int s_ListedCount;

static BOOL IsListed(LPCWSTR id)
{
    for (int i = 0; i < s_ListedCount; i++)
        if (!wcscmp(s_Listed[i], id))
            return TRUE;
    return FALSE;
}

/* The applications the machine's package records mark AppListEntry 0 ("none": not for the app list) whose package is staged:
 * their ids PackageFamilyName!AppId, up to max. Returns how many there are. */
static int GetUnlistedIds(WCHAR ids[][400], int max)
{
    HKEY hPackages;
    WCHAR szName[256];
    int n = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages", 0, KEY_READ | KEY_WOW64_64KEY, &hPackages) != ERROR_SUCCESS)
        return 0;
    for (DWORD i = 0; RegEnumKeyW(hPackages, i, szName, _countof(szName)) == ERROR_SUCCESS; i++)
    {
        HKEY hPkg, hApps;
        WCHAR szFamily[256];
        DWORD dwState = 0, cb = sizeof(dwState), cbFam = sizeof(szFamily) - sizeof(WCHAR), dwType;

        if (RegOpenKeyExW(hPackages, szName, 0, KEY_READ, &hPkg) != ERROR_SUCCESS)
            continue;
        if (RegQueryValueExW(hPkg, L"State", NULL, &dwType, (LPBYTE)&dwState, &cb) == ERROR_SUCCESS && dwType == REG_DWORD && dwState == 1 &&
            RegQueryValueExW(hPkg, L"Family", NULL, &dwType, (LPBYTE)szFamily, &cbFam) == ERROR_SUCCESS && dwType == REG_SZ &&
            RegOpenKeyExW(hPkg, L"Applications", 0, KEY_READ, &hApps) == ERROR_SUCCESS)
        {
            WCHAR szApp[256];
            szFamily[cbFam / sizeof(WCHAR)] = 0;
            for (DWORD j = 0; RegEnumKeyW(hApps, j, szApp, _countof(szApp)) == ERROR_SUCCESS; j++)
            {
                HKEY hOne;
                DWORD dwListed = 1, cbL = sizeof(dwListed);
                if (RegOpenKeyExW(hApps, szApp, 0, KEY_QUERY_VALUE, &hOne) != ERROR_SUCCESS)
                    continue;
                if (RegQueryValueExW(hOne, L"AppListEntry", NULL, &dwType, (LPBYTE)&dwListed, &cbL) == ERROR_SUCCESS &&
                    dwType == REG_DWORD && dwListed == 0 && n < max)
                    StringCchPrintfW(ids[n++], 400, L"%s!%s", szFamily, szApp);
                RegCloseKey(hOne);
            }
            RegCloseKey(hApps);
        }
        RegCloseKey(hPkg);
    }
    RegCloseKey(hPackages);
    return n;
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

/* the item of shell:AppsFolder\<id> started by its item list: the same start as by the id, with either mask */
static void TestLaunchPidl(LPCWSTR id)
{
    WCHAR url[MAX_PATH + 32];
    PIDLIST_ABSOLUTE pidl = NULL;
    static const ULONG masks[2] = { SEE_MASK_IDLIST, SEE_MASK_INVOKEIDLIST };

    StringCchPrintfW(url, _countof(url), L"shell:AppsFolder\\%s", id);
    ok_hex(SHParseDisplayName(url, NULL, &pidl, 0, NULL), S_OK);
    if (!pidl)
        return;
    for (int m = 0; m < 2; m++)
    {
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = masks[m] | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpIDList = pidl;
        sei.nShow = SW_HIDE;
        SetLastError(0xDEADBEEF);
        BOOL ret = ShellExecuteExW(&sei);
        ok(ret, "ShellExecuteEx(item list of %ls, mask %lx) failed, error %lu, hInstApp %p\n", id, masks[m], GetLastError(), sei.hInstApp);
        if (ret && sei.hProcess)
        {
            if (WaitForSingleObject(sei.hProcess, 3000) == WAIT_TIMEOUT)
                TerminateProcess(sei.hProcess, 0);
            CloseHandle(sei.hProcess);
        }
    }
    CoTaskMemFree(pidl);
}


#define APPS_FOLDER_CLSID L"{4234D49B-0245-4DF3-B780-3893943456E1}"

/* measured on Windows 10 (W5-15, W5-16): ShellExecuteEx of the id behind the folder GUID without "shell:" fails with no UI: return 0, last error 2, hInstApp 2; with "shell:" in front it starts like shell:AppsFolder\<id> */
static void TestGuidForms(LPCWSTR id)
{
    WCHAR str[MAX_PATH + 64];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    StringCchPrintfW(str, _countof(str), L"::" APPS_FOLDER_CLSID L"\\%s", id);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = str;
    sei.nShow = SW_HIDE;
    SetLastError(0xDEADBEEF);
    BOOL ret = ShellExecuteExW(&sei);
    DWORD err = GetLastError();
    ok(!ret && !sei.hProcess && err == ERROR_FILE_NOT_FOUND && (DWORD_PTR)sei.hInstApp == 2,
       "ShellExecuteEx(%ls): ret %d, process %p, error %lu, hInstApp %p\n", str, ret, sei.hProcess, err, sei.hInstApp);
    if (sei.hProcess) { TerminateProcess(sei.hProcess, 0); CloseHandle(sei.hProcess); }
    StringCchPrintfW(str, _countof(str), L"shell:::" APPS_FOLDER_CLSID L"\\%s", id);
    TestLaunch(str);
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
        HRESULT hrTarget = item2->GetString(s_TargetParsingPath, &target);
        if (SUCCEEDED(hrTarget) && target && *target)
            withTarget++;
        if (id && s_ListedCount < MAX_LISTED)
            StringCchCopyW(s_Listed[s_ListedCount++], 400, id);
        /* measured on Windows 10 22H2 (W4-01): the relative parsing name is the same bare id, no item has a file system path */
        {
            LPWSTR rel = NULL, fs = NULL;
            HRESULT hrRel = item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &rel);
            HRESULT hrFs = item->GetDisplayName(SIGDN_FILESYSPATH, &fs);
            ok(SUCCEEDED(hrRel) && rel && id && !wcscmp(rel, id), "relative parsing name [%ls], absolute [%ls]\n", rel, id);
            ok_hex(hrFs, 0x80070057);
            if (id && !wcsncmp(id, L"shell:", 6))
                ok(0, "the parsing name [%ls] has a prefix\n", id);
            CoTaskMemFree(rel);
            CoTaskMemFree(fs);
        }
        if (id && wcschr(id, L'!')) /* a packaged app: PackageFamilyName!AppId; measured (W4-01): no link target, 0x80070490 */
        {
            pkgItems++;
            if (hrTarget != HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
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
    ok(pkgBad == 0, "%d of %d packaged apps have a target (Windows: 0x80070490)\n", pkgBad, pkgItems);

    /* end of enumeration, measured on Windows 10 22H2 (W4-03) */
    if (en)
    {
        CComPtr<IShellItem> it;
        ULONG got = 5;
        HRESULT hrEnd = en->Next(1, &it, &got);
        ok_hex(hrEnd, S_FALSE);
        ok(got == 0 && !it, "after the last item: fetched %lu, item %p\n", got, it.p);
        it.Release();
        got = 5;
        hrEnd = en->Next(1, &it, &got);
        ok_hex(hrEnd, S_FALSE);
        ok(got == 0 && !it, "a second Next at the end: fetched %lu, item %p\n", got, it.p);
        ok_hex(en->Reset(), S_OK);
        if (count >= 3)
        {
            IShellItem *five[5] = { (IShellItem *)(SIZE_T)0xdddddddd, (IShellItem *)(SIZE_T)0xdddddddd,
                                    (IShellItem *)(SIZE_T)0xdddddddd, (IShellItem *)(SIZE_T)0xdddddddd,
                                    (IShellItem *)(SIZE_T)0xdddddddd };
            for (int i = 0; i < count - 3; i++)
            {
                CComPtr<IShellItem> skipIt;
                ULONG one = 0;
                LPWSTR sid = NULL;
                ok_hex(en->Next(1, &skipIt, &one), S_OK);
                if (i == 0 && skipIt && SUCCEEDED(skipIt->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &sid)))
                {
                    ok(!wcscmp(sid, s_Listed[0]), "first id after Reset [%ls], before [%ls]\n", sid, s_Listed[0]);
                    CoTaskMemFree(sid);
                }
            }
            got = 0;
            hrEnd = en->Next(5, five, &got);
            ok_hex(hrEnd, S_FALSE);
            ok(got == 3, "Next(5) with 3 left fetched %lu\n", got);
            ok(five[0] && five[1] && five[2], "the three fetched entries are not all set\n");
            ok(five[3] == (IShellItem *)(SIZE_T)0xdddddddd && five[4] == (IShellItem *)(SIZE_T)0xdddddddd,
               "the entries after the fetched ones were written (%p %p)\n", five[3], five[4]);
            for (int i = 0; i < 3; i++)
                if (five[i])
                    five[i]->Release();
        }
    }

    /* the folder item itself (W4-02): the parsing name is its class id, it has no file system path */
    if (folder)
    {
        LPWSTR fa = NULL, fr = NULL, ff = NULL;
        ok_hex(folder->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &fa), S_OK);
        ok_hex(folder->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &fr), S_OK);
        ok(fa && !wcsicmp(fa, L"::{4234D49B-0245-4DF3-B780-3893943456E1}"), "folder absolute parsing name [%ls]\n", fa);
        ok(fr && !wcsicmp(fr, L"::{4234D49B-0245-4DF3-B780-3893943456E1}"), "folder relative parsing name [%ls]\n", fr);
        ok_hex(folder->GetDisplayName(SIGDN_FILESYSPATH, &ff), 0x80070057);
        CoTaskMemFree(fa);
        CoTaskMemFree(fr);
        CoTaskMemFree(ff);
    }
    trace("%d packaged apps listed\n", pkgItems);

    /* every id once (two registered versions of one package are one application), and none that the manifest keeps out of the app list;
     * what such an application starts by its id still starts (its package's other applications are listed: the package is registered):
     * the start of an AppListEntry none id is ours, not measured on Windows */
    for (int i = 0; i < s_ListedCount; i++)
        for (int j = i + 1; j < s_ListedCount; j++)
            ok(wcscmp(s_Listed[i], s_Listed[j]) != 0, "the id %ls is listed twice\n", s_Listed[i]);
    {
        static WCHAR unlisted[16][400];
        int nUnlisted = GetUnlistedIds(unlisted, _countof(unlisted));
        trace("%d applications are marked AppListEntry none\n", nUnlisted);
        for (int i = 0; i < nUnlisted; i++)
        {
            ok(!IsListed(unlisted[i]), "%ls is marked AppListEntry none and is listed\n", unlisted[i]);
            {   /* measured (W4-04b): the id of such an application still parses */
                WCHAR url[500];
                PIDLIST_ABSOLUTE pidlHidden = NULL;
                StringCchPrintfW(url, _countof(url), L"shell:AppsFolder\\%s", unlisted[i]);
                hr = SHParseDisplayName(url, NULL, &pidlHidden, 0, NULL);
                ok_hex(hr, S_OK);
                if (pidlHidden)
                    CoTaskMemFree(pidlHidden);
            }
            WCHAR *bang = wcschr(unlisted[i], L'!');
            BOOL registered = FALSE;
            if (bang)
                for (int k = 0; k < s_ListedCount; k++)
                    if (!wcsncmp(s_Listed[k], unlisted[i], bang - unlisted[i] + 1))
                        registered = TRUE;
            if (registered)
            {
                WCHAR url[460];
                SHELLEXECUTEINFOW sei = { sizeof(sei) };
                StringCchPrintfW(url, _countof(url), L"shell:AppsFolder\\%s", unlisted[i]);
                sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
                sei.lpFile = url;
                sei.nShow = SW_HIDE;
                SetLastError(0xDEADBEEF);
                BOOL ret = ShellExecuteExW(&sei);
                ok(ret, "ShellExecuteEx(%ls) of an unlisted application failed, error %lu\n", url, GetLastError());
                if (ret && sei.hProcess)
                {
                    if (WaitForSingleObject(sei.hProcess, 3000) == WAIT_TIMEOUT)
                        TerminateProcess(sei.hProcess, 0);
                    CloseHandle(sei.hProcess);
                }
                TestLaunchPidl(unlisted[i]);
            }
        }
    }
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
        TestLaunchPidl(plainId);
        TestGuidForms(plainId);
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
            /* ours, not measured on Windows */
            hr = ppf2->GetCurFolder(&pidlCur);
            ok(FAILED(hr) && !pidlCur, "GetCurFolder of an uninitialized folder returned 0x%lx, pidl %p\n", hr, pidlCur);
        }
    }
    if (aumidName[0])
        TestLaunch(aumidName);
    if (aumidName[0])
        TestLaunchPidl(aumidName);

    pidl = NULL;
    hr = SHParseDisplayName(L"shell:AppsFolder\\No.Such.Application.Id", NULL, &pidl, 0, NULL);
    ok(FAILED(hr), "parsing an unknown id returned 0x%lx\n", hr);
    if (pidl)
        CoTaskMemFree(pidl);

    DeleteFileW(lnkPlain);
    DeleteFileW(lnkAumid);
    CoUninitialize();
}

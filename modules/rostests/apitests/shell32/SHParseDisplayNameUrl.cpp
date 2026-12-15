/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for SHParseDisplayName and ShellExecuteEx with URLs: the item of a URL
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations were measured on Windows 10 (10.0.19045). Schemes with a folder of their own (file, shell, ftp)
 * and the names of items of other folders are not part of this test.
 */

#include "shelltest.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <stdlib.h>

#define SCHEME L"rostesturl31"
#define CLS L"Software\\Classes\\" SCHEME

static const SFGAOF kAttrOther = SFGAO_CANLINK | SFGAO_BROWSABLE;                       // 0x08000004
static const SFGAOF kAttrWeb = SFGAO_CANLINK | SFGAO_BROWSABLE | SFGAO_STREAM;           // 0x08400004

static void CheckParse(int line, LPCWSTR pszIn, HRESULT hrExp, LPCWSTR pszName, SFGAOF attrExp)
{
    PIDLIST_ABSOLUTE pidl = NULL;
    SFGAOF attr = 0;
    HRESULT hr = SHParseDisplayName(pszIn, NULL, &pidl, 0, &attr);
    ok(hr == hrExp, "line %d: <%ls>: hr 0x%lx, expected 0x%lx\n", line, pszIn, hr, hrExp);
    if (FAILED(hrExp) || FAILED(hr))
    {
        if (pidl)
            ILFree(pidl);
        return;
    }
    ok(pidl != NULL, "line %d: <%ls>: no item list\n", line, pszIn);
    if (!pidl)
        return;

    LPWSTR psz = NULL;
    static const SIGDN s_Names[] = { SIGDN_NORMALDISPLAY, SIGDN_PARENTRELATIVEPARSING, SIGDN_DESKTOPABSOLUTEPARSING,
                                     SIGDN_PARENTRELATIVEEDITING, SIGDN_DESKTOPABSOLUTEEDITING,
                                     SIGDN_PARENTRELATIVEFORADDRESSBAR, SIGDN_PARENTRELATIVE };
    for (UINT i = 0; i < _countof(s_Names); ++i)
    {
        hr = SHGetNameFromIDList(pidl, s_Names[i], &psz);
        ok(hr == S_OK, "line %d: <%ls>: name %d: hr 0x%lx\n", line, pszIn, (int)s_Names[i], hr);
        if (hr == S_OK)
        {
            ok(!lstrcmpW(psz, pszName), "line %d: <%ls>: name %d: got <%ls>, expected <%ls>\n", line, pszIn, (int)s_Names[i], psz, pszName);
            CoTaskMemFree(psz);
        }
    }

    // not a file
    WCHAR szPath[MAX_PATH];
    ok(!SHGetPathFromIDListW(pidl, szPath), "line %d: <%ls>: has a path\n", line, pszIn);
    hr = SHGetNameFromIDList(pidl, SIGDN_FILESYSPATH, &psz);
    ok(hr == E_INVALIDARG, "line %d: <%ls>: FILESYSPATH hr 0x%lx\n", line, pszIn, hr);
    if (SUCCEEDED(hr))
        CoTaskMemFree(psz);

    // attributes of the item
    IShellFolder *psf = NULL;
    PCUITEMID_CHILD child = NULL;
    hr = SHBindToParent(pidl, IID_IShellFolder, (void **)&psf, &child);
    ok(hr == S_OK, "line %d: <%ls>: SHBindToParent 0x%lx\n", line, pszIn, hr);
    if (psf)
    {
        SFGAOF a = SFGAO_FOLDER | SFGAO_FILESYSTEM | SFGAO_STREAM | SFGAO_LINK | SFGAO_BROWSABLE | SFGAO_CANRENAME |
                   SFGAO_CANDELETE | SFGAO_HASSUBFOLDER | SFGAO_CANLINK | SFGAO_CANCOPY | SFGAO_CANMOVE;
        hr = psf->GetAttributesOf(1, &child, &a);
        ok(hr == S_OK, "line %d: <%ls>: GetAttributesOf 0x%lx\n", line, pszIn, hr);
        ok(a == attrExp, "line %d: <%ls>: attributes 0x%lx, expected 0x%lx\n", line, pszIn, (ULONG)a, (ULONG)attrExp);
        psf->Release();
    }
    ILFree(pidl);
}

static void SetStr(LPCWSTR pszKey, LPCWSTR pszName, LPCWSTR pszValue)
{
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, pszKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(hKey, pszName, 0, REG_SZ, (const BYTE *)pszValue, (lstrlenW(pszValue) + 1) * sizeof(WCHAR));
    RegCloseKey(hKey);
}

static void TestNames(void)
{
    #define KURL SCHEME L"://"
    CheckParse(__LINE__, KURL L"host", S_OK, KURL L"host/", kAttrOther);
    CheckParse(__LINE__, KURL L"host/", S_OK, KURL L"host/", kAttrOther);
    CheckParse(__LINE__, KURL L"host/path", S_OK, KURL L"host/path", kAttrOther);
    CheckParse(__LINE__, KURL L"host/path/", S_OK, KURL L"host/path/", kAttrOther);
    CheckParse(__LINE__, KURL L"host?q=1", S_OK, KURL L"host/?q=1", kAttrOther);
    CheckParse(__LINE__, KURL L"host/?q=1", S_OK, KURL L"host/?q=1", kAttrOther);
    CheckParse(__LINE__, KURL L"host#frag", S_OK, KURL L"host/", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a#b#c", S_OK, KURL L"host/a", kAttrOther);
    CheckParse(__LINE__, KURL L"host:81", S_OK, KURL L"host:81/", kAttrOther);
    CheckParse(__LINE__, KURL L"host:81/p", S_OK, KURL L"host:81/p", kAttrOther);
    CheckParse(__LINE__, L"ROSTESTURL31://HOST/P", S_OK, KURL L"HOST/P", kAttrOther);
    CheckParse(__LINE__, KURL L"user:pw@host/p", S_OK, KURL L"user:pw@host/p", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a%20b", S_OK, KURL L"host/a%20b", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a b", S_OK, KURL L"host/a b", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a/../b", S_OK, KURL L"host/b", kAttrOther);
    CheckParse(__LINE__, KURL L"host/./b", S_OK, KURL L"host/b", kAttrOther);
    CheckParse(__LINE__, KURL L"host//b", S_OK, KURL L"host//b", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a\\b", S_OK, KURL L"host/a\\b", kAttrOther);
    CheckParse(__LINE__, KURL L"host/%7e", S_OK, KURL L"host/%7e", kAttrOther);
    CheckParse(__LINE__, KURL L"host/%41", S_OK, KURL L"host/%41", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a\tb", S_OK, KURL L"host/ab", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a\nb", S_OK, KURL L"host/ab", kAttrOther);
    CheckParse(__LINE__, KURL L"host/a ", S_OK, KURL L"host/a", kAttrOther);
    CheckParse(__LINE__, KURL L"[::1]:81/p", S_OK, KURL L"[::1]:81/p", kAttrOther);
    CheckParse(__LINE__, SCHEME L":", S_OK, SCHEME L":", kAttrOther);
    CheckParse(__LINE__, SCHEME L":data", S_OK, SCHEME L":data", kAttrOther);
    CheckParse(__LINE__, SCHEME L":data/with/slash", S_OK, SCHEME L":data/with/slash", kAttrOther);
    CheckParse(__LINE__, SCHEME L":/path", S_OK, SCHEME L":/path", kAttrOther);
    CheckParse(__LINE__, SCHEME L":///x", S_OK, SCHEME L":///x", kAttrOther);
    CheckParse(__LINE__, SCHEME L"://", S_OK, SCHEME L":///", kAttrOther);
    CheckParse(__LINE__, L"1rostest://host/", S_OK, L"1rostest://host/", kAttrOther);
    CheckParse(__LINE__, L"-rostest://host/", S_OK, L"-rostest://host/", kAttrOther);
    CheckParse(__LINE__, L"ros+test.x-y://host/", S_OK, L"ros+test.x-y://host/", kAttrOther);
    #undef KURL

    // the web and mail schemes
    CheckParse(__LINE__, L"mailto:a@b.example", S_OK, L"mailto:a@b.example", kAttrWeb);
    CheckParse(__LINE__, L"MAILTO:A@B.EXAMPLE", S_OK, L"mailto:A@B.EXAMPLE", kAttrWeb);
    CheckParse(__LINE__, L"javascript:alert(1)", S_OK, L"javascript:alert(1)", kAttrWeb);
    CheckParse(__LINE__, L"http://host", S_OK, L"http://host/", kAttrWeb);
    CheckParse(__LINE__, L"http://host/", S_OK, L"http://host/", kAttrWeb);
    CheckParse(__LINE__, L"HTTP://HOST", S_OK, L"http://host/", kAttrWeb);
    CheckParse(__LINE__, L"https://host", S_OK, L"https://host/", kAttrWeb);
    CheckParse(__LINE__, L"HTTPS://Host/Path?Q=1", S_OK, L"https://host/Path?Q=1", kAttrWeb);
    CheckParse(__LINE__, L"http://host/a b", S_OK, L"http://host/a%20b", kAttrWeb);
    CheckParse(__LINE__, L"http://host/%41%7e", S_OK, L"http://host/A~", kAttrWeb);
    CheckParse(__LINE__, L"http://host/a\\b", S_OK, L"http://host/a/b", kAttrWeb);
    CheckParse(__LINE__, L"http://host/a\tb", S_OK, L"http://host/ab", kAttrWeb);
    CheckParse(__LINE__, L"http://host:80/", S_OK, L"http://host/", kAttrWeb);
    CheckParse(__LINE__, L"https://host:443/", S_OK, L"https://host/", kAttrWeb);
}

static void TestRejected(void)
{
    // Not a URL: the same answers as for any text the desktop cannot parse
    CheckParse(__LINE__, L" " SCHEME L"://host/", E_INVALIDARG, NULL, 0);
    CheckParse(__LINE__, L"\t" SCHEME L"://host/", E_INVALIDARG, NULL, 0);
    CheckParse(__LINE__, L"rostest url://host/", E_INVALIDARG, NULL, 0);
    CheckParse(__LINE__, L"C:foo", E_INVALIDARG, NULL, 0);

    // the longest URL
    for (int cch = 32761; cch <= 32762; ++cch)
    {
        WCHAR *psz = (WCHAR *)malloc((cch + 1) * sizeof(WCHAR));
        if (!psz)
            continue;
        lstrcpyW(psz, SCHEME L"://h/");
        for (int i = lstrlenW(psz); i < cch; ++i)
            psz[i] = L'a';
        psz[cch] = 0;
        PIDLIST_ABSOLUTE pidl = NULL;
        HRESULT hr = SHParseDisplayName(psz, NULL, &pidl, 0, NULL);
        ok(hr == (cch == 32761 ? S_OK : E_INVALIDARG), "%d characters: hr 0x%lx\n", cch, hr);
        if (pidl)
            ILFree(pidl);
        free(psz);
    }

    // a folder of the file system does not take a URL
    PIDLIST_ABSOLUTE pidlWin = NULL;
    if (SUCCEEDED(SHParseDisplayName(L"C:\\Windows", NULL, &pidlWin, 0, NULL)))
    {
        IShellFolder *psf = NULL;
        IShellFolder *psfDesktop = NULL;
        if (SUCCEEDED(SHGetDesktopFolder(&psfDesktop)) &&
            SUCCEEDED(psfDesktop->BindToObject(pidlWin, NULL, IID_IShellFolder, (void **)&psf)))
        {
            PIDLIST_RELATIVE pidl = NULL;
            HRESULT hr = psf->ParseDisplayName(NULL, NULL, (LPWSTR)SCHEME L"://host/x", NULL, &pidl, NULL);
            ok(hr == E_INVALIDARG, "file system folder: hr 0x%lx\n", hr);
            if (pidl)
                ILFree(pidl);
            psf->Release();
        }
        if (psfDesktop)
            psfDesktop->Release();
        ILFree(pidlWin);
    }
}

// ShellExecuteEx with the item list starts the handler that is registered for the scheme, and without one it
// does not start anything
static void TestExecute(void)
{
    SetStr(CLS, NULL, L"URL:RosTestUrl31");
    SetStr(CLS, L"URL Protocol", L"");
    WCHAR szCmd[MAX_PATH + 32];
    GetSystemDirectoryW(szCmd, _countof(szCmd));
    lstrcatW(szCmd, L"\\cmd.exe");
    WCHAR szLine[MAX_PATH * 2];
    wsprintfW(szLine, L"\"%ls\" /c exit 7", szCmd);
    SetStr(CLS L"\\shell\\open\\command", NULL, szLine);

    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr = SHParseDisplayName(SCHEME L"://host/x", NULL, &pidl, 0, NULL);
    ok(hr == S_OK, "parse: 0x%lx\n", hr);
    if (hr == S_OK)
    {
        static const ULONG s_Masks[] = { SEE_MASK_INVOKEIDLIST, SEE_MASK_IDLIST };
        for (UINT i = 0; i < _countof(s_Masks); ++i)
        {
            SHELLEXECUTEINFOW sei = { sizeof(sei) };
            sei.fMask = s_Masks[i] | SEE_MASK_NOCLOSEPROCESS;
            sei.lpIDList = pidl;
            sei.nShow = SW_HIDE;
            BOOL ret = ShellExecuteExW(&sei);
            ok(ret, "mask 0x%lx: ShellExecuteEx failed, error %lu\n", s_Masks[i], GetLastError());
            ok((ULONG_PTR)sei.hInstApp > 32, "mask 0x%lx: hInstApp %p\n", s_Masks[i], sei.hInstApp);
            ok(sei.hProcess != NULL, "mask 0x%lx: no process\n", s_Masks[i]);
            if (sei.hProcess)
            {
                DWORD dwWait = WaitForSingleObject(sei.hProcess, 20000);
                DWORD dwExit = 0;
                GetExitCodeProcess(sei.hProcess, &dwExit);
                ok(dwWait == WAIT_OBJECT_0 && dwExit == 7, "mask 0x%lx: wait %lu exit %lu\n", s_Masks[i], dwWait, dwExit);
                CloseHandle(sei.hProcess);
            }
        }
        ILFree(pidl);
    }
    SHDeleteKeyW(HKEY_CURRENT_USER, CLS);
}

#ifdef __REACTOS__
// An item list that a caller hands in with an item that is cut short: nothing is read beyond the item
static void TestDamagedItem(void)
{
    SetStr(CLS, NULL, L"URL:RosTestUrl31");
    SetStr(CLS, L"URL Protocol", L"");
    WCHAR szCmd[MAX_PATH + 32], szLine[MAX_PATH * 2];
    GetSystemDirectoryW(szCmd, _countof(szCmd));
    lstrcatW(szCmd, L"\\cmd.exe");
    wsprintfW(szLine, L"\"%ls\" /c exit 7", szCmd);
    SetStr(CLS L"\\shell\\open\\command", NULL, szLine);

    PIDLIST_ABSOLUTE pidl = NULL;
    if (FAILED(SHParseDisplayName(SCHEME L"://host/x", NULL, &pidl, 0, NULL)))
        return;
    UINT cb = ILGetSize(pidl);
    BYTE *pb = (BYTE *)malloc(cb + 64);
    if (!pb)
    {
        ILFree(pidl);
        return;
    }
    LPITEMIDLIST pidlItem = ILGetNext(pidl);
    UINT ibItem = (UINT)((BYTE *)pidlItem - (BYTE *)pidl);
    UINT cbItem = pidlItem->mkid.cb;

    // cb of the item cut to cover only part of the text, then a terminator: the text has no end inside the item
    for (UINT n = 0; n < 5; ++n)
    {
        static const UINT s_Cuts[] = { 4, 5, 6, 8, 20 };
        UINT cut = s_Cuts[n] > cbItem ? cbItem : s_Cuts[n];
        memset(pb, 0x41, cb + 64);
        memcpy(pb, pidl, ibItem + cut);
        ((LPITEMIDLIST)(pb + ibItem))->mkid.cb = (USHORT)cut;
        *(USHORT *)(pb + ibItem + cut) = 0;

        LPWSTR psz = NULL;
        HRESULT hr = SHGetNameFromIDList((PCIDLIST_ABSOLUTE)pb, SIGDN_NORMALDISPLAY, &psz);
        ok(FAILED(hr), "cut %u: name hr 0x%lx\n", cut, hr);
        if (SUCCEEDED(hr))
            CoTaskMemFree(psz);

        // the handler of the scheme is registered: it must not be started for an item that is not a whole URL
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_IDLIST | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpIDList = pb;
        sei.nShow = SW_HIDE;
        ShellExecuteExW(&sei);
        if (sei.hProcess)
        {
            DWORD dwExit = 0;
            WaitForSingleObject(sei.hProcess, 20000);
            GetExitCodeProcess(sei.hProcess, &dwExit);
            ok(dwExit != 7, "cut %u: the handler of the scheme was started\n", cut);
            CloseHandle(sei.hProcess);
        }

        IShellFolder *psf = NULL;
        PCUITEMID_CHILD child = NULL;
        if (SUCCEEDED(SHBindToParent((PCIDLIST_ABSOLUTE)pb, IID_IShellFolder, (void **)&psf, &child)))
        {
            SFGAOF a = ~0UL;
            hr = psf->GetAttributesOf(1, &child, &a);
            ok(FAILED(hr), "cut %u: attributes hr 0x%lx\n", cut, hr);
            hr = psf->CompareIDs(0, child, child);
            ok(FAILED(hr), "cut %u: compare hr 0x%lx\n", cut, hr);
            psf->Release();
        }
    }
    free(pb);
    ILFree(pidl);
    SHDeleteKeyW(HKEY_CURRENT_USER, CLS);
}
#endif

START_TEST(SHParseDisplayNameUrl)
{
    CoInitialize(NULL);
    TestNames();
    TestRejected();
    TestExecute();
#ifdef __REACTOS__
    TestDamagedItem();
#endif
    CoUninitialize();
}

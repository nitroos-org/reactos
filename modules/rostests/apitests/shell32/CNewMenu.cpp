/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the New menu: the verb names of GetCommandString and of InvokeCommand
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <shellutils.h>
#include <strsafe.h>

static const CLSID CLSID_TestNewMenu =
    { 0xD969A300, 0xE7FF, 0x11d0, { 0xA9, 0x3B, 0x00, 0xA0, 0xC9, 0x0F, 0x27, 0x19 } };

enum { FORM_A = 1, FORM_W = 2, FORM_AW = 3 };

/* A page of read-write memory at a 4 GB multiple, or NULL */
#ifdef _WIN64
static char *AllocHigh(void)
{
    ULONG_PTR Step;

    for (Step = 1; Step <= 32; Step++)
    {
        void *p = VirtualAlloc((void *)(Step << 32), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p)
            return (char *)p;
    }
    return NULL;
}
#endif

static WCHAR g_szDir[MAX_PATH];

static int CountEntries(void)
{
    WCHAR szPattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    int n = 0;

    StringCchPrintfW(szPattern, _countof(szPattern), L"%s\\*", g_szDir);
    HANDLE hFind = FindFirstFileW(szPattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L".."))
            n++;
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return n;
}

static void RemoveEntries(void)
{
    WCHAR szPattern[MAX_PATH], szPath[MAX_PATH];
    WIN32_FIND_DATAW fd;

    StringCchPrintfW(szPattern, _countof(szPattern), L"%s\\*", g_szDir);
    HANDLE hFind = FindFirstFileW(szPattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", g_szDir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveDirectoryW(szPath);
            else
                DeleteFileW(szPath);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    RemoveDirectoryW(g_szDir);
}

static void RemoveEntriesKeepDir(void)
{
    WCHAR szPattern[MAX_PATH], szPath[MAX_PATH];
    WIN32_FIND_DATAW fd;

    StringCchPrintfW(szPattern, _countof(szPattern), L"%s\\*", g_szDir);
    HANDLE hFind = FindFirstFileW(szPattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", g_szDir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            RemoveDirectoryW(szPath);
        else
            DeleteFileW(szPath);
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

/* The ANSI field names the verb: form A is lpVerb only, W is lpVerbW only, AW is both */
static HRESULT InvokeVerb(IContextMenu *pCM, LPCSTR pszVerb, LPCWSTR pszVerbW, int Form)
{
    CMINVOKECOMMANDINFOEX ici = { sizeof(ici) };

    ici.nShow = SW_HIDE;
    if (Form & FORM_A)
        ici.lpVerb = pszVerb;
    if (Form & FORM_W)
    {
        ici.fMask |= CMIC_MASK_UNICODE;
        ici.lpVerbW = pszVerbW;
    }
    return pCM->InvokeCommand((CMINVOKECOMMANDINFO *)&ici);
}

/* Windows: a verb the ANSI field names and the menu knows makes one folder; anything else is E_FAIL and makes nothing */
static void TestVerb(IContextMenu *pCM, LPCSTR pszVerb, BOOL bKnown, char *pszHigh)
{
    WCHAR szVerbW[32];
    char *pszLow;
    int Form, Where, nBefore, nAfter;
    HRESULT hr, hrExpected;

    MultiByteToWideChar(CP_ACP, 0, pszVerb, -1, szVerbW, _countof(szVerbW));

    pszLow = (char *)VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(pszLow != NULL, "VirtualAlloc failed\n");
    if (!pszLow)
        return;
    StringCbCopyA(pszLow + 0x100, 0x100, pszVerb);

    for (Where = 0; Where < 2; Where++)
    {
        LPCSTR pszText;

        if (Where == 0)
            pszText = pszLow + 0x100;
        else if (pszHigh)
        {
            StringCbCopyA(pszHigh + 0x10, 0x100, pszVerb);
            pszText = pszHigh + 0x10;
        }
        else
            break;

        for (Form = FORM_A; Form <= FORM_AW; Form++)
        {
            hrExpected = (bKnown && (Form & FORM_A)) ? S_OK : E_FAIL;
            nBefore = CountEntries();
            hr = InvokeVerb(pCM, pszText, szVerbW, Form);
            nAfter = CountEntries();
            ok(hr == hrExpected, "verb '%s' form %d %s: hr 0x%lx, expected 0x%lx\n",
               pszVerb, Form, Where ? "high" : "ordinary", hr, hrExpected);
            ok(nAfter - nBefore == (hrExpected == S_OK ? 1 : 0),
               "verb '%s' form %d %s: %d new entries\n", pszVerb, Form, Where ? "high" : "ordinary", nAfter - nBefore);
        }
    }
    VirtualFree(pszLow, 0, MEM_RELEASE);
}

/* GetCommandString as Windows answers it (measured): hr, and the text when the result is a success */
static void TestGcs(IContextMenu *pCM, UINT id, UINT uType, UINT cch, HRESULT hrExpected, LPCWSTR pszExpected)
{
    char szA[200] = "x";
    WCHAR szW[200] = L"x";
    WCHAR szGot[200];
    BOOL bWide = (uType == GCS_VERBW || uType == GCS_HELPTEXTW);
    HRESULT hr = pCM->GetCommandString(id, uType, NULL, bWide ? (LPSTR)szW : szA, cch);

    ok(hr == hrExpected, "id %u type %u: hr 0x%lx, expected 0x%lx\n", id, uType, hr, hrExpected);
    if (hr == hrExpected && SUCCEEDED(hr) && pszExpected)
    {
        if (bWide)
            StringCchCopyW(szGot, _countof(szGot), szW);
        else
            MultiByteToWideChar(CP_ACP, 0, szA, -1, szGot, _countof(szGot));
        ok(!wcscmp(szGot, pszExpected), "id %u type %u: text '%S'\n", id, uType, szGot);
    }
}

/* All six types for one offset as Windows answers them, with or without QueryContextMenu before */
static void TestOffsets(IContextMenu *pCM)
{
    static const UINT Other[] = { 0, 3, 4, 5, 63, 64, 256, 0x7FFE };
    UINT i, id;

    for (id = 1; id <= 2; id++)
    {
        LPCWSTR pszVerb = id == 1 ? L"NewFolder" : L"NewLink";
        WCHAR szHelp[200];
        char szHelpA[200];
        UINT cchHelp;

        TestGcs(pCM, id, GCS_VERBA, 4, S_OK, L"New");
        TestGcs(pCM, id, GCS_VERBW, 100, S_OK, pszVerb);
        TestGcs(pCM, id, GCS_VALIDATEA, 0, S_OK, NULL);
        TestGcs(pCM, id, GCS_VALIDATEW, 0, S_OK, NULL);
        /* the help text comes from the resources: only its presence and a sane length are asserted, not the words */
        StringCchCopyW(szHelp, _countof(szHelp), L"x");
        ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTW, NULL, (LPSTR)szHelp, 100), S_OK);
        cchHelp = lstrlenW(szHelp);
        ok(cchHelp >= 8 && cchHelp < 99, "id %u: help text length %u\n", id, cchHelp);
        ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTA, NULL, szHelpA, 100), S_OK);
        ok((UINT)lstrlenA(szHelpA) == cchHelp, "id %u: ANSI help text length %d, wide %u\n", id, lstrlenA(szHelpA), cchHelp);
        /* a text that does not fit is cut at the buffer size minus the terminator, with S_OK */
        TestGcs(pCM, id, GCS_VERBW, 4, S_OK, L"New");
        {
            char szCutA[16];
            WCHAR szCutW[16];
            WCHAR szWant[16];

            ZeroMemory(szCutA, sizeof(szCutA));
            ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTA, NULL, szCutA, 8), S_OK);
            ok(lstrlenA(szCutA) == 7 && !strncmp(szCutA, szHelpA, 7), "id %u: cut ANSI help text '%s'\n", id, szCutA);
            ZeroMemory(szCutW, sizeof(szCutW));
            ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTW, NULL, (LPSTR)szCutW, 2), S_OK);
            StringCchCopyNW(szWant, _countof(szWant), szHelp, 1);
            ok(!wcscmp(szCutW, szWant), "id %u: cut wide help text '%S'\n", id, szCutW);
        }
        /* room for one character: the help text is E_OUTOFMEMORY with the terminator written, the name is S_OK and empty */
        {
            char szA[8] = "xyz";
            WCHAR szW[8] = L"xyz";

            ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTA, NULL, szA, 1), E_OUTOFMEMORY);
            ok(szA[0] == 0, "GCS_HELPTEXTA, 1 character: '%s'\n", szA);
            ok_hex(pCM->GetCommandString(id, GCS_HELPTEXTW, NULL, (LPSTR)szW, 1), E_OUTOFMEMORY);
            ok(szW[0] == 0, "GCS_HELPTEXTW, 1 character\n");
            StringCchCopyW(szW, _countof(szW), L"xyz");
            ok_hex(pCM->GetCommandString(id, GCS_VERBW, NULL, (LPSTR)szW, 1), S_OK);
            ok(szW[0] == 0, "GCS_VERBW, 1 character\n");
        }
    }
    for (i = 0; i < _countof(Other); i++)
    {
        id = Other[i];
        TestGcs(pCM, id, GCS_VERBA, 100, E_FAIL, NULL);
        TestGcs(pCM, id, GCS_VERBW, 100, E_FAIL, NULL);
        TestGcs(pCM, id, GCS_HELPTEXTA, 100, E_FAIL, NULL);
        TestGcs(pCM, id, GCS_HELPTEXTW, 100, E_FAIL, NULL);
        TestGcs(pCM, id, GCS_VALIDATEA, 0, S_FALSE, NULL);
        TestGcs(pCM, id, GCS_VALIDATEW, 0, S_FALSE, NULL);
    }
}

/* A new object for the scratch directory; QueryContextMenu on a new menu when bQuery */
static BOOL MakeMenu(CComPtr<IContextMenu>& pCM, HMENU *phMenu, BOOL bQuery)
{
    CComPtr<IShellExtInit> pInit;
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr;

    *phMenu = NULL;
    pCM.Release();
    hr = CoCreateInstance(CLSID_TestNewMenu, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IContextMenu, &pCM));
    ok_hex(hr, S_OK);
    if (!pCM)
        return FALSE;
    hr = pCM->QueryInterface(IID_PPV_ARG(IShellExtInit, &pInit));
    ok_hex(hr, S_OK);
    hr = SHParseDisplayName(g_szDir, NULL, &pidl, 0, NULL);
    ok_hex(hr, S_OK);
    if (!pInit || !pidl)
    {
        if (pidl)
            CoTaskMemFree(pidl);
        return FALSE;
    }
    hr = pInit->Initialize(pidl, NULL, NULL);
    ok_hex(hr, S_OK);
    CoTaskMemFree(pidl);
    if (bQuery)
    {
        *phMenu = CreatePopupMenu();
        hr = pCM->QueryContextMenu(*phMenu, 0, 1, 0x7FFF, CMF_NORMAL);
        /* Windows reserves 0x40 ids */
        ok(HRESULT_CODE(hr) == 0x40 && SUCCEEDED(hr), "QueryContextMenu: 0x%lx\n", hr);
    }
    return TRUE;
}

enum { MSG_NONE, MSG_INIT, MSG_MEASURE, MSG_DRAW, MSG_INIT_TOP, MSG_INIT_OTHER, MSG_INIT_NULL };

/* The message a real pop-up sends, by method call; the results of MEASUREITEM and DRAWITEM are not compared (Windows: E_NOTIMPL) */
static void SendMenuMsg(IContextMenu *pCM, HMENU hMenu, int Msg)
{
    CComPtr<IContextMenu2> pCM2;
    MEASUREITEMSTRUCT mis = { ODT_MENU };
    DRAWITEMSTRUCT dis = { ODT_MENU };
    MENUITEMINFOW mii = { sizeof(mii), MIIM_ID | MIIM_DATA };
    HDC hdc;
    HBITMAP hbm;

    if (Msg == MSG_NONE)
        return;
    pCM->QueryInterface(IID_PPV_ARG(IContextMenu2, &pCM2));
    ok(pCM2 != NULL, "no IContextMenu2\n");
    if (!pCM2)
        return;
    GetMenuItemInfoW(hMenu, 0, TRUE, &mii);

    switch (Msg)
    {
        case MSG_INIT:
            ok_hex(pCM2->HandleMenuMsg(WM_INITMENUPOPUP, (WPARAM)GetSubMenu(hMenu, 0), 0), S_OK);
            break;
        case MSG_INIT_TOP:
            ok_hex(pCM2->HandleMenuMsg(WM_INITMENUPOPUP, (WPARAM)hMenu, 0), S_OK);
            break;
        case MSG_INIT_OTHER:
            /* a menu that is not the sub menu of the object: what a host holds when it merged the items into its own menu */
            {
                HMENU hOther = CreatePopupMenu();
                AppendMenuW(hOther, MF_STRING, 2, L"x");
                ok_hex(pCM2->HandleMenuMsg(WM_INITMENUPOPUP, (WPARAM)hOther, 0), S_OK);
                DestroyMenu(hOther);
            }
            break;
        case MSG_INIT_NULL:
            ok_hex(pCM2->HandleMenuMsg(WM_INITMENUPOPUP, 0, 0), S_OK);
            break;
        case MSG_MEASURE:
            mis.itemID = mii.wID;
            mis.itemData = mii.dwItemData;
            pCM2->HandleMenuMsg(WM_MEASUREITEM, 0, (LPARAM)&mis);
            break;
        case MSG_DRAW:
            hdc = CreateCompatibleDC(NULL);
            hbm = CreateBitmap(200, 20, 1, 32, NULL);
            SelectObject(hdc, hbm);
            dis.itemID = mii.wID;
            dis.itemAction = ODA_DRAWENTIRE;
            dis.hwndItem = (HWND)hMenu;
            dis.hDC = hdc;
            dis.rcItem.right = 200;
            dis.rcItem.bottom = 20;
            dis.itemData = mii.dwItemData;
            pCM2->HandleMenuMsg(WM_DRAWITEM, 0, (LPARAM)&dis);
            DeleteDC(hdc);
            DeleteObject(hbm);
            break;
    }
}

/* A number in lpVerb, with lpVerbW absent or the same number: E_FAIL and nothing made, or S_OK and one entry */
static void TestOffset(int Msg, UINT offset, BOOL bWorks)
{
    CComPtr<IContextMenu> pCM;
    HMENU hMenu;
    int Form;

    for (Form = 0; Form < 2; Form++)
    {
        CMINVOKECOMMANDINFOEX ici = { sizeof(ici) };
        int nBefore;
        HRESULT hr;

        if (!MakeMenu(pCM, &hMenu, TRUE))
            return;
        SendMenuMsg(pCM, hMenu, Msg);
        ici.nShow = SW_HIDE;
        ici.lpVerb = MAKEINTRESOURCEA(offset);
        if (Form)
        {
            ici.fMask = CMIC_MASK_UNICODE;
            ici.lpVerbW = (LPCWSTR)MAKEINTRESOURCEW(offset);
        }
        nBefore = CountEntries();
        hr = pCM->InvokeCommand((CMINVOKECOMMANDINFO *)&ici);
        ok(hr == (bWorks ? S_OK : E_FAIL), "message %d offset %u form %d: hr 0x%lx\n", Msg, offset, Form, hr);
        ok(CountEntries() - nBefore == (bWorks ? 1 : 0), "message %d offset %u form %d: %d new entries\n", Msg, offset, Form,
           CountEntries() - nBefore);
        pCM.Release();
        DestroyMenu(hMenu);
        RemoveEntriesKeepDir();
    }
}

START_TEST(CNewMenu)
{
    WCHAR szTemp[MAX_PATH];
    CComPtr<IContextMenu> pCM;
    HMENU hMenu;
    HRESULT hr;
    char *pszHigh = NULL;
    int nBefore;
    DWORD dwStart = GetTickCount();

    CoInitialize(NULL);

    GetTempPathW(_countof(szTemp), szTemp);
    StringCchPrintfW(g_szDir, _countof(g_szDir), L"%sNewMenuTest%lu", szTemp, GetCurrentProcessId());
    if (!CreateDirectoryW(g_szDir, NULL))
    {
        skip("Cannot create the directory %S\n", g_szDir);
        return;
    }

    /* Before QueryContextMenu (after Initialize) the offsets 1 and 2 answer as they do after it */
    if (MakeMenu(pCM, &hMenu, FALSE))
    {
        CMINVOKECOMMANDINFOEX ici = { sizeof(ici) };

        TestOffsets(pCM);
        ici.nShow = SW_HIDE;
        ici.lpVerb = MAKEINTRESOURCEA(1);
        hr = pCM->InvokeCommand((CMINVOKECOMMANDINFO *)&ici);
        ok(hr == E_FAIL, "offset 1 before QueryContextMenu: hr 0x%lx\n", hr);
        pCM.Release();
    }

    if (!MakeMenu(pCM, &hMenu, TRUE))
    {
        RemoveEntries();
        return;
    }
    TestOffsets(pCM);

#ifdef _WIN64
    pszHigh = AllocHigh();
    if (!pszHigh)
        skip("No page at a 4 GB multiple is free\n");
#else
    skip("Pointers are 32 bit\n");
#endif

    /* NewLink is not invoked here: it starts the shortcut wizard */
    TestVerb(pCM, "NewFolder", TRUE, pszHigh);
    TestVerb(pCM, "folder", TRUE, pszHigh);
    TestVerb(pCM, "Folder", TRUE, pszHigh);
    TestVerb(pCM, "NoSuchVerb", FALSE, pszHigh);
    TestVerb(pCM, "", FALSE, pszHigh);

    /* The name in lpVerbW alone is not a verb, for NewLink too (it starts nothing) */
    nBefore = CountEntries();
    hr = InvokeVerb(pCM, NULL, L"NewLink", FORM_W);
    ok(hr == E_FAIL, "NewLink in lpVerbW alone: hr 0x%lx\n", hr);
    ok(CountEntries() == nBefore, "NewLink in lpVerbW alone made an entry\n");
    pCM.Release();
    DestroyMenu(hMenu);

    /* Measured on Windows: a number in lpVerb names an item only after WM_INITMENUPOPUP; after QueryContextMenu alone, after
     * WM_MEASUREITEM alone and after WM_DRAWITEM alone it is E_FAIL. The offset 0 and the offsets from 0x40 are E_FAIL in every case. */
    TestOffset(MSG_NONE, 1, FALSE);
    TestOffset(MSG_MEASURE, 1, FALSE);
    TestOffset(MSG_DRAW, 1, FALSE);
    TestOffset(MSG_INIT, 1, TRUE);
    /* Measured on Windows (l320): WM_INITMENUPOPUP carrying the top menu, another menu or NULL does not count, an offset is E_FAIL */
    TestOffset(MSG_INIT_TOP, 1, FALSE);
    TestOffset(MSG_INIT_OTHER, 1, FALSE);
    TestOffset(MSG_INIT_NULL, 1, FALSE);
    TestOffset(MSG_INIT_OTHER, 3, FALSE);
    TestOffset(MSG_NONE, 0, FALSE);
    TestOffset(MSG_INIT, 0, FALSE);
    TestOffset(MSG_INIT, 0x40, FALSE);
    TestOffset(MSG_INIT, 0x7FFE, FALSE);

#ifdef _WIN64
    if (pszHigh)
        VirtualFree(pszHigh, 0, MEM_RELEASE);
#endif
    RemoveEntries();
    trace("CNewMenu: %lu ms\n", GetTickCount() - dwStart);
}

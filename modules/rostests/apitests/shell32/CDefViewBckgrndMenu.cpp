/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for IContextMenu::InvokeCommand of the folder view background menu:
 *              a string verb is a string wherever it lives in memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <shellutils.h>
#include <strsafe.h>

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

static HRESULT InvokeVerb(IContextMenu *pCM, LPCSTR pszVerb)
{
    CMINVOKECOMMANDINFO ici = { sizeof(ici) };
    ici.lpVerb = pszVerb;
    ici.nShow = SW_SHOWNORMAL;
    return pCM->InvokeCommand(&ici);
}

static void TestVerb(IContextMenu *pCM, LPCSTR pszVerb, char *pszHigh)
{
    HRESULT hrNormal, hrHigh, hrSecond;
    char *pszLow;

    /* A string at an ordinary address (bits 16..31 of it are not zero) */
    pszLow = (char *)VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(pszLow != NULL, "VirtualAlloc failed\n");
    if (!pszLow)
        return;
    StringCbCopyA(pszLow + 0x100, 0x100, pszVerb);
    hrNormal = InvokeVerb(pCM, pszLow + 0x100);
    trace("verb '%s' ordinary %p: 0x%lx\n", pszVerb, pszLow + 0x100, hrNormal);

    if (pszHigh)
    {
        /* Bits 16..31 of the address are zero: this is the address of an offset for a 16 bit test */
        StringCbCopyA(pszHigh, 0x100, pszVerb);
        ok(((ULONG_PTR)pszHigh >> 16 & 0xFFFF) == 0, "Bits 16..31 of %p are not zero\n", pszHigh);
        hrHigh = InvokeVerb(pCM, pszHigh);
        trace("verb '%s' high %p: 0x%lx\n", pszVerb, pszHigh, hrHigh);
        ok(hrHigh == hrNormal, "verb '%s': high address 0x%lx, ordinary address 0x%lx\n", pszVerb, hrHigh, hrNormal);

        /* The same again at an address whose low 16 bits are not zero */
        StringCbCopyA(pszHigh + 0x10, 0x100, pszVerb);
        hrSecond = InvokeVerb(pCM, pszHigh + 0x10);
        ok(hrSecond == hrNormal, "verb '%s': high address +0x10 0x%lx, ordinary address 0x%lx\n", pszVerb, hrSecond, hrNormal);
    }
    VirtualFree(pszLow, 0, MEM_RELEASE);
}

/* A number in lpVerb is an offset whatever lpVerbW holds */
static HRESULT InvokeNumber(IContextMenu *pCM, UINT_PTR Id, LPCWSTR pszVerbW)
{
    CMINVOKECOMMANDINFOEX ici = { sizeof(ici) };
    ici.lpVerb = MAKEINTRESOURCEA(Id);
    if (pszVerbW)
    {
        ici.fMask = CMIC_MASK_UNICODE;
        ici.lpVerbW = pszVerbW;
    }
    ici.nShow = SW_SHOWNORMAL;
    return pCM->InvokeCommand((LPCMINVOKECOMMANDINFO)&ici);
}

static void TestNumber(IContextMenu *pCM)
{
    static const UINT_PTR Ids[] = { 0x7103, 0x702B, 0x1 };
    static const LPCWSTR Strings[] = { L"NoSuchVerb", L"ViewList", L"" };
    UINT i, j;

    for (i = 0; i < _countof(Ids); i++)
    {
        HRESULT hrNumber = InvokeNumber(pCM, Ids[i], NULL);
        trace("number 0x%Ix alone: 0x%lx\n", Ids[i], hrNumber);
        for (j = 0; j < _countof(Strings); j++)
        {
            HRESULT hr = InvokeNumber(pCM, Ids[i], Strings[j]);
            trace("number 0x%Ix, lpVerbW '%ls': 0x%lx\n", Ids[i], Strings[j], hr);
            ok(hr == hrNumber, "number 0x%Ix, lpVerbW '%ls': 0x%lx, the number alone: 0x%lx\n",
               Ids[i], Strings[j], hr, hrNumber);
        }
    }
}

START_TEST(CDefViewBckgrndMenu)
{
    CComPtr<IShellFolder> pDesktop;
    CComPtr<IShellView> pView;
    CComPtr<IContextMenu> pCM;
    HRESULT hr;
    char *pszHigh = NULL;

    CoInitialize(NULL);

    hr = SHGetDesktopFolder(&pDesktop);
    ok_hex(hr, S_OK);
    if (!pDesktop)
        return;

    SFV_CREATE sfvc = { sizeof(sfvc), pDesktop };
    hr = SHCreateShellFolderView(&sfvc, &pView);
    ok_hex(hr, S_OK);
    if (!pView)
        return;

    hr = pView->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARG(IContextMenu, &pCM));
    if (FAILED(hr) || !pCM)
    {
        skip("No background menu from a view without a window (0x%lx)\n", hr);
        return;
    }

#ifdef _WIN64
    pszHigh = AllocHigh();
    if (!pszHigh)
        skip("No page at a 4 GB multiple is free\n");
#else
    skip("Pointers are 32 bit\n");
#endif

    /* Known names, and one the menu does not know */
    TestVerb(pCM, "ViewList", pszHigh);
    TestVerb(pCM, "ViewDetails", pszHigh);
    TestVerb(pCM, "NoSuchVerb", pszHigh);

    /* A number in lpVerb with a string in lpVerbW */
    TestNumber(pCM);

#ifdef _WIN64
    if (pszHigh)
        VirtualFree(pszHigh, 0, MEM_RELEASE);
#endif
}

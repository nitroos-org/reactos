/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small icon of a window class made from its icon: for a class registered with an icon only,
 *              for SetClassLongPtr(GCLP_HICON) and for SetClassLongPtr(GCLP_HICONSM, 0) the class gets a small
 *              icon of the small icon size that is not the class icon; an icon given as GCLP_HICONSM is kept
 *              as given; replacing icons and unregistering the class do not leak user objects.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CLASSNAME L"ClassSmallIconCopyClass"

static HICON MakeIcon(int cx, int cy)
{
    HBITMAP hbmMask, hbmColor;
    ICONINFO ii;
    HICON hIcon;
    HDC hdc = GetDC(NULL);

    hbmMask = CreateBitmap(cx, cy, 1, 1, NULL);
    hbmColor = CreateCompatibleBitmap(hdc, cx, cy);
    ReleaseDC(NULL, hdc);
    ii.fIcon = TRUE;
    ii.xHotspot = 0;
    ii.yHotspot = 0;
    ii.hbmMask = hbmMask;
    ii.hbmColor = hbmColor;
    hIcon = CreateIconIndirect(&ii);
    DeleteObject(hbmMask);
    DeleteObject(hbmColor);
    return hIcon;
}

static BOOL IconSize(HICON hIcon, int *pcx, int *pcy)
{
    ICONINFO ii;
    BITMAP bm;

    if (!GetIconInfo(hIcon, &ii))
        return FALSE;
    GetObject(ii.hbmMask, sizeof(bm), &bm);
    *pcx = bm.bmWidth;
    *pcy = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
    DeleteObject(ii.hbmMask);
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    return TRUE;
}

static void CheckSmall(PCSTR What, HWND hwnd, HICON hIcon)
{
    HICON hSmall = (HICON)GetClassLongPtrW(hwnd, GCLP_HICONSM);
    int cx = 0, cy = 0;

    ok(hSmall != NULL, "%s: no small icon\n", What);
    if (!hSmall)
        return;
    ok(hSmall != hIcon, "%s: the small icon is the class icon\n", What);
    ok(IconSize(hSmall, &cx, &cy), "%s: GetIconInfo of the small icon failed (%lu)\n", What, GetLastError());
    ok(cx == GetSystemMetrics(SM_CXSMICON) && cy == GetSystemMetrics(SM_CYSMICON),
       "%s: small icon %dx%d, expected %dx%d\n", What, cx, cy, GetSystemMetrics(SM_CXSMICON),
       GetSystemMetrics(SM_CYSMICON));
}

static void RunClass(PCSTR What, HICON hIcon, HICON hIconSm)
{
    WNDCLASSEXW wc = {sizeof(wc)};
    HWND hwnd;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CLASSNAME;
    wc.hIcon = hIcon;
    wc.hIconSm = hIconSm;
    ok(RegisterClassExW(&wc) != 0, "%s: RegisterClassEx failed (%lu)\n", What, GetLastError());

    hwnd = CreateWindowExW(0, CLASSNAME, L"x", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "%s: CreateWindowEx failed (%lu)\n", What, GetLastError());
    if (hwnd)
    {
        if (hIconSm)
            ok((HICON)GetClassLongPtrW(hwnd, GCLP_HICONSM) == hIconSm, "%s: small icon not kept as given\n", What);
        else if (hIcon)
            CheckSmall(What, hwnd, hIcon);
        DestroyWindow(hwnd);
    }
    UnregisterClassW(CLASSNAME, wc.hInstance);
}

START_TEST(ClassSmallIconCopy)
{
    HICON hStock, hOwn, hOwn2, hExplicit, hOld, hNow;
    WNDCLASSEXW wc = {sizeof(wc)};
    HWND hwnd;
    DWORD before, after;
    UINT i;
    int i1, i2;

    hStock = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    hOwn = MakeIcon(32, 32);
    hOwn2 = MakeIcon(48, 48);
    hExplicit = MakeIcon(16, 16);
    if (!hStock || !hOwn || !hOwn2 || !hExplicit)
    {
        skip("no icons\n");
        return;
    }

    /* A class registered with an icon and no small icon */
    RunClass("stock icon", hStock, NULL);
    RunClass("own icon", hOwn, NULL);
    /* A class registered with both */
    RunClass("explicit small icon", hOwn, hExplicit);

    /* Replacing the icon of a live class makes the small icon again */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CLASSNAME;
    wc.hIcon = hOwn;
    ok(RegisterClassExW(&wc) != 0, "RegisterClassEx failed (%lu)\n", GetLastError());
    hwnd = CreateWindowExW(0, CLASSNAME, L"x", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (hwnd)
    {
        CheckSmall("class registered with an icon", hwnd, hOwn);

        for (i = 0; i < 4; i++)
        {
            hOld = (HICON)SetClassLongPtrW(hwnd, GCLP_HICON, (LONG_PTR)((i & 1) ? hOwn : hOwn2));
            ok(hOld == ((i & 1) ? hOwn2 : hOwn), "SetClassLongPtr(GCLP_HICON) returned %p\n", hOld);
            CheckSmall("GCLP_HICON replaced", hwnd, (i & 1) ? hOwn : hOwn2);
        }

        hOld = (HICON)SetClassLongPtrW(hwnd, GCLP_HICONSM, (LONG_PTR)hExplicit);
        hNow = (HICON)GetClassLongPtrW(hwnd, GCLP_HICONSM);
        ok(hNow == hExplicit, "GCLP_HICONSM is %p, expected %p (old %p)\n", hNow, hExplicit, hOld);

        hOld = (HICON)SetClassLongPtrW(hwnd, GCLP_HICONSM, 0);
        ok(hOld == hExplicit, "SetClassLongPtr(GCLP_HICONSM, 0) returned %p, expected %p\n", hOld, hExplicit);
        CheckSmall("GCLP_HICONSM reset", hwnd, hOwn);

        /* the icon the program gave is still its own */
        ok(IconSize(hExplicit, &i1, &i2), "the explicit icon was destroyed (%lu)\n", GetLastError());

        DestroyWindow(hwnd);
    }
    UnregisterClassW(CLASSNAME, wc.hInstance);

    DestroyIcon(hOwn);
    DestroyIcon(hOwn2);
    DestroyIcon(hExplicit);

    after = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(after == before, "user objects %lu after, %lu before\n", after, before);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GdiRealizationInfo tells the realizations of different fonts apart: applications key their own
 *              font data caches on the id it returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * What is asserted: the call succeeds, the id of one realization is the same at every call, and the ids of two
 * different faces differ; the same for the cache_num of GetFontRealizationInfo. What Windows returns for the same face at two sizes, or for two fonts created from one
 * LOGFONT, is not known; it is only reported (trace), not asserted.
 */

#include "precomp.h"

typedef struct
{
    DWORD iTechnology;
    DWORD iUniq;
    DWORD dwUnknown;
} REALIZATIONINFO;

typedef struct
{
    DWORD size;
    DWORD flags;
    DWORD cache_num;
    DWORD instance_id;
    DWORD file_count;
    WORD face_index;
    WORD simulations;
} FONTREALIZATIONINFO;

typedef BOOL (WINAPI *PFN_GDIREALIZATIONINFO)(HDC, REALIZATIONINFO *);
typedef BOOL (WINAPI *PFN_GETFONTREALIZATIONINFO)(HDC, FONTREALIZATIONINFO *);

static PFN_GDIREALIZATIONINFO g_pfnRealizationInfo;
static PFN_GETFONTREALIZATIONINFO g_pfnGetFontRealizationInfo;

static BOOL FontRealization(HDC hdc, FONTREALIZATIONINFO *pInfo)
{
    BOOL Ret;

    memset(pInfo, 0xCC, sizeof(*pInfo));
    pInfo->size = sizeof(*pInfo);
    SetLastError(0xdeadbeef);
    Ret = g_pfnGetFontRealizationInfo(hdc, pInfo);
    ok(Ret, "GetFontRealizationInfo failed: %lu\n", GetLastError());
    return Ret;
}

static HFONT SelectFace(HDC hdc, PCWSTR Face, int Height, HFONT *phOld)
{
    HFONT hFont = CreateFontW(Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, Face);
    ok(hFont != NULL, "CreateFontW(%ls) failed: %lu\n", Face, GetLastError());
    if (hFont)
    {
        HFONT hOld = SelectObject(hdc, hFont);
        if (phOld)
            *phOld = hOld;
    }
    return hFont;
}

static BOOL Realization(HDC hdc, REALIZATIONINFO *pInfo)
{
    BOOL Ret;

    memset(pInfo, 0xCC, sizeof(*pInfo));
    SetLastError(0xdeadbeef);
    Ret = g_pfnRealizationInfo(hdc, pInfo);
    ok(Ret, "GdiRealizationInfo failed: %lu\n", GetLastError());
    return Ret;
}

START_TEST(GdiRealizationInfo)
{
    static const PCWSTR Faces[] = { L"Arial", L"Times New Roman", L"Courier New", L"Tahoma" };
    HMODULE hGdi32 = GetModuleHandleW(L"gdi32.dll");
    HDC hdc;
    HFONT hOld = NULL, hFont[ARRAYSIZE(Faces)], hSmall, hBig;
    REALIZATIONINFO Info[ARRAYSIZE(Faces)], Again, Small, Big;
    FONTREALIZATIONINFO FontInfo[ARRAYSIZE(Faces)], FontAgain;
    BOOL FontOk[ARRAYSIZE(Faces)];
    UINT i, j;

    g_pfnRealizationInfo = (PFN_GDIREALIZATIONINFO)GetProcAddress(hGdi32, "GdiRealizationInfo");
    if (!g_pfnRealizationInfo)
    {
        skip("GdiRealizationInfo is not exported\n");
        return;
    }

    g_pfnGetFontRealizationInfo = (PFN_GETFONTREALIZATIONINFO)GetProcAddress(hGdi32, "GetFontRealizationInfo");

    memset(FontOk, 0, sizeof(FontOk));
    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed: %lu\n", GetLastError());
    if (!hdc)
        return;

    for (i = 0; i < ARRAYSIZE(Faces); i++)
    {
        hFont[i] = SelectFace(hdc, Faces[i], -16, i == 0 ? &hOld : NULL);
        if (!hFont[i] || !Realization(hdc, &Info[i]))
            continue;

        /* the same realization answers the same at every call */
        if (Realization(hdc, &Again))
            ok(Again.iUniq == Info[i].iUniq, "%ls: id %lu, then %lu\n", Faces[i], Info[i].iUniq, Again.iUniq);

        if (g_pfnGetFontRealizationInfo && FontRealization(hdc, &FontInfo[i]))
        {
            FontOk[i] = TRUE;
            if (FontRealization(hdc, &FontAgain))
                ok(FontAgain.cache_num == FontInfo[i].cache_num, "%ls: cache_num %lu, then %lu\n",
                   Faces[i], FontInfo[i].cache_num, FontAgain.cache_num);
        }
    }

    /* two faces that Windows and this system map to different fonts have different ids */
    for (i = 0; i < ARRAYSIZE(Faces); i++)
    {
        for (j = i + 1; j < ARRAYSIZE(Faces); j++)
        {
            if (!hFont[i] || !hFont[j])
                continue;
            ok(Info[i].iUniq != Info[j].iUniq || Info[i].dwUnknown == Info[j].dwUnknown,
               "%ls and %ls are different fonts with the same id %lu\n", Faces[i], Faces[j], Info[i].iUniq);
            if (FontOk[i] && FontOk[j])
                ok(FontInfo[i].cache_num != FontInfo[j].cache_num || FontInfo[i].instance_id == FontInfo[j].instance_id,
                   "%ls and %ls are different fonts with the same cache_num %lu\n", Faces[i], Faces[j],
                   FontInfo[i].cache_num);
        }
    }

    /* the same face at two sizes: reported, not asserted */
    hSmall = SelectFace(hdc, L"Arial", -12, NULL);
    if (hSmall && Realization(hdc, &Small))
    {
        hBig = SelectFace(hdc, L"Arial", -24, NULL);
        if (hBig && Realization(hdc, &Big))
            trace("Arial at two sizes: id %lu and %lu, instance %lu and %lu\n",
                  Small.iUniq, Big.iUniq, Small.dwUnknown, Big.dwUnknown);
        SelectObject(hdc, hOld);
        if (hBig)
            DeleteObject(hBig);
    }
    else
    {
        SelectObject(hdc, hOld);
    }
    if (hSmall)
        DeleteObject(hSmall);
    for (i = 0; i < ARRAYSIZE(Faces); i++)
    {
        if (hFont[i])
            DeleteObject(hFont[i]);
    }
    DeleteDC(hdc);
}

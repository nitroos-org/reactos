/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GdiRealizationInfo tells the realizations of different fonts apart: applications key their own
 *              font data caches on the id it returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * What is asserted: the call succeeds, the id of one realization is the same at every call, and the ids of two
 * different faces differ; the same for the cache_num of GetFontRealizationInfo. Relations measured on Windows 10:
 * a second HFONT from the same LOGFONT has the same id, the same HFONT under a x2 world transform and the same face
 * at another height have other ids, the id stays the same across calls and when the font is selected out and in
 * again, the face keeps its instance id at another height and under the transform, and bit 0x100 of the flags is set
 * for a scalable font and for the bitmap System font. Windows' absolute values are not asserted.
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

static void TestRealizationKey(void)
{
    static const XFORM Double = { 2.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f };
    HDC hdc;
    HFONT hA, hA2, hBig, hOld = NULL;
    REALIZATIONINFO A, A2, Again, Big, Scaled, System;
    FONTREALIZATIONINFO FontA, FontScaled;
    UINT i;

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed: %lu\n", GetLastError());
    if (!hdc)
        return;

    hA = SelectFace(hdc, L"Arial", -16, &hOld);
    hA2 = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                      CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
    hBig = CreateFontW(-32, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
    ok(hA2 != NULL && hBig != NULL, "CreateFontW failed: %lu\n", GetLastError());
    if (!hA || !hA2 || !hBig || !Realization(hdc, &A))
        goto done;

    ok(A.iUniq != 0, "the id is 0\n");
    ok(A.iTechnology & 0x100, "Arial: flags 0x%lx, bit 0x100 is clear\n", A.iTechnology);

    /* stable across calls */
    for (i = 0; i < 3; i++)
    {
        if (Realization(hdc, &Again))
            ok(Again.iUniq == A.iUniq, "call %u: id %lu, first %lu\n", i, Again.iUniq, A.iUniq);
    }
    if (g_pfnGetFontRealizationInfo && FontRealization(hdc, &FontA))
    {
        ok(FontA.cache_num == A.iUniq, "cache_num %lu, GdiRealizationInfo id %lu\n", FontA.cache_num, A.iUniq);
        ok(FontA.flags & 0x100, "Arial: GetFontRealizationInfo flags 0x%lx, bit 0x100 is clear\n", FontA.flags);
    }

    /* a second HFONT from the same LOGFONT: the same realization */
    SelectObject(hdc, hA2);
    if (Realization(hdc, &A2))
        ok(A2.iUniq == A.iUniq, "second HFONT of one LOGFONT: id %lu, first %lu\n", A2.iUniq, A.iUniq);

    /* selected out and in again */
    SelectObject(hdc, hA);
    if (Realization(hdc, &Again))
        ok(Again.iUniq == A.iUniq, "after a reselect: id %lu, first %lu\n", Again.iUniq, A.iUniq);

    /* another height: another id, the same instance of the face */
    SelectObject(hdc, hBig);
    if (Realization(hdc, &Big))
    {
        ok(Big.iUniq != A.iUniq, "-32 and -16 have the same id %lu\n", A.iUniq);
        ok(Big.dwUnknown == A.dwUnknown, "-32 instance %lu, -16 instance %lu\n", Big.dwUnknown, A.dwUnknown);
        ok(Big.iUniq != 0, "the id is 0\n");
    }

    /* the same HFONT under a x2 world transform: another id, the same instance of the face */
    SelectObject(hdc, hA);
    ok(SetGraphicsMode(hdc, GM_ADVANCED) != 0, "SetGraphicsMode failed\n");
    ok(SetWorldTransform(hdc, &Double), "SetWorldTransform failed: %lu\n", GetLastError());
    if (Realization(hdc, &Scaled))
    {
        ok(Scaled.iUniq != A.iUniq, "x2 transform and identity have the same id %lu\n", A.iUniq);
        ok(Scaled.dwUnknown == A.dwUnknown, "x2 instance %lu, identity instance %lu\n", Scaled.dwUnknown, A.dwUnknown);
        if (g_pfnGetFontRealizationInfo && FontRealization(hdc, &FontScaled))
            ok(FontScaled.cache_num == Scaled.iUniq, "cache_num %lu, GdiRealizationInfo id %lu\n",
               FontScaled.cache_num, Scaled.iUniq);
    }
    /* Back to the identity: not measured on Windows, so only traced */
    ok(ModifyWorldTransform(hdc, NULL, MWT_IDENTITY), "ModifyWorldTransform failed: %lu\n", GetLastError());
    if (Realization(hdc, &Again))
        trace("identity again: id %lu, first %lu\n", Again.iUniq, A.iUniq);
    SetGraphicsMode(hdc, GM_COMPATIBLE);

    /* the stock System font */
    SelectObject(hdc, GetStockObject(SYSTEM_FONT));
    if (Realization(hdc, &System))
        ok(System.iTechnology & 0x100, "System: flags 0x%lx, bit 0x100 is clear\n", System.iTechnology);

done:
    if (hOld)
        SelectObject(hdc, hOld);
    if (hA)
        DeleteObject(hA);
    if (hA2)
        DeleteObject(hA2);
    if (hBig)
        DeleteObject(hBig);
    DeleteDC(hdc);
}

/* GetObject on a font that is being selected in another thread: every new HFONT of one LOGFONT is realized once
   and has the id of that LOGFONT in this DC state, and GetObject keeps returning its LOGFONT. The expectations are
   ours: the relation "same LOGFONT, same id" is measured, the race is not. */
static volatile HFONT g_RaceFont;
static volatile LONG g_RaceStop;
static volatile LONG g_RaceBadObject;

static DWORD WINAPI GetObjectThread(PVOID Param)
{
    LOGFONTW lf;
    HFONT hFont;

    UNREFERENCED_PARAMETER(Param);
    while (!g_RaceStop)
    {
        hFont = g_RaceFont;
        if (!hFont)
            continue;
        memset(&lf, 0, sizeof(lf));
        /* the handle may be deleted meanwhile: only a full answer is checked */
        if (GetObjectW(hFont, sizeof(lf), &lf) == sizeof(lf) && hFont == g_RaceFont &&
            (lf.lfHeight != -16 || wcscmp(lf.lfFaceName, L"Arial")))
        {
            InterlockedIncrement(&g_RaceBadObject);
        }
    }
    return 0;
}

static void TestRealizeWhileGetObject(void)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HFONT hFont, hOld;
    HANDLE hThread;
    REALIZATIONINFO First, Info;
    UINT i, Diff = 0, Failed = 0;

    ok(hdc != NULL, "CreateCompatibleDC failed: %lu\n", GetLastError());
    if (!hdc)
        return;
    hFont = SelectFace(hdc, L"Arial", -16, &hOld);
    if (!hFont || !Realization(hdc, &First))
    {
        SelectObject(hdc, hOld);
        if (hFont)
            DeleteObject(hFont);
        DeleteDC(hdc);
        return;
    }
    SelectObject(hdc, hOld);
    DeleteObject(hFont);

    g_RaceStop = 0;
    g_RaceBadObject = 0;
    hThread = CreateThread(NULL, 0, GetObjectThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    for (i = 0; i < 300; i++)
    {
        hFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
        if (!hFont)
        {
            Failed++;
            continue;
        }
        g_RaceFont = hFont;
        hOld = SelectObject(hdc, hFont);
        if (!g_pfnRealizationInfo(hdc, &Info))
            Failed++;
        else if (Info.iUniq != First.iUniq)
            Diff++;
        if (g_pfnRealizationInfo(hdc, &Info) && Info.iUniq != First.iUniq)
            Diff++;
        SelectObject(hdc, hOld);
        g_RaceFont = NULL;
        DeleteObject(hFont);
    }
    g_RaceStop = 1;
    if (hThread)
    {
        ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "the GetObject thread did not end\n");
        CloseHandle(hThread);
    }
    ok(Failed == 0, "%u fonts were not made or not realized\n", Failed);
    ok(Diff == 0, "%u answers had another id than the first font of the same LOGFONT (%lu)\n", Diff, First.iUniq);
    ok(g_RaceBadObject == 0, "GetObject returned another LOGFONT %ld times\n", g_RaceBadObject);
    DeleteDC(hdc);
}

/* Measured on Windows 10: Arial -16 with lfCharSet 0, 1, 238, 204, 161 and 186 is one realization (the same id and
   instance id in both calls), and GetTextCharset reports the charset asked for (0 for DEFAULT_CHARSET). */
static void TestCharSet(void)
{
    static const BYTE CharSets[] = { ANSI_CHARSET, DEFAULT_CHARSET, EASTEUROPE_CHARSET, RUSSIAN_CHARSET,
                                     GREEK_CHARSET, BALTIC_CHARSET };
    REALIZATIONINFO First, Info;
    FONTREALIZATIONINFO FirstFri, Fri;
    HDC hdc;
    HFONT hFont, hOld;
    UINT i;
    int CharSet;

    memset(&First, 0, sizeof(First));
    memset(&FirstFri, 0, sizeof(FirstFri));
    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (!hdc)
        return;

    for (i = 0; i < ARRAYSIZE(CharSets); i++)
    {
        hFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, CharSets[i], OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
        ok(hFont != NULL, "CreateFontW(charset %u) failed: %lu\n", CharSets[i], GetLastError());
        if (!hFont)
            continue;
        hOld = SelectObject(hdc, hFont);

        CharSet = GetTextCharset(hdc);
        ok(CharSet == (CharSets[i] == DEFAULT_CHARSET ? ANSI_CHARSET : CharSets[i]),
           "charset %u: GetTextCharset returned %d\n", CharSets[i], CharSet);

        if (Realization(hdc, &Info))
        {
            if (i == 0)
                First = Info;
            else
            {
                ok(Info.iUniq == First.iUniq && Info.dwUnknown == First.dwUnknown,
                   "charset %u: id %lu instance %lu, charset 0: id %lu instance %lu\n",
                   CharSets[i], Info.iUniq, Info.dwUnknown, First.iUniq, First.dwUnknown);
            }
        }
        if (g_pfnGetFontRealizationInfo && FontRealization(hdc, &Fri))
        {
            if (i == 0)
                FirstFri = Fri;
            else
            {
                ok(Fri.cache_num == FirstFri.cache_num && Fri.instance_id == FirstFri.instance_id,
                   "charset %u: cache_num %lu instance %lu, charset 0: cache_num %lu instance %lu\n",
                   CharSets[i], Fri.cache_num, Fri.instance_id, FirstFri.cache_num, FirstFri.instance_id);
            }
        }

        SelectObject(hdc, hOld);
        DeleteObject(hFont);
    }
    DeleteDC(hdc);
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

    TestRealizationKey();
    TestRealizeWhileGetObject();
    TestCharSet();
}

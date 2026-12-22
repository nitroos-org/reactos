/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the metrics enumeration reports for a face do not depend on the size the
 *              face was last realized at
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The expectation is ours: the same answer before and after the face is realized at another size.
 * The values themselves are not asserted. */

typedef struct
{
    BOOL Found;
    LOGFONTW LogFont;
    NEWTEXTMETRICW Ntm;
} ENUM_FIRST;

static
int
CALLBACK
FirstTrueTypeProc(
    _In_ const LOGFONTW *LogFont,
    _In_ const TEXTMETRICW *TextMetric,
    _In_ DWORD FontType,
    _In_ LPARAM lParam)
{
    ENUM_FIRST *First = (ENUM_FIRST *)lParam;

    if (!(FontType & TRUETYPE_FONTTYPE))
        return 1;
    First->Found = TRUE;
    First->LogFont = *LogFont;
    First->Ntm = ((const NEWTEXTMETRICEXW *)TextMetric)->ntmTm;
    return 0;
}

static BOOL Enumerate(HDC hdc, ENUM_FIRST *First)
{
    LOGFONTW lf;

    ZeroMemory(&lf, sizeof(lf));
    lf.lfCharSet = ANSI_CHARSET;
    wcscpy(lf.lfFaceName, L"Arial");
    ZeroMemory(First, sizeof(*First));
    EnumFontFamiliesExW(hdc, &lf, FirstTrueTypeProc, (LPARAM)First, 0);
    return First->Found;
}

static void Realize(HDC hdc, LONG Height)
{
    HFONT hFont, hOld;
    TEXTMETRICW tm;

    hFont = CreateFontW(Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
    ok(hFont != NULL, "CreateFontW(%ld) failed\n", Height);
    if (!hFont)
        return;
    hOld = SelectObject(hdc, hFont);
    ok(GetTextMetricsW(hdc, &tm), "GetTextMetricsW at %ld failed\n", Height);
    SelectObject(hdc, hOld);
    DeleteObject(hFont);
}

static void Compare(const ENUM_FIRST *A, const ENUM_FIRST *B, const char *What)
{
    ok(B->Ntm.tmHeight == A->Ntm.tmHeight, "%s: tmHeight %ld, before %ld\n", What, B->Ntm.tmHeight, A->Ntm.tmHeight);
    ok(B->Ntm.tmAscent == A->Ntm.tmAscent, "%s: tmAscent %ld, before %ld\n", What, B->Ntm.tmAscent, A->Ntm.tmAscent);
    ok(B->Ntm.tmDescent == A->Ntm.tmDescent, "%s: tmDescent %ld, before %ld\n", What, B->Ntm.tmDescent, A->Ntm.tmDescent);
    ok(B->Ntm.tmInternalLeading == A->Ntm.tmInternalLeading, "%s: tmInternalLeading %ld, before %ld\n", What,
       B->Ntm.tmInternalLeading, A->Ntm.tmInternalLeading);
    ok(B->Ntm.tmExternalLeading == A->Ntm.tmExternalLeading, "%s: tmExternalLeading %ld, before %ld\n", What,
       B->Ntm.tmExternalLeading, A->Ntm.tmExternalLeading);
    ok(B->Ntm.tmAveCharWidth == A->Ntm.tmAveCharWidth, "%s: tmAveCharWidth %ld, before %ld\n", What,
       B->Ntm.tmAveCharWidth, A->Ntm.tmAveCharWidth);
    ok(B->Ntm.tmMaxCharWidth == A->Ntm.tmMaxCharWidth, "%s: tmMaxCharWidth %ld, before %ld\n", What,
       B->Ntm.tmMaxCharWidth, A->Ntm.tmMaxCharWidth);
    ok(B->LogFont.lfHeight == A->LogFont.lfHeight, "%s: lfHeight %ld, before %ld\n", What,
       B->LogFont.lfHeight, A->LogFont.lfHeight);
    ok(B->LogFont.lfWidth == A->LogFont.lfWidth, "%s: lfWidth %ld, before %ld\n", What,
       B->LogFont.lfWidth, A->LogFont.lfWidth);
}

START_TEST(EnumFontFamiliesSize)
{
    HDC hdc;
    ENUM_FIRST Small, Big, SmallAgain;

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (!hdc)
        return;

    Realize(hdc, -12);
    if (!Enumerate(hdc, &Small))
    {
        skip("Arial is not enumerated\n");
        DeleteDC(hdc);
        return;
    }
    trace("after -12: tmHeight %ld, tmAscent %ld, lfHeight %ld\n", Small.Ntm.tmHeight, Small.Ntm.tmAscent,
          Small.LogFont.lfHeight);

    Realize(hdc, -107);
    ok(Enumerate(hdc, &Big), "Arial is not enumerated after -107\n");
    Compare(&Small, &Big, "after -107");

    Realize(hdc, -12);
    ok(Enumerate(hdc, &SmallAgain), "Arial is not enumerated after -12 again\n");
    Compare(&Small, &SmallAgain, "after -12 again");

    DeleteDC(hdc);
}

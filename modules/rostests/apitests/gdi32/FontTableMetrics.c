/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text and outline metrics that come from the tables of a font
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The values were read on Windows 10 (19045) with Carlito-Regular.ttf 1.104, the file of media/fonts: em 2048, font
 * box -1002 to 2351, OS/2 cap height 1314 and x height 978, no line gap in 'hhea' but one of 452 in OS/2, smallest
 * readable size 6. Another font of this name is skipped, by its design metrics.
 */

#include "precomp.h"

typedef struct
{
    INT Height;
    BYTE Quality;
    INT MaxCharWidth;
    INT Descent;
    UINT CapEmHeight;
    UINT XHeight;
    INT SpaceWidth;
} METRIC_SAMPLE;

static const METRIC_SAMPLE s_Samples[] =
{
    { 2048, ANTIALIASED_QUALITY,       3353, -512, 1024, 512, 463 },
    {   13, CLEARTYPE_NATURAL_QUALITY,   21,   -3,    7,   3,   3 },
    {   13, CLEARTYPE_QUALITY,           21,   -3,    7,   3,   3 },
    {    8, CLEARTYPE_NATURAL_QUALITY,   13,   -2,    4,   2,   2 },
    {    8, CLEARTYPE_QUALITY,           13,   -2,    4,   2,   2 },
    {    2, CLEARTYPE_NATURAL_QUALITY,    3,   -1,    1,   1,   0 },
};

static DWORD ReadBe32(const BYTE *pb)
{
    return ((DWORD)pb[0] << 24) | (pb[1] << 16) | (pb[2] << 8) | pb[3];
}

/* A copy of the selected font, with the name Cbrlito and another box, is loaded for this process */
static HANDLE LoadWithBox(HDC hdc, const SHORT *Box)
{
    static const BYTE Name[] = { 0, 'C', 0, 'a', 0, 'r', 0, 'l', 0, 'i', 0, 't', 0, 'o' };
    DWORD cb = GetFontData(hdc, 0, 0, NULL, 0), cFonts = 0, i, j, Offset, Length;
    HANDLE hFont = NULL;
    BYTE *pb;

    if (cb == GDI_ERROR || cb < 12)
        return NULL;
    pb = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!pb)
        return NULL;
    if (GetFontData(hdc, 0, 0, pb, cb) == cb)
    {
        for (i = 0; i < (DWORD)MAKEWORD(pb[5], pb[4]) && 12 + 16 * (i + 1) <= cb; i++)
        {
            Offset = ReadBe32(pb + 12 + 16 * i + 8);
            Length = ReadBe32(pb + 12 + 16 * i + 12);
            if (Offset > cb || Length > cb - Offset)
                continue;
            if (!memcmp(pb + 12 + 16 * i, "head", 4) && Length >= 54)
            {
                for (j = 0; j < 4; j++)
                {
                    pb[Offset + 36 + 2 * j] = HIBYTE(Box[j]);
                    pb[Offset + 37 + 2 * j] = LOBYTE(Box[j]);
                }
            }
            else if (!memcmp(pb + 12 + 16 * i, "name", 4))
            {
                for (j = 0; j + sizeof(Name) <= Length; j++)
                {
                    if (!memcmp(pb + Offset + j, Name, sizeof(Name)))
                        pb[Offset + j + 3] = 'b';
                }
            }
        }
        hFont = AddFontMemResourceEx(pb, cb, NULL, &cFonts);
    }
    HeapFree(GetProcessHeap(), 0, pb);
    return hFont;
}

/* Layouts are computed from tmMaxCharWidth, so a font whose box is none does not give a width of 0 or less. Windows 10
 * gives no metrics for such a font. */
static void TestBox(HDC hdc)
{
    static const SHORT Boxes[][4] = { { 0, 0, 0, 0 }, { 2351, -543, -1002, 1983 } };
    static const INT Heights[] = { 2048, 13, 1 };
    HANDLE hMem;
    HGDIOBJ hOld;
    WCHAR szFace[LF_FACESIZE];
    TEXTMETRICW tm;
    UINT i, j;

    for (i = 0; i < _countof(Boxes); i++)
    {
        hMem = LoadWithBox(hdc, Boxes[i]);
        if (!hMem)
        {
            skip("box %u: the font is not taken\n", i);
            continue;
        }
        for (j = 0; j < _countof(Heights); j++)
        {
            hOld = SelectObject(hdc, CreateFontW(-Heights[j], 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                                 DEFAULT_PITCH, L"Cbrlito"));
            GetTextFaceW(hdc, _countof(szFace), szFace);
            ok(!lstrcmpW(szFace, L"Cbrlito"), "box %u, %d: the font is %ls\n", i, Heights[j], szFace);
            if (GetTextMetricsW(hdc, &tm))
                ok(tm.tmMaxCharWidth > 0, "box %u, %d: tmMaxCharWidth %ld\n", i, Heights[j], tm.tmMaxCharWidth);
            DeleteObject(SelectObject(hdc, hOld));
        }
        ok(RemoveFontMemResourceEx(hMem), "box %u: RemoveFontMemResourceEx failed\n", i);
    }
}

/* With CFF outlines the widest advance, 3000 in an em of 1000, is the largest width, and not the font box, -1002 to
 * 2928. The heights are those of OS/2: 733 and 543. The font is NotoSansKR-Regular.otf of media/fonts. */
static void TestCff(HDC hdc)
{
    static const struct
    {
        INT Height, MaxCharWidth;
        UINT CapEmHeight, XHeight;
    } Samples[] =
    {
        { 1000, 3000, 733, 543 }, { 2048, 6144, 1501, 1112 }, { 20, 60, 15, 11 }, { 13, 39, 10, 7 }, { 8, 24, 6, 4 },
    };
    union
    {
        OUTLINETEXTMETRICW otm;
        BYTE ab[2048];
    } u;
    HGDIOBJ hOld;
    UINT i;

    for (i = 0; i < _countof(Samples); i++)
    {
        hOld = SelectObject(hdc, CreateFontW(-Samples[i].Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH,
                                             L"Noto Sans KR"));
        ZeroMemory(&u, sizeof(u));
        GetOutlineTextMetricsW(hdc, sizeof(u), &u.otm);
        DeleteObject(SelectObject(hdc, hOld));
        if (i == 0 && (u.otm.otmrcFontBox.left != -1002 || u.otm.otmrcFontBox.right != 2928))
        {
            skip("Not the Noto Sans KR that was measured\n");
            break;
        }
        ok(u.otm.otmTextMetrics.tmMaxCharWidth == Samples[i].MaxCharWidth, "CFF, %d: tmMaxCharWidth %ld, expected %d\n",
           Samples[i].Height, u.otm.otmTextMetrics.tmMaxCharWidth, Samples[i].MaxCharWidth);
        ok(u.otm.otmsCapEmHeight == Samples[i].CapEmHeight, "CFF, %d: otmsCapEmHeight %u, expected %u\n",
           Samples[i].Height, u.otm.otmsCapEmHeight, Samples[i].CapEmHeight);
        ok(u.otm.otmsXHeight == Samples[i].XHeight, "CFF, %d: otmsXHeight %u, expected %u\n",
           Samples[i].Height, u.otm.otmsXHeight, Samples[i].XHeight);
    }
}

START_TEST(FontTableMetrics)
{
    union
    {
        OUTLINETEXTMETRICW otm;
        BYTE ab[2048];
    } u;
    TEXTMETRICW tm;
    HFONT hFont;
    HGDIOBJ hOld;
    ABC abc;
    HDC hdc;
    UINT i;

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (!hdc)
        return;

    for (i = 0; i < _countof(s_Samples); i++)
    {
        const METRIC_SAMPLE *p = &s_Samples[i];

        hFont = CreateFontW(-p->Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, p->Quality, DEFAULT_PITCH, L"Carlito");
        hOld = SelectObject(hdc, hFont);
        ZeroMemory(&u, sizeof(u));
        ok(GetOutlineTextMetricsW(hdc, sizeof(u), &u.otm) != 0, "%d: GetOutlineTextMetricsW failed\n", p->Height);
        ok(GetTextMetricsW(hdc, &tm), "%d: GetTextMetricsW failed\n", p->Height);

        if (i == 0 && (u.otm.otmrcFontBox.left != -1002 || u.otm.otmrcFontBox.right != 2351 ||
                       u.otm.otmLineGap != 452))
        {
            skip("Not the Carlito 1.104 that was measured\n");
            DeleteObject(SelectObject(hdc, hOld));
            break;
        }

        if (i == 0)
            TestBox(hdc);

        ok(tm.tmMaxCharWidth == p->MaxCharWidth, "%d/%u: tmMaxCharWidth %ld, expected %d\n", p->Height, p->Quality,
           tm.tmMaxCharWidth, p->MaxCharWidth);
        ok(u.otm.otmTextMetrics.tmMaxCharWidth == p->MaxCharWidth, "%d/%u: otm tmMaxCharWidth %ld, expected %d\n",
           p->Height, p->Quality, u.otm.otmTextMetrics.tmMaxCharWidth, p->MaxCharWidth);
        ok(u.otm.otmDescent == p->Descent, "%d/%u: otmDescent %d, expected %d\n", p->Height, p->Quality,
           u.otm.otmDescent, p->Descent);
        ok(u.otm.otmsCapEmHeight == p->CapEmHeight, "%d/%u: otmsCapEmHeight %u, expected %u\n", p->Height, p->Quality,
           u.otm.otmsCapEmHeight, p->CapEmHeight);
        ok(u.otm.otmsXHeight == p->XHeight, "%d/%u: otmsXHeight %u, expected %u\n", p->Height, p->Quality,
           u.otm.otmsXHeight, p->XHeight);
        ok(u.otm.otmMacLineGap == 0, "%d/%u: otmMacLineGap %u\n", p->Height, p->Quality, u.otm.otmMacLineGap);
        ok(u.otm.otmusMinimumPPEM == 6, "%d/%u: otmusMinimumPPEM %u\n", p->Height, p->Quality,
           u.otm.otmusMinimumPPEM);

        /* A glyph without an outline has a box of one pixel */
        ok(GetCharABCWidthsW(hdc, L' ', L' ', &abc), "%d: GetCharABCWidthsW failed\n", p->Height);
        ok(abc.abcA == 0 && abc.abcB == 1 && abc.abcC == p->SpaceWidth - 1, "%d/%u: space %d/%u/%d, expected 0/1/%d\n",
           p->Height, p->Quality, abc.abcA, abc.abcB, abc.abcC, p->SpaceWidth - 1);

        DeleteObject(SelectObject(hdc, hOld));
    }
    TestCff(hdc);
    DeleteDC(hdc);
}

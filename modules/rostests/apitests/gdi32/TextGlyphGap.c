/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         A dot after a wide letter in small smoothed text stays a separate mark, and the extent is the sum of the advances
 */

#include "precomp.h"

#define BM_WIDTH 120
#define BM_HEIGHT 16
#define ORIGIN_X 4

static const PCWSTR g_strings[] =
{
    L"form.pdf", L"norm.pdf", L"form.txt", L"farm.pdf", L"images.pdf", L"text20.pdf"
};

static const BYTE g_qualities[] = { DEFAULT_QUALITY, ANTIALIASED_QUALITY, CLEARTYPE_QUALITY };

static int Luminance(COLORREF c)
{
    return (GetRValue(c) + GetGValue(c) + GetBValue(c)) / 3;
}

/* Darkest pixel of one column, 255 when the column is empty */
static int DarkestInColumn(HDC hdc, int x)
{
    int y, darkest = 255;

    for (y = 0; y < BM_HEIGHT; y++)
    {
        int v = Luminance(GetPixel(hdc, x, y));
        if (v < darkest)
            darkest = v;
    }
    return darkest;
}

static void TestString(HDC hdc, PCWSTR pszStr, INT nHeight, UINT uQuality)
{
    BOOL bAfterM = (pszStr[3] == L'm' && pszStr[4] == L'.');
    HFONT hfont, hOld;
    WCHAR szFace[LF_FACESIZE];
    RECT rc = { 0, 0, BM_WIDTH, BM_HEIGHT };
    SIZE size;
    ABC abc;
    INT cch = lstrlenW(pszStr), i, iDot = -1, xDot, nSum = 0, nWidth, nBefore, nAt;

    hfont = CreateFontW(nHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, uQuality, DEFAULT_PITCH, L"Tahoma");
    hOld = SelectObject(hdc, hfont);
    GetTextFaceW(hdc, ARRAYSIZE(szFace), szFace);
    if (lstrcmpiW(szFace, L"Tahoma") != 0)
    {
        skip("Tahoma is not available\n");
        SelectObject(hdc, hOld);
        DeleteObject(hfont);
        return;
    }

    FillRect(hdc, &rc, GetStockObject(WHITE_BRUSH));
    SetBkMode(hdc, TRANSPARENT);
    ok(TextOutW(hdc, ORIGIN_X, 1, pszStr, cch), "TextOutW failed\n");

    for (i = 0; i < cch; i++)
    {
        if (iDot < 0 && pszStr[i] == L'.')
        {
            iDot = i;
            xDot = ORIGIN_X + nSum;
        }
        ok(GetCharWidth32W(hdc, pszStr[i], pszStr[i], &nWidth), "GetCharWidth32W failed\n");
        nSum += nWidth;
    }
    ok(GetTextExtentPoint32W(hdc, pszStr, cch, &size), "GetTextExtentPoint32W failed\n");
    ok(size.cx == nSum, "%ls h=%d q=%u: extent %ld, sum of the advances %d\n", pszStr, nHeight, uQuality, size.cx, nSum);

    /* The dot has ink where its box begins and the column before that is (nearly) empty */
    ok(GetCharABCWidthsW(hdc, L'.', L'.', &abc), "GetCharABCWidthsW failed\n");
    xDot += abc.abcA;
    nAt = DarkestInColumn(hdc, xDot);
    nBefore = DarkestInColumn(hdc, xDot - 1);
    ok(nAt < 128, "%ls h=%d q=%u: no dot at x=%d (darkest %d)\n", pszStr, nHeight, uQuality, xDot, nAt);
    /* Only a dot after an "m" has a cell of its own; after other letters the ink may legitimately meet it */
    ok(!bAfterM || nBefore > 128, "%ls h=%d q=%u: ink touches the dot at x=%d (darkest %d)\n", pszStr, nHeight, uQuality, xDot - 1, nBefore);

    SelectObject(hdc, hOld);
    DeleteObject(hfont);
}

START_TEST(TextGlyphGap)
{
    HDC hdc = CreateCompatibleDC(NULL);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), BM_WIDTH, -BM_HEIGHT, 1, 32, BI_RGB } };
    PVOID pvBits;
    HBITMAP hbm, hbmOld;
    UINT iQuality, iString;
    INT nHeight;

    /* A 32 bpp surface whatever the display is */
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    if (!hbm)
    {
        skip("No 32 bpp DIB section (%lu)\n", GetLastError());
        DeleteDC(hdc);
        return;
    }
    hbmOld = SelectObject(hdc, hbm);

    for (nHeight = -11; nHeight >= -12; nHeight--)
        for (iQuality = 0; iQuality < ARRAYSIZE(g_qualities); iQuality++)
            for (iString = 0; iString < ARRAYSIZE(g_strings); iString++)
                TestString(hdc, g_strings[iString], nHeight, g_qualities[iQuality]);

    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

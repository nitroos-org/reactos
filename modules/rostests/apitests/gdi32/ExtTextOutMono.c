/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Text drawn into a 1 bpp bitmap is bilevel at every font quality
 */

#include "precomp.h"

/* Not in every header set */
#ifndef CLIP_DFA_DISABLE
#define CLIP_DFA_DISABLE 0x40
#endif

#define CX 260
#define CY 20

static const BYTE g_qualities[] =
{
    NONANTIALIASED_QUALITY, DEFAULT_QUALITY, DRAFT_QUALITY, PROOF_QUALITY, ANTIALIASED_QUALITY, CLEARTYPE_QUALITY
};

static BOOL FontInstalled(HDC hdc, PCSTR pszFace)
{
    LOGFONTA lf = { 0 };
    char szFace[LF_FACESIZE] = "";
    HFONT hfont, hOld;

    lf.lfHeight = -12;
    lf.lfCharSet = DEFAULT_CHARSET;
    StringCchCopyA(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), pszFace);
    hfont = CreateFontIndirectA(&lf);
    hOld = SelectObject(hdc, hfont);
    GetTextFaceA(hdc, ARRAYSIZE(szFace), szFace);
    SelectObject(hdc, hOld);
    DeleteObject(hfont);
    return lstrcmpiA(szFace, pszFace) == 0;
}

typedef enum { SURF_DDB1, SURF_DIB1, SURF_DIB32 } SURF;

/* Draws the name in black on white the way an application builds a name image (opaque, clipped rectangle),
   and returns one byte per pixel: 1 for black, 2 for a pixel that is neither black nor white, 0 for white */
static void Render(SURF surf, PCSTR pszFace, INT nHeight, BYTE bQuality, BYTE *pbOut, SIZE *psize)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm, hbmOld;
    LOGFONTA lf = { 0 };
    HFONT hfont, hOld;
    RECT rc = { 21, 0, CX, CY };
    INT x, y;

    if (surf == SURF_DDB1)
    {
        hbm = CreateBitmap(CX, CY, 1, 1, NULL);
    }
    else
    {
        struct { BITMAPINFOHEADER bmih; RGBQUAD pal[2]; } bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 1, BI_RGB } };
        PVOID pvBits;

        if (surf == SURF_DIB32)
            bmi.bmih.biBitCount = 32;
        else
            bmi.pal[1].rgbBlue = bmi.pal[1].rgbGreen = bmi.pal[1].rgbRed = 255;
        hbm = CreateDIBSection(hdcScreen, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    }
    hbmOld = SelectObject(hdc, hbm);
    PatBlt(hdc, 0, 0, CX, CY, WHITENESS);

    lf.lfHeight = nHeight;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_ONLY_PRECIS;
    lf.lfClipPrecision = CLIP_DFA_DISABLE;
    lf.lfQuality = bQuality;
    StringCchCopyA(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), pszFace);
    hfont = CreateFontIndirectA(&lf);
    hOld = SelectObject(hdc, hfont);
    SetBkMode(hdc, OPAQUE);
    SetBkColor(hdc, RGB(255, 255, 255));
    SetTextColor(hdc, RGB(0, 0, 0));
    ExtTextOutA(hdc, 22, 0, ETO_OPAQUE | ETO_CLIPPED, &rc, "Hamburgefonstiv", 15, NULL);
    GetTextExtentPoint32A(hdc, "Hamburgefonstiv", 15, psize);
    GdiFlush();

    for (y = 0; y < CY; y++)
    {
        for (x = 0; x < CX; x++)
        {
            COLORREF cr = GetPixel(hdc, x, y);
            pbOut[y * CX + x] = (cr == RGB(0, 0, 0)) ? 1 : (cr == RGB(255, 255, 255)) ? 0 : 2;
        }
    }

    SelectObject(hdc, hOld);
    DeleteObject(hfont);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    ReleaseDC(NULL, hdcScreen);
}

static INT Count(const BYTE *pb, BYTE value)
{
    INT i, n = 0;

    for (i = 0; i < CX * CY; i++)
        n += (pb[i] == value);
    return n;
}

static void TestFont(PCSTR pszFace, INT nHeight)
{
    static BYTE s_ref[CX * CY], s_img[CX * CY];
    SIZE sizeRef, size;
    UINT iQuality, iSurf;

    /* Bilevel text on a colour surface is the reference */
    Render(SURF_DIB32, pszFace, nHeight, NONANTIALIASED_QUALITY, s_ref, &sizeRef);
    ok(Count(s_ref, 1) > 20, "%s %d: reference has only %d black pixels\n", pszFace, nHeight, Count(s_ref, 1));
    ok(Count(s_ref, 2) == 0, "%s %d: bilevel text on 32 bpp has %d gray pixels\n", pszFace, nHeight, Count(s_ref, 2));

    for (iSurf = SURF_DDB1; iSurf <= SURF_DIB1; iSurf++)
    {
        for (iQuality = 0; iQuality < ARRAYSIZE(g_qualities); iQuality++)
        {
            Render(iSurf, pszFace, nHeight, g_qualities[iQuality], s_img, &size);
            ok(Count(s_img, 2) == 0, "%s %d surface %u quality %u: %d pixels are neither black nor white\n",
               pszFace, nHeight, iSurf, g_qualities[iQuality], Count(s_img, 2));
            ok(Count(s_img, 1) > 20, "%s %d surface %u quality %u: only %d black pixels, the text is lost\n",
               pszFace, nHeight, iSurf, g_qualities[iQuality], Count(s_img, 1));
            ok(memcmp(s_img, s_ref, sizeof(s_img)) == 0,
               "%s %d surface %u quality %u: not the image bilevel text makes on a colour surface (%d black, reference %d)\n",
               pszFace, nHeight, iSurf, g_qualities[iQuality], Count(s_img, 1), Count(s_ref, 1));
            ok(size.cx == sizeRef.cx && size.cy == sizeRef.cy,
               "%s %d surface %u quality %u: extent %ldx%ld, on 32 bpp %ldx%ld\n",
               pszFace, nHeight, iSurf, g_qualities[iQuality], size.cx, size.cy, sizeRef.cx, sizeRef.cy);
        }
    }

    /* A colour surface keeps its smoothing (the small sizes of these faces come from their bitmap strikes) */
    Render(SURF_DIB32, pszFace, nHeight, ANTIALIASED_QUALITY, s_img, &size);
    if (nHeight == 20)
        ok(Count(s_img, 2) > 0, "%s %d: antialiased text on 32 bpp has no gray pixel\n", pszFace, nHeight);
    ok(size.cx == sizeRef.cx, "%s %d: antialiased extent %ld, bilevel %ld\n", pszFace, nHeight, size.cx, sizeRef.cx);
}

START_TEST(ExtTextOutMono)
{
    static const PCSTR s_faces[] = { "Arial", "Tahoma" };
    static const INT s_heights[] = { 20, -11, -16 };
    HDC hdc = GetDC(NULL);
    UINT iFace, iHeight;

    for (iFace = 0; iFace < ARRAYSIZE(s_faces); iFace++)
    {
        if (!FontInstalled(hdc, s_faces[iFace]))
        {
            skip("%s is not installed\n", s_faces[iFace]);
            continue;
        }
        for (iHeight = 0; iHeight < ARRAYSIZE(s_heights); iHeight++)
            TestFont(s_faces[iFace], s_heights[iHeight]);
    }
    ReleaseDC(NULL, hdc);
}

/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         The cell increment GetGlyphOutline reports is the advance GetCharWidth32 reports
 */

#include "precomp.h"

typedef struct FACE_SIZES
{
    PCSTR pszFace;
    INT nWeight;
    INT nFirst, nLast;  /* heights -nFirst .. -nLast */
} FACE_SIZES;

/* The first three have embedded bitmap strikes at these sizes in the font set of the system; the others have none */
static const FACE_SIZES s_faces[] =
{
    { "Tahoma", FW_NORMAL, 8, 16 },
    { "Tahoma", FW_BOLD, 9, 13 },
    { "Microsoft Sans Serif", FW_NORMAL, 8, 13 },
    { "Arial", FW_NORMAL, 9, 16 },
    { "Times New Roman", FW_NORMAL, 9, 16 },
    { "Courier New", FW_NORMAL, 9, 16 },
};

static void TestSize(HDC hdc, const FACE_SIZES *pFace, INT nHeight)
{
    static const MAT2 mat2 = { {0,1}, {0,0}, {0,0}, {0,1} };
    LOGFONTA lf = { 0 };
    HFONT hfont, hOld;
    CHAR szFace[LF_FACESIZE] = "";
    UINT ch, cBad = 0, cTested = 0;

    lf.lfHeight = -nHeight;
    lf.lfWeight = pFace->nWeight;
    lf.lfCharSet = DEFAULT_CHARSET;
    StringCchCopyA(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), pFace->pszFace);
    hfont = CreateFontIndirectA(&lf);
    hOld = SelectObject(hdc, hfont);
    GetTextFaceA(hdc, ARRAYSIZE(szFace), szFace);
    if (lstrcmpiA(szFace, pFace->pszFace) != 0)
    {
        SelectObject(hdc, hOld);
        DeleteObject(hfont);
        return;
    }

    for (ch = 0x20; ch < 0x7F; ch++)
    {
        GLYPHMETRICS gm;
        ABC abc;
        INT width = -1;

        memset(&gm, 0, sizeof(gm));
        if (GetGlyphOutlineW(hdc, ch, GGO_METRICS, &gm, 0, NULL, &mat2) == GDI_ERROR ||
            !GetCharWidth32W(hdc, ch, ch, &width) || !GetCharABCWidthsW(hdc, ch, ch, &abc))
            continue;
        cTested++;
        if (gm.gmCellIncX != width || gm.gmCellIncX != abc.abcA + (INT)abc.abcB + abc.abcC || gm.gmCellIncY != 0)
        {
            if (cBad++ < 3)
                ok(0, "%s %d w%d '%c': cell increment %d,%d, GetCharWidth32 %d, ABC sum %d\n", pFace->pszFace, nHeight,
                   pFace->nWeight, ch, gm.gmCellIncX, gm.gmCellIncY, width, abc.abcA + (INT)abc.abcB + abc.abcC);
        }
    }
    ok(cTested > 90, "%s %d: only %u characters tested\n", pFace->pszFace, nHeight, cTested);

    SelectObject(hdc, hOld);
    DeleteObject(hfont);
}

START_TEST(GetGlyphOutlineAdvance)
{
    HDC hdc = CreateCompatibleDC(NULL);
    UINT i;
    INT nHeight;

    for (i = 0; i < ARRAYSIZE(s_faces); i++)
        for (nHeight = s_faces[i].nFirst; nHeight <= s_faces[i].nLast; nHeight++)
            TestSize(hdc, &s_faces[i], nHeight);

    DeleteDC(hdc);
}

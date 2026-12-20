/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test text measurement when a FreeType allocation fails
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * For every installed scalable font face, row n makes the n+1-th FreeType allocation of a GetTextExtentPoint32
 * call and GetGlyphOutline calls for glyphs with many points, in a new font size, fail (the Debug-only escape
 * 0x7FFE4654 of win32k), for n = 0, 1, 2, ... until the calls make fewer allocations; then the same for the first
 * glyph loads of new faces (a private copy of arial.ttf and cour.ttf per row). The calls may fail; the same
 * calls in the same font must work afterwards. Before the fixes: a TrueType size without an execution context ran
 * its font program (NULL), the autofitter freed a buffer twice, and a glyph loader left without its extra points
 * array was used for the next glyph (kernel stops). Skips without the escape.
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_FREETYPE_ALLOC in win32ss/gdi/eng/engobjects.h */
#define ESCAPE_FAIL_FREETYPE_ALLOC 0x7FFE4654
#define MAX_FACES 48
#define MAX_ROWS 200

static WCHAR Faces[MAX_FACES][LF_FACESIZE];
static INT FaceCount;
/* Font sizes are cached system-wide: a width of this run makes every size of the rows new */
static LONG RunWidth;

static INT
ArmFreeTypeAllocFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_FREETYPE_ALLOC, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static INT CALLBACK
EnumFaceProc(const LOGFONTW *plf, const TEXTMETRICW *ptm, DWORD FontType, LPARAM lParam)
{
    INT i;

    UNREFERENCED_PARAMETER(ptm);
    UNREFERENCED_PARAMETER(lParam);
    if (!(FontType & TRUETYPE_FONTTYPE) || plf->lfFaceName[0] == L'@')
        return 1;
    for (i = 0; i < FaceCount; i++)
    {
        if (!wcscmp(Faces[i], plf->lfFaceName))
            return 1;
    }
    if (FaceCount < MAX_FACES)
        wcscpy(Faces[FaceCount++], plf->lfFaceName);
    return 1;
}

/* Rows of one face; returns the number of rows with an injected failure, counts rows that fail afterwards */
/* Text extent and the outlines of a few glyphs with many points (the glyph loader grows for them) */
static VOID
LoadGlyphs(HDC hdc, SIZE *psz)
{
    static const MAT2 Identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    static const WCHAR Chars[] = L"W@&%g";
    GLYPHMETRICS gm;
    static BYTE Buffer[65536];
    INT i;

    GetTextExtentPoint32W(hdc, L"Wg", 2, psz);
    for (i = 0; Chars[i]; i++)
        GetGlyphOutlineW(hdc, Chars[i], GGO_NATIVE, &gm, sizeof(Buffer), Buffer, &Identity);
}

static LONG
TestFace(HDC hdc, PCWSTR Face, LONG *pBad)
{
    HFONT hFont, hOld;
    SIZE sz;
    LONG n, NotFired = 0, Fired = 0;
    INT iRet;

    for (n = 0; n < MAX_ROWS && NotFired < 3; n++)
    {
        /* A size not used before: the glyphs are loaded again */
        hFont = CreateFontW(-(9 + n), RunWidth, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, Face);
        ok(hFont != NULL, "%ls row %ld: CreateFontW failed\n", Face, n);
        if (!hFont)
            break;
        hOld = SelectObject(hdc, hFont);

        ok(ArmFreeTypeAllocFailure(n) == 1, "%ls row %ld: arming failed\n", Face, n);
        LoadGlyphs(hdc, &sz);
        iRet = ArmFreeTypeAllocFailure(-1);
        if (iRet == 2)
        {
            Fired++;
            NotFired = 0;
        }
        else
        {
            NotFired++;
        }

        /* The same font works now (and its glyphs load again) */
        sz.cx = sz.cy = 0;
        LoadGlyphs(hdc, &sz);
        if (!GetTextExtentPoint32W(hdc, L"Wg", 2, &sz) || sz.cx <= 0 || sz.cy <= 0)
        {
            (*pBad)++;
            trace("%ls row %ld: measure after the failure: %ldx%ld\n", Face, n, sz.cx, sz.cy);
        }

        SelectObject(hdc, hOld);
        DeleteObject(hFont);
    }
    return Fired;
}

/* A private copy of a font file is a new FreeType face, whose first glyph loads grow its glyph loader: row n
   fails the n+1-th FreeType allocation of the first glyph loads of a new copy */
static LONG
TestFreshFaces(HDC hdc, PCWSTR File, PCWSTR Family, LONG *pBad)
{
    WCHAR Src[MAX_PATH], Tmp[MAX_PATH], TempDir[MAX_PATH];
    HFONT hFont, hOld;
    SIZE sz;
    LONG n, NotFired = 0, Fired = 0;
    INT iRet;

    GetWindowsDirectoryW(Src, MAX_PATH);
    wcscat(Src, L"\\Fonts\\");
    wcscat(Src, File);
    if (GetFileAttributesW(Src) == INVALID_FILE_ATTRIBUTES)
    {
        trace("%ls not installed\n", File);
        return 0;
    }
    GetTempPathW(MAX_PATH, TempDir);

    for (n = 0; n < MAX_ROWS && NotFired < 3; n++)
    {
        _snwprintf(Tmp, MAX_PATH, L"%ls%lu-%ld-%ls", TempDir, GetCurrentProcessId(), n, File);
        if (!CopyFileW(Src, Tmp, FALSE))
        {
            skip("copy of %ls failed: %lu\n", File, GetLastError());
            break;
        }
        if (AddFontResourceExW(Tmp, FR_PRIVATE, 0) <= 0)
        {
            skip("AddFontResourceExW(%ls) failed\n", Tmp);
            DeleteFileW(Tmp);
            break;
        }
        hFont = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, Family);
        hOld = SelectObject(hdc, hFont);

        ok(ArmFreeTypeAllocFailure(n) == 1, "%ls fresh row %ld: arming failed\n", File, n);
        LoadGlyphs(hdc, &sz);
        iRet = ArmFreeTypeAllocFailure(-1);
        if (iRet == 2)
        {
            Fired++;
            NotFired = 0;
        }
        else
        {
            NotFired++;
        }

        sz.cx = sz.cy = 0;
        LoadGlyphs(hdc, &sz);
        if (!GetTextExtentPoint32W(hdc, L"Wg", 2, &sz) || sz.cx <= 0 || sz.cy <= 0)
        {
            (*pBad)++;
            trace("%ls fresh row %ld: measure after the failure: %ldx%ld\n", File, n, sz.cx, sz.cy);
        }

        SelectObject(hdc, hOld);
        DeleteObject(hFont);
        RemoveFontResourceExW(Tmp, FR_PRIVATE, 0);
        DeleteFileW(Tmp);
    }
    return Fired;
}

START_TEST(FreeTypeAllocFailure)
{
    LOGFONTW lf = { 0 };
    HDC hdc;
    LONG Fired = 0, Bad = 0, f;
    INT i, iRet;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (!hdc)
        return;

    iRet = ArmFreeTypeAllocFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No FreeType allocation failure injection (not a Debug build of win32k): %d\n", iRet);
        DeleteDC(hdc);
        return;
    }

    RunWidth = 3 + (LONG)((GetTickCount() / 16 + GetCurrentProcessId()) % 400);
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, EnumFaceProc, 0, 0);
    ok(FaceCount > 0, "no TrueType faces\n");

    for (i = 0; i < FaceCount; i++)
    {
        f = TestFace(hdc, Faces[i], &Bad);
        trace("%ls: %ld rows with an injected failure\n", Faces[i], f);
        Fired += f;
    }

    /* New faces: the first glyph loads of a face */
    f = TestFreshFaces(hdc, L"arial.ttf", L"Arial", &Bad);
    trace("fresh arial.ttf: %ld rows with an injected failure\n", f);
    Fired += f;
    f = TestFreshFaces(hdc, L"cour.ttf", L"Courier New", &Bad);
    trace("fresh cour.ttf: %ld rows with an injected failure\n", f);
    Fired += f;

    ok(Fired > 0, "no FreeType allocation failure was injected\n");
    ok(Bad == 0, "%ld rows could not measure the text after the failure\n", Bad);
    DeleteDC(hdc);
}

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Test for GetCharWidth... functions
 * COPYRIGHT:   Copyright 2026 Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include "precomp.h"

static void Test_CharWidthA(HDC hDC)
{
    BOOL ret;
    INT anBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(NULL, 'A', 'Z', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(NULL, 'B', 'A', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(hDC, 'A', 'Z', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthA(hDC, 'A', 'B', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

static void Test_CharWidthW(HDC hDC)
{
    BOOL ret;
    INT anBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(NULL, 'A', 'Z', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(NULL, 'B', 'A', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(hDC, 'A', 'Z', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthW(hDC, 'A', 'B', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

static void Test_CharWidthI(HDC hDC)
{
    BOOL ret;
    WORD awBuffer['Z' - 'A' + 1];
    INT anWidths['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(NULL, 0, 0, NULL, NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(hDC, 0, 0, NULL, NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(NULL, 0, 1, awBuffer, anWidths);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_HANDLE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(hDC, 0, 1, awBuffer, NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(hDC, 0, 1, awBuffer, anWidths);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthI(hDC, 0, _countof(awBuffer), awBuffer, anWidths);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

#if 0 // These tests take time in ReactOS
    INT count = 0x2710000 / sizeof(INT);
    PINT pn = malloc((count + 1) * sizeof(INT));
    PWORD pw = malloc((count + 1) * sizeof(WORD));

    if (!pn || !pw)
    {
        skip("allocation failed\n");
    }
    else
    {
        SetLastError(0xBEEFCAFE);
        ret = GetCharWidthI(hDC, 0, count, pw, pn);
        ok_int(ret, TRUE);
        ok_err(0xBEEFCAFE);

        SetLastError(0xBEEFCAFE);
        ret = GetCharWidthI(hDC, 0, count + 1, pw, pn);
        ok_int(ret, FALSE);
        ok_err(0xBEEFCAFE);
    }

    free(pn);
    free(pw);
#endif
}

static void Test_CharWidth32A(HDC hDC)
{
    BOOL ret;
    INT anBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(NULL, 'A', 'Z', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(NULL, 'B', 'A', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(hDC, 'A', 'Z', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32A(hDC, 'A', 'B', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

static void Test_CharWidth32W(HDC hDC)
{
    BOOL ret;
    INT anBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(NULL, 'A', 'Z', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(NULL, 'B', 'A', anBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(hDC, 'A', 'Z', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidth32W(hDC, 'A', 'B', anBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

static void Test_CharWidthFloatA(HDC hDC)
{
    BOOL ret;
    FLOAT aeBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(NULL, 'A', 'Z', aeBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(NULL, 'B', 'A', aeBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER); //

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(hDC, 'A', 'Z', aeBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatA(hDC, 'A', 'B', aeBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

static void Test_CharWidthFloatW(HDC hDC)
{
    BOOL ret;
    FLOAT aeBuffer['Z' - 'A' + 1];

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(NULL, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(NULL, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(NULL, 'A', 'Z', aeBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(NULL, 'B', 'A', aeBuffer);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(hDC, 'A', 'Z', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(hDC, 'B', 'A', NULL);
    ok_int(ret, FALSE);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(hDC, 'A', 'Z', aeBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);

    SetLastError(0xBEEFCAFE);
    ret = GetCharWidthFloatW(hDC, 'A', 'B', aeBuffer);
    ok_int(ret, TRUE);
    ok_err(0xBEEFCAFE);
}

/* Windows reports GetCharWidthFloat in 1/16 of the GetCharWidth32 value (mintty sizes its cells from it) */
static void Test_CharWidthFloatScale(HDC hDC, const char *pszName)
{
    UINT ch;
    INT nWidth;
    FLOAT eWidth;
    BOOL ret, bOK = TRUE;

    for (ch = 'A'; ch <= 'Z'; ++ch)
    {
        nWidth = -1;
        eWidth = -1;
        ret = GetCharWidth32W(hDC, ch, ch, &nWidth);
        ok(ret, "%s: GetCharWidth32W failed\n", pszName);
        ret = GetCharWidthFloatW(hDC, ch, ch, &eWidth);
        ok(ret, "%s: GetCharWidthFloatW failed\n", pszName);
        if (nWidth <= 0 || eWidth != (FLOAT)nWidth / 16.0f)
        {
            ok(0, "%s: U+%04X: width %d, float %f\n", pszName, ch, nWidth, eWidth);
            bOK = FALSE;
            break;
        }
    }
    ok(bOK, "%s: float widths are not 1/16 of the integer ones\n", pszName);
}

static void Test_CharWidthFloatScaleFonts(HDC hDC)
{
    HFONT hFont, hOld;

    hOld = SelectObject(hDC, GetStockObject(SYSTEM_FIXED_FONT));
    Test_CharWidthFloatScale(hDC, "SYSTEM_FIXED_FONT");
    SelectObject(hDC, hOld);

    hFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                        FIXED_PITCH | FF_MODERN, L"Courier New");
    ok(hFont != NULL, "CreateFontW failed\n");
    hOld = SelectObject(hDC, hFont);
    Test_CharWidthFloatScale(hDC, "Courier New -12");
    SelectObject(hDC, hOld);
    DeleteObject(hFont);

    hFont = CreateFontW(-24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                        VARIABLE_PITCH | FF_SWISS, L"Arial");
    ok(hFont != NULL, "CreateFontW failed\n");
    hOld = SelectObject(hDC, hFont);
    Test_CharWidthFloatScale(hDC, "Arial -24");
    SelectObject(hDC, hOld);
    DeleteObject(hFont);
}

/* The DC of an enhanced metafile gives the widths of its reference device */
static void Test_CharWidth32W_EnhMetaFile(HDC hdcRef, const char *what, const WCHAR *face, LONG height)
{
    static const WCHAR chars[] = L"ABCDEFGHIijklmW .,1";
    HENHMETAFILE hemf;
    HGDIOBJ hOld;
    HFONT hFont;
    HDC hDC;
    UINT i;

    hDC = CreateEnhMetaFileW(hdcRef, NULL, NULL, NULL);
    ok(hDC != NULL, "%s: CreateEnhMetaFileW failed\n", what);
    if (!hDC)
        return;

    hFont = CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, face);
    hOld = SelectObject(hDC, hFont);

    for (i = 0; i < ARRAYSIZE(chars) - 1; i++)
    {
        INT width = -1;
        SIZE size = { 0, 0 };
        ABC abc = { 0, 0, 0 };
        BOOL ret;

        ret = GetCharWidth32W(hDC, chars[i], chars[i], &width);
        ok(ret, "%s %ld: GetCharWidth32W failed for %u\n", what, height, chars[i]);
        GetTextExtentPoint32W(hDC, &chars[i], 1, &size);
        ok(width == size.cx, "%s %ld: width of %u is %d, extent %ld\n", what, height, chars[i], width, size.cx);
        ok(GetCharABCWidthsW(hDC, chars[i], chars[i], &abc), "%s %ld: GetCharABCWidthsW failed\n", what, height);
        ok(width == abc.abcA + (INT)abc.abcB + abc.abcC, "%s %ld: width of %u is %d, ABC %d %u %d\n", what, height,
           chars[i], width, abc.abcA, abc.abcB, abc.abcC);
    }

    SelectObject(hDC, hOld);
    DeleteObject(hFont);
    hemf = CloseEnhMetaFile(hDC);
    ok(hemf != NULL, "%s: CloseEnhMetaFile failed\n", what);
    DeleteEnhMetaFile(hemf);
}

static void Test_CharWidth32W_EnhMetaFiles(void)
{
    static const char *names[] = { "no reference", "screen", "CreateDC", "CreateIC", "memory" };
    HDC refs[ARRAYSIZE(names)];
    UINT i;

    refs[0] = NULL;
    refs[1] = GetDC(NULL);
    refs[2] = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    refs[3] = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    refs[4] = CreateCompatibleDC(NULL);

    for (i = 0; i < ARRAYSIZE(refs); i++)
    {
        Test_CharWidth32W_EnhMetaFile(refs[i], names[i], L"Arial", -12);
        Test_CharWidth32W_EnhMetaFile(refs[i], names[i], L"Courier New", -24);
    }

    ReleaseDC(NULL, refs[1]);
    DeleteDC(refs[2]);
    DeleteDC(refs[3]);
    DeleteDC(refs[4]);
}

START_TEST(GetCharWidth)
{
    HDC hDC = CreateCompatibleDC(NULL);
    Test_CharWidthA(hDC);
    Test_CharWidthW(hDC);
    Test_CharWidthI(hDC);
    Test_CharWidth32A(hDC);
    Test_CharWidth32W(hDC);
    Test_CharWidthFloatA(hDC);
    Test_CharWidthFloatW(hDC);
    Test_CharWidthFloatScaleFonts(hDC);
    Test_CharWidth32W_EnhMetaFiles();
    DeleteDC(hDC);
}

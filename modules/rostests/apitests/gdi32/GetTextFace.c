/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for GetTextFace
 * PROGRAMMERS:     Timo Kreuzer
 *                  Katayama Hirofumi MZ
 *                  Doug Lyons
 */

#include "precomp.h"

/* Exported by gdi32.dll but undocumented */
INT
WINAPI
GetTextFaceAliasW(
    IN HDC hdc,
    IN INT c,
    OUT LPWSTR lpAliasName);

void Test_GetTextFace(void)
{
    HDC hDC;
    INT ret;
    INT ret2;
    WCHAR Buffer[20];

    hDC = CreateCompatibleDC(NULL);
    ok(hDC != 0, "CreateCompatibleDC failed, skipping tests.\n");
    if (!hDC) return;

    /* Whether asking for the string size (NULL buffer) ignores the size argument */
    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 0, NULL);
    TEST(ret != 0);
    ok_err(0xE000BEEF);
    ret2 = ret;

    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, -1, NULL);
    TEST(ret != 0);
    ok_int(ret, ret2);
    ok_err(0xE000BEEF);
    ret2 = ret;

    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 10000, NULL);
    TEST(ret != 0);
    ok_int(ret, ret2);
    ok_err(0xE000BEEF);
    ret2 = ret;

    /* Whether the buffer is correctly filled */
    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 20, Buffer);
    TEST(ret != 0);
    TEST(ret <= 20);
    ok_int(Buffer[ret - 1], 0);
    ok_err(0xE000BEEF);

    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 1, Buffer);
    ok_int(ret, 1);
    ok_int(Buffer[ret - 1], 0);
    ok_err(0xE000BEEF);

    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 2, Buffer);
    ok_int(ret, 2);
    ok_int(Buffer[ret - 1], 0);
    ok_err(0xE000BEEF);

    /* Whether invalid buffer sizes are correctly ignored */
    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, 0, Buffer);
    ok_int(ret, 0);
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xE000BEEF);
    ret = GetTextFaceW(hDC, -1, Buffer);
    ok_int(ret, 0);
    ok_err(ERROR_INVALID_PARAMETER);

    DeleteDC(hDC);
}

/* GetTextFaceA for a DC, and for its handle when the DC is gone: there is no name then */
static void Test_GetTextFaceA(void)
{
    char Buffer[64];
    HDC hDC;
    INT ret, i;

    hDC = CreateCompatibleDC(NULL);
    ok(hDC != 0, "CreateCompatibleDC failed, skipping tests.\n");
    if (!hDC) return;

    FillMemory(Buffer, sizeof(Buffer), 0x5A);
    ret = GetTextFaceA(hDC, sizeof(Buffer), Buffer);
    ok(ret > 0 && ret < (INT)sizeof(Buffer) && Buffer[ret] == 0, "GetTextFaceA returned %d\n", ret);
    for (i = ret + 1; i < (INT)sizeof(Buffer); i++)
        ok(Buffer[i] == 0x5A, "Byte %d behind the name is written\n", i);

    /* A buffer that is too short gets the beginning of the name, and that is no error */
    for (i = 1; i <= 3; i++)
    {
        FillMemory(Buffer, sizeof(Buffer), 0x5A);
        SetLastError(0xE000BEEF);
        ret = GetTextFaceA(hDC, i, Buffer);
        ok_int(ret, i - 1);
        ok_int(Buffer[i - 1], 0);
        ok_int(Buffer[i], 0x5A);
        ok_err(0xE000BEEF);
    }

    ok(DeleteDC(hDC), "The DC is not deleted\n");

    FillMemory(Buffer, sizeof(Buffer), 0x5A);
    SetLastError(0xE000BEEF);
    ret = GetTextFaceA(hDC, sizeof(Buffer), Buffer);
    ok_int(ret, 0);
    ok_err(0xE000BEEF);
    for (i = 0; i < (INT)sizeof(Buffer); i++)
        ok(Buffer[i] == 0x5A, "No DC: byte %d is written\n", i);

    SetLastError(0xE000BEEF);
    ret = GetTextFaceA(hDC, 0, NULL);
    ok_int(ret, 0);
    ok_err(0xE000BEEF);

    SetLastError(0xE000BEEF);
    ret = GetTextFaceA(hDC, 0, Buffer);
    ok_int(ret, 0);
    ok_err(ERROR_INVALID_PARAMETER);
}

/* GetTextFaceW without a DC returns 0 and leaves the buffer and the last error alone */
static void Test_GetTextFaceW_NoDC(void)
{
    HDC ahDC[3];
    WCHAR Buffer[64];
    INT ret;
    UINT i, k;

    ahDC[0] = CreateCompatibleDC(NULL);
    ok(ahDC[0] != 0 && DeleteDC(ahDC[0]), "No deleted DC\n");
    ahDC[1] = NULL;
    ahDC[2] = (HDC)GetStockObject(WHITE_BRUSH);

    for (i = 0; i < _countof(ahDC); i++)
    {
        FillMemory(Buffer, sizeof(Buffer), 0x5A);
        SetLastError(0xE000BEEF);
        ret = GetTextFaceW(ahDC[i], _countof(Buffer), Buffer);
        ok(ret == 0, "Handle %u: returned %d\n", i, ret);
        ok(GetLastError() == 0xE000BEEF, "Handle %u: error %lu\n", i, GetLastError());
        for (k = 0; k < _countof(Buffer); k++)
            ok(Buffer[k] == 0x5A5A, "Handle %u: character %u is written\n", i, k);

        SetLastError(0xE000BEEF);
        ret = GetTextFaceW(ahDC[i], 0, NULL);
        ok(ret == 0, "Handle %u: returned %d without a buffer\n", i, ret);
        ok(GetLastError() == 0xE000BEEF, "Handle %u: error %lu without a buffer\n", i, GetLastError());

        SetLastError(0xE000BEEF);
        ret = GetTextFaceW(ahDC[i], 0, Buffer);
        ok(ret == 0, "Handle %u: returned %d for the count 0\n", i, ret);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "Handle %u: error %lu for the count 0\n", i, GetLastError());
    }
}

static INT CallGetTextFace(UINT uFunction, HDC hDC, INT cch, PVOID pvBuffer)
{
    switch (uFunction)
    {
        case 0: return GetTextFaceW(hDC, cch, pvBuffer);
        case 1: return GetTextFaceA(hDC, cch, pvBuffer);
        default: return GetTextFaceAliasW(hDC, cch, pvBuffer);
    }
}

/* All three functions, also for the DC of an old metafile, and with a negative count when there is no buffer */
static void Test_AllFunctions_NoDC(void)
{
    static const char * const Functions[] = { "GetTextFaceW", "GetTextFaceA", "GetTextFaceAliasW" };
    static const char * const Handles[] = { "deleted DC", "NULL", "brush", "old metafile DC" };
    HDC ahDC[_countof(Handles)];
    BYTE Buffer[64 * sizeof(WCHAR)];
    HMETAFILE hMetaFile;
    INT ret;
    UINT i, k, f, cWritten;

    ahDC[3] = CreateMetaFileW(NULL);
    ok(ahDC[3] != NULL, "CreateMetaFileW failed\n");
    ahDC[0] = CreateCompatibleDC(NULL);
    ok(ahDC[0] != NULL && DeleteDC(ahDC[0]), "No deleted DC\n");
    ahDC[1] = NULL;
    ahDC[2] = (HDC)GetStockObject(WHITE_BRUSH);

    for (i = 0; i < _countof(ahDC); i++)
    {
        for (f = 0; f < _countof(Functions); f++)
        {
            FillMemory(Buffer, sizeof(Buffer), 0x5A);
            SetLastError(0xE000BEEF);
            ret = CallGetTextFace(f, ahDC[i], 64, Buffer);
            ok(ret == 0, "%s, %s: returned %d\n", Functions[f], Handles[i], ret);
            ok(GetLastError() == 0xE000BEEF, "%s, %s: error %lu\n", Functions[f], Handles[i], GetLastError());
            for (k = 0, cWritten = 0; k < sizeof(Buffer); k++)
                cWritten += (Buffer[k] != 0x5A);
            ok(cWritten == 0, "%s, %s: %u bytes are written\n", Functions[f], Handles[i], cWritten);

            for (k = 0; k < 2; k++)
            {
                SetLastError(0xE000BEEF);
                ret = CallGetTextFace(f, ahDC[i], k ? -1 : 0, NULL);
                ok(ret == 0, "%s, %s, count %d, no buffer: returned %d\n", Functions[f], Handles[i], k ? -1 : 0, ret);
                ok(GetLastError() == 0xE000BEEF, "%s, %s, count %d, no buffer: error %lu\n",
                   Functions[f], Handles[i], k ? -1 : 0, GetLastError());
            }
        }
    }

    hMetaFile = CloseMetaFile(ahDC[3]);
    ok(hMetaFile != NULL, "CloseMetaFile failed\n");
    DeleteMetaFile(hMetaFile);
}

void Test_GetTextFaceAliasW(void)
{
    HDC hDC;
    INT ret;
    INT ret2;
    UINT i;
    LOGFONTW lf;
    HFONT hFontOld, hFont;
    WCHAR buf1[LF_FACESIZE];
    WCHAR buf2[LF_FACESIZE];

    static struct
    {
        LPCWSTR lpFaceName;
        LPCWSTR lpExpectedFaceName;
        LPCWSTR lpExpectedAlias;
    } FaceTests[] =
    {
        {L"Arial", L"Arial", L"Arial"},
        {L"Tahoma", L"Tahoma", L"Tahoma"},
//        {L"Tahoma Bold", L"MS Sans Serif", L"MS Sans Serif"}, // That's what Windows 2003 and 7/10 returns. But not WHS testbot.
        {L"Helv", L"Helv", L"Helv"},
        {L"Tms Rmn", L"Tms Rmn", L"Tms Rmn"},
        {L"Times", L"Times", L"Times"},
        {L"invalid", L"MS Sans Serif", L"MS Sans Serif"}
    };

    hDC = CreateCompatibleDC(NULL);
    ok(hDC != 0, "CreateCompatibleDC failed, skipping tests.\n");
    if (!hDC) return;

    for (i = 0; i < ARRAYSIZE(FaceTests); ++i)
    {
        ZeroMemory(&lf, sizeof(lf));
        StringCchCopyW(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), FaceTests[i].lpFaceName);

        hFont = CreateFontIndirectW(&lf);
        if (!hFont)
        {
            trace("Failed to create font '%S'!\n", lf.lfFaceName);
            continue;
        }

        hFontOld = SelectObject(hDC, hFont);

        ret = GetTextFaceW(hDC, ARRAYSIZE(buf1), buf1);
        ok(ret != 0, "%S GetTextFaceW failed.\n", FaceTests[i].lpFaceName);
        ok(wcscmp(buf1, FaceTests[i].lpExpectedFaceName) == 0, "'%S' GetTextFaceW failed, got '%S', expected '%S'.\n",
            FaceTests[i].lpFaceName, buf1, FaceTests[i].lpExpectedFaceName);

        ret2 = GetTextFaceAliasW(hDC, ARRAYSIZE(buf2), buf2);
        ok(ret2 != 0, "%S GetTextFaceAliasW failed.\n", FaceTests[i].lpFaceName);
        ok(wcscmp(buf2, FaceTests[i].lpExpectedAlias) == 0, "'%S' GetTextFaceAliasW failed, got '%S', expected '%S'.\n",
            FaceTests[i].lpFaceName, buf2, FaceTests[i].lpExpectedAlias);

        SelectObject(hDC, hFontOld);
        DeleteObject(hFont);
    }

    DeleteDC(hDC);
}

START_TEST(GetTextFace)
{
    Test_GetTextFace();
    Test_GetTextFaceA();
    Test_GetTextFaceW_NoDC();
    Test_AllFunctions_NoDC();
    Test_GetTextFaceAliasW();
}

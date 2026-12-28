/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateFontW with long face names, and what GetObjectW and GetObjectA give back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The font keeps the first 32 characters of the string. When all 32 are used, there is no terminator behind them. The
 * strings that the test gives to CreateFontW are terminated.
 */

#include "precomp.h"

#define GUARD 0x5A

/*                                1234567890123456789012345678901234567890 */
static const WCHAR s_Long[] =   L"Qzx Face Name Of Thirty One ChrXYZ012345";
static const char s_LongA[] =    "Qzx Face Name Of Thirty One ChrXYZ012345";

static void TestLength(UINT Length)
{
    struct { LOGFONTW lf; BYTE Guard[16]; } Wide;
    struct { LOGFONTA lf; BYTE Guard[16]; } Narrow;
    WCHAR Name[_countof(s_Long)];
    UINT i, Kept = min(Length, LF_FACESIZE);
    HFONT hFont;
    int Ret;

    CopyMemory(Name, s_Long, sizeof(Name));
    Name[Length] = UNICODE_NULL;
    hFont = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, Name);
    ok(hFont != NULL, "%u: no font\n", Length);

    FillMemory(&Wide, sizeof(Wide), GUARD);
    Ret = GetObjectW(hFont, sizeof(Wide.lf), &Wide.lf);
    ok(Ret == sizeof(Wide.lf), "%u: GetObjectW returned %d\n", Length, Ret);
    ok(Wide.lf.lfHeight == -20 && Wide.lf.lfWeight == FW_NORMAL, "%u: height %ld, weight %ld\n", Length, Wide.lf.lfHeight,
       Wide.lf.lfWeight);
    ok(!memcmp(Wide.lf.lfFaceName, s_Long, Kept * sizeof(WCHAR)), "%u: GetObjectW: %.32ls\n", Length, Wide.lf.lfFaceName);
    if (Kept < LF_FACESIZE)
        ok(Wide.lf.lfFaceName[Kept] == UNICODE_NULL, "%u: GetObjectW: no terminator\n", Length);

    FillMemory(&Narrow, sizeof(Narrow), GUARD);
    Ret = GetObjectA(hFont, sizeof(Narrow.lf), &Narrow.lf);
    ok(Ret == sizeof(Narrow.lf), "%u: GetObjectA returned %d\n", Length, Ret);
    ok(Narrow.lf.lfHeight == -20 && Narrow.lf.lfWeight == FW_NORMAL, "%u: height %ld, weight %ld\n", Length,
       Narrow.lf.lfHeight, Narrow.lf.lfWeight);
    ok(!memcmp(Narrow.lf.lfFaceName, s_LongA, Kept), "%u: GetObjectA: %.32s\n", Length, Narrow.lf.lfFaceName);
    if (Kept < LF_FACESIZE)
        ok(Narrow.lf.lfFaceName[Kept] == 0, "%u: GetObjectA: no terminator\n", Length);

    for (i = 0; i < sizeof(Wide.Guard); i++)
        ok(Wide.Guard[i] == GUARD && Narrow.Guard[i] == GUARD, "%u: byte %u behind the structure is written\n", Length, i);
    ok(DeleteObject(hFont), "%u: the font is not deleted\n", Length);
}

/* The string ends at the end of a page, and the next page cannot be read */
static void TestPageEnd(UINT Length)
{
    SYSTEM_INFO si;
    WCHAR *Name;
    LOGFONTW lf;
    HFONT hFont;
    BYTE *Pages;
    DWORD Old;

    GetSystemInfo(&si);
    Pages = VirtualAlloc(NULL, 2 * si.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Pages != NULL && VirtualProtect(Pages + si.dwPageSize, si.dwPageSize, PAGE_NOACCESS, &Old), "no pages\n");
    if (!Pages)
        return;
    Name = (WCHAR *)(Pages + si.dwPageSize) - (Length + 1);
    CopyMemory(Name, s_Long, Length * sizeof(WCHAR));
    Name[Length] = UNICODE_NULL;
    hFont = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, Name);
    ok(hFont != NULL, "%u at the end of a page: no font\n", Length);
    ZeroMemory(&lf, sizeof(lf));
    ok(GetObjectW(hFont, sizeof(lf), &lf) == sizeof(lf) &&
       !memcmp(lf.lfFaceName, s_Long, min(Length, LF_FACESIZE) * sizeof(WCHAR)),
       "%u at the end of a page: %.32ls\n", Length, lf.lfFaceName);
    DeleteObject(hFont);
    VirtualFree(Pages, 0, MEM_RELEASE);
}

START_TEST(CreateFontLongName)
{
    static const UINT Lengths[] = { 1, 30, 31, 32, 33, 40 };
    UINT i;

    for (i = 0; i < _countof(Lengths); i++)
    {
        TestLength(Lengths[i]);
        TestPageEnd(Lengths[i]);
    }
}

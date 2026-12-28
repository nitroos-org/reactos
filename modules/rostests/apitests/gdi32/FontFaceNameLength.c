/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fonts asked for with a face name of 31 characters, the longest one with its terminator in lfFaceName
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Such a name selects the font of that name while it is loaded, and the font of any unknown name otherwise.
 */

#include "precomp.h"

#define TEXT_WIDTH  200
#define TEXT_HEIGHT 40

typedef struct
{
    BOOL Valid;
    WCHAR Face[LF_FACESIZE];
    TEXTMETRICW tm;
    DWORD Bits[TEXT_WIDTH * TEXT_HEIGHT];
} FONT_RESULT;

/*                                 1234567890123456789012345678901 */
static const WCHAR s_Name31[] = L"Qzx Face Name Of Thirty One Chr";

C_ASSERT(_countof(s_Name31) == 31 + 1);

static FONT_RESULT s_Courier, s_None, s_NoneLoaded, s_Result;

/* The family is not the one of Courier New: a font made of that is used only if its name is asked for */
static HFONT CreateNamed(const WCHAR *Name)
{
    LOGFONTW lf;
    UINT i;

    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -20;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
    for (i = 0; i < LF_FACESIZE && Name[i]; i++)
        lf.lfFaceName[i] = Name[i];
    return CreateFontIndirectW(&lf);
}

/* The name, the metrics and the pixels of the font that a name gives. One character of the text is in few fonts. */
static void GetResult(const char *What, const WCHAR *Name, FONT_RESULT *Result)
{
    static const WCHAR Text[] = { 'A', 'b', 'g', '1', 0x4E2D, 'W' };
    BITMAPINFO bmi;
    HGDIOBJ hOldBmp, hOldFont;
    HBITMAP hbm;
    HFONT hFont;
    HDC hdc;
    PVOID pvBits;
    UINT i, cDrawn = 0;

    ZeroMemory(Result, sizeof(*Result));
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = TEXT_WIDTH;
    bmi.bmiHeader.biHeight = -TEXT_HEIGHT;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    hFont = CreateNamed(Name);
    ok(hFont != NULL, "%s: no font\n", What);
    if (hdc && hbm && hFont)
    {
        hOldBmp = SelectObject(hdc, hbm);
        hOldFont = SelectObject(hdc, hFont);
        ok(hOldFont != NULL, "%s: the font is not selected\n", What);
        PatBlt(hdc, 0, 0, TEXT_WIDTH, TEXT_HEIGHT, WHITENESS);

        Result->Valid = TRUE;
        if (!GetTextFaceW(hdc, _countof(Result->Face), Result->Face) || !Result->Face[0])
        {
            ok(FALSE, "%s: no face name\n", What);
            Result->Valid = FALSE;
        }
        if (!GetTextMetricsW(hdc, &Result->tm))
        {
            ok(FALSE, "%s: no metrics\n", What);
            Result->Valid = FALSE;
        }
        if (!TextOutW(hdc, 2, 2, Text, _countof(Text)))
        {
            ok(FALSE, "%s: no text\n", What);
            Result->Valid = FALSE;
        }
        GdiFlush();
        CopyMemory(Result->Bits, pvBits, sizeof(Result->Bits));
        for (i = 0; i < _countof(Result->Bits); i++)
            cDrawn += (Result->Bits[i] & 0xFFFFFF) != 0xFFFFFF;
        ok(cDrawn > 50, "%s: %u pixels drawn\n", What, cDrawn);

        SelectObject(hdc, hOldFont);
        SelectObject(hdc, hOldBmp);
    }
    if (hFont)
        ok(DeleteObject(hFont), "%s: the font is not deleted\n", What);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

static void TestSame(const char *What, const WCHAR *Name, const WCHAR *Face, const FONT_RESULT *Expected)
{
    GetResult(What, Name, &s_Result);
    if (!s_Result.Valid || !Expected->Valid)
    {
        skip("%s: nothing to compare\n", What);
        return;
    }
    ok(!lstrcmpW(s_Result.Face, Face), "%s: the font is %ls, not %ls\n", What, s_Result.Face, Face);
    ok(s_Result.tm.tmHeight == Expected->tm.tmHeight && s_Result.tm.tmAscent == Expected->tm.tmAscent &&
       s_Result.tm.tmAveCharWidth == Expected->tm.tmAveCharWidth &&
       s_Result.tm.tmMaxCharWidth == Expected->tm.tmMaxCharWidth,
       "%s: height %ld, ascent %ld, widths %ld and %ld, not %ld, %ld, %ld and %ld\n", What,
       s_Result.tm.tmHeight, s_Result.tm.tmAscent, s_Result.tm.tmAveCharWidth, s_Result.tm.tmMaxCharWidth,
       Expected->tm.tmHeight, Expected->tm.tmAscent, Expected->tm.tmAveCharWidth, Expected->tm.tmMaxCharWidth);
    ok(!memcmp(s_Result.Bits, Expected->Bits, sizeof(s_Result.Bits)), "%s: other pixels\n", What);
}

static void PutBe16(BYTE *pb, UINT Value)
{
    pb[0] = HIBYTE(Value);
    pb[1] = LOBYTE(Value);
}

static void PutBe32(BYTE *pb, DWORD Value)
{
    PutBe16(pb, HIWORD(Value));
    PutBe16(pb + 2, LOWORD(Value));
}

/* A copy of Courier New with the given family name is loaded for this process: the name table is a new one behind the file */
static HANDLE LoadNamed(const WCHAR *Name)
{
    static const WORD NameIds[] = { 1, 2, 4 }; /* family, style, full name */
    static const WCHAR Regular[] = L"Regular";
    const UINT cbHeader = 6 + 12 * _countof(NameIds);
    HDC hdc = CreateCompatibleDC(NULL);
    HFONT hFont = CreateNamed(L"Courier New");
    HGDIOBJ hOld = SelectObject(hdc, hFont);
    DWORD cbFile = GetFontData(hdc, 0, 0, NULL, 0), cbStart, cbName, cFonts = 0;
    const WCHAR *Value;
    HANDLE hMem = NULL;
    BYTE *pb = NULL, *Table, *Record;
    UINT i, j, cch, cbText = 0;

    if (cbFile != GDI_ERROR && cbFile > 12)
        pb = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbFile + 1024);
    if (pb && GetFontData(hdc, 0, 0, pb, cbFile) == cbFile)
    {
        cbStart = (cbFile + 3) & ~3;
        Table = pb + cbStart;
        PutBe16(Table + 2, _countof(NameIds));
        PutBe16(Table + 4, cbHeader);
        for (i = 0; i < _countof(NameIds); i++)
        {
            Value = NameIds[i] == 2 ? Regular : Name;
            cch = lstrlenW(Value);
            Record = Table + 6 + 12 * i;
            PutBe16(Record, 3);
            PutBe16(Record + 2, 1);
            PutBe16(Record + 4, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
            PutBe16(Record + 6, NameIds[i]);
            PutBe16(Record + 8, cch * sizeof(WCHAR));
            PutBe16(Record + 10, cbText);
            for (j = 0; j < cch; j++)
                PutBe16(Table + cbHeader + cbText + 2 * j, Value[j]);
            cbText += cch * sizeof(WCHAR);
        }
        cbName = cbHeader + cbText;
        for (i = 0; i < (UINT)MAKEWORD(pb[5], pb[4]) && 12 + 16 * (i + 1) <= cbFile; i++)
        {
            Record = pb + 12 + 16 * i;
            if (!memcmp(Record, "name", 4))
            {
                PutBe32(Record + 8, cbStart);
                PutBe32(Record + 12, cbName);
                hMem = AddFontMemResourceEx(pb, (cbStart + cbName + 3) & ~3, NULL, &cFonts);
                break;
            }
        }
    }
    if (pb)
        HeapFree(GetProcessHeap(), 0, pb);
    SelectObject(hdc, hOld);
    DeleteObject(hFont);
    DeleteDC(hdc);
    return hMem;
}

START_TEST(FontFaceNameLength)
{
    HANDLE hMem;
    UINT i;

    GetResult("Courier New", L"Courier New", &s_Courier);
    GetResult("no such font", L"Kwv", &s_None);

    /* No font has the name. It is asked for twice: the second answer can be a remembered one. */
    for (i = 0; i < 2; i++)
        TestSame("31, not installed", s_Name31, s_None.Face, &s_None);

    hMem = LoadNamed(s_Name31);
    if (!hMem)
    {
        skip("the font with the long name is not loaded\n");
        return;
    }
    GetResult("no such font, with the long name installed", L"Kwv", &s_NoneLoaded);
    ok(lstrcmpW(s_NoneLoaded.Face, s_Name31), "the font with the long name is used for any name\n");
    for (i = 0; i < 2; i++)
        TestSame("31, installed", s_Name31, s_Name31, &s_Courier);
    ok(RemoveFontMemResourceEx(hMem), "the font is not removed\n");
    TestSame("31, removed", s_Name31, s_None.Face, &s_None);
}

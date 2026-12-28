/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The face name in the font record of an old metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* A LOGFONT with 16 bits for each number: the name is behind 18 bytes */
#define NAME_OFFSET 18

/*                               1234567890123456789012345678901 */
static const WCHAR s_Name[] =  L"Qzx Face Name Of Thirty One Chr";
static const char s_NameA[] =   "Qzx Face Name Of Thirty One Chr";

static void TestLength(UINT Length)
{
    HDC hdc = CreateMetaFileW(NULL);
    METARECORD *Record;
    BYTE Bits[1024];
    LOGFONTW lf;
    HMETAFILE hmf;
    HFONT hFont;
    const char *Name;
    UINT cb, Offset, cFonts = 0;

    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -20;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    CopyMemory(lf.lfFaceName, s_Name, Length * sizeof(WCHAR));
    hFont = CreateFontIndirectW(&lf);
    ok(hdc && hFont, "%u: no metafile or no font\n", Length);
    ok(SelectObject(hdc, hFont) != NULL, "%u: the font is not selected\n", Length);
    hmf = CloseMetaFile(hdc);
    cb = GetMetaFileBitsEx(hmf, sizeof(Bits), Bits);
    ok(cb > sizeof(METAHEADER), "%u: %u bytes\n", Length, cb);
    for (Offset = sizeof(METAHEADER); Offset + 6 <= cb; Offset += Record->rdSize * sizeof(WORD))
    {
        Record = (METARECORD *)(Bits + Offset);
        if (Record->rdSize < 3 || Record->rdSize > (cb - Offset) / sizeof(WORD))
            break;
        if (Record->rdFunction != META_CREATEFONTINDIRECT)
            continue;
        cFonts++;
        ok(Record->rdSize * sizeof(WORD) == 6 + NAME_OFFSET + LF_FACESIZE, "%u: a record of %lu words\n", Length,
           Record->rdSize);
        if (Record->rdSize * sizeof(WORD) != 6 + NAME_OFFSET + LF_FACESIZE)
            continue;
        Name = (const char *)Record->rdParm + NAME_OFFSET;
        ok(!memcmp(Name, s_NameA, Length) && !Name[Length], "%u: the name is %.32s\n", Length, Name);
    }
    ok(cFonts == 1, "%u: %u fonts\n", Length, cFonts);
    ok(DeleteMetaFile(hmf), "%u: the metafile is not deleted\n", Length);
    ok(DeleteObject(hFont), "%u: the font is not deleted\n", Length);
}

START_TEST(MetafileFontName)
{
    static const UINT Lengths[] = { 0, 1, 30, 31 };
    UINT i;

    for (i = 0; i < _countof(Lengths); i++)
        TestLength(Lengths[i]);
}

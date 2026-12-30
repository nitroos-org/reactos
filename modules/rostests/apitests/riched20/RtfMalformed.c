/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for reading RTF text with over-long and incomplete parts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static void TestPicture(HWND Window, const char *Name, const SMALLDIB *Dib, ULONG Size, LONG Expected)
{
    LONG Count;

    StreamPicture(Window, Dib, Size);
    Count = CountObjects(Window);
    ok(Count == Expected, "%s: %ld objects, expected %ld\n", Name, Count, Expected);
    if (!Expected)
        CheckText(Window, "after", Name, Size);
}

static void TestPictures(HWND Window)
{
    const ULONG Whole = FIELD_OFFSET(SMALLDIB, Bits[4]);
    SMALLDIB Dib;

    InitDib(&Dib);
    TestPicture(Window, "Whole picture", &Dib, Whole, 1);
    TestPicture(Window, "One byte", &Dib, 1, 0);
    TestPicture(Window, "Half a header", &Dib, 20, 0);
    TestPicture(Window, "No bits", &Dib, sizeof(Dib.Header), 0);
    TestPicture(Window, "One byte missing", &Dib, Whole - 1, 0);
    Dib.Header.biHeight = -2;
    TestPicture(Window, "Top-down picture", &Dib, Whole, 1);
    Dib.Header.biHeight = MINLONG;
    TestPicture(Window, "Lowest height", &Dib, Whole, 0);
    Dib.Header.biHeight = 0x40000000;
    TestPicture(Window, "Large height", &Dib, Whole, 0);
    InitDib(&Dib);
    Dib.Header.biWidth = MAXLONG;
    TestPicture(Window, "Large width", &Dib, Whole, 0);
    InitDib(&Dib);
    Dib.Header.biClrUsed = 0x40000000;
    TestPicture(Window, "Large colour table", &Dib, Whole, 0);
    InitDib(&Dib);
    Dib.Header.biBitCount = 8;
    TestPicture(Window, "No colour table", &Dib, Whole, 0);
    InitDib(&Dib);
    Dib.Header.biSize = 0xfffffff0;
    TestPicture(Window, "Large header", &Dib, Whole, 0);
    InitDib(&Dib);
    Dib.Header.biBitCount = 8;
    Dib.Header.biClrUsed = 1;
    Dib.Header.biCompression = BI_RLE8;
    Dib.Header.biSizeImage = 1000;
    TestPicture(Window, "Short compressed bits", &Dib, Whole, 0);
}

static void TestOpenGroups(HWND Window, ULONG Count)
{
    RTFTEXT Text = { 0 };
    DWORD Error;

    Append(&Text, "{\\rtf1\\ansi text");
    AppendRepeated(&Text, '{', Count);
    Error = StreamIn(Window, &Text);
    ok(Error != 0, "%lu open groups: no error\n", Count);
    TestControlWord(Window, 3);
}

/* Nothing behind the end of the outermost group belongs to the text, also if a table closed that group */
static void TestOutermostGroup(HWND Window)
{
    static const struct
    {
        const char *Name, *Start, *Expected;
    } Tests[] =
    {
        { "Text", "{\\rtf1\\ansi{\\fonttbl{\\f0 A;}}abc}", "abc" },
        { "Font table", "{\\rtf1\\ansi\\fonttbl\\f0 A;}", "" },
        { "Font table with groups", "{\\rtf1\\ansi\\fonttbl{\\f0 A;}}", "" },
        { "Style sheet", "{\\rtf1\\ansi\\stylesheet{\\s0 A;}}", "" },
        { "Style sheet with an optional part", "{\\rtf1\\ansi\\stylesheet\\s0\\*\\x A}", "" },
        { "Colour table", "{\\rtf1\\ansi\\colortbl;\\red1\\green2\\blue3;}", "" },
    };
    static const char * const Rest[] = { "xyz", "}}}}xyz", "}}}}{{{{xyz}}}}", "\\par{\\b x}y}{z" };
    RTFTEXT Text = { 0 };
    ULONG i, j;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        for (j = 0; j < ARRAYSIZE(Rest); j++)
        {
            Append(&Text, Tests[i].Start);
            Append(&Text, Rest[j]);
            ok(StreamIn(Window, &Text) == 0, "%s, %lu: the stream has an error\n", Tests[i].Name, j);
            CheckText(Window, Tests[i].Expected, Tests[i].Name, j);
        }
    }
}

START_TEST(RtfMalformed)
{
    static const ULONG Counts[] = { 1021, 1022, 1023, 1024, 1025, 2048, 100000 };
    static const ULONG Depths[] = { 31, 32, 33, 64, 65, 100, 1000 };
    HWND Window;
    ULONG i;

    OleInitialize(NULL);
    Window = CreateControl();
    if (!Window)
        return;
    for (i = 0; i < ARRAYSIZE(Counts); i++)
    {
        TestControlWord(Window, Counts[i]);
        TestParameter(Window, Counts[i], FALSE);
        TestParameter(Window, Counts[i], TRUE);
        TestFontName(Window, Counts[i]);
        TestStyleName(Window, Counts[i]);
    }
    for (i = 0; i < ARRAYSIZE(Depths); i++)
    {
        TestGroups(Window, Depths[i]);
        TestOpenGroups(Window, Depths[i]);
    }
    TestPictures(Window);
    TestOutermostGroup(Window);
    DestroyWindow(Window);
    OleUninitialize();
}

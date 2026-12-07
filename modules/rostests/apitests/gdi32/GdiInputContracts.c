/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test GDI input checks (sizes, font buffers, batch records, Eng entry points)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/ntndk.h>
#include <prntfont.h>
#include <ntgdi.h>

INT APIENTRY NtGdiAddFontResourceW(PCWCH, ULONG, ULONG, FLONG, DWORD, const DESIGNVECTOR *);
BOOL APIENTRY NtGdiRemoveFontResourceW(PCWCH, ULONG, ULONG, ULONG, DWORD, const DESIGNVECTOR *);
BOOL APIENTRY NtGdiGetRealizationInfo(HDC, PREALIZATION_INFO, HFONT);

static void test_sizes(HDC dc)
{
    POINT point = { 1, 1 };
    BYTE type = 0;
    TRIVERTEX vertex = { 0 };
    GRADIENT_RECT mesh = { 0, 0 };
    PATRECT rectangle = { { 0, 0, 1, 1 }, NULL };
    BYTE data = 0;

    ok(!NtGdiTransformPoints(dc, &point, &point, 0x40000000, GdiDpToLp),
       "TransformPoints accepted a count whose byte size overflows\n");
    ok(NtGdiGetPath(dc, &point, &type, 0x40000000) == -1,
       "GetPath accepted a count whose byte size overflows\n");
    ok(!NtGdiCreateServerMetaFile(GDITAG_TYPE_MFP, 0xffffffff, &data, 0, 0, 0),
       "CreateServerMetaFile accepted a wrapped object size\n");
    ok(!NtGdiGradientFill(dc, &vertex, 0x10000000, &mesh, 1, GRADIENT_FILL_RECT_H),
       "GradientFill accepted a wrapped vertex size\n");
    ok(!NtGdiPolyPatBlt(dc, PATCOPY, (PPOLYPATBLT)&rectangle, 0x40000000, 0),
       "PolyPatBlt accepted a wrapped rectangle size\n");
    ok(NtGdiTransformPoints(dc, &point, &point, 1, GdiDpToLp),
       "TransformPoints rejected a valid point\n");
}

static void test_fonts(HDC dc)
{
    GLYPHMETRICS metrics = { 0 };
    const MAT2 matrix = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    const WCHAR names[] = { L'Z', 0, L'X' };
    BYTE data[4];
    DWORD size;

    ok(NtGdiGetGlyphOutline(dc, L'A', GGO_METRICS, &metrics, 0, NULL,
                            (const MAT2 *)(ULONG_PTR)1, FALSE) == GDI_ERROR,
       "GetGlyphOutline accepted an unreadable matrix\n");
    ok(NtGdiGetGlyphOutline(dc, L'A', GGO_METRICS, &metrics, 0, NULL,
                            &matrix, FALSE) != GDI_ERROR,
       "GetGlyphOutline rejected a valid matrix\n");
    size = NtGdiGetFontData(dc, 0, 0, NULL, 0);
    if (size != GDI_ERROR && size >= sizeof(data))
    {
        ok(NtGdiGetFontData(dc, 0, 0, (PVOID)(ULONG_PTR)1, sizeof(data)) == GDI_ERROR,
           "GetFontData accepted an unwritable output buffer\n");
        ok(NtGdiGetFontData(dc, 0, 0, data, sizeof(data)) == sizeof(data),
           "GetFontData rejected a valid output buffer\n");
    }
    else
        skip("Selected font has no accessible table\n");

    ok(!NtGdiAddFontResourceW(names, 3, 2, 0, 0, NULL),
       "AddFontResource accepted a nonterminated name list\n");
    ok(!NtGdiRemoveFontResourceW(names, 3, 2, 0, 0, NULL),
       "RemoveFontResource accepted a nonterminated name list\n");
}

/* Counts the pixels of a 32 bit DIB section that are not the given color */
static UINT count_other(const UINT *bits, UINT count, UINT color)
{
    UINT i, n = 0;

    for (i = 0; i < count; i++)
        if ((bits[i] & 0xffffff) != color)
            n++;
    return n;
}

static void test_textout_norect(void)
{
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), 120, -40, 1, 32, BI_RGB } };
    const WCHAR text[] = L"WWWWWWWW";
    const RECT tiny = { 0, 0, 1, 1 };
    HDC dc = CreateCompatibleDC(NULL);
    UINT *bits = NULL;
    HBITMAP bitmap, old_bitmap;
    HFONT font, old_font;
    UINT plain, clipped;

    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!dc || !bitmap || !bits)
    {
        skip("Could not prepare a DIB section\n");
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return;
    }
    old_bitmap = SelectObject(dc, bitmap);
    font = CreateFontW(20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
    old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));

    PatBlt(dc, 0, 0, 120, 40, WHITENESS);
    GdiFlush();
    NtGdiExtTextOutW(dc, 2, 2, 0, NULL, text, 8, NULL, 0);
    GdiFlush();
    plain = count_other(bits, 120 * 40, 0xffffff);
    ok(plain > 50, "Text without a rectangle drew %u pixels\n", plain);

    /* The rectangle of the call before is on the same place of the kernel stack, so the two calls follow each other with
       nothing in between: with no rectangle there is none to clip to (the one pixel of the first call may be drawn) */
    PatBlt(dc, 0, 0, 120, 40, WHITENESS);
    GdiFlush();
    NtGdiExtTextOutW(dc, 2, 2, ETO_CLIPPED, &tiny, text, 8, NULL, 0);
    NtGdiExtTextOutW(dc, 2, 2, ETO_CLIPPED, NULL, text, 8, NULL, 0);
    clipped = count_other(bits, 120 * 40, 0xffffff);
    ok(clipped >= plain && clipped <= plain + 1,
       "Clipped text without a rectangle drew %u pixels, not %u\n", clipped, plain);

    SelectObject(dc, old_font);
    DeleteObject(font);
    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

static void test_realization_cache(HDC dc)
{
    PGDI_SHARED_HANDLE_TABLE table = NtCurrentTeb()->ProcessEnvironmentBlock->GdiSharedHandleTable;
    REALIZATION_INFO info;
    CFONT saved[GDI_CFONT_MAX];
    HFONT font = GetCurrentObject(dc, OBJ_FONT);
    BOOL wow64 = FALSE;
    BOOL (WINAPI *pIsWow64Process)(HANDLE, PBOOL) =
        (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process");

    if (pIsWow64Process)
        pIsWow64Process(GetCurrentProcess(), &wow64);
    if (!table || wow64)
    {
        skip("The shared font cache is not mapped in this layout\n");
        return;
    }

    memcpy(saved, table->cfPublic, sizeof(saved));
    ok(NtGdiGetRealizationInfo(dc, &info, NULL), "GetRealizationInfo failed\n");
    ok(!memcmp(saved, table->cfPublic, sizeof(saved)),
       "GetRealizationInfo without a font handle changed the shared font cache\n");
    ok(NtGdiGetRealizationInfo(dc, &info, (HFONT)(ULONG_PTR)0x00123456),
       "GetRealizationInfo with a bogus handle failed\n");
    ok(!memcmp(saved, table->cfPublic, sizeof(saved)),
       "GetRealizationInfo with a bogus handle changed the shared font cache\n");
    ok(NtGdiGetRealizationInfo(dc, &info, font), "GetRealizationInfo with the font failed\n");
    ok(!memcmp(saved, table->cfPublic, sizeof(saved)),
       "GetRealizationInfo with a font that is in no cache entry changed the shared font cache\n");
}

static void test_rle_absolute_run(void)
{
    struct
    {
        BITMAPINFOHEADER header;
        RGBQUAD colors[256];
    } info = { { sizeof(BITMAPINFOHEADER), 300, 1, 1, 8, BI_RLE8 } };
    BITMAPINFO dest = { { sizeof(BITMAPINFOHEADER), 300, -1, 1, 32, BI_RGB } };
    BYTE rle[266];
    HDC dc = CreateCompatibleDC(NULL);
    UINT *bits = NULL;
    HBITMAP bitmap, old_bitmap;
    UINT x, red = 0, white = 0;
    INT lines;

    bitmap = CreateDIBSection(dc, &dest, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!dc || !bitmap || !bits)
    {
        skip("Could not prepare a DIB section\n");
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return;
    }
    old_bitmap = SelectObject(dc, bitmap);

    /* An absolute run of 255 pixels (255 bytes of index 1, one padding byte), a jump of 20 pixels (they stay as they
       were), a run of 25 pixels, end of bitmap */
    memset(rle, 0, sizeof(rle));
    rle[0] = 0;
    rle[1] = 255;
    memset(&rle[2], 1, 255);
    rle[258] = 0;
    rle[259] = 2;
    rle[260] = 20;
    rle[261] = 0;
    rle[262] = 25;
    rle[263] = 1;
    rle[264] = 0;
    rle[265] = 1;
    info.header.biSizeImage = sizeof(rle);
    info.header.biClrUsed = 256;
    info.colors[1].rgbRed = 255;

    memset(bits, 0xff, 300 * sizeof(*bits));
    lines = SetDIBitsToDevice(dc, 0, 0, 300, 1, 0, 0, 0, 1, rle, (BITMAPINFO *)&info, DIB_RGB_COLORS);
    GdiFlush();
    ok(lines == 1, "SetDIBitsToDevice returned %d\n", lines);
    for (x = 0; x < 300; x++)
    {
        if ((bits[x] & 0xffffff) == 0xff0000)
            red++;
        else if ((bits[x] & 0xffffff) == 0xffffff)
            white++;
    }
    ok(red == 280, "RLE8 with a run of 255 pixels painted %u pixels, not 280\n", red);
    ok(white == 20, "RLE8 jump after a run of 255 pixels left %u pixels untouched, not 20\n", white);

    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

static void test_batch(HDC dc)
{
    PTEB teb = NtCurrentTeb();
    PGDIBATCHHDR header;
    PGDIBSPPATBLT rectangles;

    GdiFlush();
    header = (PGDIBATCHHDR)teb->GdiTebBatch.Buffer;
    header->Cmd = GdiBCPatBlt;
    header->Size = 0;
    teb->GdiBatchCount = 1;
    teb->GdiTebBatch.Offset = sizeof(*header);
    teb->GdiTebBatch.HDC = dc;
    NtGdiFlush();
    ok(!teb->GdiBatchCount && !teb->GdiTebBatch.Offset,
       "Malformed batch was not cleared\n");

    header->Size = 0x7fff;
    teb->GdiBatchCount = 1;
    teb->GdiTebBatch.Offset = sizeof(*header);
    teb->GdiTebBatch.HDC = dc;
    NtGdiFlush();
    ok(!teb->GdiBatchCount && !teb->GdiTebBatch.Offset,
       "Oversized batch record was not cleared\n");

    teb->GdiBatchCount = 0xffffffff;
    teb->GdiTebBatch.Offset = sizeof(*header);
    teb->GdiTebBatch.HDC = dc;
    NtGdiFlush();
    ok(teb->GdiBatchCount == 0xffffffff,
       "Invalid count changed unexpectedly\n");
    teb->GdiBatchCount = 0;
    teb->GdiTebBatch.Offset = 0;
    teb->GdiTebBatch.HDC = 0;

    rectangles = (PGDIBSPPATBLT)teb->GdiTebBatch.Buffer;
    rectangles->gbHdr.Cmd = GdiBCPolyPatBlt;
    rectangles->gbHdr.Size = sizeof(*rectangles);
    rectangles->Count = 1000;
    teb->GdiBatchCount = 1;
    teb->GdiTebBatch.Offset = sizeof(*rectangles);
    teb->GdiTebBatch.HDC = dc;
    NtGdiFlush();
    ok(!teb->GdiBatchCount && !teb->GdiTebBatch.Offset,
       "Out-of-range rectangle count was not cleared\n");

    {
        PGDIBSTEXTOUT text = (PGDIBSTEXTOUT)teb->GdiTebBatch.Buffer;
        text->gbHdr.Cmd = GdiBCTextOut;
        text->gbHdr.Size = sizeof(*text);
        text->cbCount = 1000;
        text->Size = 0;
        teb->GdiBatchCount = 1;
        teb->GdiTebBatch.Offset = sizeof(*text);
        teb->GdiTebBatch.HDC = dc;
        NtGdiFlush();
        ok(!teb->GdiBatchCount && !teb->GdiTebBatch.Offset,
           "Out-of-range text count was not cleared\n");
    }
}

static void test_eng(void)
{
    HPALETTE palette = GetStockObject(DEFAULT_PALETTE);
    ULONG color = RGB(255, 0, 0);
    HPALETTE owned;

    ok(!NtGdiEngLockSurface(NULL), "EngLockSurface returned an object pointer\n");
    ok(!NtGdiEngBitBlt(NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0),
       "EngBitBlt accepted unsupported object pointers\n");
    ok(!NtGdiEngStretchBlt(NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0),
       "EngStretchBlt accepted unsupported object pointers\n");
    ok(!NtGdiEngAlphaBlend(NULL, NULL, NULL, NULL, NULL, NULL, NULL),
       "EngAlphaBlend accepted unsupported object pointers\n");
    ok(!NtGdiEngDeletePalette(palette), "EngDeletePalette accepted a stock palette\n");
    ok(GetStockObject(DEFAULT_PALETTE) == palette, "Stock palette changed\n");
    owned = NtGdiEngCreatePalette(PAL_INDEXED, 1, &color, 0, 0, 0);
    if (owned)
        ok(NtGdiEngDeletePalette(owned), "Owned palette could not be deleted\n");
    else
        skip("EngCreatePalette is unavailable\n");
}

static void test_process_lifetime(void)
{
    CHAR executable[MAX_PATH], command[MAX_PATH + 64];
    STARTUPINFOA startup = { sizeof(startup) };
    PROCESS_INFORMATION process;
    DWORD exit_code = 0;
    HDC dc;
    HRGN region;
    HBRUSH brush;
    RECT bounds;

    if (!GetModuleFileNameA(NULL, executable, sizeof(executable)))
    {
        skip("Cannot find the test executable\n");
        return;
    }

    wsprintfA(command, "\"%s\" GdiInputContracts process-child", executable);
    if (!CreateProcessA(executable, command, NULL, NULL, FALSE, 0,
                        NULL, NULL, &startup, &process))
    {
        skip("Cannot start the GDI owner process: %lu\n", GetLastError());
        return;
    }

    ok(WaitForSingleObject(process.hProcess, 30000) == WAIT_OBJECT_0,
       "GDI owner process did not exit\n");
    ok(GetExitCodeProcess(process.hProcess, &exit_code) && exit_code == 0,
       "GDI owner process exited with %lu\n", exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    dc = CreateCompatibleDC(NULL);
    region = CreateRectRgn(0, 0, 8, 8);
    brush = CreateSolidBrush(RGB(10, 20, 30));
    ok(dc && region && brush, "GDI creation failed after owner exit\n");
    if (dc && region && brush)
    {
        ok(FillRgn(dc, region, brush), "GDI drawing failed after owner exit\n");
        ok(GetRgnBox(region, &bounds) == SIMPLEREGION,
           "GDI region failed after owner exit\n");
    }
    if (brush) DeleteObject(brush);
    if (region) DeleteObject(region);
    if (dc) DeleteDC(dc);
}

START_TEST(GdiInputContracts)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    unsigned int index;

    if (argc > 2 && !strcmp(argv[2], "process-child"))
    {
        for (index = 0; index < 64; index++)
        {
            CreateCompatibleDC(NULL);
            CreateRectRgn(0, 0, 8, 8);
            CreateSolidBrush(RGB(10, 20, 30));
        }
        return;
    }

    HDC dc = CreateCompatibleDC(NULL);
    HFONT font = CreateFontW(16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             0, 0, 0, 0, L"Tahoma");
    HGDIOBJ old_font;

    if (!dc || !font)
    {
        skip("Could not prepare a font and DC\n");
        if (font) DeleteObject(font);
        if (dc) DeleteDC(dc);
        return;
    }
    old_font = SelectObject(dc, font);
    test_sizes(dc);
    test_fonts(dc);
    test_textout_norect();
    test_realization_cache(dc);
    test_rle_absolute_run();
    test_batch(dc);
    test_eng();
    test_process_lifetime();
    SelectObject(dc, old_font);
    DeleteObject(font);
    DeleteDC(dc);
}

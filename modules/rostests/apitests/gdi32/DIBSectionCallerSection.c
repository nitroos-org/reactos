/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CreateDIBSection with a section handle of the calling process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIB_CX 16
#define DIB_CY 16
#define DIB_BYTES (DIB_CX * DIB_CY * 4)
#define SECTION_BYTES 0x40000
#define CREATING_HANDLE ((DWORD)-1) /* use the handle CreateFileMapping returned */

static void
FillInfo(BITMAPINFO *bmi)
{
    ZeroMemory(bmi, sizeof(*bmi));
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = DIB_CX;
    bmi->bmiHeader.biHeight = -DIB_CY; /* top-down: row 0 is at the start of the bits */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 32;
    bmi->bmiHeader.biCompression = BI_RGB;
}

/* Draws into the DIB section through a DC and reads it back through the bits,
   then writes through the bits and reads it back through the DC */
static void
DrawAndReadBack(HBITMAP hbm, DWORD *pBits, const char *what)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HGDIOBJ hOld;
    HBRUSH hbr;
    RECT rc = { 0, 0, DIB_CX, DIB_CY };

    ok(hdc != NULL, "%s: CreateCompatibleDC failed\n", what);
    if (!hdc)
    {
        ReleaseDC(NULL, hdcScreen);
        return;
    }

    hOld = SelectObject(hdc, hbm);
    ok(hOld != NULL, "%s: SelectObject failed\n", what);

    hbr = CreateSolidBrush(RGB(0x11, 0x22, 0x33));
    ok(FillRect(hdc, &rc, hbr) != 0, "%s: FillRect failed\n", what);
    DeleteObject(hbr);
    GdiFlush();
    ok(pBits[0] == 0x00112233, "%s: first pixel 0x%08lx\n", what, pBits[0]);
    ok(pBits[DIB_CX * DIB_CY - 1] == 0x00112233, "%s: last pixel 0x%08lx\n", what, pBits[DIB_CX * DIB_CY - 1]);

    pBits[DIB_CX + 1] = 0x00445566;
    ok(GetPixel(hdc, 1, 1) == RGB(0x44, 0x55, 0x66), "%s: GetPixel 0x%08lx\n", what, GetPixel(hdc, 1, 1));

    SelectObject(hdc, hOld);
    DeleteDC(hdc);
    ReleaseDC(NULL, hdcScreen);
}

static void
TestSection(DWORD Offset)
{
    char what[64];
    BITMAPINFO bmi;
    HANDLE hMap;
    HBITMAP hbm;
    PVOID pvBits = NULL;
    PBYTE pView;
    DIBSECTION ds;

    StringCbPrintfA(what, sizeof(what), "offset 0x%lx", Offset);
    FillInfo(&bmi);

    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, SECTION_BYTES, NULL);
    ok(hMap != NULL, "%s: CreateFileMapping failed %lu\n", what, GetLastError());
    if (!hMap)
        return;

    pView = MapViewOfFile(hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    ok(pView != NULL, "%s: MapViewOfFile failed %lu\n", what, GetLastError());
    if (!pView)
    {
        CloseHandle(hMap);
        return;
    }

    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, hMap, Offset);
    ok(hbm != NULL, "%s: CreateDIBSection failed %lu\n", what, GetLastError());
    ok(pvBits != NULL, "%s: no bits\n", what);
    if (hbm && pvBits)
    {
        ok(GetObjectW(hbm, sizeof(ds), &ds) == sizeof(ds), "%s: GetObject failed\n", what);
        ok(ds.dshSection == hMap, "%s: dshSection %p, expected %p\n", what, ds.dshSection, hMap);
        ok(ds.dsOffset == Offset, "%s: dsOffset 0x%lx\n", what, ds.dsOffset);
        ok(ds.dsBm.bmBits == pvBits, "%s: bmBits %p, bits %p\n", what, ds.dsBm.bmBits, pvBits);

        DrawAndReadBack(hbm, pvBits, what);

        /* The drawing went into the section at the offset given */
        ok(*(DWORD *)(pView + Offset) == 0x00112233, "%s: section at offset 0x%08lx\n",
           what, *(DWORD *)(pView + Offset));
        ok(*(DWORD *)(pView + Offset + (DIB_CX + 1) * 4) == 0x00445566, "%s: section pixel (1,1) 0x%08lx\n",
           what, *(DWORD *)(pView + Offset + (DIB_CX + 1) * 4));
        if (Offset >= 4)
            ok(*(DWORD *)(pView + Offset - 4) == 0, "%s: section before offset 0x%08lx\n",
               what, *(DWORD *)(pView + Offset - 4));
        ok(*(DWORD *)(pView + Offset + DIB_BYTES) == 0, "%s: section after the bits 0x%08lx\n",
           what, *(DWORD *)(pView + Offset + DIB_BYTES));
    }
    if (hbm)
        DeleteObject(hbm);

    UnmapViewOfFile(pView);
    CloseHandle(hMap);
}

static void
TestNoSection(void)
{
    BITMAPINFO bmi;
    HBITMAP hbm;
    PVOID pvBits = NULL;
    DIBSECTION ds;

    FillInfo(&bmi);
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    ok(hbm != NULL, "no section: CreateDIBSection failed %lu\n", GetLastError());
    ok(pvBits != NULL, "no section: no bits\n");
    if (hbm && pvBits)
    {
        ok(GetObjectW(hbm, sizeof(ds), &ds) == sizeof(ds), "no section: GetObject failed\n");
        ok(ds.dshSection == NULL, "no section: dshSection %p\n", ds.dshSection);
        DrawAndReadBack(hbm, pvBits, "no section");
    }
    if (hbm)
        DeleteObject(hbm);
}

static void
TestBadHandle(HANDLE hSection, const char *what)
{
    BITMAPINFO bmi;
    HBITMAP hbm;
    PVOID pvBits = NULL;

    FillInfo(&bmi);
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, hSection, 0);
    ok(hbm == NULL, "%s: CreateDIBSection returned %p\n", what, hbm);
    if (hbm)
        DeleteObject(hbm);
}

/* Cells measured on Windows 10: a bitmap for read and write mapping access to a read-write
   section; a read-only or copy-on-write section gives NULL, ERROR_INVALID_PARAMETER and no bits */
static void
TestAccess(HANDLE hSection, DWORD Access, BOOL Expected, const char *what)
{
    BITMAPINFO bmi;
    HANDLE hDup = NULL;
    HBITMAP hbm;
    PVOID pvBits = (PVOID)(ULONG_PTR)0x1234;

    if (Access != CREATING_HANDLE)
    {
        ok(DuplicateHandle(GetCurrentProcess(), hSection, GetCurrentProcess(), &hDup, Access, FALSE, 0),
           "%s: DuplicateHandle failed %lu\n", what, GetLastError());
        if (!hDup)
            return;
        hSection = hDup;
    }

    FillInfo(&bmi);
    SetLastError(0xdeadbeef);
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, hSection, 0);
    if (Expected)
    {
        ok(hbm != NULL, "%s: CreateDIBSection failed %lu\n", what, GetLastError());
        ok(pvBits != NULL, "%s: no bits\n", what);
        if (hbm && pvBits)
            DrawAndReadBack(hbm, pvBits, what);
    }
    else
    {
        ok(hbm == NULL, "%s: CreateDIBSection returned %p\n", what, hbm);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s: last error %lu\n", what, GetLastError());
        ok(pvBits == NULL, "%s: bits %p\n", what, pvBits);
    }
    if (hbm)
        DeleteObject(hbm);
    if (hDup)
        CloseHandle(hDup);
}

static void
TestPagefileAccess(void)
{
    HANDLE hMap;

    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, SECTION_BYTES, NULL);
    ok(hMap != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    if (hMap)
    {
        TestAccess(hMap, CREATING_HANDLE, TRUE, "pagefile read-write, creating handle");
        TestAccess(hMap, FILE_MAP_ALL_ACCESS, TRUE, "pagefile read-write, all access");
        TestAccess(hMap, FILE_MAP_READ | FILE_MAP_WRITE, TRUE, "pagefile read-write, read and write");
        CloseHandle(hMap);
    }

    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READONLY, 0, SECTION_BYTES, NULL);
    ok(hMap != NULL, "CreateFileMapping(PAGE_READONLY) failed %lu\n", GetLastError());
    if (hMap)
    {
        TestAccess(hMap, CREATING_HANDLE, FALSE, "pagefile read-only");
        CloseHandle(hMap);
    }
}

static void
TestFileAccess(void)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    HANDLE hFile, hMap;

    if (!GetTempPathW(ARRAYSIZE(szDir), szDir) || !GetTempFileNameW(szDir, L"dsc", 0, szFile))
    {
        skip("No temporary file name: %lu\n", GetLastError());
        return;
    }

    hFile = CreateFileW(szFile, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile failed %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    ok(SetFilePointer(hFile, SECTION_BYTES, NULL, FILE_BEGIN) == SECTION_BYTES, "SetFilePointer failed\n");
    ok(SetEndOfFile(hFile), "SetEndOfFile failed %lu\n", GetLastError());

    hMap = CreateFileMappingW(hFile, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(hMap != NULL, "file CreateFileMapping failed %lu\n", GetLastError());
    if (hMap)
    {
        TestAccess(hMap, CREATING_HANDLE, TRUE, "file read-write, creating handle");
        CloseHandle(hMap);
    }

    hMap = CreateFileMappingW(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    ok(hMap != NULL, "file CreateFileMapping(PAGE_READONLY) failed %lu\n", GetLastError());
    if (hMap)
    {
        TestAccess(hMap, CREATING_HANDLE, FALSE, "file read-only");
        CloseHandle(hMap);
    }

    hMap = CreateFileMappingW(hFile, NULL, PAGE_WRITECOPY, 0, 0, NULL);
    ok(hMap != NULL, "file CreateFileMapping(PAGE_WRITECOPY) failed %lu\n", GetLastError());
    if (hMap)
    {
        TestAccess(hMap, CREATING_HANDLE, FALSE, "file copy-on-write");
        CloseHandle(hMap);
    }

    CloseHandle(hFile);
}

START_TEST(DIBSectionCallerSection)
{
    HANDLE hMap;

    TestSection(0);
    TestSection(0x1000);
    TestSection(0x10000);
    TestNoSection();
    TestPagefileAccess();
    TestFileAccess();

    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, SECTION_BYTES, NULL);
    ok(hMap != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    if (hMap)
    {
        CloseHandle(hMap);
        TestBadHandle(hMap, "closed handle");
    }
    TestBadHandle((HANDLE)(ULONG_PTR)0x12345678, "garbage handle");

    /* the bits would run past the end of the section: no bitmap */
    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, SECTION_BYTES, NULL);
    ok(hMap != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    if (hMap)
    {
        BITMAPINFO bmi;
        PVOID pvBits = NULL;
        HBITMAP hbm;

        FillInfo(&bmi);
        hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, hMap, SECTION_BYTES - DIB_BYTES / 2);
        ok(hbm == NULL, "past the end: CreateDIBSection returned %p\n", hbm);
        if (hbm)
            DeleteObject(hbm);
        CloseHandle(hMap);
    }
}

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CreateDIBSection refuses an image section (NULL, ERROR_INVALID_PARAMETER) and makes a drawable
 *              bitmap of a SEC_RESERVE section of which nothing is committed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIB_CX 16
#define DIB_CY 16
#define SECTION_BYTES 0x40000

static void
FillInfo(BITMAPINFO *bmi)
{
    ZeroMemory(bmi, sizeof(*bmi));
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = DIB_CX;
    bmi->bmiHeader.biHeight = -DIB_CY;
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 32;
    bmi->bmiHeader.biCompression = BI_RGB;
}

static void
ExpectRefused(HANDLE hSection, DWORD Offset, const char *What)
{
    BITMAPINFO bmi;
    PVOID pBits = NULL;
    HBITMAP hbm;

    FillInfo(&bmi);
    SetLastError(0xdeadbeef);
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pBits, hSection, Offset);
    ok(hbm == NULL, "%s, offset %lu: a bitmap was made\n", What, Offset);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s, offset %lu: error %lu\n", What, Offset, GetLastError());
    if (hbm)
        DeleteObject(hbm);
}

static void
ExpectDrawable(HANDLE hSection, DWORD Offset)
{
    BITMAPINFO bmi;
    DWORD *pBits = NULL;
    MEMORY_BASIC_INFORMATION Info;
    HBITMAP hbm;
    HDC hdc;
    HGDIOBJ hOld;
    HBRUSH hbr;
    RECT rc = { 0, 0, DIB_CX, DIB_CY };

    FillInfo(&bmi);
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (PVOID *)&pBits, hSection, Offset);
    ok(hbm != NULL, "reserved section, offset %lu: no bitmap, error %lu\n", Offset, GetLastError());
    if (!hbm)
        return;
    ok(pBits != NULL, "reserved section, offset %lu: no bits\n", Offset);
    if (pBits)
    {
        ok(VirtualQuery(pBits, &Info, sizeof(Info)) == sizeof(Info), "VirtualQuery failed: %lu\n", GetLastError());
        ok(Info.Type == MEM_MAPPED, "offset %lu: type 0x%lx\n", Offset, Info.Type);
        ok(Info.Protect == PAGE_READWRITE, "offset %lu: protection 0x%lx\n", Offset, Info.Protect);
        ok(Info.State == MEM_COMMIT, "offset %lu: state 0x%lx\n", Offset, Info.State);

        hdc = CreateCompatibleDC(NULL);
        ok(hdc != NULL, "CreateCompatibleDC failed\n");
        if (hdc)
        {
            hOld = SelectObject(hdc, hbm);
            hbr = CreateSolidBrush(RGB(0x12, 0x34, 0x56));
            ok(FillRect(hdc, &rc, hbr), "offset %lu: FillRect failed\n", Offset);
            GdiFlush();
            ok((pBits[0] & 0xffffff) == 0x123456, "offset %lu: first pixel 0x%08lx\n", Offset, pBits[0]);
            ok((pBits[DIB_CX * DIB_CY - 1] & 0xffffff) == 0x123456, "offset %lu: last pixel 0x%08lx\n", Offset,
               pBits[DIB_CX * DIB_CY - 1]);
            DeleteObject(hbr);
            SelectObject(hdc, hOld);
            DeleteDC(hdc);
        }
    }
    DeleteObject(hbm);
}

START_TEST(DIBSectionReserveImage)
{
    WCHAR Path[MAX_PATH];
    HANDLE hFile, hImage, hDup, hReserve;

    /* An image section, as created and duplicated with map read, map write and query access */
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        hImage = CreateFileMappingW(hFile, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
        ok(hImage != NULL, "CreateFileMapping(SEC_IMAGE) failed: %lu\n", GetLastError());
        if (hImage)
        {
            ExpectRefused(hImage, 0, "image section");
            ExpectRefused(hImage, 4096, "image section");
            if (DuplicateHandle(GetCurrentProcess(), hImage, GetCurrentProcess(), &hDup,
                                SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY, FALSE, 0))
            {
                ExpectRefused(hDup, 0, "duplicated image section");
                ExpectRefused(hDup, 4096, "duplicated image section");
                CloseHandle(hDup);
            }
            else
            {
                skip("DuplicateHandle failed: %lu\n", GetLastError());
            }
            CloseHandle(hImage);
        }
        CloseHandle(hFile);
    }

    /* A read-write SEC_RESERVE section, nothing committed */
    hReserve = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE | SEC_RESERVE, 0, SECTION_BYTES, NULL);
    ok(hReserve != NULL, "CreateFileMapping(SEC_RESERVE) failed: %lu\n", GetLastError());
    if (hReserve)
    {
        ExpectDrawable(hReserve, 0);
        ExpectDrawable(hReserve, 65536);
        CloseHandle(hReserve);
    }
}

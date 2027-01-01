/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test ResetDC on a printer DC
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static void
CheckPage(HDC hdc, int cx, int cy, const char *what)
{
    ok(GetDeviceCaps(hdc, HORZRES) == cx && GetDeviceCaps(hdc, VERTRES) == cy,
       "%s: resolution is %dx%d, expected %dx%d\n", what,
       GetDeviceCaps(hdc, HORZRES), GetDeviceCaps(hdc, VERTRES), cx, cy);
    ok((GetDeviceCaps(hdc, PHYSICALWIDTH) > GetDeviceCaps(hdc, PHYSICALHEIGHT)) == (cx > cy),
       "%s: physical page is %dx%d\n", what,
       GetDeviceCaps(hdc, PHYSICALWIDTH), GetDeviceCaps(hdc, PHYSICALHEIGHT));
}

/* The last column of the page takes a pixel */
static void
CheckCorner(HDC hdc, const char *what)
{
    int x = GetDeviceCaps(hdc, HORZRES) - 1, y = GetDeviceCaps(hdc, VERTRES) - 1;

    SetPixel(hdc, x, y, RGB(0, 0, 0));
    ok(GetPixel(hdc, x, y) == RGB(0, 0, 0), "%s: pixel %d,%d is %08lx\n", what, x, y, GetPixel(hdc, x, y));
}

/* The pixel x,y of a printed 24 bpp bottom-up bitmap, or CLR_INVALID */
static COLORREF
PrintedPixel(HANDLE file, const BITMAPFILEHEADER *header, const BITMAPINFOHEADER *info, int x, int y)
{
    LONG stride = (info->biWidth * 3 + 3) & ~3;
    BYTE bgr[3];
    DWORD read;

    if (SetFilePointer(file, header->bfOffBits + (info->biHeight - 1 - y) * stride + x * 3,
                       NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
        !ReadFile(file, bgr, sizeof(bgr), &read, NULL) || read != sizeof(bgr))
    {
        return CLR_INVALID;
    }
    return RGB(bgr[2], bgr[1], bgr[0]);
}

/* A reset DC has its default attributes again */
static void
TestAttributes(HDC hdc, DEVMODEW *devmode)
{
    static const XFORM doubled = { 2.0f, 0.0f, 0.0f, 2.0f, 10.0f, 20.0f };
    HPEN pen = CreatePen(PS_SOLID, 3, RGB(255, 0, 0));
    XFORM xform;
    POINT point;
    RECT clip;

    SetGraphicsMode(hdc, GM_ADVANCED);
    SetWorldTransform(hdc, &doubled);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetViewportOrgEx(hdc, 7, 9, NULL);
    SetTextColor(hdc, RGB(0, 0, 255));
    SetBkMode(hdc, TRANSPARENT);
    SetTextAlign(hdc, TA_CENTER);
    SetStretchBltMode(hdc, HALFTONE);
    SelectObject(hdc, pen);
    IntersectClipRect(hdc, 0, 0, 100, 100);

    ok(ResetDCW(hdc, devmode) == hdc, "ResetDCW failed: %lu\n", GetLastError());

    ok(GetMapMode(hdc) == MM_TEXT, "map mode %d\n", GetMapMode(hdc));
    ok(GetGraphicsMode(hdc) == GM_COMPATIBLE, "graphics mode %d\n", GetGraphicsMode(hdc));
    GetViewportOrgEx(hdc, &point);
    ok(point.x == 0 && point.y == 0, "viewport origin %ld,%ld\n", point.x, point.y);
    GetWorldTransform(hdc, &xform);
    ok(xform.eM11 == 1.0f && xform.eDx == 0.0f, "world transform is left\n");
    ok(GetTextColor(hdc) == RGB(0, 0, 0), "text color %08lx\n", GetTextColor(hdc));
    ok(GetBkMode(hdc) == OPAQUE, "background mode %d\n", GetBkMode(hdc));
    ok(GetTextAlign(hdc) == 0, "text alignment %u\n", GetTextAlign(hdc));
    ok(GetStretchBltMode(hdc) == BLACKONWHITE, "stretch mode %d\n", GetStretchBltMode(hdc));
    ok(GetCurrentObject(hdc, OBJ_PEN) != pen, "the pen stayed selected\n");
    GetClipBox(hdc, &clip);
    ok(clip.left == 0 && clip.top == 0 && clip.right == GetDeviceCaps(hdc, HORZRES) &&
       clip.bottom == GetDeviceCaps(hdc, VERTRES),
       "clip box %ld,%ld-%ld,%ld\n", clip.left, clip.top, clip.right, clip.bottom);
    DeleteObject(pen);
}

START_TEST(ResetDC)
{
    WCHAR printer_name[256], directory[MAX_PATH], output[MAX_PATH];
    DOCINFOW document = { sizeof(document), L"ResetDC", NULL, NULL, 0 };
    DEVMODEW devmode;
    DEVMODEA devmodeA;
    HDC printer;
    HANDLE file = INVALID_HANDLE_VALUE;
    BITMAPFILEHEADER header;
    BITMAPINFOHEADER info;
    DWORD size, read;
    unsigned int attempt;
    int cx, cy;
    RECT box = { 100, 100, 200, 200 };
    COLORREF color;
    HBRUSH red;

    size = GetEnvironmentVariableW(L"GDI_TEST_PRINTER", printer_name, ARRAYSIZE(printer_name));
    if (size == 0 || size >= ARRAYSIZE(printer_name))
        lstrcpyW(printer_name, L"Dummy Printer On LPT1");

    ZeroMemory(&devmode, sizeof(devmode));
    lstrcpynW(devmode.dmDeviceName, printer_name, CCHDEVICENAME);
    devmode.dmSpecVersion = DM_SPECVERSION;
    devmode.dmSize = sizeof(devmode);
    devmode.dmFields = DM_ORIENTATION;
    devmode.dmOrientation = DMORIENT_PORTRAIT;

    printer = CreateDCW(L"WINSPOOL", printer_name, NULL, &devmode);
    if (!printer)
    {
        skip("Printer %s is unavailable: %lu\n", wine_dbgstr_w(printer_name), GetLastError());
        return;
    }

    cx = GetDeviceCaps(printer, HORZRES);
    cy = GetDeviceCaps(printer, VERTRES);
    if (cx >= cy)
    {
        skip("The portrait page is %dx%d\n", cx, cy);
        DeleteDC(printer);
        return;
    }

    devmode.dmOrientation = DMORIENT_LANDSCAPE;
    ok(ResetDCW(printer, &devmode) == printer, "ResetDCW failed: %lu\n", GetLastError());
    CheckPage(printer, cy, cx, "landscape");
    CheckCorner(printer, "landscape");

    devmode.dmOrientation = DMORIENT_PORTRAIT;
    ok(ResetDCW(printer, &devmode) == printer, "ResetDCW failed: %lu\n", GetLastError());
    CheckPage(printer, cx, cy, "portrait again");
    CheckCorner(printer, "portrait again");

    ZeroMemory(&devmodeA, sizeof(devmodeA));
    WideCharToMultiByte(CP_ACP, 0, devmode.dmDeviceName, -1, (char *)devmodeA.dmDeviceName,
                        CCHDEVICENAME - 1, NULL, NULL);
    devmodeA.dmSpecVersion = DM_SPECVERSION;
    devmodeA.dmSize = sizeof(devmodeA);
    devmodeA.dmFields = DM_ORIENTATION;
    devmodeA.dmOrientation = DMORIENT_LANDSCAPE;
    ok(ResetDCA(printer, &devmodeA) == printer, "ResetDCA failed: %lu\n", GetLastError());
    CheckPage(printer, cy, cx, "ResetDCA");

    TestAttributes(printer, &devmode);
    devmode.dmOrientation = DMORIENT_LANDSCAPE;
    TestAttributes(printer, &devmode);
    CheckPage(printer, cy, cx, "after the attributes");
    CheckCorner(printer, "after the attributes");

    {
        HDC screen = CreateDCW(L"DISPLAY", NULL, NULL, NULL);

        ok(ResetDCW(screen, &devmode) == NULL, "ResetDCW of a screen DC succeeded\n");
        DeleteDC(screen);
    }

    /* The printed page has the new size */
    size = GetTempPathW(ARRAYSIZE(directory), directory);
    if (size == 0 || size >= ARRAYSIZE(directory) || !GetTempFileNameW(directory, L"rdc", 0, output))
    {
        skip("No temporary file name: %lu\n", GetLastError());
        DeleteDC(printer);
        return;
    }
    DeleteFileW(output);
    document.lpszOutput = output;

    if (StartDocW(printer, &document) <= 0)
    {
        ok(0, "StartDocW failed: %lu\n", GetLastError());
        DeleteDC(printer);
        return;
    }
    /* A level saved before a reset to another size, and a map mode set before the page starts */
    devmode.dmOrientation = DMORIENT_PORTRAIT;
    ok(ResetDCW(printer, &devmode) == printer, "ResetDCW failed: %lu\n", GetLastError());
    ok(SaveDC(printer) != 0, "SaveDC failed\n");
    devmode.dmOrientation = DMORIENT_LANDSCAPE;
    ok(ResetDCW(printer, &devmode) == printer, "ResetDCW failed: %lu\n", GetLastError());
    SetMapMode(printer, MM_LOMETRIC);
    ok(StartPage(printer) > 0, "StartPage failed: %lu\n", GetLastError());
    SetMapMode(printer, MM_TEXT);
    red = CreateSolidBrush(RGB(255, 0, 0));
    FillRect(printer, &box, red);
    RestoreDC(printer, -1);
    OffsetRect(&box, 200, 0);
    FillRect(printer, &box, red);
    DeleteObject(red);
    ok(EndPage(printer) > 0, "EndPage failed: %lu\n", GetLastError());
    ok(EndDoc(printer) > 0, "EndDoc failed: %lu\n", GetLastError());
    DeleteDC(printer);

    /* The spooler may still be writing after EndDoc: a bitmap is complete at the size its header states */
    for (attempt = 0; attempt < 300; attempt++)
    {
        file = CreateFileW(output, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
        {
            size = GetFileSize(file, NULL);
            if (size != INVALID_FILE_SIZE && size > sizeof(header) + sizeof(info) &&
                ReadFile(file, &header, sizeof(header), &read, NULL) && read == sizeof(header) &&
                (header.bfType != 0x4D42 || size >= header.bfSize))
            {
                SetFilePointer(file, 0, NULL, FILE_BEGIN);
                break;
            }
            CloseHandle(file);
            file = INVALID_HANDLE_VALUE;
        }
        Sleep(100);
    }
    ok(file != INVALID_HANDLE_VALUE, "Printed output was not written to the file\n");
    if (file != INVALID_HANDLE_VALUE)
    {
        /* Our printer DC prints its page as a bitmap */
        if (ReadFile(file, &header, sizeof(header), &read, NULL) && header.bfType == 0x4D42 &&
            ReadFile(file, &info, sizeof(info), &read, NULL))
        {
            ok(info.biWidth == cy && info.biHeight == cx, "page bitmap is %ldx%ld, expected %dx%d\n",
               info.biWidth, info.biHeight, cy, cx);
            color = PrintedPixel(file, &header, &info, 150, 150);
            ok(color == RGB(255, 0, 0), "first box is %08lx\n", color);
            color = PrintedPixel(file, &header, &info, 350, 150);
            ok(color == RGB(255, 0, 0), "box drawn after RestoreDC is %08lx\n", color);
            /* cy is the width of the landscape page, cx its height */
            color = PrintedPixel(file, &header, &info, cy - 2, cx - 2);
            ok(color == RGB(255, 255, 255), "bottom right corner is %08lx\n", color);
            color = PrintedPixel(file, &header, &info, 2, cx - 2);
            ok(color == RGB(255, 255, 255), "bottom left corner is %08lx\n", color);
        }
        else
        {
            skip("The printed file is not a bitmap\n");
        }
        CloseHandle(file);
    }
    DeleteFileW(output);
}

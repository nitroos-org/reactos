/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A stretched wallpaper covers the whole screen after the display mode changes to a larger one
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A wallpaper in the stretch style is a copy made for the size of the screen when it is set. After a change to a
 * larger mode, the part of the screen outside the old size was never painted (it stayed as the mode change left it).
 */

#include "precomp.h"
#include <winreg.h>

#define WALLPAPER_RGB RGB(200, 30, 30)

/* A 24 bpp picture of one colour */
static BOOL
MakeSolidBmp(const WCHAR *path, LONG cx, LONG cy, COLORREF color)
{
    BITMAPFILEHEADER bf = { 0x4D42 };
    BITMAPINFOHEADER bi = { sizeof(bi), cx, cy, 1, 24, BI_RGB };
    DWORD stride = ((cx * 3) + 3) & ~3, n;
    BYTE *row;
    HANDLE h;
    LONG x, y;

    row = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, stride);
    if (!row)
        return FALSE;
    for (x = 0; x < cx; x++)
    {
        row[x * 3 + 0] = GetBValue(color);
        row[x * 3 + 1] = GetGValue(color);
        row[x * 3 + 2] = GetRValue(color);
    }
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        HeapFree(GetProcessHeap(), 0, row);
        return FALSE;
    }
    bf.bfOffBits = sizeof(bf) + sizeof(bi);
    bf.bfSize = bf.bfOffBits + stride * cy;
    WriteFile(h, &bf, sizeof(bf), &n, NULL);
    WriteFile(h, &bi, sizeof(bi), &n, NULL);
    for (y = 0; y < cy; y++)
        WriteFile(h, row, stride, &n, NULL);
    CloseHandle(h);
    HeapFree(GetProcessHeap(), 0, row);
    return TRUE;
}

static VOID
Pump(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    while (GetTickCount() - start < ms)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
}

static BOOL
SetMode(DWORD cx, DWORD cy, DWORD bpp)
{
    DEVMODEW dm;

    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmPelsWidth = cx;
    dm.dmPelsHeight = cy;
    dm.dmBitsPerPel = bpp;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    return ChangeDisplaySettingsW(&dm, 0) == DISP_CHANGE_SUCCESSFUL;
}

/* The colour of the screen at (x, y); waits up to 5 s for the desktop to be painted */
static COLORREF
WaitScreenPixel(int x, int y, COLORREF want)
{
    COLORREF c = CLR_INVALID;
    DWORD start = GetTickCount();
    HDC hdc;

    do
    {
        Pump(100);
        hdc = GetDC(NULL);
        c = GetPixel(hdc, x, y);
        ReleaseDC(NULL, hdc);
        if (c == want)
            break;
    } while (GetTickCount() - start < 5000);
    return c;
}

START_TEST(WallpaperModeChange)
{
    WCHAR file[MAX_PATH], old[MAX_PATH] = L"", oldStyle[16] = L"", oldTile[16] = L"";
    DWORD cbStyle, cbTile, typeStyle, typeTile, i;
    BOOL hadStyle, hadTile;
    DEVMODEW cur, dm;
    DWORD smallCx = 0, smallCy = 0, bigCx = 0, bigCy = 0;
    COLORREF c;
    HKEY key;
    int cxScreen, cyScreen;

    ZeroMemory(&cur, sizeof(cur));
    cur.dmSize = sizeof(cur);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &cur))
    {
        skip("no current display mode\n");
        return;
    }

    /* the smallest and the largest listed mode of the current colour depth */
    for (i = 0; ; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(NULL, i, &dm))
            break;
        if (dm.dmBitsPerPel != cur.dmBitsPerPel)
            continue;
        if (!smallCx || dm.dmPelsWidth * dm.dmPelsHeight < smallCx * smallCy)
        {
            smallCx = dm.dmPelsWidth;
            smallCy = dm.dmPelsHeight;
        }
        if (dm.dmPelsWidth * dm.dmPelsHeight > bigCx * bigCy)
        {
            bigCx = dm.dmPelsWidth;
            bigCy = dm.dmPelsHeight;
        }
    }
    if (smallCx >= bigCx || smallCy >= bigCy)
    {
        skip("no smaller and larger mode of %lu bits\n", cur.dmBitsPerPel);
        return;
    }

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key))
    {
        skip("cannot open the desktop settings\n");
        return;
    }
    GetTempPathW(MAX_PATH, file);
    wcscat(file, L"wpmodechange.bmp");
    if (!MakeSolidBmp(file, 64, 64, WALLPAPER_RGB))
    {
        skip("cannot make the picture, error %lu\n", GetLastError());
        RegCloseKey(key);
        return;
    }

    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, old, 0);
    cbStyle = sizeof(oldStyle);
    hadStyle = (RegQueryValueExW(key, L"WallpaperStyle", NULL, &typeStyle, (BYTE *)oldStyle, &cbStyle) == ERROR_SUCCESS &&
                typeStyle == REG_SZ);
    cbTile = sizeof(oldTile);
    hadTile = (RegQueryValueExW(key, L"TileWallpaper", NULL, &typeTile, (BYTE *)oldTile, &cbTile) == ERROR_SUCCESS &&
               typeTile == REG_SZ);

    /* the small mode first, then the stretched wallpaper for it, then the large mode */
    if (!SetMode(smallCx, smallCy, cur.dmBitsPerPel))
    {
        skip("cannot set %lux%lu\n", smallCx, smallCy);
        goto Done;
    }
    RegSetValueExW(key, L"WallpaperStyle", 0, REG_SZ, (const BYTE *)L"2", 2 * sizeof(WCHAR));
    RegSetValueExW(key, L"TileWallpaper", 0, REG_SZ, (const BYTE *)L"0", 2 * sizeof(WCHAR));
    ok(SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, file, 0), "SPI_SETDESKWALLPAPER failed, error %lu\n",
       GetLastError());

    if (!SetMode(bigCx, bigCy, cur.dmBitsPerPel))
    {
        skip("cannot set %lux%lu\n", bigCx, bigCy);
    }
    else
    {
        cxScreen = GetSystemMetrics(SM_CXSCREEN);
        cyScreen = GetSystemMetrics(SM_CYSCREEN);
        ok(cxScreen == (int)bigCx && cyScreen == (int)bigCy, "screen %dx%d, expected %lux%lu\n",
           cxScreen, cyScreen, bigCx, bigCy);

        /* the top right corner is outside the old screen and is no window's */
        c = WaitScreenPixel(cxScreen - 3, 3, WALLPAPER_RGB);
        ok(c == WALLPAPER_RGB, "%lux%lu: top right pixel is %06lx, expected the wallpaper %06lx\n",
           bigCx, bigCy, (unsigned long)c, (unsigned long)WALLPAPER_RGB);
        c = WaitScreenPixel(cxScreen / 2, cyScreen / 3, WALLPAPER_RGB);
        ok(c == WALLPAPER_RGB, "%lux%lu: middle pixel is %06lx, expected the wallpaper %06lx\n",
           bigCx, bigCy, (unsigned long)c, (unsigned long)WALLPAPER_RGB);
    }

Done:
    if (hadStyle)
        RegSetValueExW(key, L"WallpaperStyle", 0, REG_SZ, (const BYTE *)oldStyle, (DWORD)(wcslen(oldStyle) + 1) * sizeof(WCHAR));
    else
        RegDeleteValueW(key, L"WallpaperStyle");
    if (hadTile)
        RegSetValueExW(key, L"TileWallpaper", 0, REG_SZ, (const BYTE *)oldTile, (DWORD)(wcslen(oldTile) + 1) * sizeof(WCHAR));
    else
        RegDeleteValueW(key, L"TileWallpaper");
    RegCloseKey(key);
    SetMode(cur.dmPelsWidth, cur.dmPelsHeight, cur.dmBitsPerPel);
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, old, 0);
    Pump(200);
    DeleteFileW(file);
}

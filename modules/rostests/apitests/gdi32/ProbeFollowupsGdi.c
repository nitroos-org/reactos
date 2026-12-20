/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device contexts made with a real DEVMODE and with none, and PolyBezierTo with valid counts
 */

#include "precomp.h"

START_TEST(ProbeFollowupsGdi)
{
    DEVMODEW dm;
    HDC hdc, hdcMem;
    POINT pts[7];
    int i;

    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm), "EnumDisplaySettingsW failed %lu\n", GetLastError());

    /* a real DEVMODE */
    hdc = CreateDCW(L"DISPLAY", NULL, NULL, &dm);
    ok(hdc != NULL, "CreateDCW with a DEVMODE failed %lu\n", GetLastError());
    if (hdc)
    {
        ok(GetDeviceCaps(hdc, HORZRES) == (int)dm.dmPelsWidth, "width %d\n", GetDeviceCaps(hdc, HORZRES));
        DeleteDC(hdc);
    }
    hdc = CreateICW(L"DISPLAY", NULL, NULL, &dm);
    ok(hdc != NULL, "CreateICW with a DEVMODE failed %lu\n", GetLastError());
    if (hdc) DeleteDC(hdc);

    /* none */
    hdc = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    ok(hdc != NULL, "CreateDCW without a DEVMODE failed %lu\n", GetLastError());
    if (hdc)
    {
        ok(GetDeviceCaps(hdc, BITSPIXEL) > 0, "bits %d\n", GetDeviceCaps(hdc, BITSPIXEL));
        DeleteDC(hdc);
    }
    hdc = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    ok(hdc != NULL, "CreateICW without a DEVMODE failed %lu\n", GetLastError());
    if (hdc) DeleteDC(hdc);

    /* PolyBezierTo: the points are 3n */
    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);
    ok(hdcMem != NULL, "CreateCompatibleDC failed\n");
    if (hdcMem)
    {
        HBITMAP bmp = CreateCompatibleBitmap(hdc, 64, 64), old;

        old = SelectObject(hdcMem, bmp);
        for (i = 0; i < 7; i++) { pts[i].x = 4 + i * 5; pts[i].y = 4 + (i % 2) * 20; }
        MoveToEx(hdcMem, 1, 1, NULL);
        ok(PolyBezierTo(hdcMem, pts, 3), "PolyBezierTo with 3 points failed %lu\n", GetLastError());
        ok(PolyBezierTo(hdcMem, pts, 6), "PolyBezierTo with 6 points failed %lu\n", GetLastError());
        ok(!PolyBezierTo(hdcMem, pts, 4), "PolyBezierTo with 4 points succeeded\n");
        ok(!PolyBezierTo(hdcMem, pts, 2), "PolyBezierTo with 2 points succeeded\n");
        SelectObject(hdcMem, old);
        DeleteObject(bmp);
        DeleteDC(hdcMem);
    }
    ReleaseDC(NULL, hdc);
}

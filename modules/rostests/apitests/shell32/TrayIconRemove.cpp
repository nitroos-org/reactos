/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test that removing a notification icon without a picture leaves the other icons drawn
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An icon of one colour is added to the notification area and looked for on the screen. A second icon that has
 * no picture is added and removed; the first one must still be drawn.
 */

#include "shelltest.h"

#define TEST_COLOR      RGB(255, 0, 255)
#define MIN_PIXELS      40

static BOOL IsOurShell(void)
{
    WCHAR szPath[MAX_PATH];
    UINT cch = GetWindowsDirectoryW(szPath, _countof(szPath));

    return cch >= 7 && cch < _countof(szPath) && !lstrcmpiW(szPath + cch - 7, L"ReactOS");
}

static HWND CreateTestWindow(void)
{
    return CreateWindowW(L"STATIC", L"TrayIconRemove", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100,
                         NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static HICON CreateColorIcon(void)
{
    const int cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
    BITMAPINFO bmi = {};
    ICONINFO info = {};
    DWORD *pBits = NULL;
    BYTE MaskBits[64 * 64 / 8] = {};
    HICON hIcon = NULL;
    int i;

    if (cx > 64 || cy > 64)
        return NULL;

    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;

    info.fIcon = TRUE;
    info.hbmColor = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    info.hbmMask = CreateBitmap(cx, cy, 1, 1, MaskBits);
    if (info.hbmColor && info.hbmMask)
    {
        for (i = 0; i < cx * cy; i++)
            pBits[i] = 0xFFFF00FF;
        hIcon = CreateIconIndirect(&info);
    }
    if (info.hbmColor)
        DeleteObject(info.hbmColor);
    if (info.hbmMask)
        DeleteObject(info.hbmMask);
    return hIcon;
}

static INT CountPixels(HWND hwndNotify)
{
    RECT rc;
    HDC hdc;
    INT x, y, nCount = 0;

    if (!GetWindowRect(hwndNotify, &rc))
        return 0;

    hdc = GetDC(NULL);
    for (y = rc.top; y < rc.bottom; y++)
    {
        for (x = rc.left; x < rc.right; x++)
        {
            if (GetPixel(hdc, x, y) == TEST_COLOR)
                nCount++;
        }
    }
    ReleaseDC(NULL, hdc);
    return nCount;
}

/* Paint the notification area anew and count the pixels of the test icon; wait for them for a moment */
static INT PaintAndCount(HWND hwndNotify, DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();
    INT nCount;

    for (;;)
    {
        RedrawWindow(hwndNotify, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        Sleep(200);
        nCount = CountPixels(hwndNotify);
        if (nCount >= MIN_PIXELS || GetTickCount() - dwStart >= dwMilliseconds)
            return nCount;
    }
}

START_TEST(TrayIconRemove)
{
    NOTIFYICONDATAW Shown = {}, Other = {};
    HWND hwndTray, hwndNotify, hwnd;
    HICON hIcon;
    INT nCount;
    BOOL ret;

    hwndTray = FindWindowW(L"Shell_TrayWnd", NULL);
    hwndNotify = hwndTray ? FindWindowExW(hwndTray, NULL, L"TrayNotifyWnd", NULL) : NULL;
    if (!hwndNotify)
    {
        skip("There is no notification area\n");
        return;
    }

    hwnd = CreateTestWindow();
    hIcon = CreateColorIcon();
    ok(hwnd != NULL, "CreateWindow failed, error %lu\n", GetLastError());
    ok(hIcon != NULL, "CreateIconIndirect failed, error %lu\n", GetLastError());
    if (!hwnd || !hIcon)
        goto done;

    Shown.cbSize = sizeof(Shown);
    Shown.hWnd = hwnd;
    Shown.uID = 1;
    Shown.uFlags = NIF_ICON | NIF_TIP;
    Shown.hIcon = hIcon;
    lstrcpyW(Shown.szTip, L"TrayIconRemove");

    Other.cbSize = sizeof(Other);
    Other.hWnd = hwnd;
    Other.uID = 2;
    Other.uFlags = NIF_TIP;
    lstrcpyW(Other.szTip, L"TrayIconRemove 2");

    ret = Shell_NotifyIconW(NIM_ADD, &Shown);
    ok(ret, "NIM_ADD failed\n");

    nCount = PaintAndCount(hwndNotify, 3000);
    /* Another shell may hide a new icon, ours shows it (for 32-bit and 64-bit programs) */
    if (IsOurShell())
        ok(nCount >= MIN_PIXELS, "The test icon is not on the screen, %d pixels\n", nCount);

    if (nCount < MIN_PIXELS)
    {
        skip("The test icon is not on the screen (%d pixels)\n", nCount);
    }
    else
    {
        ret = Shell_NotifyIconW(NIM_ADD, &Other);
        ok(ret, "NIM_ADD without a picture failed\n");
        ret = Shell_NotifyIconW(NIM_DELETE, &Other);
        ok(ret, "NIM_DELETE failed\n");

        nCount = PaintAndCount(hwndNotify, 3000);
        ok(nCount >= MIN_PIXELS, "The icon is gone after another one was removed, %d pixels\n", nCount);
    }

    Shell_NotifyIconW(NIM_DELETE, &Shown);

done:
    if (hIcon)
        DestroyIcon(hIcon);
    if (hwnd)
        DestroyWindow(hwnd);
}

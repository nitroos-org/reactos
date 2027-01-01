/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that is destroyed while another thread draws into it, and the next users of DCs
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <stdlib.h>

#define WINDOWS 12
#define COLOR RGB(10, 20, 30)
#define TIMEOUT 20000

typedef struct _DRAW
{
    HWND hwnd;
    HANDLE hDrawn;
    HANDLE hGone;
    BOOL bPen;
} DRAW;

/* Every thread of the test may create, use and delete objects of its own, whatever happens to the window */
static DWORD WINAPI DrawThread(PVOID pv)
{
    DRAW *p = pv;
    RECT rc = { 0, 0, 50, 50 };
    LOGBRUSH lb;
    HBRUSH hbr;
    HPEN hpen = NULL;
    HDC hdc;

    hdc = GetDC(p->hwnd);
    ok(hdc != NULL, "GetDC failed\n");
    hbr = CreateSolidBrush(COLOR);
    ok(hbr != NULL, "CreateSolidBrush failed\n");
    GdiFlush();

    ok(FillRect(hdc, &rc, hbr) != 0, "FillRect failed\n");
    if (p->bPen)
    {
        hpen = CreatePen(PS_SOLID, 1, COLOR);
        ok(hpen != NULL, "CreatePen failed\n");
    }

    SetEvent(p->hDrawn);
    ok(WaitForSingleObject(p->hGone, TIMEOUT) == WAIT_OBJECT_0, "The window was not destroyed\n");

    /* The brush is still this process's */
    ZeroMemory(&lb, sizeof(lb));
    ok(GetObjectW(hbr, sizeof(lb), &lb) == sizeof(lb), "GetObject failed\n");
    ok(lb.lbStyle == BS_SOLID, "lbStyle %u\n", lb.lbStyle);
    ok(lb.lbColor == COLOR, "lbColor %06lx\n", lb.lbColor);

    ok(DeleteObject(hbr), "DeleteObject failed for the brush\n");
    if (hpen)
        ok(DeleteObject(hpen), "DeleteObject failed for the pen\n");
    GdiFlush();
    ok(GetObjectW(hbr, sizeof(lb), &lb) == 0, "The deleted brush is still there\n");

    return 0;
}

static void DestroyWhileDrawn(BOOL bPen)
{
    DRAW draw;
    HANDLE hThread;
    MSG msg;

    draw.bPen = bPen;
    draw.hDrawn = CreateEventW(NULL, FALSE, FALSE, NULL);
    draw.hGone = CreateEventW(NULL, FALSE, FALSE, NULL);
    draw.hwnd = CreateWindowW(L"static", L"", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200, NULL, NULL, NULL, NULL);
    ok(draw.hwnd != NULL, "CreateWindow failed\n");
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);

    hThread = CreateThread(NULL, 0, DrawThread, &draw, 0, NULL);
    ok(hThread != NULL, "CreateThread failed\n");
    ok(WaitForSingleObject(draw.hDrawn, TIMEOUT) == WAIT_OBJECT_0, "The thread did not draw\n");
    ok(DestroyWindow(draw.hwnd), "DestroyWindow failed\n");
    SetEvent(draw.hGone);
    ok(WaitForSingleObject(hThread, TIMEOUT) == WAIT_OBJECT_0, "The thread did not end\n");

    CloseHandle(hThread);
    CloseHandle(draw.hDrawn);
    CloseHandle(draw.hGone);
}

/* Windows with a DC each, all held at the same time, so that the cached DCs of before are among them: each is a
   fresh DC, and a brush fills with its colour */
static void UseDcs(void)
{
    HWND ahwnd[WINDOWS];
    HDC ahdc[WINDOWS];
    RECT rc = { 0, 0, 20, 20 }, rcClip;
    HBRUSH hbr;
    INT i;

    for (i = 0; i < WINDOWS; i++)
    {
        ahwnd[i] = CreateWindowW(L"static", L"", WS_POPUP | WS_VISIBLE, 100 + i * 50, 400, 40, 40, NULL, NULL, NULL, NULL);
        ok(ahwnd[i] != NULL, "%d: CreateWindow failed\n", i);
        ahdc[i] = GetDC(ahwnd[i]);
        ok(ahdc[i] != NULL, "%d: GetDC failed\n", i);
        ok(GetCurrentObject(ahdc[i], OBJ_BRUSH) == GetStockObject(WHITE_BRUSH), "%d: not the default brush\n", i);
        ok(GetCurrentObject(ahdc[i], OBJ_PEN) == GetStockObject(BLACK_PEN), "%d: not the default pen\n", i);
        ok(GetClipRgn(ahdc[i], NULL) <= 0, "%d: a clip region is selected\n", i);
        ok(GetClipBox(ahdc[i], &rcClip) != ERROR, "%d: GetClipBox failed\n", i);
    }

    for (i = 0; i < WINDOWS; i++)
    {
        hbr = CreateSolidBrush(RGB(i * 20, 100, 200));
        ok(hbr != NULL, "%d: CreateSolidBrush failed\n", i);
        ok(FillRect(ahdc[i], &rc, hbr) != 0, "%d: FillRect failed\n", i);
        ok(DeleteObject(hbr), "%d: DeleteObject failed\n", i);
        ok(GetPixel(ahdc[i], 5, 5) == RGB(i * 20, 100, 200), "%d: colour %06lx\n", i, GetPixel(ahdc[i], 5, 5));
    }

    for (i = 0; i < WINDOWS; i++)
    {
        ok(ReleaseDC(ahwnd[i], ahdc[i]) == 1, "%d: ReleaseDC failed\n", i);
        DestroyWindow(ahwnd[i]);
    }
}

START_TEST(GdiBatchDcGone)
{
    WCHAR szCmd[MAX_PATH + 40], szExe[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        UseDcs();
        return;
    }

    /* The next user of the DCs is this process, then another one */
    DestroyWhileDrawn(FALSE);
    UseDcs();
    DestroyWhileDrawn(TRUE);

    GetModuleFileNameW(NULL, szExe, _countof(szExe));
    wsprintfW(szCmd, L"\"%s\" GdiBatchDcGone child", szExe);
    ok(CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi), "CreateProcess failed\n");
    winetest_wait_child_process(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

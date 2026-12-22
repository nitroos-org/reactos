/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a DC held since before its window's top-level window got its surface draws stays on the screen
 *              (window redirection: amd64; none on i386)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program takes the DC of a child window while its top-level window is hidden (an own DC of a CS_OWNDC class, or a
 * cache or window DC it does not release) and keeps drawing through it without asking for it again. The top-level
 * window gets its surface later, when it is shown and painted. What the held DC draws is the window's content from
 * then on: it is on the screen where the child window is, nowhere else, and stays there when the surface is shown
 * again (the window grows: a resize shows all of the surface).
 *
 * These expectations are ours, not measured on Windows: without surfaces (i386, or Windows without desktop
 * composition) a DC draws on the screen and they hold by construction; how Windows 10 with the Desktop Window Manager
 * treats such a DC was not measured (verify on Windows: run this test there).
 *
 * Arms: an own DC; a cache DC got with GetDC and kept; a window DC got with GetWindowDC and kept; an own DC held while
 * the window is hidden and shown again (the window lets go of its surface and gets a new one); an own DC whose
 * window's surface is made by another process (its GetDC); and a class DC got again after the window is shown (the
 * way a class DC is used: it is bound at its GetDC, as before).
 */

#include "precomp.h"
#include <strsafe.h>

#define WX  96
#define WY  96
#define WCX 320
#define WCY 240
#define GROW 40
#define CX  20
#define CY  20
#define CW  200
#define CH  120

#define RED  RGB(255, 0, 0)
#define BLUE RGB(0, 0, 255)

enum
{
    ARM_OWN,        /* CS_OWNDC, GetDC once while hidden */
    ARM_CACHE,      /* GetDC while hidden, not released */
    ARM_WINDOW,     /* GetWindowDC while hidden, not released */
    ARM_RESHOW,     /* CS_OWNDC, GetDC while shown; hidden and shown again */
    ARM_FOREIGN,    /* CS_OWNDC, GetDC while hidden; the surface is made by another process's GetDC */
    ARM_CLASS,      /* CS_CLASSDC, GetDC while hidden and released; GetDC again after the show */
    ARM_COUNT
};

static const char *ArmName[ARM_COUNT] = { "own DC", "cache DC", "window DC", "own DC, shown again", "own DC, other process", "class DC" };

static void Pump(DWORD Ms)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

/* The top-level window paints itself blue on every paint (not over its child: WS_CLIPCHILDREN) */
static LRESULT CALLBACK TopProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            HBRUSH hbr = CreateSolidBrush(BLUE);
            RECT rc;

            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, hbr);
            DeleteObject(hbr);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* The child never paints: what it shows is what the held DC draws */
static LRESULT CALLBACK ChildProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT)
    {
        ValidateRect(hwnd, NULL);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL);
    COLORREF c = GetPixel(hdcScreen, x, y);

    ReleaseDC(NULL, hdcScreen);
    return c;
}

/* Another process takes a DC of the window and lets it go (argv[3] = the window, decimal) */
static BOOL ForeignGetDC(HWND hwnd)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH * 2];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Pi;
    DWORD Wait, Code = 1;
    MSG msg;

    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" RedirHeldDc child %lu", Path, (ULONG)(ULONG_PTR)hwnd);
    if (!CreateProcessW(Path, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Pi))
    {
        skip("CreateProcess failed (%lu)\n", GetLastError());
        return FALSE;
    }
    /* Sent messages are answered while the other process works; no paint of the window is pumped here */
    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Pi.hProcess, FALSE, 20000, QS_SENDMESSAGE);
        if (Wait == WAIT_OBJECT_0 + 1)
        {
            PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            continue;
        }
        break;
    }
    ok(Wait == WAIT_OBJECT_0, "the other process did not finish\n");
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    GetExitCodeProcess(Pi.hProcess, &Code);
    ok(Code == 0, "the other process could not take the DC\n");
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return Code == 0;
}

static void ChildMain(HWND hwnd)
{
    HDC hdc = GetDC(hwnd);

    if (!hdc)
        ExitProcess(1);
    ReleaseDC(hwnd, hdc);
    ExitProcess(0);
}

static void RunArm(int Arm)
{
    HINSTANCE hInst = GetModuleHandleW(NULL);
    const WCHAR *ChildClass = (Arm == ARM_CLASS) ? L"RedirHeldDcClassDc" :
                              (Arm == ARM_OWN || Arm == ARM_RESHOW || Arm == ARM_FOREIGN) ? L"RedirHeldDcOwnDc" :
                              L"RedirHeldDcPlain";
    HWND hwndTop, hwndChild;
    HDC hdcHeld = NULL;
    RECT rc = { 0, 0, CW, CH };
    HBRUSH hbr;
    COLORREF c;
    int xIn = WX + CX + CW / 2, yIn = WY + CY + CH / 2;

    hwndTop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"RedirHeldDcTop", L"RedirHeldDc",
                              WS_POPUP | WS_CLIPCHILDREN, WX, WY, WCX, WCY, NULL, NULL, hInst, NULL);
    ok(hwndTop != NULL, "%s: CreateWindowExW failed: %lu\n", ArmName[Arm], GetLastError());
    if (!hwndTop)
        return;
    hwndChild = CreateWindowExW(0, ChildClass, NULL, WS_CHILD | WS_VISIBLE, CX, CY, CW, CH, hwndTop, NULL, hInst, NULL);
    ok(hwndChild != NULL, "%s: CreateWindowExW failed: %lu\n", ArmName[Arm], GetLastError());
    if (!hwndChild)
        goto Done;

    switch (Arm)
    {
        case ARM_OWN:
        case ARM_CACHE:
        case ARM_FOREIGN:
        case ARM_CLASS:
            hdcHeld = GetDC(hwndChild);
            break;
        case ARM_WINDOW:
            hdcHeld = GetWindowDC(hwndChild);
            break;
        default:
            break;
    }

    if (Arm == ARM_FOREIGN)
    {
        /* Shown without a paint: this thread takes no DC of it; the other process's GetDC makes its surface */
        SetWindowPos(hwndTop, NULL, 0, 0, 0, 0,
                     SWP_SHOWWINDOW | SWP_NOREDRAW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (!ForeignGetDC(hwndTop))
            goto Done;
        RedrawWindow(hwndTop, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    }
    else
    {
        ShowWindow(hwndTop, SW_SHOWNOACTIVATE);
        ValidateRect(hwndChild, NULL);
        UpdateWindow(hwndTop);
    }
    Pump(300);

    if (Arm == ARM_RESHOW)
    {
        /* Taken while the window has its surface; the window lets go of it and gets a new one */
        hdcHeld = GetDC(hwndChild);
        ShowWindow(hwndTop, SW_HIDE);
        Pump(100);
        ShowWindow(hwndTop, SW_SHOWNOACTIVATE);
        ValidateRect(hwndChild, NULL);
        UpdateWindow(hwndTop);
        Pump(300);
    }
    else if (Arm == ARM_CLASS)
    {
        /* A class DC is got for each use */
        ReleaseDC(hwndChild, hdcHeld);
        hdcHeld = GetDC(hwndChild);
    }
    ok(hdcHeld != NULL, "%s: no DC\n", ArmName[Arm]);
    if (!hdcHeld)
        goto Done;

    hbr = CreateSolidBrush(RED);
    FillRect(hdcHeld, &rc, hbr);
    DeleteObject(hbr);
    GdiFlush();
    Pump(300);
    c = ScreenPixel(xIn, yIn);
    ok(c == RED, "%s: the child shows %06lx for what the held DC drew\n", ArmName[Arm], c);
    c = ScreenPixel(WX + 8, WY + 8);
    ok(c == BLUE, "%s: the top-level window shows %06lx outside its child\n", ArmName[Arm], c);
    c = ScreenPixel(WX + CX + CW + 8, WY + CY + CH + 8);
    ok(c == BLUE, "%s: the top-level window shows %06lx past the child's corner\n", ArmName[Arm], c);

    /* The window grows: all of its surface is shown again */
    SetWindowPos(hwndTop, NULL, 0, 0, WCX + GROW, WCY + GROW, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump(300);
    c = ScreenPixel(xIn, yIn);
    ok(c == RED, "%s: the child shows %06lx for what the held DC drew after the window grew\n", ArmName[Arm], c);
    c = ScreenPixel(WX + WCX + GROW / 2, WY + WCY + GROW / 2);
    ok(c == BLUE, "%s: the window shows %06lx in the part that it gained\n", ArmName[Arm], c);

    /* What the held DC draws after the window grew reaches the screen too */
    hbr = CreateSolidBrush(BLUE);
    FillRect(hdcHeld, &rc, hbr);
    DeleteObject(hbr);
    GdiFlush();
    Pump(300);
    c = ScreenPixel(xIn, yIn);
    ok(c == BLUE, "%s: the child shows %06lx for what the held DC drew last\n", ArmName[Arm], c);

    ReleaseDC(hwndChild, hdcHeld);

Done:
    DestroyWindow(hwndTop);
    Pump(100);
}

START_TEST(RedirHeldDc)
{
    char **Argv;
    WNDCLASSW wc = { 0 };
    HDC hdcScreen;
    int Arm;

    if (winetest_get_mainargs(&Argv) >= 4 && !strcmp(Argv[2], "child"))
    {
        ChildMain((HWND)(ULONG_PTR)strtoul(Argv[3], NULL, 10));
        return;
    }

    hdcScreen = GetDC(NULL);
    if (GetDeviceCaps(hdcScreen, BITSPIXEL) < 24)
    {
        skip("screen has fewer than 24 bits per pixel\n");
        ReleaseDC(NULL, hdcScreen);
        return;
    }
    ReleaseDC(NULL, hdcScreen);

    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpfnWndProc = TopProc;
    wc.lpszClassName = L"RedirHeldDcTop";
    RegisterClassW(&wc);
    wc.lpfnWndProc = ChildProc;
    wc.lpszClassName = L"RedirHeldDcPlain";
    RegisterClassW(&wc);
    wc.style = CS_OWNDC;
    wc.lpszClassName = L"RedirHeldDcOwnDc";
    RegisterClassW(&wc);
    wc.style = CS_CLASSDC;
    wc.lpszClassName = L"RedirHeldDcClassDc";
    RegisterClassW(&wc);

    for (Arm = 0; Arm < ARM_COUNT; Arm++)
        RunArm(Arm);

    UnregisterClassW(L"RedirHeldDcClassDc", wc.hInstance);
    UnregisterClassW(L"RedirHeldDcOwnDc", wc.hInstance);
    UnregisterClassW(L"RedirHeldDcPlain", wc.hInstance);
    UnregisterClassW(L"RedirHeldDcTop", wc.hInstance);
}

/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that a process of a lower integrity level draws into keeps showing what that process drew
 *              when something that covered it goes away; a per-pixel-alpha popup over it has the window behind its
 *              transparent margin, not what lies below the window (window surfaces on amd64)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Chromium and Electron present the page of a browser window from a sandboxed process of low integrity level, and
 * their menus are layered popups with a transparent margin that the browser process presents with
 * UpdateLayeredWindow. This process (Medium or above) shows window C, and window A over it. A paints nothing by
 * itself. It takes one DC of A (the window gets a surface when it does), then a child of Low integrity level (a
 * duplicate of the caller's token lowered with SetTokenInformation, as in RedirIntegrity) fills A through
 * GetDC(A): that goes to the screen, not into any surface of A. After that:
 * - the screen shows A's colour where the child drew (A answers WM_PAINT, from then on, with its colour: a window that
 *   a process draws into on demand);
 * - a layered popup owned by A, shown over A with a transparent margin, shows A's colour in the margin and its own
 *   opaque white in the middle;
 * - when the popup is destroyed, A's colour is on the screen where it was, not the window C below A or black (the old
 *   surface of A, which the child never reached, would show that), and
 * - a second popup at the same place has the same margin.
 * An ellipse that the child draws in window D (a primitive without an exact rectangle) is in D's surface where it is
 * drawn; a WS_EX_TRANSPARENT window over D, which D's visible region leaves in, does not get its pixels into D's surface.
 * Without surfaces (i386) the rows hold as they are.
 */

#include "precomp.h"
#include <strsafe.h>

#define ACOLOUR RGB(0xC0, 0x30, 0x30)
#define CCOLOUR RGB(0x30, 0x40, 0xC8)

#define CX 100
#define CY 100
#define CW 420
#define CH 320
#define AX 160
#define AY 130
#define AW 300
#define AH 220
#define PX 220
#define PY 160
#define PW 140
#define PH 160
#define MARGIN 24

/* A repaints when it is asked to once its content is there, as an application does that draws from a compositor on demand */
static BOOL g_bRepaint;
/* WM_PAINT messages that A and the window B of the held-DC rows got (B never paints, A paints nothing until g_bRepaint) */
static HWND g_hwndA, g_hwndB;
static LONG g_cPaintA, g_cPaintB;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_ERASEBKGND:
            if (GetWindowLongW(hwnd, GWL_USERDATA) > 1)
            {
                RECT rc;
                HBRUSH hbr = CreateSolidBrush(GetWindowLongW(hwnd, GWL_USERDATA));

                GetClientRect(hwnd, &rc);
                FillRect((HDC)wParam, &rc, hbr);
                DeleteObject(hbr);
            }
            return 1;
        case WM_PAINT:
            if (hwnd == g_hwndA)
                g_cPaintA++;
            else if (hwnd == g_hwndB)
                g_cPaintB++;
            if (GetWindowLongW(hwnd, GWL_USERDATA) > 1)
            {
                /* The cover windows: their colour */
                PAINTSTRUCT ps;
                HBRUSH hbr = CreateSolidBrush(GetWindowLongW(hwnd, GWL_USERDATA));
                HDC hdc = BeginPaint(hwnd, &ps);

                FillRect(hdc, &ps.rcPaint, hbr);
                EndPaint(hwnd, &ps);
                DeleteObject(hbr);
                return 0;
            }
            if (GetWindowLongW(hwnd, GWL_USERDATA) == 1 && g_bRepaint)
            {
                PAINTSTRUCT ps;
                HBRUSH hbr = CreateSolidBrush(ACOLOUR);
                HDC hdc = BeginPaint(hwnd, &ps);

                FillRect(hdc, &ps.rcPaint, hbr);
                EndPaint(hwnd, &ps);
                DeleteObject(hbr);
                return 0;
            }
            /* Before that A paints nothing and asks for no DC: its content comes from the child, straight onto the screen */
            ValidateRect(hwnd, NULL);
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void Pump(DWORD ms)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < ms);
}

/* A pixel of the screen, layered windows included */
static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 1, 1);
    HGDIOBJ hOld = SelectObject(hdcMem, hbm);
    COLORREF c;

    PatBlt(hdcMem, 0, 0, 1, 1, BLACKNESS);
    BitBlt(hdcMem, 0, 0, 1, 1, hdcScreen, x, y, SRCCOPY | CAPTUREBLT);
    c = GetPixel(hdcMem, 0, 0);
    SelectObject(hdcMem, hOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return c;
}

/* The popup's content: opaque white in the middle, fully transparent (premultiplied zero) in the margin */
static BOOL PopupContent(HWND hwnd)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER) } };
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT Src = { 0, 0 }, Dst = { PX, PY };
    SIZE Size = { PW, PH };
    HDC hdcScreen = GetDC(NULL), hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm, hbmOld;
    PVOID Bits = NULL;
    BOOL Ret = FALSE;
    int x, y;

    bmi.bmiHeader.biWidth = PW;
    bmi.bmiHeader.biHeight = -PH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    hbmOld = SelectObject(hdc, hbm);
    if (Bits)
    {
        for (y = 0; y < PH; y++)
            for (x = 0; x < PW; x++)
                ((DWORD *)Bits)[y * PW + x] = (x >= MARGIN && x < PW - MARGIN && y >= MARGIN && y < PH - MARGIN) ? 0xFFFFFFFF : 0;
        Ret = UpdateLayeredWindow(hwnd, hdcScreen, &Dst, &Size, hdc, &Src, 0, &Blend, ULW_ALPHA);
    }
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    ReleaseDC(NULL, hdcScreen);
    return Ret;
}

static HWND ShowPopupEx(HWND hwndOwner, DWORD ExStyle)
{
    HWND hwnd = CreateWindowExW(ExStyle | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirLowDrawClass", L"", WS_POPUP,
                                PX, PY, PW, PH, hwndOwner, NULL, GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "CreateWindowExW of the popup failed (%lu)\n", GetLastError());
    if (hwnd)
    {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        Pump(50);
        ok(PopupContent(hwnd), "UpdateLayeredWindow failed (%lu)\n", GetLastError());
        Pump(200);
    }
    return hwnd;
}

static HWND ShowPopup(HWND hwndOwner)
{
    return ShowPopupEx(hwndOwner, 0);
}

/* Window B of the held-DC rows */
#define BX 520
#define BY 40
#define BW 200
#define BH 120
#define BCOLOUR RGB(0x20, 0xC0, 0x20)

/*
 * Child (Low) of the held-DC rows: argv[3] = hwnd of B (decimal), which is hidden. It takes a DC of B now and keeps it, shows a small
 * window that tells the parent it has it, waits until B is shown (the parent paints it meanwhile and its window gets a surface),
 * then draws through the DC it took while B was hidden.
 */
static void ChildHold(HWND hwndB)
{
    HDC hdc = GetDC(hwndB);
    HBRUSH hbr = CreateSolidBrush(BCOLOUR);
    HWND hwndReady;
    DWORD Start = GetTickCount();
    RECT rc;

    ok(hdc != NULL, "child: GetDC of the hidden window failed (%lu)\n", GetLastError());
    hwndReady = CreateWindowExW(0, L"STATIC", L"RLDREADY", WS_POPUP | WS_VISIBLE, 0, 0, 8, 8, NULL, NULL, GetModuleHandleW(NULL), NULL);
    while (!IsWindowVisible(hwndB) && GetTickCount() - Start < 20000)
        Pump(20);
    Pump(600);
    if (hdc)
    {
        GetClientRect(hwndB, &rc);
        FillRect(hdc, &rc, hbr);
        ReleaseDC(hwndB, hdc);
    }
    DeleteObject(hbr);
    if (hwndReady)
        DestroyWindow(hwndReady);
}

/* Window D of the transparent-window rows, the WS_EX_TRANSPARENT window T over its right part, and the ellipse the child draws in D's left part */
#define DX 540
#define DY 220
#define DW 180
#define DH 120
#define DCOLOUR RGB(0xE0, 0xD0, 0x40)
#define TX (DX + 100)
#define TY (DY - 20)
#define TW 60
#define TH (DH + 40)
#define TCOLOUR RGB(0x40, 0xD0, 0xE0)
#define ECOLOUR RGB(0x80, 0x10, 0x80)
#define EX 10
#define EY 30
#define EW 60
#define EH 60

/*
 * Child (Low) of the transparent-window rows: argv[3] = hwnd of D (decimal). A filled ellipse without outline in D's left
 * part, away from T: a primitive that does not give the exact rectangle it writes (the DC's whole clip bounds count as
 * drawn).
 */
static void ChildEllipse(HWND hwndD)
{
    HDC hdc = GetDC(hwndD);
    HBRUSH hbr = CreateSolidBrush(ECOLOUR);
    HGDIOBJ hOldBrush, hOldPen;

    ok(hdc != NULL, "child: GetDC of window D failed (%lu)\n", GetLastError());
    if (hdc)
    {
        hOldBrush = SelectObject(hdc, hbr);
        hOldPen = SelectObject(hdc, GetStockObject(NULL_PEN));
        ok(Ellipse(hdc, EX, EY, EX + EW, EY + EH), "child: Ellipse failed (%lu)\n", GetLastError());
        SelectObject(hdc, hOldPen);
        SelectObject(hdc, hOldBrush);
        ReleaseDC(hwndD, hdc);
    }
    DeleteObject(hbr);
}

/* A pixel of the window's content through PrintWindow with PW_RENDERFULLCONTENT (its surface); FALSE when that fails */
static BOOL ContentPixel(HWND hwnd, int cx, int cy, int x, int y, COLORREF *pc)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, cx, cy);
    HGDIOBJ hOld = SelectObject(hdcMem, hbm);
    BOOL Ret;

    PatBlt(hdcMem, 0, 0, cx, cy, BLACKNESS);
    Ret = PrintWindow(hwnd, hdcMem, 2);
    *pc = GetPixel(hdcMem, x, y);
    SelectObject(hdcMem, hOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return Ret;
}

/* Child (Low): argv[3] = hwnd of A (decimal) */
static void Child(HWND hwndA)
{
    HDC hdc = GetDC(hwndA);
    HBRUSH hbr = CreateSolidBrush(ACOLOUR);
    RECT rc;

    ok(hdc != NULL, "child: GetDC of the window failed (%lu)\n", GetLastError());
    if (hdc)
    {
        GetClientRect(hwndA, &rc);
        FillRect(hdc, &rc, hbr);
        ReleaseDC(hwndA, hdc);
    }
    DeleteObject(hbr);
}

static BOOL LoweredToken(PHANDLE Out)
{
    SID_IDENTIFIER_AUTHORITY LabelAuth = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL Label;
    HANDLE Token;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Token))
        return FALSE;
    Ret = DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, Out);
    CloseHandle(Token);
    if (!Ret)
        return FALSE;
    InitializeSid((PSID)Sid, &LabelAuth, 1);
    *GetSidSubAuthority((PSID)Sid, 0) = SECURITY_MANDATORY_LOW_RID;
    Label.Label.Sid = (PSID)Sid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Ret = SetTokenInformation(*Out, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid((PSID)Sid));
    if (!Ret)
        CloseHandle(*Out);
    return Ret;
}

/* Starts a copy of this program as the Low child in the given mode on a window; FALSE (skipped) when that is not possible */
static BOOL StartChild(HANDLE Low, const WCHAR *Mode, HWND hwnd, PROCESS_INFORMATION *Pi)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH * 2];
    STARTUPINFOW Startup = {sizeof(Startup)};

    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" RedirLowDraw %s %lu", Path, Mode, (ULONG)(ULONG_PTR)hwnd);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    return CreateProcessAsUserW(Low, Path, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, Pi);
}

/* Waits for the child to finish (dispatching messages) and returns its exit code, or 0xFFFF when it did not finish */
static DWORD WaitChild(PROCESS_INFORMATION *Pi)
{
    DWORD Wait, Code = 1;
    MSG msg;

    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Pi->hProcess, FALSE, 30000, QS_ALLINPUT);
        if (Wait == WAIT_OBJECT_0 + 1)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            continue;
        }
        break;
    }
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(Pi->hProcess, 1);
        Code = 0xFFFF;
    }
    else
    {
        GetExitCodeProcess(Pi->hProcess, &Code);
    }
    CloseHandle(Pi->hProcess);
    CloseHandle(Pi->hThread);
    return Code;
}

static DWORD LevelOf(void)
{
    BYTE Buffer[256];
    HANDLE Token;
    DWORD Length, Level = 0;
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
            Level = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
        CloseHandle(Token);
    }
    return Level;
}

/* A point of the popup's margin, one of its middle, and one of A that no popup covers */
#define MARGIN_X (PX + 6)
#define MARGIN_Y (PY + PH / 2)
#define MIDDLE_X (PX + PW / 2)
#define MIDDLE_Y (PY + PH / 2)
#define OUTSIDE_X (AX + AW - 10)
#define OUTSIDE_Y (AY + AH - 10)

/* The Low process fills a window that UpdateLayeredWindow gave its content: that shows nothing, the content stays */
static void Test_LayeredContent(HANDLE Low)
{
    HWND hwndP = ShowPopup(NULL);
    PROCESS_INFORMATION Pi;
    DWORD Failures;
    COLORREF c;
    int i;

    if (!hwndP)
        return;
    for (i = 0; i < 2; i++)
    {
        if (!StartChild(Low, L"child", hwndP, &Pi))
        {
            skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
            break;
        }
        Failures = WaitChild(&Pi);
        ok(Failures == 0, "layered: the child reported %lu failures\n", Failures);
        Pump(200);
        c = ScreenPixel(MIDDLE_X, MIDDLE_Y);
        ok(c == RGB(255, 255, 255), "layered, round %d: middle %08lx after the child drew, expected its content, white\n", i, c);
        c = ScreenPixel(MARGIN_X, MARGIN_Y);
        ok(c == CCOLOUR, "layered, round %d: margin %08lx after the child drew, expected window C, %08lx\n", i, c, CCOLOUR);
        /* All of it is drawn again */
        ShowWindow(hwndP, SW_HIDE);
        Pump(100);
        ShowWindow(hwndP, SW_SHOWNOACTIVATE);
        Pump(200);
        c = ScreenPixel(MIDDLE_X, MIDDLE_Y);
        ok(c == RGB(255, 255, 255), "layered, round %d: middle %08lx when shown again, expected its content, white\n", i, c);
        c = ScreenPixel(MARGIN_X, MARGIN_Y);
        ok(c == CCOLOUR, "layered, round %d: margin %08lx when shown again, expected window C, %08lx\n", i, c, CCOLOUR);
    }
    DestroyWindow(hwndP);
    Pump(200);
}

/*
 * Window S over window C never paints. The Low process fills it, then a popup with a transparent margin comes over it: the
 * margin shows what the process drew. S has WS_EX_TRANSPARENT from the start, or gets it after it was drawn into.
 */
static void Test_SeeThrough(HANDLE Low, BOOL bLater)
{
    const char *What = bLater ? "made see-through later" : "see-through";
    PROCESS_INFORMATION Pi;
    HWND hwndS, hwndP;
    DWORD Failures;
    COLORREF c;
    HDC hdc;

    hwndS = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | (bLater ? 0 : WS_EX_TRANSPARENT), L"RedirLowDrawClass", L"S", WS_POPUP,
                            AX, AY, AW, AH, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndS != NULL, "CreateWindowExW of S failed (%lu)\n", GetLastError());
    if (!hwndS)
        return;
    ShowWindow(hwndS, SW_SHOWNA);
    Pump(100);
    /* Its first DC: its surface */
    hdc = GetDC(hwndS);
    if (hdc)
    {
        PatBlt(hdc, 0, 0, 2, 2, BLACKNESS);
        ReleaseDC(hwndS, hdc);
    }
    Pump(100);
    if (!StartChild(Low, L"child", hwndS, &Pi))
    {
        skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
        DestroyWindow(hwndS);
        return;
    }
    Failures = WaitChild(&Pi);
    ok(Failures == 0, "%s: the child reported %lu failures\n", What, Failures);
    Pump(200);
    if (bLater)
    {
        SetWindowLongW(hwndS, GWL_EXSTYLE, GetWindowLongW(hwndS, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        Pump(100);
    }
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "%s: %08lx after the child drew, expected %08lx\n", What, c, ACOLOUR);

    hwndP = ShowPopup(NULL);
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "%s: popup margin %08lx, expected the child's draw, %08lx (window C is %08lx)\n", What, c, ACOLOUR, CCOLOUR);
    if (hwndP)
        DestroyWindow(hwndP);
    Pump(200);
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "%s: %08lx after the popup was destroyed, expected %08lx\n", What, c, ACOLOUR);
    DestroyWindow(hwndS);
    Pump(200);
}

/*
 * The Low process draws into window S while a popup that lets the mouse through (WS_EX_TRANSPARENT) is over it: the popup's
 * transparent margin shows the drawing. A fill leaves its opaque middle as it is, and stays in S when the popup goes. With
 * bLater the popup gets the style after its content.
 */
static void Test_UnderClickThrough(HANDLE Low, BOOL bEllipse, BOOL bLater)
{
    const char *What = bEllipse ? "ellipse under a popup" : bLater ? "fill under a popup, style set later" : "fill under a popup";
    COLORREF Drawn = bEllipse ? ECOLOUR : ACOLOUR;
    int x = MARGIN_X, y = bEllipse ? AY + EY + EH / 2 : MARGIN_Y;
    PROCESS_INFORMATION Pi;
    HWND hwndS, hwndP;
    DWORD Failures;
    COLORREF c;

    hwndS = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirLowDrawClass", L"S", WS_POPUP, AX, AY, AW, AH,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndS != NULL, "CreateWindowExW of S failed (%lu)\n", GetLastError());
    if (!hwndS)
        return;
    SetWindowLongW(hwndS, GWL_USERDATA, DCOLOUR);
    ShowWindow(hwndS, SW_SHOWNA);
    Pump(100);
    hwndP = ShowPopupEx(NULL, bLater ? 0 : WS_EX_TRANSPARENT);
    if (bLater)
    {
        SetWindowLongW(hwndP, GWL_EXSTYLE, GetWindowLongW(hwndP, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        Pump(100);
    }
    c = ScreenPixel(x, y);
    ok(c == DCOLOUR, "%s: margin %08lx, expected S, %08lx\n", What, c, DCOLOUR);
    if (!StartChild(Low, bEllipse ? L"ellipse" : L"child", hwndS, &Pi))
    {
        skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
    }
    else
    {
        Failures = WaitChild(&Pi);
        ok(Failures == 0, "%s: the child reported %lu failures\n", What, Failures);
        Pump(300);
        c = ScreenPixel(x, y);
        ok(c == Drawn, "%s: margin %08lx after the child drew, expected its draw, %08lx\n", What, c, Drawn);
        c = ScreenPixel(MIDDLE_X, MIDDLE_Y);
        ok(c == RGB(255, 255, 255), "%s: the popup's middle %08lx after the child drew, expected white\n", What, c);
        ShowWindow(hwndP, SW_HIDE);
        Pump(300);
        if (!bEllipse)
        {
            c = ScreenPixel(x, y);
            ok(c == Drawn, "%s: %08lx when the popup is gone, expected the draw, %08lx\n", What, c, Drawn);
        }
    }
    if (hwndP)
        DestroyWindow(hwndP);
    DestroyWindow(hwndS);
    Pump(200);
}

START_TEST(RedirLowDraw)
{
    char **Argv;
    WNDCLASSW wc = { 0 };
    HWND hwndC, hwndA, hwndP, hwndB;
    HANDLE Low = NULL;
    WCHAR Path[MAX_PATH], Command[MAX_PATH * 2];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Pi;
    HDC hdc;
    MSG msg;
    DWORD Wait, Code = 1;
    COLORREF c;
    BOOL bSurfaces = FALSE;

    if (winetest_get_mainargs(&Argv) >= 4 && !strcmp(Argv[2], "child"))
    {
        Child((HWND)(ULONG_PTR)strtoul(Argv[3], NULL, 10));
        return;
    }
    if (winetest_get_mainargs(&Argv) >= 4 && !strcmp(Argv[2], "hold"))
    {
        ChildHold((HWND)(ULONG_PTR)strtoul(Argv[3], NULL, 10));
        return;
    }
    if (winetest_get_mainargs(&Argv) >= 4 && !strcmp(Argv[2], "ellipse"))
    {
        ChildEllipse((HWND)(ULONG_PTR)strtoul(Argv[3], NULL, 10));
        return;
    }

    if (LevelOf() < SECURITY_MANDATORY_MEDIUM_RID)
    {
        skip("the test needs a caller at Medium or above\n");
        return;
    }

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"RedirLowDrawClass";
    RegisterClassW(&wc);
    hwndC = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"C", WS_POPUP | WS_VISIBLE, CX, CY, CW, CH, NULL, NULL, wc.hInstance, NULL);
    SetWindowLongW(hwndC, GWL_USERDATA, CCOLOUR);
    hwndA = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"A", WS_POPUP | WS_VISIBLE, AX, AY, AW, AH, NULL, NULL, wc.hInstance, NULL);
    ok(hwndC && hwndA, "windows not created\n");
    g_hwndA = hwndA;
    if (hwndA)
        SetWindowLongW(hwndA, GWL_USERDATA, 1);   /* A: answers WM_PAINT with its colour once g_bRepaint is set */
    if (!hwndC || !hwndA)
        goto cleanup;
    RedrawWindow(hwndC, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    Pump(300);

    /* A's surface (amd64) is made by its first DC: from what the screen shows there, window C */
    hdc = GetDC(hwndA);
    ok(hdc != NULL, "GetDC failed\n");
    if (hdc)
    {
        PatBlt(hdc, 0, 0, 2, 2, BLACKNESS);
        ReleaseDC(hwndA, hdc);
    }
    Pump(100);
    c = ScreenPixel(OUTSIDE_X, OUTSIDE_Y);
    trace("before the child: A shows %08lx (C's colour is %08lx)\n", c, CCOLOUR);

    /* Whether windows have surfaces here (PrintWindow with PW_RENDERFULLCONTENT works exactly then, for C that nobody drew into): without them what is uncovered gets WM_PAINT */
    {
        HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
        HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 8, 8), hbmOld = SelectObject(hdcMem, hbm);

        bSurfaces = PrintWindow(hwndC, hdcMem, 2);
        SelectObject(hdcMem, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdcMem);
        ReleaseDC(NULL, hdcScreen);
        trace("windows have surfaces: %d\n", bSurfaces);
    }

    if (!LoweredToken(&Low))
    {
        skip("no lowered token (%lu)\n", GetLastError());
        goto cleanup;
    }
    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" RedirLowDraw child %lu", Path, (ULONG)(ULONG_PTR)hwndA);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessAsUserW(Low, Path, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Pi))
    {
        skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
        goto cleanup;
    }
    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Pi.hProcess, FALSE, 30000, QS_ALLINPUT);
        if (Wait == WAIT_OBJECT_0 + 1)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            continue;
        }
        break;
    }
    ok(Wait == WAIT_OBJECT_0, "the child did not finish\n");
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    GetExitCodeProcess(Pi.hProcess, &Code);
    ok(Code == 0, "the child reported %lu failures\n", Code);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    Pump(200);

    c = ScreenPixel(OUTSIDE_X, OUTSIDE_Y);
    ok(c == ACOLOUR, "A after the child drew: %08lx, expected %08lx\n", c, ACOLOUR);

    /*
     * What the child drew stays when the window is covered and uncovered, with no WM_PAINT (A still paints nothing): the
     * draw is in the window's surface too (a Low-integrity draw behaves like an equal-integrity one, as measured)
     */
    {
        HWND hwndX;
        LONG cPaintBefore = g_cPaintA;

        hwndX = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"X", WS_POPUP | WS_VISIBLE, AX + AW - 80, AY + AH - 80, 160, 160,
                                NULL, NULL, wc.hInstance, NULL);
        SetWindowLongW(hwndX, GWL_USERDATA, CCOLOUR);
        RedrawWindow(hwndX, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        Pump(300);
        c = ScreenPixel(OUTSIDE_X, OUTSIDE_Y);
        ok(c == CCOLOUR, "the cover window is not on the screen: %08lx\n", c);
        DestroyWindow(hwndX);
        Pump(300);
        c = ScreenPixel(OUTSIDE_X, OUTSIDE_Y);
        if (bSurfaces)
        {
            ok(c == ACOLOUR, "A where it was covered and uncovered again: %08lx, expected the child's draw, %08lx\n", c, ACOLOUR);
            ok(g_cPaintA == cPaintBefore, "A got %ld WM_PAINT for the cover and uncover, expected none\n", g_cPaintA - cPaintBefore);
        }
    }

    /* From now on A answers WM_PAINT with its colour (without surfaces it must paint what the cover and uncover left blank) */
    g_bRepaint = TRUE;
    RedrawWindow(hwndA, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    Pump(100);

    /*
     * PrintWindow with PW_RENDERFULLCONTENT (2) of a window that has a surface works (window C, nobody drew into it:
     * it works exactly when windows have surfaces). A has none now: the call must still be accepted and show A.
     */
    {
        HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
        HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, AW, AH), hbmOld = SelectObject(hdcMem, hbm);
        BOOL RetC, RetA;

        PatBlt(hdcMem, 0, 0, AW, AH, BLACKNESS);
        RetC = PrintWindow(hwndC, hdcMem, 2);
        PatBlt(hdcMem, 0, 0, AW, AH, BLACKNESS);
        RetA = PrintWindow(hwndA, hdcMem, 2);
        trace("PrintWindow(PW_RENDERFULLCONTENT): C %d, A %d\n", RetC, RetA);
        if (RetC)
        {
            ok(RetA, "PrintWindow with PW_RENDERFULLCONTENT of the window a lower process drew into failed (%lu)\n", GetLastError());
            if (RetA)
            {
                c = GetPixel(hdcMem, OUTSIDE_X - AX, OUTSIDE_Y - AY);
                ok(c == ACOLOUR, "PrintWindow with PW_RENDERFULLCONTENT of A: %08lx, expected %08lx\n", c, ACOLOUR);
            }
        }
        SelectObject(hdcMem, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdcMem);
        ReleaseDC(NULL, hdcScreen);
    }

    /* The first popup */
    hwndP = ShowPopup(hwndA);
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "popup margin: %08lx, expected the window behind it, %08lx (window C is %08lx)\n", c, ACOLOUR, CCOLOUR);
    c = ScreenPixel(MIDDLE_X, MIDDLE_Y);
    ok(c == RGB(255, 255, 255), "popup middle: %08lx, expected white\n", c);
    c = ScreenPixel(OUTSIDE_X, OUTSIDE_Y);
    ok(c == ACOLOUR, "A outside the popup while it is shown: %08lx, expected %08lx\n", c, ACOLOUR);
    if (hwndP)
        DestroyWindow(hwndP);
    Pump(300);
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "A where the popup was, after it was destroyed: %08lx, expected %08lx (window C is %08lx)\n", c, ACOLOUR, CCOLOUR);
    c = ScreenPixel(MIDDLE_X, MIDDLE_Y);
    ok(c == ACOLOUR, "A in the middle of where the popup was: %08lx, expected %08lx\n", c, ACOLOUR);

    /* A second popup over the same place: the margin is the window again */
    hwndP = ShowPopup(hwndA);
    c = ScreenPixel(MARGIN_X, MARGIN_Y);
    ok(c == ACOLOUR, "second popup margin: %08lx, expected %08lx (window C is %08lx)\n", c, ACOLOUR, CCOLOUR);
    if (hwndP)
        DestroyWindow(hwndP);
    Pump(200);

    /*
     * A DC that the Low process took while window B was hidden, and holds: B is shown and painted afterwards (its window gets
     * a surface now), then the process draws through that DC. The draw is on the screen and stays after a cover and uncover.
     */
    {
        PROCESS_INFORMATION PiHold;
        HWND hwndReady = NULL, hwndX;
        DWORD Start, Failures;
        LONG cPaintBefore;

        hwndB = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"B", WS_POPUP, BX, BY, BW, BH, NULL, NULL, wc.hInstance, NULL);
        g_hwndB = hwndB;
        ok(hwndB != NULL, "CreateWindowExW of B failed (%lu)\n", GetLastError());
        if (hwndB && StartChild(Low, L"hold", hwndB, &PiHold))
        {
            Start = GetTickCount();
            while (!(hwndReady = FindWindowW(L"STATIC", L"RLDREADY")) && GetTickCount() - Start < 20000)
                Pump(20);
            ok(hwndReady != NULL, "the child did not take its DC of the hidden window\n");
            ShowWindow(hwndB, SW_SHOWNA);
            Pump(200);
            /* B's own first DC: its surface */
            hdc = GetDC(hwndB);
            if (hdc)
            {
                PatBlt(hdc, 0, 0, 2, 2, BLACKNESS);
                ReleaseDC(hwndB, hdc);
            }
            Failures = WaitChild(&PiHold);
            ok(Failures == 0, "the child of the held DC reported %lu failures\n", Failures);
            Pump(200);
            c = ScreenPixel(BX + BW / 2, BY + BH / 2);
            ok(c == BCOLOUR, "B after the held DC drew: %08lx, expected %08lx\n", c, BCOLOUR);

            cPaintBefore = g_cPaintB;
            hwndX = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"X", WS_POPUP | WS_VISIBLE, BX + BW / 2 - 40, BY + BH / 2 - 30, 80, 60,
                                    NULL, NULL, wc.hInstance, NULL);
            SetWindowLongW(hwndX, GWL_USERDATA, CCOLOUR);
            RedrawWindow(hwndX, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            Pump(300);
            DestroyWindow(hwndX);
            Pump(300);
            c = ScreenPixel(BX + BW / 2, BY + BH / 2);
            if (bSurfaces)
            {
                ok(c == BCOLOUR, "B (held DC) after it was covered and uncovered: %08lx, expected %08lx\n", c, BCOLOUR);
                ok(g_cPaintB == cPaintBefore, "B got %ld WM_PAINT for the cover and uncover, expected none\n", g_cPaintB - cPaintBefore);
            }
        }
        else if (hwndB)
        {
            skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
        }
        if (hwndB)
            DestroyWindow(hwndB);
    }

    /*
     * Window D (painted with its colour, so its surface holds that colour), and over its right part a WS_EX_TRANSPARENT window
     * T of another colour, which D's visible region does not take out. The Low process draws an ellipse in D's left part,
     * away from T. Where the ellipse is, the draw is in D's surface; under T, the surface does not take T's pixels.
     */
    {
        PROCESS_INFORMATION PiShape;
        HWND hwndD, hwndT;
        DWORD Failures;

        hwndD = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"D", WS_POPUP, DX, DY, DW, DH, NULL, NULL, wc.hInstance, NULL);
        ok(hwndD != NULL, "CreateWindowExW of D failed (%lu)\n", GetLastError());
        if (hwndD)
        {
            SetWindowLongW(hwndD, GWL_USERDATA, DCOLOUR);
            ShowWindow(hwndD, SW_SHOWNA);
            RedrawWindow(hwndD, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            Pump(200);
        }
        hwndT = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, wc.lpszClassName, L"T", WS_POPUP, TX, TY, TW, TH,
                                NULL, NULL, wc.hInstance, NULL);
        ok(hwndT != NULL, "CreateWindowExW of T failed (%lu)\n", GetLastError());
        if (hwndT)
        {
            SetWindowLongW(hwndT, GWL_USERDATA, TCOLOUR);
            ShowWindow(hwndT, SW_SHOWNA);
            RedrawWindow(hwndT, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            Pump(200);
        }
        if (hwndD && hwndT)
        {
            c = ScreenPixel(TX + TW / 2, DY + 20);
            ok(c == TCOLOUR, "T over D: %08lx, expected %08lx\n", c, TCOLOUR);
            c = ScreenPixel(DX + 20, DY + 20);
            ok(c == DCOLOUR, "D: %08lx, expected %08lx\n", c, DCOLOUR);

            if (StartChild(Low, L"ellipse", hwndD, &PiShape))
            {
                Failures = WaitChild(&PiShape);
                ok(Failures == 0, "the child of the ellipse reported %lu failures\n", Failures);
                Pump(200);
                c = ScreenPixel(DX + EX + EW / 2, DY + EY + EH / 2);
                ok(c == ECOLOUR, "the ellipse on the screen: %08lx, expected %08lx\n", c, ECOLOUR);
                c = ScreenPixel(TX + TW / 2, DY + 20);
                ok(c == TCOLOUR, "T over D after the ellipse: %08lx, expected %08lx\n", c, TCOLOUR);

                if (bSurfaces)
                {
                    if (ContentPixel(hwndD, DW, DH, EX + EW / 2, EY + EH / 2, &c))
                    {
                        ok(c == ECOLOUR, "D's content where the ellipse is: %08lx, expected %08lx\n", c, ECOLOUR);
                        ContentPixel(hwndD, DW, DH, TX + TW / 2 - DX, 20, &c);
                        ok(c != TCOLOUR, "D's content under T: %08lx, the transparent window's pixels\n", c);
                        trace("D's content under T: %08lx (D's colour is %08lx)\n", c, DCOLOUR);
                    }
                    else
                    {
                        ok(FALSE, "PrintWindow with PW_RENDERFULLCONTENT of D failed (%lu)\n", GetLastError());
                    }
                }
            }
            else
            {
                skip("CreateProcessAsUser failed (%lu)\n", GetLastError());
            }
        }
        if (hwndT)
            DestroyWindow(hwndT);
        if (hwndD)
            DestroyWindow(hwndD);
    }

    /* Without A: window C is what is below */
    if (bSurfaces)
    {
        ShowWindow(hwndA, SW_HIDE);
        Pump(200);
        Test_SeeThrough(Low, FALSE);
        Test_SeeThrough(Low, TRUE);
        Test_LayeredContent(Low);
        Test_UnderClickThrough(Low, FALSE, FALSE);
        Test_UnderClickThrough(Low, FALSE, TRUE);
        Test_UnderClickThrough(Low, TRUE, FALSE);
    }

cleanup:
    if (Low)
        CloseHandle(Low);
    if (hwndA)
        DestroyWindow(hwndA);
    if (hwndC)
        DestroyWindow(hwndC);
}

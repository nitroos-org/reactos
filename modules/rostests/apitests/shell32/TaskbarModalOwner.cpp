/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test that a click on the taskbar button of the active window minimizes it and the next one brings it back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The owner of a modal dialog is disabled. Minimized, it ignores SC_RESTORE, and its dialog is hidden: only
 * ShowWindow brings both back. The window functions behave like that on Windows 10 too; the clicks need the
 * classic list of task buttons and are skipped where there is none.
 */

#include "shelltest.h"
#include <commctrl.h>

static const WCHAR s_szClassName[] = L"TaskbarModalOwnerTest";
static BOOL s_bIgnoreCommands;

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    /* Some programs do not pass the system commands on while a dialog is open */
    if (uMsg == WM_SYSCOMMAND && s_bIgnoreCommands && !IsWindowEnabled(hwnd))
        return 0;
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void Pump(DWORD dwMilliseconds)
{
    MSG msg;
    DWORD dwStart = GetTickCount();

    while (GetTickCount() - dwStart < dwMilliseconds)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
}

/* Wait until the window is minimized or not, then a little longer for what follows from it */
static BOOL WaitForIconic(HWND hwnd, BOOL bIconic, DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();

    while (!IsIconic(hwnd) != !bIconic && GetTickCount() - dwStart < dwMilliseconds)
        Pump(50);
    Pump(200);
    return !IsIconic(hwnd) == !bIconic;
}

static HWND CreateOwner(PCWSTR pszTitle)
{
    return CreateWindowW(s_szClassName, pszTitle, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 250,
                         NULL, NULL, GetModuleHandleW(NULL), NULL);
}

/* What a modal dialog does to its owner */
static HWND CreateDialogOf(HWND hwndOwner)
{
    HWND hwnd;

    EnableWindow(hwndOwner, FALSE);
    hwnd = CreateWindowW(s_szClassName, L"Modal", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, 150, 150, 200, 100,
                         hwndOwner, NULL, GetModuleHandleW(NULL), NULL);
    SetForegroundWindow(hwnd);
    return hwnd;
}

static void CloseDialogOf(HWND hwndOwner, HWND hwndDialog)
{
    EnableWindow(hwndOwner, TRUE);
    DestroyWindow(hwndDialog);
}

static void TestWindowFunctions(void)
{
    HWND hwndOwner, hwndDialog;

    hwndOwner = CreateOwner(L"Modal owner, functions");
    hwndDialog = CreateDialogOf(hwndOwner);
    Pump(200);

    ShowWindow(hwndOwner, SW_MINIMIZE);
    ok(IsIconic(hwndOwner), "The owner is not minimized\n");
    ok(!IsWindowVisible(hwndDialog), "The dialog of a minimized owner is visible\n");

    DefWindowProcW(hwndOwner, WM_SYSCOMMAND, SC_RESTORE, 0);
    Pump(200);
    ok(IsIconic(hwndOwner), "SC_RESTORE restored a disabled window\n");

    SetForegroundWindow(hwndOwner);
    Pump(200);
    ok(IsIconic(hwndOwner), "SetForegroundWindow restored a disabled window\n");

    SwitchToThisWindow(hwndOwner, TRUE);
    Pump(300);
    ok(IsIconic(hwndOwner), "SwitchToThisWindow restored a disabled window\n");
    ok(!IsWindowVisible(hwndDialog), "The dialog is visible\n");

    ShowWindowAsync(hwndOwner, SW_RESTORE);
    ok(WaitForIconic(hwndOwner, FALSE, 3000), "ShowWindowAsync did not restore the owner\n");
    ok(IsWindowVisible(hwndDialog), "The dialog did not come back with its owner\n");
    ok(!IsWindowEnabled(hwndOwner), "The owner is enabled\n");

    CloseDialogOf(hwndOwner, hwndDialog);
    DestroyWindow(hwndOwner);
}

static BOOL CALLBACK FindToolbarProc(HWND hwnd, LPARAM lParam)
{
    WCHAR szClass[64];

    if (!GetClassNameW(hwnd, szClass, _countof(szClass)) || wcscmp(szClass, L"MSTaskSwWClass"))
        return TRUE;

    *(HWND *)lParam = FindWindowExW(hwnd, NULL, L"ToolbarWindow32", NULL);
    return *(HWND *)lParam == NULL;
}

static HWND GetTaskToolbar(void)
{
    HWND hwndToolbar = NULL, hwndTray = FindWindowW(L"Shell_TrayWnd", NULL);

    if (hwndTray && IsWindowVisible(hwndTray))
        EnumChildWindows(hwndTray, FindToolbarProc, (LPARAM)&hwndToolbar);
    return hwndToolbar;
}

/* The centre of the last button: the one of the window that was shown last */
static BOOL GetLastButton(HWND hwndToolbar, INT nButtons, POINT *ppt)
{
    DWORD dwProcessId;
    HANDLE hProcess;
    RECT rc, *pRemote;
    BOOL bOk = FALSE;

    GetWindowThreadProcessId(hwndToolbar, &dwProcessId);
    hProcess = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, dwProcessId);
    if (!hProcess)
        return FALSE;

    pRemote = (RECT *)VirtualAllocEx(hProcess, NULL, sizeof(*pRemote), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (pRemote)
    {
        bOk = SendMessageW(hwndToolbar, TB_GETITEMRECT, nButtons - 1, (LPARAM)pRemote) &&
              ReadProcessMemory(hProcess, pRemote, &rc, sizeof(rc), NULL);
        VirtualFreeEx(hProcess, pRemote, 0, MEM_RELEASE);
    }
    CloseHandle(hProcess);
    if (!bOk)
        return FALSE;

    ppt->x = (rc.left + rc.right) / 2;
    ppt->y = (rc.top + rc.bottom) / 2;
    ClientToScreen(hwndToolbar, ppt);
    return WindowFromPoint(*ppt) == hwndToolbar;
}

static void Click(const POINT *ppt)
{
    INPUT Input[2];

    SetCursorPos(ppt->x, ppt->y);
    Pump(100);
    ZeroMemory(Input, sizeof(Input));
    Input[0].type = Input[1].type = INPUT_MOUSE;
    Input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    Input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, Input, sizeof(INPUT));
}

static BOOL WaitForButtonCount(HWND hwndToolbar, INT nButtons)
{
    DWORD dwStart = GetTickCount();

    while ((INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0) != nButtons)
    {
        if (GetTickCount() - dwStart >= 5000)
            return FALSE;
        Pump(100);
    }
    Pump(200);
    return TRUE;
}

static void TestClicks(HWND hwndToolbar, PCSTR pszWhat, BOOL bDialog, BOOL bIgnoreCommands)
{
    HWND hwndOwner, hwndDialog = NULL;
    INT nBefore, nButtons, i;
    DWORD dwStart;
    POINT pt;

    nBefore = (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    hwndOwner = CreateOwner(L"Modal owner, clicks");
    SetForegroundWindow(hwndOwner);
    if (bDialog)
        hwndDialog = CreateDialogOf(hwndOwner);
    s_bIgnoreCommands = bIgnoreCommands;

    dwStart = GetTickCount();
    do
    {
        Pump(200);
        nButtons = (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    } while (nButtons != nBefore + 1 && GetTickCount() - dwStart < 5000);

    if (nButtons != nBefore + 1 || !GetLastButton(hwndToolbar, nButtons, &pt))
    {
        skip("%s: the button of the window was not found\n", pszWhat);
    }
    else
    {
        for (i = 0; i < 2; i++)
        {
            /* The dialog counts as its owner: a click on the button of the active window minimizes it */
            Click(&pt);
            ok(WaitForIconic(hwndOwner, TRUE, 3000), "%s: not minimized in round %d\n", pszWhat, i);
            ok(!hwndDialog || !IsWindowVisible(hwndDialog), "%s: the dialog is visible in round %d\n", pszWhat, i);

            Click(&pt);
            ok(WaitForIconic(hwndOwner, FALSE, 3000), "%s: did not come back in round %d\n", pszWhat, i);
            ok(!hwndDialog || IsWindowVisible(hwndDialog), "%s: the dialog is hidden in round %d\n", pszWhat, i);
            ok(!!IsWindowEnabled(hwndOwner) == !bDialog,"%s: enabled state changed in round %d\n", pszWhat, i);
        }
    }

    s_bIgnoreCommands = FALSE;
    if (hwndDialog)
        CloseDialogOf(hwndOwner, hwndDialog);
    DestroyWindow(hwndOwner);

    dwStart = GetTickCount();
    while (SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0) != nBefore && GetTickCount() - dwStart < 5000)
        Pump(100);
}

/* The window of another thread, which handles its messages only as long as hStop is not set, and again after hGo */
typedef struct _OTHER_WINDOW
{
    HWND hwnd;
    HANDLE hReady, hStop, hStopped, hGo;
} OTHER_WINDOW;

static DWORD WINAPI OtherWindowThread(LPVOID lpParameter)
{
    OTHER_WINDOW *pOther = (OTHER_WINDOW *)lpParameter;

    pOther->hwnd = CreateOwner(L"Other window");
    SetEvent(pOther->hReady);
    while (WaitForSingleObject(pOther->hStop, 0) == WAIT_TIMEOUT)
        Pump(50);

    SetEvent(pOther->hStopped);
    WaitForSingleObject(pOther->hGo, 30000);
    while (IsWindow(pOther->hwnd))
    {
        Pump(50);
        if (WaitForSingleObject(pOther->hReady, 0) == WAIT_OBJECT_0)
            DestroyWindow(pOther->hwnd);
    }
    return 0;
}

static void TestClicksOnActive(HWND hwndToolbar, HWND hwndActive, INT nButtons, PCSTR pszWhat)
{
    POINT pt;
    INT i;

    if (!GetLastButton(hwndToolbar, nButtons, &pt))
    {
        skip("%s: the button of the active window was not found\n", pszWhat);
        return;
    }

    for (i = 0; i < 2; i++)
    {
        ok(GetForegroundWindow() == hwndActive, "%s: another window is the active one in round %d\n", pszWhat, i);
        Click(&pt);
        ok(WaitForIconic(hwndActive, TRUE, 3000), "%s: not minimized in round %d\n", pszWhat, i);
        Click(&pt);
        ok(WaitForIconic(hwndActive, FALSE, 3000), "%s: did not come back in round %d\n", pszWhat, i);
    }
}

/* A thread gets to the activation of its window only when another window is the active one again */
static void TestLateActivation(HWND hwndToolbar)
{
    OTHER_WINDOW Other;
    HWND hwndActive = NULL;
    HANDLE hThread;
    INT nBefore;

    nBefore = (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    ZeroMemory(&Other, sizeof(Other));
    Other.hReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    Other.hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    Other.hStopped = CreateEventW(NULL, TRUE, FALSE, NULL);
    Other.hGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, OtherWindowThread, &Other, 0, NULL);
    if (!hThread)
    {
        skip("CreateThread failed\n");
        goto Cleanup;
    }

    WaitForSingleObject(Other.hReady, 10000);
    if (WaitForButtonCount(hwndToolbar, nBefore + 1))
        hwndActive = CreateOwner(L"Active window");
    if (!hwndActive || !WaitForButtonCount(hwndToolbar, nBefore + 2))
    {
        skip("The buttons of the two windows were not found\n");
    }
    else
    {
        SetForegroundWindow(hwndActive);
        Pump(500);
        SetEvent(Other.hStop);
        WaitForSingleObject(Other.hStopped, 10000);
        SetForegroundWindow(Other.hwnd);
        SetForegroundWindow(hwndActive);
        Pump(300);
        SetEvent(Other.hGo);
        Pump(500);
        TestClicksOnActive(hwndToolbar, hwndActive, nBefore + 2, "Late activation");
    }

    SetEvent(Other.hStop);
    SetEvent(Other.hGo);
    SetEvent(Other.hReady);
    ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "The other thread did not end\n");
    CloseHandle(hThread);
    if (hwndActive)
        DestroyWindow(hwndActive);
    WaitForButtonCount(hwndToolbar, nBefore);

Cleanup:
    CloseHandle(Other.hReady);
    CloseHandle(Other.hStop);
    CloseHandle(Other.hStopped);
    CloseHandle(Other.hGo);
}

/* The active window stays the active one of the task bar when a window with an earlier button goes away */
static void TestEarlierWindowGone(HWND hwndToolbar)
{
    HWND hwndEarlier, hwndActive;
    INT nBefore;

    nBefore = (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    hwndEarlier = CreateOwner(L"Earlier window");
    if (WaitForButtonCount(hwndToolbar, nBefore + 1))
        hwndActive = CreateOwner(L"Active window");
    else
        hwndActive = NULL;

    if (!hwndActive || !WaitForButtonCount(hwndToolbar, nBefore + 2))
    {
        skip("The buttons of the two windows were not found\n");
    }
    else
    {
        SetForegroundWindow(hwndActive);
        Pump(300);
        DestroyWindow(hwndEarlier);
        hwndEarlier = NULL;

        if (WaitForButtonCount(hwndToolbar, nBefore + 1))
            TestClicksOnActive(hwndToolbar, hwndActive, nBefore + 1, "Earlier window gone");
        else
            skip("The button of the earlier window did not go away\n");
    }

    if (hwndEarlier)
        DestroyWindow(hwndEarlier);
    if (hwndActive)
        DestroyWindow(hwndActive);
    WaitForButtonCount(hwndToolbar, nBefore);
}

START_TEST(TaskbarModalOwner)
{
    WNDCLASSW wc;
    HWND hwndToolbar;
    POINT ptOld;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = s_szClassName;
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClassW failed\n");
        return;
    }

    TestWindowFunctions();

    hwndToolbar = GetTaskToolbar();
    if (!hwndToolbar)
    {
        skip("The list of the task buttons was not found\n");
    }
    else
    {
        GetCursorPos(&ptOld);
        TestClicks(hwndToolbar, "No dialog", FALSE, FALSE);
        TestClicks(hwndToolbar, "Dialog", TRUE, FALSE);
        TestClicks(hwndToolbar, "Dialog, commands ignored", TRUE, TRUE);
        TestEarlierWindowGone(hwndToolbar);
        TestLateActivation(hwndToolbar);
        SetCursorPos(ptOld.x, ptOld.y);
    }

    UnregisterClassW(s_szClassName, GetModuleHandleW(NULL));
}

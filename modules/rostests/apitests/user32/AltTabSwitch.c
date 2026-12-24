/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Alt+Tab and Alt+Esc are the user's: windows and CBT hooks have no say, posted keys do nothing
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* 15 typed chords: a run in which every one fails still ends well within the test time limit */
#define WAIT_MS 1500

static BOOL s_bEat;
static UINT s_cCommands;
static UINT s_cCbtCommands;
static HWND s_hWndClient;

static LRESULT CALLBACK
AltTabWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_SYSCOMMAND)
    {
        /* An Alt that is released alone would start the menu loop */
        if ((wParam & 0xfff0) == SC_KEYMENU)
            return 0;
        if ((wParam & 0xfff0) == SC_NEXTWINDOW || (wParam & 0xfff0) == SC_PREVWINDOW)
        {
            s_cCommands++;
            if (s_bEat)
                return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK
FrameWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_SYSCOMMAND && (wParam & 0xfff0) == SC_KEYMENU)
        return 0;
    return DefFrameProcW(hWnd, s_hWndClient, uMsg, wParam, lParam);
}

static LRESULT CALLBACK
MdiWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_SYSCOMMAND)
    {
        if ((wParam & 0xfff0) == SC_KEYMENU)
            return 0;
        if ((wParam & 0xfff0) == SC_NEXTWINDOW || (wParam & 0xfff0) == SC_PREVWINDOW)
            s_cCommands++;
    }
    return DefMDIChildProcW(hWnd, uMsg, wParam, lParam);
}

/* Refuses the switch commands, and counts how often it is asked */
static LRESULT CALLBACK
CbtProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HCBT_SYSCOMMAND && ((wParam & 0xfff0) == SC_NEXTWINDOW || (wParam & 0xfff0) == SC_PREVWINDOW))
    {
        s_cCbtCommands++;
        return 1;
    }
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static void
PumpMessages(DWORD Time)
{
    DWORD End = GetTickCount() + Time;
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    } while ((LONG)(End - GetTickCount()) > 0);
}

typedef struct
{
    BYTE Vk;
    BOOL bShift;
} CHORD;

static void
AddKey(INPUT *Input, UINT *pCount, WORD Vk, DWORD Flags)
{
    INPUT *Key = &Input[(*pCount)++];

    Key->type = INPUT_KEYBOARD;
    Key->ki.wVk = Vk;
    Key->ki.wScan = (WORD)MapVirtualKeyW(Vk, 0);
    Key->ki.dwFlags = Flags;
}

/* Presses and releases go in with one call: a run that is killed cannot leave Alt held down */
static BOOL
TypeChord(const CHORD *Chord)
{
    INPUT Input[6] = { { 0 } };
    UINT Count = 0;

    AddKey(Input, &Count, VK_MENU, 0);
    if (Chord->bShift)
        AddKey(Input, &Count, VK_SHIFT, 0);
    AddKey(Input, &Count, Chord->Vk, 0);
    AddKey(Input, &Count, Chord->Vk, KEYEVENTF_KEYUP);
    if (Chord->bShift)
        AddKey(Input, &Count, VK_SHIFT, KEYEVENTF_KEYUP);
    AddKey(Input, &Count, VK_MENU, KEYEVENTF_KEYUP);
    return SendInput(Count, Input, sizeof(Input[0])) == Count;
}

static BOOL
BringToFront(HWND hWndA, HWND hWndB, const char *Name)
{
    s_bEat = FALSE;
    SetForegroundWindow(hWndB);
    PumpMessages(100);
    SetForegroundWindow(hWndA);
    PumpMessages(100);
    /* A failure, not a skip: a run in which nothing was typed proves nothing */
    ok(GetForegroundWindow() == hWndA, "%s: the foreground was refused\n", Name);
    return GetForegroundWindow() == hWndA;
}

static void
TestSwitch(HWND hWndA, HWND hWndB, HWND hWndFocus, BOOL bEat, const CHORD *Chord, const char *Name)
{
    DWORD End;

    if (!BringToFront(hWndA, hWndB, Name))
        return;
    SetFocus(hWndFocus);
    PumpMessages(50);

    s_bEat = bEat;
    s_cCommands = 0;
    s_cCbtCommands = 0;
    ok(TypeChord(Chord), "%s: SendInput failed, error %lu\n", Name, GetLastError());

    End = GetTickCount() + WAIT_MS;
    do
    {
        PumpMessages(20);
    } while (GetForegroundWindow() == hWndA && (LONG)(End - GetTickCount()) > 0);
    PumpMessages(200);

    ok(GetForegroundWindow() != hWndA, "%s: did not switch\n", Name);
    /* The switch is not the window procedure's business: no WM_SYSCOMMAND arrives, passed on or not */
    ok(s_cCommands == 0, "%s: the procedure got the command %u times\n", Name, s_cCommands);
    ok(s_cCbtCommands == 0, "%s: the CBT hook was asked %u times\n", Name, s_cCbtCommands);
    s_bEat = FALSE;
}

/* A WM_SYSKEYDOWN that a program posts is no Alt+Tab of the user: nothing is switched and no command is sent */
static void
TestPosted(HWND hWndA, HWND hWndB, BYTE Vk, const char *Name)
{
    if (!BringToFront(hWndA, hWndB, Name))
        return;
    SetFocus(hWndA);
    PumpMessages(50);

    s_cCommands = 0;
    PostMessageW(hWndA, WM_SYSKEYDOWN, Vk, MAKELPARAM(1, KF_ALTDOWN));
    PostMessageW(hWndA, WM_KEYUP, VK_MENU, MAKELPARAM(1, KF_UP));
    PumpMessages(500);
    ok(GetForegroundWindow() == hWndA, "%s: switched\n", Name);
    ok(s_cCommands == 0, "%s: the procedure got the command %u times\n", Name, s_cCommands);
}

START_TEST(AltTabSwitch)
{
    static const CHORD Chords[] =
    {
        { VK_TAB, FALSE },
        { VK_ESCAPE, FALSE },
        { VK_TAB, TRUE }
    };
    static const char *const ChordNames[] = { "Alt+Tab", "Alt+Esc", "Alt+Shift+Tab" };
    WNDCLASSW wc = { 0 };
    HWND hWndA, hWndB, hWndChild, hWndFrame, hWndMdi;
    CLIENTCREATESTRUCT ccs = { NULL, 1000 };
    MDICREATESTRUCTW mcs = { L"AltTabSwitchMdi" };
    HHOOK hHook;
    char Name[64];
    UINT i;

    wc.lpfnWndProc = AltTabWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"AltTabSwitch";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    hWndB = CreateWindowW(L"AltTabSwitch", L"AltTabSwitch B", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                          420, 100, 300, 200, NULL, NULL, wc.hInstance, NULL);
    hWndA = CreateWindowW(L"AltTabSwitch", L"AltTabSwitch A", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                          100, 100, 300, 200, NULL, NULL, wc.hInstance, NULL);
    hWndChild = CreateWindowW(L"AltTabSwitch", NULL, WS_CHILD | WS_VISIBLE,
                              0, 0, 100, 60, hWndA, NULL, wc.hInstance, NULL);
    ok(hWndA && hWndB && hWndChild, "CreateWindowW failed, error %lu\n", GetLastError());

    if (hWndA && hWndB && hWndChild)
    {
        for (i = 0; i < _countof(Chords); i++)
        {
            sprintf(Name, "%s, passed on", ChordNames[i]);
            TestSwitch(hWndA, hWndB, hWndA, FALSE, &Chords[i], Name);
            sprintf(Name, "%s, kept by the window", ChordNames[i]);
            TestSwitch(hWndA, hWndB, hWndA, TRUE, &Chords[i], Name);
            sprintf(Name, "%s, kept by a child with the focus", ChordNames[i]);
            TestSwitch(hWndA, hWndB, hWndChild, TRUE, &Chords[i], Name);
        }

        hHook = SetWindowsHookExW(WH_CBT, CbtProc, NULL, GetCurrentThreadId());
        ok(hHook != NULL, "SetWindowsHookExW failed, error %lu\n", GetLastError());
        for (i = 0; i < _countof(Chords); i++)
        {
            sprintf(Name, "%s, refused by a CBT hook", ChordNames[i]);
            TestSwitch(hWndA, hWndB, hWndA, FALSE, &Chords[i], Name);
        }
        if (hHook)
            UnhookWindowsHookEx(hHook);

        TestPosted(hWndA, hWndB, VK_TAB, "posted Tab");
        TestPosted(hWndA, hWndB, VK_ESCAPE, "posted Esc");
    }

    /* An MDI child with the focus: Alt+Tab leaves the program and the documents stay as they are */
    wc.lpfnWndProc = FrameWndProc;
    wc.lpszClassName = L"AltTabSwitchFrame";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
    wc.lpfnWndProc = MdiWndProc;
    wc.lpszClassName = L"AltTabSwitchMdi";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
    hWndFrame = CreateWindowW(L"AltTabSwitchFrame", L"AltTabSwitch frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              100, 100, 300, 200, NULL, NULL, wc.hInstance, NULL);
    s_hWndClient = CreateWindowW(L"MDICLIENT", NULL, WS_CHILD | WS_VISIBLE, 0, 0, 280, 160,
                                 hWndFrame, (HMENU)1, wc.hInstance, &ccs);
    mcs.hOwner = wc.hInstance;
    mcs.cx = 150;
    mcs.cy = 80;
    mcs.szTitle = L"second";
    SendMessageW(s_hWndClient, WM_MDICREATE, 0, (LPARAM)&mcs);
    mcs.szTitle = L"first";
    hWndMdi = (HWND)SendMessageW(s_hWndClient, WM_MDICREATE, 0, (LPARAM)&mcs);
    ok(hWndFrame && s_hWndClient && hWndMdi, "CreateWindowW failed, error %lu\n", GetLastError());

    if (hWndFrame && hWndB && hWndMdi)
    {
        for (i = 0; i < _countof(Chords); i++)
        {
            SendMessageW(s_hWndClient, WM_MDIACTIVATE, (WPARAM)hWndMdi, 0);
            sprintf(Name, "%s, focus on an MDI child", ChordNames[i]);
            TestSwitch(hWndFrame, hWndB, hWndMdi, FALSE, &Chords[i], Name);
            ok((HWND)SendMessageW(s_hWndClient, WM_MDIGETACTIVE, 0, 0) == hWndMdi,
               "%s: another document became active\n", Name);
        }
    }

    if (hWndFrame)
        DestroyWindow(hWndFrame);
    if (hWndA)
        DestroyWindow(hWndA);
    if (hWndB)
        DestroyWindow(hWndB);
    UnregisterClassW(L"AltTabSwitch", wc.hInstance);
    UnregisterClassW(L"AltTabSwitchFrame", wc.hInstance);
    UnregisterClassW(L"AltTabSwitchMdi", wc.hInstance);
}

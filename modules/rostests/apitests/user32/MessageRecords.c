/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The members of the WINDOWPOS of WM_NCCALCSIZE and of the MSG given to message hooks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define WM_RECORD       (WM_APP + 7)
#define RECORD_WPARAM   ((WPARAM)0x12345678)
#define RECORD_LPARAM   ((LPARAM)0x0BADCAFE)
#define ESCAPE_LPARAM   ((LPARAM)0x00010001)
#define TIMER_GIVE_UP   1

static HWND s_hWnd;
static HHOOK s_hHook;
static int s_cCalc, s_cRecord, s_cEscape;
static WINDOWPOS s_Pos;
static MSG s_Record, s_Escape;

static LRESULT CALLBACK
RecordsProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_NCCALCSIZE && wParam && hWnd == s_hWnd && !s_cCalc++)
    {
        const WINDOWPOS *Pos = ((const NCCALCSIZE_PARAMS *)lParam)->lppos;

        s_Pos.hwnd = Pos->hwnd;
        s_Pos.x = Pos->x;
        s_Pos.y = Pos->y;
        s_Pos.cx = Pos->cx;
        s_Pos.cy = Pos->cy;
        s_Pos.flags = Pos->flags;
    }
    else if (uMsg == WM_TIMER && wParam == TIMER_GIVE_UP)
    {
        ok(0, "The menu did not end\n");
        KillTimer(hWnd, TIMER_GIVE_UP);
        EndMenu();
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void
KeepMessage(const MSG *Msg)
{
    MSG *Kept;

    if (Msg->hwnd != s_hWnd)
        return;
    if (Msg->message == WM_RECORD && !s_cRecord++)
        Kept = &s_Record;
    else if (Msg->message == WM_KEYDOWN && !s_cEscape++)
        Kept = &s_Escape;
    else
        return;

    Kept->message = Msg->message;
    Kept->wParam = Msg->wParam;
    Kept->lParam = Msg->lParam;
    Kept->time = Msg->time;
}

static LRESULT CALLBACK
GetMessageHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION)
        KeepMessage((const MSG *)lParam);
    return CallNextHookEx(s_hHook, Code, wParam, lParam);
}

static LRESULT CALLBACK
MenuFilterHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == MSGF_MENU)
        KeepMessage((const MSG *)lParam);
    return CallNextHookEx(s_hHook, Code, wParam, lParam);
}

static void
TestPosition(const char *Name, int x, int y, int cx, int cy, UINT Flags)
{
    s_cCalc = 0;
    ZeroMemory(&s_Pos, sizeof(s_Pos));
    ok(SetWindowPos(s_hWnd, NULL, x, y, cx, cy, Flags | SWP_NOZORDER | SWP_NOACTIVATE),
       "%s: SetWindowPos failed, error %lu\n", Name, GetLastError());
    ok(s_cCalc != 0, "%s: no WM_NCCALCSIZE\n", Name);
    if (!s_cCalc)
        return;

    ok(s_Pos.hwnd == s_hWnd, "%s: hwnd %p, expected %p\n", Name, s_Pos.hwnd, s_hWnd);
    if (!(Flags & SWP_NOMOVE))
        ok(s_Pos.x == x && s_Pos.y == y, "%s: position %d,%d, expected %d,%d\n", Name, s_Pos.x, s_Pos.y, x, y);
    if (!(Flags & SWP_NOSIZE))
        ok(s_Pos.cx == cx && s_Pos.cy == cy, "%s: size %d,%d, expected %d,%d\n", Name, s_Pos.cx, s_Pos.cy, cx, cy);
    ok((s_Pos.flags & (SWP_NOZORDER | SWP_FRAMECHANGED)) == (SWP_NOZORDER | (Flags & SWP_FRAMECHANGED)),
       "%s: flags 0x%x\n", Name, s_Pos.flags);
}

static void
CheckKept(const char *Name, const MSG *Kept, int Count, UINT Message, WPARAM wParam, LPARAM lParam,
          DWORD Before, DWORD After)
{
    ok(Count != 0, "%s: the hook did not get message 0x%x\n", Name, Message);
    if (!Count)
        return;
    ok(Kept->message == Message, "%s: message 0x%x, expected 0x%x\n", Name, Kept->message, Message);
    ok(Kept->wParam == wParam, "%s: wParam %p, expected %p\n", Name, (PVOID)Kept->wParam, (PVOID)wParam);
    ok(Kept->lParam == lParam, "%s: lParam %p, expected %p\n", Name, (PVOID)Kept->lParam, (PVOID)lParam);
    ok(Kept->time - Before <= After - Before, "%s: time %lu, posted between %lu and %lu\n",
       Name, Kept->time, Before, After);
}

static void
TestHooks(void)
{
    DWORD Before, After;
    HMENU hMenu;
    MSG Msg;

    /* A message taken by PeekMessage */
    s_cRecord = s_cEscape = 0;
    s_hHook = SetWindowsHookExW(WH_GETMESSAGE, GetMessageHook, NULL, GetCurrentThreadId());
    ok(s_hHook != NULL, "WH_GETMESSAGE: no hook, error %lu\n", GetLastError());
    Before = GetTickCount();
    ok(PostMessageW(s_hWnd, WM_RECORD, RECORD_WPARAM, RECORD_LPARAM), "PostMessageW failed\n");
    After = GetTickCount();
    ok(PeekMessageW(&Msg, s_hWnd, WM_RECORD, WM_RECORD, PM_REMOVE), "The message was not there\n");
    UnhookWindowsHookEx(s_hHook);
    CheckKept("WH_GETMESSAGE", &s_Record, s_cRecord, WM_RECORD, RECORD_WPARAM, RECORD_LPARAM, Before, After);

    /* Messages the loop of a menu takes: the Escape key ends it */
    hMenu = CreatePopupMenu();
    ok(hMenu != NULL && AppendMenuW(hMenu, MF_STRING, 1, L"Item"), "No menu, error %lu\n", GetLastError());
    s_cRecord = s_cEscape = 0;
    s_hHook = SetWindowsHookExW(WH_MSGFILTER, MenuFilterHook, NULL, GetCurrentThreadId());
    ok(s_hHook != NULL, "WH_MSGFILTER: no hook, error %lu\n", GetLastError());
    SetTimer(s_hWnd, TIMER_GIVE_UP, 5000, NULL);
    Before = GetTickCount();
    PostMessageW(s_hWnd, WM_RECORD, RECORD_WPARAM, RECORD_LPARAM);
    PostMessageW(s_hWnd, WM_KEYDOWN, VK_ESCAPE, ESCAPE_LPARAM);
    After = GetTickCount();
    TrackPopupMenu(hMenu, TPM_RETURNCMD, 200, 200, 0, s_hWnd, NULL);
    KillTimer(s_hWnd, TIMER_GIVE_UP);
    UnhookWindowsHookEx(s_hHook);
    DestroyMenu(hMenu);
    CheckKept("WH_MSGFILTER", &s_Record, s_cRecord, WM_RECORD, RECORD_WPARAM, RECORD_LPARAM, Before, After);
    CheckKept("WH_MSGFILTER key", &s_Escape, s_cEscape, WM_KEYDOWN, VK_ESCAPE, ESCAPE_LPARAM, Before, After);
}

START_TEST(MessageRecords)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = RecordsProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MessageRecords";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    s_hWnd = CreateWindowW(L"MessageRecords", L"MessageRecords", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, wc.hInstance, NULL);
    ok(s_hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (s_hWnd)
    {
        SetForegroundWindow(s_hWnd);
        TestPosition("move and size", 120, 130, 420, 310, 0);
        TestPosition("size", 0, 0, 380, 290, SWP_NOMOVE);
        TestPosition("frame", 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        TestHooks();
        DestroyWindow(s_hWnd);
    }
    UnregisterClassW(L"MessageRecords", wc.hInstance);
}

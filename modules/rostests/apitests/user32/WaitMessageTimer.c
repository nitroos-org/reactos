/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WaitMessage ends when a timer expires and leaves it a timer: KillTimer after it takes the message away
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * WM_TIMER is posted by GetMessage and PeekMessage, and KillTimer does not remove a message that is already posted.
 * WaitMessage reads no message, so an expired timer that is killed after the wait gives no WM_TIMER.
 */

#include "precomp.h"

#define ID_A 0x46
#define ID_B 0x47

static VOID CALLBACK TimerProc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
}

static VOID Drain(VOID)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

/* WM_TIMER messages in the queue, taken out; the last one in pMsg */
static INT TakeTimers(MSG *pMsg)
{
    MSG Msg;
    INT Count = 0;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
    {
        if (Msg.message == WM_TIMER)
        {
            *pMsg = Msg;
            Count++;
        }
        if (Count > 20)
            break;
    }
    return Count;
}

/* Waits with WaitMessage until a timer of this thread has expired (other messages are taken out) */
static BOOL WaitForTimer(VOID)
{
    INT i;

    for (i = 0; i < 50; i++)
    {
        if (!WaitMessage())
            return FALSE;
        if (HIWORD(GetQueueStatus(QS_ALLINPUT | QS_ALLPOSTMESSAGE)) & QS_TIMER)
            return TRUE;
        Drain();
    }
    return FALSE;
}

static VOID Test_Kill(HWND hwnd)
{
    MSG Msg;
    UINT_PTR Id;
    INT i, Found = 0;

    /* A program that does its idle work when a period without messages has passed */
    for (i = 0; i < 10; i++)
    {
        Drain();
        Id = SetTimer(hwnd, ID_A, 30, NULL);
        ok(Id != 0, "%d: SetTimer failed: %lu\n", i, GetLastError());
        ok(WaitMessage(), "%d: WaitMessage failed: %lu\n", i, GetLastError());
        ok(KillTimer(hwnd, hwnd ? ID_A : Id), "%d: KillTimer failed: %lu\n", i, GetLastError());
        Found += TakeTimers(&Msg);
    }
    ok(Found == 0, "%s: %d WM_TIMER after KillTimer, expected none\n", hwnd ? "window" : "thread", Found);
}

static VOID Test_Read(HWND hwnd, TIMERPROC Proc)
{
    MSG Msg;
    UINT_PTR Id;
    DWORD Start, Elapsed, Status;
    INT Count;

    Drain();
    ZeroMemory(&Msg, sizeof(Msg));
    Start = GetTickCount();
    Id = SetTimer(hwnd, ID_A, 100, Proc);
    ok(Id != 0, "SetTimer failed: %lu\n", GetLastError());
    ok(WaitForTimer(), "WaitMessage did not end with an expired timer\n");
    Elapsed = GetTickCount() - Start;
    ok(Elapsed >= 60 && Elapsed < 3000, "The wait took %lu ms, expected about 100\n", Elapsed);

    Status = GetQueueStatus(QS_TIMER | QS_POSTMESSAGE);
    ok(HIWORD(Status) & QS_TIMER, "Queue status %08lx, expected QS_TIMER\n", Status);
    ok(!(HIWORD(Status) & QS_POSTMESSAGE), "Queue status %08lx, expected no QS_POSTMESSAGE\n", Status);

    /* The message is there for the first read, once */
    Count = PeekMessageW(&Msg, NULL, WM_TIMER, WM_TIMER, PM_REMOVE);
    ok(Count, "No WM_TIMER after the wait\n");
    ok(Msg.message == WM_TIMER, "Message %x, expected WM_TIMER\n", Msg.message);
    ok(Msg.hwnd == hwnd, "Window %p, expected %p\n", Msg.hwnd, hwnd);
    ok(Msg.wParam == (hwnd ? ID_A : Id), "Timer %Ix, expected %Ix\n", Msg.wParam, hwnd ? (UINT_PTR)ID_A : Id);
    ok(Msg.lParam == (LPARAM)Proc, "Routine %Ix, expected %p\n", Msg.lParam, Proc);
    ok(!PeekMessageW(&Msg, NULL, WM_TIMER, WM_TIMER, PM_REMOVE), "A second WM_TIMER at once\n");

    ok(KillTimer(hwnd, hwnd ? ID_A : Id), "KillTimer failed: %lu\n", GetLastError());
}

static VOID Test_TwoTimers(HWND hwnd)
{
    MSG Msg;
    INT Count;

    Drain();
    ZeroMemory(&Msg, sizeof(Msg));
    SetTimer(hwnd, ID_A, 30, NULL);
    SetTimer(hwnd, ID_B, 30, NULL);
    ok(WaitForTimer(), "WaitMessage did not end with an expired timer\n");
    Sleep(100);
    ok(KillTimer(hwnd, ID_A), "KillTimer failed: %lu\n", GetLastError());
    Count = TakeTimers(&Msg);
    ok(Count == 1, "%d WM_TIMER, expected 1\n", Count);
    ok(Msg.wParam == ID_B, "Timer %Ix, expected %x\n", Msg.wParam, ID_B);
    ok(KillTimer(hwnd, ID_B), "KillTimer failed: %lu\n", GetLastError());
}

/* A posted message ends the wait as well and is read before the timer */
static VOID Test_PostedFirst(HWND hwnd)
{
    MSG Msg;

    Drain();
    SetTimer(hwnd, ID_A, 30, NULL);
    ok(WaitForTimer(), "WaitMessage did not end with an expired timer\n");
    ok(PostMessageW(hwnd, WM_APP, 1, 2), "PostMessage failed: %lu\n", GetLastError());
    ok(WaitMessage(), "WaitMessage failed: %lu\n", GetLastError());
    ZeroMemory(&Msg, sizeof(Msg));
    ok(PeekMessageW(&Msg, hwnd, 0, 0, PM_REMOVE), "No message\n");
    ok(Msg.message == WM_APP, "Message %x, expected WM_APP\n", Msg.message);
    ZeroMemory(&Msg, sizeof(Msg));
    ok(PeekMessageW(&Msg, hwnd, 0, 0, PM_REMOVE), "No second message\n");
    ok(Msg.message == WM_TIMER, "Message %x, expected WM_TIMER\n", Msg.message);
    KillTimer(hwnd, ID_A);
}

START_TEST(WaitMessageTimer)
{
    HWND hwnd;

    hwnd = CreateWindowExW(0, L"Static", L"WaitMessageTimer", WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    Test_Read(hwnd, NULL);
    Test_Read(hwnd, TimerProc);
    Test_Read(NULL, NULL);
    Test_TwoTimers(hwnd);
    Test_PostedFirst(hwnd);
    Test_Kill(hwnd);
    Test_Kill(NULL);

    DestroyWindow(hwnd);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The client data of a thread's input context is balanced by ImmLockIMC/ImmUnlockIMC and freed when the thread ends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every GUI thread has a default input context; imm32 keeps its client data (CLIENTIMC) and the input context memory
 * in the process heap and frees them when the thread ends. A lock of the client data that is never given back keeps
 * both for good: a process that runs many short GUI threads (Winlogon's status windows at every logon and logoff)
 * grows with each of them.
 */

#include "precomp.h"

#define THREAD_COUNT 30

typedef struct
{
    LONG LockBefore, LockAfter;
    BOOL HaveContext;
} THREAD_RESULT;

/* Busy blocks of the process heap */
static ULONG HeapBusyBlocks(void)
{
    PROCESS_HEAP_ENTRY Entry;
    HANDLE hHeap = GetProcessHeap();
    ULONG Count = 0;

    Entry.lpData = NULL;
    if (!HeapLock(hHeap))
        return 0;
    while (HeapWalk(hHeap, &Entry))
    {
        if (Entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
            Count++;
    }
    HeapUnlock(hHeap);
    return Count;
}

static DWORD WINAPI GuiThread(LPVOID Param)
{
    THREAD_RESULT *Result = Param;
    HWND hwnd;
    HIMC hIMC;
    PCLIENTIMC pClientImc;
    MSG msg;
    INT i;

    hwnd = CreateWindowExW(0, L"EDIT", L"ClientImcThreadEnd", WS_OVERLAPPEDWINDOW, 0, 0, 100, 50, NULL, NULL, NULL, NULL);
    if (!hwnd)
        return 1;

    hIMC = ImmGetContext(hwnd);
    if (hIMC)
    {
        Result->HaveContext = TRUE;

        /* The input context memory exists from the first lock on */
        if (ImmLockIMC(hIMC))
            ImmUnlockIMC(hIMC);

        pClientImc = ImmLockClientImc(hIMC);
        if (pClientImc)
        {
            Result->LockBefore = pClientImc->cLockObj;
            ImmUnlockClientImc(pClientImc);
        }

        for (i = 0; i < 3; i++)
        {
            if (ImmLockIMC(hIMC))
                ImmUnlockIMC(hIMC);
        }

        pClientImc = ImmLockClientImc(hIMC);
        if (pClientImc)
        {
            Result->LockAfter = pClientImc->cLockObj;
            ImmUnlockClientImc(pClientImc);
        }
        ImmReleaseContext(hwnd, hIMC);
    }

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
    DestroyWindow(hwnd);
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
    return 0;
}

static void RunThread(THREAD_RESULT *Result)
{
    HANDLE hThread;

    ZeroMemory(Result, sizeof(*Result));
    hThread = CreateThread(NULL, 0, GuiThread, Result, 0, NULL);
    ok(hThread != NULL, "CreateThread failed, error %lu\n", GetLastError());
    if (!hThread)
        return;
    ok(WaitForSingleObject(hThread, 30000) == WAIT_OBJECT_0, "the thread did not end\n");
    CloseHandle(hThread);
}

START_TEST(ClientImcThreadEnd)
{
    THREAD_RESULT Result;
    ULONG Before, After;
    UINT i;

    /* One thread first: what is made once per process is not counted */
    RunThread(&Result);
    if (!Result.HaveContext)
    {
        skip("No input context (IMM not enabled)\n");
        return;
    }

    /* ImmLockIMC and ImmUnlockIMC leave the lock count of the client data as it was */
    ok(Result.LockAfter == Result.LockBefore, "lock count of the client data %ld before and %ld after three ImmLockIMC/ImmUnlockIMC\n",
       Result.LockBefore, Result.LockAfter);

    /* The client data and the input context memory of a thread that ended are freed */
    Before = HeapBusyBlocks();
    for (i = 0; i < THREAD_COUNT; i++)
        RunThread(&Result);
    After = HeapBusyBlocks();
    trace("process heap busy blocks %lu -> %lu after %u threads\n", Before, After, THREAD_COUNT);
    ok((LONG)(After - Before) < THREAD_COUNT / 2, "%ld heap blocks of %u ended GUI threads are left (%lu -> %lu)\n",
       (LONG)(After - Before), THREAD_COUNT, Before, After);
}

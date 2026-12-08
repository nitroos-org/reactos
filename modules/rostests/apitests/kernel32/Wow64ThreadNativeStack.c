/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Nesting in a thread of a 32-bit program: the calls that nest are made in a thread with the default
 *              stack of a megabyte and must all return. Under WoW64 a nested callback or APC keeps a frame on the
 *              thread's native stack, which is smaller than the thread's own stack.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winuser.h>

#define THREAD_STACK    (1024 * 1024)
#define SEND_LEVELS     500
#define CHILD_LEVELS    12
#define HOOK_LEVELS     5
#define HOOK_COUNT      5
#define APC_LEVELS      40
#define EXCEPTION_LEVELS 100
#define NEST_EXCEPTION  0xE0000001

static LONG ChildDepth, ChildrenMade, HookCalls, ApcDepth, ApcRan, ExceptionDepth, ExceptionsSeen;
static LRESULT SendResult, HookResult;
static DWORD ThreadWait;

static LRESULT CALLBACK NestProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Message == WM_APP)
    {
        LRESULT Result = 1;
        /* A send to a window of the thread's own */
        if (wParam > 1) Result += SendMessageW(Window, WM_APP, wParam - 1, 0);
        return Result;
    }
    if (Message == WM_CREATE && ChildDepth)
    {
        /* A window made while another is being made */
        ChildrenMade++;
        if (ChildrenMade < ChildDepth)
            CreateWindowExW(0, L"Wow64NativeStack", L"child", WS_CHILD, 0, 0, 10, 10, Window, NULL,
                            GetModuleHandleW(NULL), NULL);
        return 0;
    }
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static LRESULT CALLBACK HookProc(int Code, WPARAM wParam, LPARAM lParam)
{
    CWPSTRUCT *Info = (CWPSTRUCT *)lParam;
    if (Code == HC_ACTION && Info->message == WM_APP) HookCalls++;
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static VOID CALLBACK NestApc(ULONG_PTR Parameter)
{
    ApcDepth++;
    ApcRan++;
    if (ApcDepth < APC_LEVELS)
    {
        QueueUserAPC(NestApc, GetCurrentThread(), 0);
        SleepEx(0, TRUE);
    }
    ApcDepth--;
}

static LONG CALLBACK NestException(EXCEPTION_POINTERS *Pointers)
{
    if (Pointers->ExceptionRecord->ExceptionCode != NEST_EXCEPTION) return EXCEPTION_CONTINUE_SEARCH;
    ExceptionDepth++;
    ExceptionsSeen++;
    /* An exception raised in the handler of another */
    if (ExceptionDepth < EXCEPTION_LEVELS) RaiseException(NEST_EXCEPTION, 0, 0, NULL);
    ExceptionDepth--;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static DWORD WINAPI NestThread(void *Parameter)
{
    WNDCLASSW Class = {0};
    HWND Window, Top;
    HHOOK Hooks[HOOK_COUNT] = {0};
    PVOID Handler;
    ULONG i;

    Class.lpfnWndProc = NestProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"Wow64NativeStack";
    RegisterClassW(&Class);
    Window = CreateWindowExW(0, L"Wow64NativeStack", L"nest", WS_OVERLAPPED, 0, 0, 100, 100, NULL, NULL,
                             Class.hInstance, NULL);
    if (!Window) return 1;

    SendResult = SendMessageW(Window, WM_APP, SEND_LEVELS, 0);

    ChildDepth = CHILD_LEVELS;
    ChildrenMade = 0;
    Top = CreateWindowExW(0, L"Wow64NativeStack", L"tree", WS_OVERLAPPED, 0, 0, 100, 100, NULL, NULL,
                          Class.hInstance, NULL);
    ChildDepth = 0;
    if (Top) DestroyWindow(Top);

    for (i = 0; i < HOOK_COUNT; i++)
        Hooks[i] = SetWindowsHookExW(WH_CALLWNDPROC, HookProc, NULL, GetCurrentThreadId());
    HookResult = SendMessageW(Window, WM_APP, HOOK_LEVELS, 0);
    for (i = 0; i < HOOK_COUNT; i++)
        if (Hooks[i]) UnhookWindowsHookEx(Hooks[i]);

    QueueUserAPC(NestApc, GetCurrentThread(), 0);
    SleepEx(0, TRUE);

    Handler = AddVectoredExceptionHandler(1, NestException);
    RaiseException(NEST_EXCEPTION, 0, 0, NULL);
    if (Handler) RemoveVectoredExceptionHandler(Handler);

    DestroyWindow(Window);
    UnregisterClassW(L"Wow64NativeStack", Class.hInstance);
    return 0;
}

START_TEST(Wow64ThreadNativeStack)
{
    HANDLE Thread;
    DWORD Exit = 0;

    /* The native stack only exists for a thread of a 32-bit program under WoW64, but the calls are the same */
    if (sizeof(PVOID) != 4)
    {
        skip("64-bit program\n");
        return;
    }

    Thread = CreateThread(NULL, THREAD_STACK, NestThread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread) return;
    ThreadWait = WaitForSingleObject(Thread, 60000);
    ok(ThreadWait == WAIT_OBJECT_0, "the thread did not end: %lu\n", ThreadWait);
    if (ThreadWait != WAIT_OBJECT_0) return;
    GetExitCodeThread(Thread, &Exit);
    CloseHandle(Thread);
    ok(Exit == 0, "the thread ended with %lu\n", Exit);

    ok(SendResult == SEND_LEVELS, "%d nested sends returned %ld\n", SEND_LEVELS, (LONG)SendResult);
    ok(ChildrenMade == CHILD_LEVELS, "%d windows made inside the creation of each other, %ld made\n",
       CHILD_LEVELS, ChildrenMade);
    ok(HookResult == HOOK_LEVELS, "%d nested sends under hooks returned %ld\n", HOOK_LEVELS, (LONG)HookResult);
    ok(HookCalls == HOOK_COUNT * HOOK_LEVELS, "%d hooks saw %ld of %d messages\n",
       HOOK_COUNT, HookCalls, HOOK_COUNT * HOOK_LEVELS);
    ok(ApcRan == APC_LEVELS, "%d nested APCs, %ld ran\n", APC_LEVELS, ApcRan);
    ok(ExceptionsSeen == EXCEPTION_LEVELS, "%d nested exceptions, %ld seen\n", EXCEPTION_LEVELS, ExceptionsSeen);
}

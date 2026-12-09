/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PsExitCallback test child: a process with a user-mode callback routine of its own
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A user-mode callback needs a GUI thread (its large kernel stack): the child loads user32 and makes each of
 * its threads a GUI thread. Its callback table is a copy of user32's with one more routine at PSEXITCB_INDEX,
 * which answers the argument XOR PSEXITCB_XOR and counts its calls. The child starts one thread that returns
 * at once and, once that thread is gone, one thread that sleeps until the main thread terminates it. The exit
 * code is the number of calls of the routine.
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#define NTOS_MODE_USER
#include <ndk/pstypes.h>
#include <ndk/kefuncs.h>
#include <ndk/rtlfuncs.h>
#include "PsExitCallback.h"

/* The number of user32's callback routines */
#define DEFINE_USER32_CALLBACK(id, value, fn) id,
enum
{
#include <u32cb.h>
    USER32_CALLBACK_COUNT
};
#undef DEFINE_USER32_CALLBACK

C_ASSERT(USER32_CALLBACK_COUNT <= PSEXITCB_INDEX);

static volatile LONG Calls;
static PVOID CallbackTable[PSEXITCB_INDEX + 1];

static
NTSTATUS
NTAPI
CallbackRoutine(
    _In_ PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG Answer = 0;

    InterlockedIncrement(&Calls);
    if (Buffer && Length >= sizeof(ULONG))
        Answer = *(PULONG)Buffer ^ PSEXITCB_XOR;
    return NtCallbackReturn(&Answer, sizeof(Answer), STATUS_SUCCESS);
}

static
DWORD
WINAPI
ReturnThread(
    _In_ PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    IsGUIThread(TRUE);
    return 0;
}

static
DWORD
WINAPI
SleepThread(
    _In_ PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    IsGUIThread(TRUE);
    SetEvent((HANDLE)Parameter);
    Sleep(INFINITE);
    return 0;
}

int
main(int argc, char **argv)
{
    PPEB Peb = NtCurrentPeb();
    HANDLE hThread, hReady;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);

    if (!IsGUIThread(TRUE) || !Peb->KernelCallbackTable)
        return 250;
    RtlCopyMemory(CallbackTable, Peb->KernelCallbackTable, USER32_CALLBACK_COUNT * sizeof(PVOID));
    CallbackTable[PSEXITCB_INDEX] = CallbackRoutine;
    Peb->KernelCallbackTable = CallbackTable;

    /* A thread that ends itself */
    hThread = CreateThread(NULL, 0, ReturnThread, NULL, 0, NULL);
    if (!hThread)
        return 251;
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    /* A thread that another thread ends */
    hReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hReady)
        return 252;
    hThread = CreateThread(NULL, 0, SleepThread, hReady, 0, NULL);
    if (!hThread)
        return 253;
    WaitForSingleObject(hReady, INFINITE);
    TerminateThread(hThread, 0x77);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);
    CloseHandle(hReady);

    return Calls;
}

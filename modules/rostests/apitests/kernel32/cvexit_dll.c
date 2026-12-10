/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helper DLL for ConditionVariableEndedSleeper: wakes its condition variable at DLL_PROCESS_DETACH of the
 *              process exit, after the threads that slept on it have ended, and leaves a marker file when the wake returned
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows keeps the stacks of the threads that ExitProcess ends mapped while the DLLs get DLL_PROCESS_DETACH (measured on
 * Windows 10, 32-bit and 64-bit), so a wake of a variable those threads slept on returns. The marker reads
 * "WOKEN <mapped>/<sleepers>": the wake returned, and that many of the sleepers' stacks were still mapped before it.
 */

/* Condition variables are NT6 */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x600
#include <windows.h>

static CONDITION_VARIABLE Cv = CONDITION_VARIABLE_INIT;
static CRITICAL_SECTION Cs;
static PVOID Published[8];
static LONG PublishedCount;

CONDITION_VARIABLE * WINAPI CvExitCv(VOID)
{
    return &Cv;
}

CRITICAL_SECTION * WINAPI CvExitCs(VOID)
{
    return &Cs;
}

/* A sleeper gives an address in its own stack */
VOID WINAPI CvExitPublish(PVOID Address)
{
    LONG Index = InterlockedIncrement(&PublishedCount) - 1;

    if (Index < (LONG)(sizeof(Published) / sizeof(Published[0])))
        Published[Index] = Address;
}

/* <temp>cvexit.<pid>.txt, without the C runtime */
static VOID WriteMarker(LONG Mapped, LONG Count)
{
    WCHAR Path[MAX_PATH + 32], Digits[16];
    DWORD Length, Pid = GetCurrentProcessId(), Written;
    char Text[16] = "WOKEN 0/0";
    int Digit = 0;
    HANDLE hFile;

    Length = GetTempPathW(MAX_PATH, Path);
    if (!Length || Length >= MAX_PATH)
        return;
    lstrcatW(Path, L"cvexit.");
    do
    {
        Digits[Digit++] = L'0' + (WCHAR)(Pid % 10);
        Pid /= 10;
    } while (Pid);
    Length = lstrlenW(Path);
    while (Digit)
        Path[Length++] = Digits[--Digit];
    Path[Length] = UNICODE_NULL;
    lstrcatW(Path, L".txt");

    /* at most 8 sleepers: one digit each */
    Text[6] = (char)('0' + Mapped);
    Text[8] = (char)('0' + Count);
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        WriteFile(hFile, Text, lstrlenA(Text), &Written, NULL);
        CloseHandle(hFile);
    }
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, PVOID Reserved)
{
    MEMORY_BASIC_INFORMATION Info;
    LONG i, Count, Mapped = 0;

    UNREFERENCED_PARAMETER(Instance);
    if (Reason == DLL_PROCESS_ATTACH)
        InitializeCriticalSection(&Cs);
    /* Reserved is not NULL at the process exit: the other threads have been ended */
    if (Reason == DLL_PROCESS_DETACH && Reserved)
    {
        /* Let the ended threads finish their exit */
        Sleep(500);
        Count = PublishedCount;
        if (Count > (LONG)(sizeof(Published) / sizeof(Published[0])))
            Count = sizeof(Published) / sizeof(Published[0]);
        for (i = 0; i < Count; i++)
        {
            if (VirtualQuery(Published[i], &Info, sizeof(Info)) && Info.State == MEM_COMMIT)
                Mapped++;
        }
        WakeAllConditionVariable(&Cv);
        WriteMarker(Mapped, Count);
    }
    return TRUE;
}

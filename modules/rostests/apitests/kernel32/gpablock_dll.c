/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helper DLL for GetProcAddressLoaderLock: its DLL_PROCESS_ATTACH and DLL_PROCESS_DETACH say that they
 *              entered and wait (the loader lock held by the loading or unloading thread) until the test lets them go;
 *              it exports a plain function and forwarders to a loaded module and to a module that is not loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

static volatile LONG Initialised;

/* <Prefix><pid>, without the C runtime */
static HANDLE OpenNamedEvent(PCWSTR Prefix)
{
    WCHAR Name[64], Digits[16];
    DWORD Pid = GetCurrentProcessId(), Length;
    int Count = 0;

    lstrcpyW(Name, Prefix);
    do
    {
        Digits[Count++] = L'0' + (WCHAR)(Pid % 10);
        Pid /= 10;
    } while (Pid);
    Length = lstrlenW(Name);
    while (Count)
        Name[Length++] = Digits[--Count];
    Name[Length] = UNICODE_NULL;
    return OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, Name);
}

/* Blocks only when the test created both events */
static VOID Block(PCWSTR EnteredPrefix, PCWSTR GoPrefix)
{
    HANDLE Entered = OpenNamedEvent(EnteredPrefix), Go = OpenNamedEvent(GoPrefix);

    if (Entered && Go)
    {
        SetEvent(Entered);
        WaitForSingleObject(Go, 20000);
    }
    if (Entered)
        CloseHandle(Entered);
    if (Go)
        CloseHandle(Go);
}

VOID WINAPI GpaPlain(VOID)
{
}

LONG WINAPI GpaIsInitialised(VOID)
{
    return Initialised;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        Block(L"GpaEnterA.", L"GpaGoA.");
        InterlockedExchange(&Initialised, 1);
    }
    else if (Reason == DLL_PROCESS_DETACH)
    {
        InterlockedExchange(&Initialised, 0);
        Block(L"GpaEnterD.", L"GpaGoD.");
    }
    return TRUE;
}

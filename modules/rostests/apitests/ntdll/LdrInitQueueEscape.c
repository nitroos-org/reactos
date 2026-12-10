/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An exception that leaves the loader run of the init routines must not leave its state behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The run of the init routines of a load marks the thread as a top level loader and publishes the list of the
 * routines still to run, both in the frame of the run. A break on the load of a module (the image file execution
 * option BreakOnDllLoad, taken when the process is marked as debugged) raises an exception from inside the run; a
 * caller that handles it must not find the thread still inside a loader callout afterwards.
 */

#include "precomp.h"
#include <winbase.h>
#include <winreg.h>

#define IFEO_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\ntdll_loadinit_a.dll"

START_TEST(LdrInitQueueEscape)
{
    HMODULE hP;
    HKEY Key;
    DWORD One = 1, Disposition;
    LONG Error;
    PPEB Peb = NtCurrentPeb();
    BOOLEAN WasDebugged;
    BOOL Caught = FALSE;
    BOOL WithinBefore, WithinAfter;

    /* The helper DLLs are there, and none of them is loaded yet */
    if (GetModuleHandleW(L"ntdll_loadinit_a.dll") || GetModuleHandleW(L"ntdll_loadinit_p.dll"))
    {
        skip("a helper DLL is already loaded\n");
        return;
    }
    hP = LoadLibraryW(L"ntdll_loadinit_p.dll");
    if (!hP)
    {
        skip("ntdll_loadinit_p.dll is missing or does not load (error %lu)\n", GetLastError());
        return;
    }
    FreeLibrary(hP);
    if (GetModuleHandleW(L"ntdll_loadinit_a.dll"))
    {
        skip("the helper DLLs stay loaded\n");
        return;
    }

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, IFEO_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, &Disposition);
    if (Error != ERROR_SUCCESS)
    {
        skip("cannot create the image file execution options key (error %ld)\n", Error);
        return;
    }
    Error = RegSetValueExW(Key, L"BreakOnDllLoad", 0, REG_DWORD, (PBYTE)&One, sizeof(One));
    if (Error != ERROR_SUCCESS)
    {
        skip("cannot set BreakOnDllLoad (error %ld)\n", Error);
        RegCloseKey(Key);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, IFEO_KEY);
        return;
    }

    WithinBefore = RtlIsThreadWithinLoaderCallout();

    /* The loader only looks the option up in a process that is being debugged: say so, for this one load */
    WasDebugged = Peb->BeingDebugged;
    Peb->BeingDebugged = TRUE;
    _SEH2_TRY
    {
        hP = LoadLibraryW(L"ntdll_loadinit_p.dll");
    }
    _SEH2_EXCEPT(_SEH2_GetExceptionCode() == STATUS_BREAKPOINT)
    {
        Caught = TRUE;
    }
    _SEH2_END;
    Peb->BeingDebugged = WasDebugged;

    WithinAfter = RtlIsThreadWithinLoaderCallout();

    RegDeleteValueW(Key, L"BreakOnDllLoad");
    RegCloseKey(Key);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, IFEO_KEY);

    ok(Caught, "the break on the load of a module did not reach the caller (module %p)\n", hP);
    ok(!WithinBefore, "the thread was inside a loader callout before the load\n");
    ok(!WithinAfter, "the thread is still inside a loader callout after the exception left the load\n");
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     32-bit target of the DebugSecondChanceBreak test: takes a breakpoint, as an int3 or a raise
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <intrin.h>

/* The last word of the command line selects the kind: "int3" or "raise" */
void __cdecl mainCRTStartup(void)
{
    LPWSTR Command = GetCommandLineW();
    int Length = lstrlenW(Command);

    if (Length >= 4 && Command[Length - 1] == L'3')
        __debugbreak();
    else
        RaiseException(EXCEPTION_BREAKPOINT, 0, 0, NULL);
    ExitProcess(0x7d);
}

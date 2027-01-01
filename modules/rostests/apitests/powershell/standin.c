/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Stands in for pwsh.exe in the test of the launcher
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Writes its command line to the standard error handle, copies its input to its output, and ends with the exit code
 * of the variable STANDIN_EXIT. With "console" there it is 101 when the program has a console, and 100 without one.
 */

#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wincon.h>

int wmain(void)
{
    PCWSTR CommandLine = GetCommandLineW();
    WCHAR Code[20] = L"0";
    CHAR Data[256];
    DWORD Size;

    WriteFile(GetStdHandle(STD_ERROR_HANDLE), CommandLine, lstrlenW(CommandLine) * sizeof(WCHAR), &Size, NULL);
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), Data, sizeof(Data), &Size, NULL) && Size)
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Data, Size, &Size, NULL);
    GetEnvironmentVariableW(L"STANDIN_EXIT", Code, _countof(Code));
    if (!lstrcmpW(Code, L"console"))
        ExitProcess(GetConsoleCP() ? 101 : 100);
    ExitProcess(wcstoul(Code, NULL, 0));
}

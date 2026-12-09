/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NtContinue with a context that names only some register groups keeps the other registers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Under WoW64 the continue goes through the translation layer, whose native code uses the processor's SSE registers
 * on the way; the guest's xmm0-xmm7 have to be the ones it had. The i386 fixture wow64_ntcont does the continue and
 * exits with the mask of the registers that changed.
 */

#include "precomp.h"

START_TEST(Wow64NtContinue)
{
    WCHAR Image[MAX_PATH];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Process;
    DWORD ExitCode = ~0u;

    GetWindowsDirectoryW(Image, RTL_NUMBER_OF(Image));
#ifdef _WIN64
    wcscat(Image, L"\\SysWOW64\\wow64_ntcont.exe");
#else
    /* A 32-bit system: the fixture is installed next to the test programs */
    if (GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image)))
    {
        PWCHAR Name = wcsrchr(Image, L'\\');

        if (Name)
            *Name = UNICODE_NULL;
    }
    wcscat(Image, L"\\wow64_ntcont.exe");
#endif
    if (GetFileAttributesW(Image) == INVALID_FILE_ATTRIBUTES)
    {
        skip("Install the i386 wow64_ntcont.exe fixture to run this test\n");
        return;
    }
    if (!CreateProcessW(Image, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcess wow64_ntcont.exe failed %lu\n", GetLastError());
        return;
    }
    ok(WaitForSingleObject(Process.hProcess, 60000) == WAIT_OBJECT_0, "fixture did not exit\n");
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    ok(ExitCode == 0, "NtContinue with CONTEXT_CONTROL | CONTEXT_INTEGER changed xmm registers (mask 0x%lx, 100 and 101 are fixture errors)\n",
       ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

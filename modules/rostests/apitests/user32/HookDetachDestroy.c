/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         A program with the global hooks of kbswitch (indicdll) loaded exits while a DLL of its own destroys
 *                  a window in its DLL_PROCESS_DETACH, after indicdll had its detach: the program ends with its own
 *                  exit code
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CHILD_NO_DLL        3
#define CHILD_NO_WINDOW     4
#define CHILD_NO_INDICDLL   2

static VOID
Child(VOID)
{
    HMODULE hMod;
    HWND (WINAPI *pDwCreateWindow)(VOID);

    /* An exception that nothing handles ends the program with its status; no error box */
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    /* Loaded before indicdll, so detached after it */
    hMod = LoadLibraryA("user32_detwnd.dll");
    if (!hMod)
        ExitProcess(CHILD_NO_DLL);
    pDwCreateWindow = (PVOID)GetProcAddress(hMod, "DwCreateWindow");
    if (!pDwCreateWindow || !pDwCreateWindow())
        ExitProcess(CHILD_NO_WINDOW);

    /* The CBT hook of kbswitch loaded indicdll here while the window was created */
    if (!GetModuleHandleA("indicdll.dll"))
        ExitProcess(CHILD_NO_INDICDLL);

    ExitProcess(0);
}

START_TEST(HookDetachDestroy)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    char Path[MAX_PATH], CmdLine[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Wait, Code = 0xdeadbeef;

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        Child();
        return;
    }

    if (!FindWindowW(L"Indicator", NULL))
    {
        skip("kbswitch is not running: no global hook of indicdll\n");
        return;
    }

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" HookDetachDestroy child", Path);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return;
    }

    Wait = WaitForSingleObject(pi.hProcess, 20000);
    ok(Wait == WAIT_OBJECT_0, "the program did not exit within 20 s (wait %lu)\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    else
        GetExitCodeProcess(pi.hProcess, &Code);

    if (Code == CHILD_NO_INDICDLL)
        skip("indicdll was not loaded into the program\n");
    else if (Wait == WAIT_OBJECT_0)
        ok(Code == 0, "exit code 0x%lx\n", Code);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

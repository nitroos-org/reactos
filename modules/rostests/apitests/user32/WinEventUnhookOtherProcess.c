/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UnhookWinEvent of a WinEvent hook of this process, called by another process at the same integrity
 *              level: fails with ERROR_INVALID_HANDLE and the hook stays; this process then unhooks it (measured on
 *              Windows 10, UAC on and off).
 */

#include "precomp.h"

/* the exit code of the child: what its unhook gave */
#define WU_OK        0x1
#define WU_INVALID   0x2   /* failed with ERROR_INVALID_HANDLE */
#define WU_CHILD_BAD 0x100

static void CALLBACK EventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                               DWORD thread, DWORD time)
{
}

static DWORD Child(const char *Text)
{
    void *p = NULL;

    if (sscanf(Text, "%p", &p) != 1)
        return WU_CHILD_BAD;
    SetLastError(0xdeadbeef);
    if (UnhookWinEvent((HWINEVENTHOOK)p))
        return WU_OK;
    return GetLastError() == ERROR_INVALID_HANDLE ? WU_INVALID : 0;
}

START_TEST(WinEventUnhookOtherProcess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HWINEVENTHOOK h;
    CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 100];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Code = 0xFFFFFFFF, e;
    BOOL r;

    if (argc >= 4 && !lstrcmpA(argv[2], "child"))
        ExitProcess(Child(argv[3]));

    h = SetWinEventHook(EVENT_MIN, EVENT_MAX, NULL, EventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    ok(h != NULL, "SetWinEventHook failed: %lu\n", GetLastError());
    if (!h)
        return;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" WinEventUnhookOtherProcess child %p", Path, (void *)h);
    r = CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(r, "the child was not started (%lu)\n", GetLastError());
    if (r)
    {
        if (WaitForSingleObject(pi.hProcess, 10000) != WAIT_OBJECT_0)
        {
            ok(0, "the child did not end\n");
            TerminateProcess(pi.hProcess, 99);
            WaitForSingleObject(pi.hProcess, 10000);
        }
        GetExitCodeProcess(pi.hProcess, &Code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        ok(Code == WU_INVALID, "the child's unhook gave 0x%lx, expected 0x%x\n", Code, WU_INVALID);
    }

    SetLastError(0xdeadbeef);
    r = UnhookWinEvent(h);
    e = GetLastError();
    ok(r, "the hook was not there any more for this process (%lu)\n", e);
}

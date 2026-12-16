/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetWindowsHookEx for a thread of another process with the image of the calling program as the
 *              module: a WH_CALLWNDPROCRET hook fails with ERROR_HOOK_NEEDS_HMOD (measured on Windows 10, for a
 *              64-bit and a 32-bit program, against a process of the same program and of the other bitness).
 *              A hook of a thread of the calling program needs no other module.
 *              VERIFY ON ORACLE (not measured, so not tested here): the other hook types for a thread of another
 *              process with the module of the calling program, with no module, and with a module of a DLL.
 */

#include "precomp.h"

#define HM_CLASS L"HookModuleOtherProcessRecv"

static LRESULT CALLBACK HookProc(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK ReceiverProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* The other process: a window and its message loop until the parent ends the process */
static void Child(const char *Title)
{
    WNDCLASSW wc = { 0 };
    WCHAR wTitle[64];
    HWND Window;
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    wc.lpfnWndProc = ReceiverProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = HM_CLASS;
    RegisterClassW(&wc);
    Window = CreateWindowExW(0, HM_CLASS, wTitle, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                             GetModuleHandleW(NULL), NULL);
    while (Window && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void HookRows(DWORD Thread, const char *Who)
{
    HINSTANCE Exe = GetModuleHandleW(NULL);
    HHOOK Hook;
    DWORD Error;

    SetLastError(0xdeadbeef);
    Hook = SetWindowsHookExW(WH_CALLWNDPROCRET, HookProc, Exe, Thread);
    Error = Hook ? 0 : GetLastError();
    ok(Hook == NULL && Error == ERROR_HOOK_NEEDS_HMOD,
       "%s: WH_CALLWNDPROCRET, thread of another process, module of the program: %p, %lu\n", Who, Hook, Error);
    if (Hook)
        UnhookWindowsHookEx(Hook);

    /* a hook of a thread of this program keeps working with the module of the program */
    SetLastError(0xdeadbeef);
    Hook = SetWindowsHookExW(WH_CALLWNDPROCRET, HookProc, Exe, GetCurrentThreadId());
    Error = Hook ? 0 : GetLastError();
    ok(Hook != NULL, "%s: WH_CALLWNDPROCRET, thread of this program, module of the program: error %lu\n", Who, Error);
    if (Hook)
        UnhookWindowsHookEx(Hook);
}

static void OtherProcess(const char *Exe, const char *Who)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Window = NULL;
    DWORD Start, Thread;
    int i;

    sprintf(Title, "HookModuleOtherProcessChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" HookModuleOtherProcess child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed with %lu\n", Who, GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Window && GetTickCount() - Start < 15000; )
    {
        Window = FindWindowW(HM_CLASS, wTitle);
        if (!Window)
            Sleep(20);
    }
    ok(Window != NULL, "%s: the child window was not found\n", Who);
    if (Window)
    {
        Thread = GetWindowThreadProcessId(Window, NULL);
        HookRows(Thread, Who);
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(HookModuleOtherProcess)
{
    CHAR Path[MAX_PATH], *Slash;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        Child(argv[3]);
        return;
    }
    trace("program bitness %d\n", (int)sizeof(void *) * 8);

    /* another process of the same program, and the program of the other bitness next to it */
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    OtherProcess(Path, "another process");
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\user32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "user32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
            OtherProcess(Path, "a process of the other bitness");
        else
            skip("no %s: one bitness only\n", Path);
    }
}

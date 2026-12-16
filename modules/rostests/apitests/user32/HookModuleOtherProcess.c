/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetWindowsHookEx for a thread of another process with the image of the calling program as the
 *              module or with no module (measured on Windows 10, for a 64-bit and a 32-bit program, against a
 *              process of the same program and of the other bitness): the eleven types that can be set on a
 *              thread fail with ERROR_HOOK_NEEDS_HMOD; the five that can only be global fail with
 *              ERROR_GLOBAL_ONLY_HOOK, for a thread of the calling program too. A hook of a thread of the calling
 *              program needs no other module.
 *              VERIFY ON ORACLE (not measured, so not tested here): a module of a DLL.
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

static const struct { int Id; const char *Name; BOOL GlobalOnly; } Types[] =
{
    { WH_MSGFILTER, "WH_MSGFILTER", FALSE }, { WH_JOURNALRECORD, "WH_JOURNALRECORD", TRUE },
    { WH_JOURNALPLAYBACK, "WH_JOURNALPLAYBACK", TRUE }, { WH_KEYBOARD, "WH_KEYBOARD", FALSE },
    { WH_GETMESSAGE, "WH_GETMESSAGE", FALSE }, { WH_CALLWNDPROC, "WH_CALLWNDPROC", FALSE },
    { WH_CBT, "WH_CBT", FALSE }, { WH_SYSMSGFILTER, "WH_SYSMSGFILTER", TRUE }, { WH_MOUSE, "WH_MOUSE", FALSE },
    { WH_HARDWARE, "WH_HARDWARE", FALSE }, { WH_DEBUG, "WH_DEBUG", FALSE }, { WH_SHELL, "WH_SHELL", FALSE },
    { WH_FOREGROUNDIDLE, "WH_FOREGROUNDIDLE", FALSE }, { WH_CALLWNDPROCRET, "WH_CALLWNDPROCRET", FALSE },
    { WH_KEYBOARD_LL, "WH_KEYBOARD_LL", TRUE }, { WH_MOUSE_LL, "WH_MOUSE_LL", TRUE },
};

/* Every type, with no module and with the image of the program, for a thread of this program and one of another
   process. Nothing that succeeds stays installed. */
static void HookRows(DWORD Thread, const char *Who)
{
    HINSTANCE Exe = GetModuleHandleW(NULL);
    HHOOK Hook;
    DWORD Error;
    int i, k;

    for (i = 0; i < (int)ARRAYSIZE(Types); i++)
    {
        for (k = 0; k < 2; k++)
        {
            HINSTANCE Module = k ? Exe : NULL;
            const char *With = k ? "module of the program" : "no module";

            /* another process */
            SetLastError(0xdeadbeef);
            Hook = SetWindowsHookExW(Types[i].Id, HookProc, Module, Thread);
            Error = Hook ? 0 : GetLastError();
            ok(Hook == NULL && Error == (Types[i].GlobalOnly ? ERROR_GLOBAL_ONLY_HOOK : ERROR_HOOK_NEEDS_HMOD),
               "%s: %s, thread of another process, %s: %p, %lu\n", Who, Types[i].Name, With, Hook, Error);
            if (Hook)
                UnhookWindowsHookEx(Hook);

            /* this program: the types that can be set on a thread are set; the others fail the same */
            SetLastError(0xdeadbeef);
            Hook = SetWindowsHookExW(Types[i].Id, HookProc, Module, GetCurrentThreadId());
            Error = Hook ? 0 : GetLastError();
            if (Types[i].GlobalOnly)
                ok(Hook == NULL && Error == ERROR_GLOBAL_ONLY_HOOK,
                   "%s: %s, thread of this program, %s: %p, %lu\n", Who, Types[i].Name, With, Hook, Error);
            else
                ok(Hook != NULL, "%s: %s, thread of this program, %s: error %lu\n", Who, Types[i].Name, With, Error);
            if (Hook)
                UnhookWindowsHookEx(Hook);
        }
    }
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

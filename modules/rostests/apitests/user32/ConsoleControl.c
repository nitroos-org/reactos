/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for user32!ConsoleControl (control events requested by a console host)
 */

#include "precomp.h"
#include <wincon.h>
#include <ndk/umtypes.h>

typedef NTSTATUS (WINAPI *CONSOLE_CONTROL)(ULONG Command, PVOID Information, DWORD Length);

/* Command numbers and layout as in microsoft/terminal src/host/conwinuserrefs.h (MIT) */
#define CC_NOTIFY_CONSOLE_APPLICATION 1
#define CC_END_TASK                   7

typedef struct
{
    HANDLE ProcessId;
    HWND hwnd;
    ULONG ConsoleEventCode;
    ULONG ConsoleFlags;
} CC_END_TASK_INFO;

#define CHILD_BREAK_EXIT 0x77

static
BOOL
WINAPI
ChildHandler(DWORD Event)
{
    if (Event == CTRL_BREAK_EVENT)
        ExitProcess(CHILD_BREAK_EXIT);
    return FALSE;
}

static
VOID
Child(VOID)
{
    SetConsoleCtrlHandler(ChildHandler, TRUE);
    Sleep(30000);
    ExitProcess(1);
}

START_TEST(ConsoleControl)
{
    CONSOLE_CONTROL pConsoleControl;
    CC_END_TASK_INFO EndTask;
    DWORD Notify[2] = { GetCurrentProcessId(), 1 };
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Command[MAX_PATH + 64];
    DWORD ExitCode = 0;
    NTSTATUS Status;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        Child();
        return;
    }

    pConsoleControl = (CONSOLE_CONTROL)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ConsoleControl");
    ok(pConsoleControl != NULL, "ConsoleControl is not exported\n");
    if (!pConsoleControl)
        return;

    /* Malformed requests */
    Status = pConsoleControl(CC_END_TASK, NULL, sizeof(EndTask));
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = pConsoleControl(CC_END_TASK, &EndTask, sizeof(EndTask) - 1);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = pConsoleControl(CC_END_TASK, (PVOID)(ULONG_PTR)0x1000, sizeof(EndTask));
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = pConsoleControl(99, &EndTask, sizeof(EndTask));
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    memset(&EndTask, 0, sizeof(EndTask));
    EndTask.ProcessId = ULongToHandle(GetCurrentProcessId());
    EndTask.ConsoleEventCode = 99;
    Status = pConsoleControl(CC_END_TASK, &EndTask, sizeof(EndTask));
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    EndTask.ProcessId = ULongToHandle(0xfffffff0);
    EndTask.ConsoleEventCode = CTRL_BREAK_EVENT;
    Status = pConsoleControl(CC_END_TASK, &EndTask, sizeof(EndTask));
    ok(!NT_SUCCESS(Status), "EndTask of no process returned 0x%lx\n", Status);

    /* Window bookkeeping requests are accepted */
    Status = pConsoleControl(CC_NOTIFY_CONSOLE_APPLICATION, Notify, sizeof(Notify));
    ok_hex(Status, STATUS_SUCCESS);

    /* A break event reaches the handler of the target process */
    sprintf(Command, "\"%s\" ConsoleControl child", argv[0]);
    if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
    {
        skip("CreateProcess failed %lu\n", GetLastError());
        return;
    }
    Sleep(1500);
    EndTask.ProcessId = ULongToHandle(Process.dwProcessId);
    EndTask.hwnd = NULL;
    EndTask.ConsoleEventCode = CTRL_BREAK_EVENT;
    EndTask.ConsoleFlags = 2; /* CONSOLE_CTRL_BREAK_FLAG */
    Status = pConsoleControl(CC_END_TASK, &EndTask, sizeof(EndTask));
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(WaitForSingleObject(Process.hProcess, 10000), WAIT_OBJECT_0);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    ok_long(ExitCode, CHILD_BREAK_EXIT);
    if (ExitCode != CHILD_BREAK_EXIT)
        TerminateProcess(Process.hProcess, 0);

    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

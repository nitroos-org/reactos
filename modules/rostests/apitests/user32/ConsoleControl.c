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

/* The caller does not use SeDebugPrivilege: process access is decided by the process's DACL */
static
VOID
DisableDebugPrivilege(VOID)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = 0;
    if (LookupPrivilegeValueA(NULL, "SeDebugPrivilege", &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, sizeof(Privileges), NULL, NULL);
    CloseHandle(Token);
}

/*
 * A process whose DACL gives everyone only SYNCHRONIZE and limited query:
 * the caller can neither end it nor start a thread in it through
 * OpenProcess, and ConsoleControl gives it no more than that.
 */
static
VOID
TestNoRights(
    _In_ CONSOLE_CONTROL pConsoleControl,
    _In_ PCSTR Exe)
{
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    SECURITY_ATTRIBUTES Attributes;
    SECURITY_DESCRIPTOR Sd;
    CC_END_TASK_INFO EndTask;
    char Command[MAX_PATH + 64];
    UCHAR AclBuffer[64];
    PACL Acl = (PACL)AclBuffer;
    PSID Everyone = NULL;
    HANDLE Direct;
    NTSTATUS Status;

    DisableDebugPrivilege();
    if (!AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone) ||
        !InitializeAcl(Acl, sizeof(AclBuffer), ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, Everyone) ||
        !InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Sd, TRUE, Acl, FALSE))
    {
        skip("no security descriptor (%lu)\n", GetLastError());
        if (Everyone)
            FreeSid(Everyone);
        return;
    }
    Attributes.nLength = sizeof(Attributes);
    Attributes.lpSecurityDescriptor = &Sd;
    Attributes.bInheritHandle = FALSE;

    sprintf(Command, "\"%s\" ConsoleControl sleeper", Exe);
    if (!CreateProcessA(NULL, Command, &Attributes, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
    {
        skip("CreateProcess failed %lu\n", GetLastError());
        FreeSid(Everyone);
        return;
    }

    Direct = OpenProcess(PROCESS_TERMINATE, FALSE, Process.dwProcessId);
    if (Direct)
    {
        skip("this caller may end the process anyway\n");
        CloseHandle(Direct);
    }
    else
    {
        ok_long(GetLastError(), ERROR_ACCESS_DENIED);

        /* A close event: had it been delivered, the process would be ended after 5 seconds */
        memset(&EndTask, 0, sizeof(EndTask));
        EndTask.ProcessId = ULongToHandle(Process.dwProcessId);
        EndTask.ConsoleEventCode = CTRL_CLOSE_EVENT;
        EndTask.ConsoleFlags = 4; /* CONSOLE_CTRL_CLOSE_FLAG */
        Status = pConsoleControl(CC_END_TASK, &EndTask, sizeof(EndTask));
        ok_hex(Status, STATUS_ACCESS_DENIED);
        ok_long(WaitForSingleObject(Process.hProcess, 7000), WAIT_TIMEOUT);
    }

    if (!TerminateProcess(Process.hProcess, 0))
        WaitForSingleObject(Process.hProcess, 30000);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    FreeSid(Everyone);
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
    if (argc >= 3 && !strcmp(argv[2], "sleeper"))
    {
        Sleep(15000);
        ExitProcess(0);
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

    TestNoRights(pConsoleControl, argv[0]);
}

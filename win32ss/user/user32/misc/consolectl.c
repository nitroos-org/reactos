/*
 * PROJECT:     NitroOS user32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ConsoleControl, the requests a console host makes of the window manager
 *
 * A console host that serves its clients through \Device\ConDrv (such as
 * OpenConsole.exe) asks user32!ConsoleControl to deliver control events
 * (Ctrl+C, Ctrl+Break, close) to its client processes. The command numbers
 * and the request layouts are interface facts, written here from the public
 * microsoft/terminal repository (MIT), src/host/conwinuserrefs.h at commit
 * 74da6b602c25b333e24261e39fc39a3820ddd0d0.
 *
 * The event is started in the client as consrv starts it, through the
 * control routine of kernel32, but with the caller's own rights: a host can
 * reach only the processes it could start a thread in anyway.
 */

#include <user32.h>
#include <wincon.h>

WINE_DEFAULT_DEBUG_CHANNEL(user32);

/* Commands */
#define CC_NOTIFY_CONSOLE_APPLICATION  1
#define CC_SET_CARET_INFO              3
#define CC_SET_FOREGROUND              5
#define CC_SET_WINDOW_OWNER            6
#define CC_END_TASK                    7

typedef struct _CC_END_TASK_INFO
{
    HANDLE ProcessId;
    HWND hwnd;
    ULONG ConsoleEventCode;
    ULONG ConsoleFlags;
} CC_END_TASK_INFO;

/* How long a process has to handle close, logoff or shutdown before it is ended (as consrv) */
#define CC_TERMINATE_TIMEOUT 5000

typedef struct _CC_PENDING_END
{
    HANDLE Process;
    HANDLE Thread;
} CC_PENDING_END, *PCC_PENDING_END;

static
BOOLEAN
CcIsTerminatingEvent(
    _In_ ULONG Event)
{
    return Event == CTRL_CLOSE_EVENT || Event == CTRL_LOGOFF_EVENT || Event == CTRL_SHUTDOWN_EVENT;
}

/* A worker waits for the handler of a terminating event, then ends the process as consrv does */
static
DWORD
WINAPI
CcFinishEndTask(
    _In_ LPVOID Parameter)
{
    PCC_PENDING_END Pending = Parameter;
    DWORD ExitCode = 0;

    if (WaitForSingleObject(Pending->Thread, CC_TERMINATE_TIMEOUT) != WAIT_OBJECT_0 ||
        (GetExitCodeThread(Pending->Thread, &ExitCode) && ExitCode != 0))
    {
        TerminateProcess(Pending->Process, STATUS_CONTROL_C_EXIT);
    }

    CloseHandle(Pending->Thread);
    CloseHandle(Pending->Process);
    HeapFree(GetProcessHeap(), 0, Pending);
    return 0;
}

static
NTSTATUS
CcEndTask(
    _In_ const CC_END_TASK_INFO *Info)
{
    LPTHREAD_START_ROUTINE CtrlRoutine;
    BOOL TargetWow64 = FALSE, SelfWow64 = FALSE;
    PCC_PENDING_END Pending;
    HANDLE Process, Thread;
    ULONG Event = Info->ConsoleEventCode;

    if (Event > CTRL_SHUTDOWN_EVENT)
        return STATUS_INVALID_PARAMETER;

    CtrlRoutine = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CtrlRoutine");
    if (!CtrlRoutine)
        return STATUS_NOT_SUPPORTED;

    Process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_OPERATION |
                          PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_TERMINATE | SYNCHRONIZE,
                          FALSE, HandleToUlong(Info->ProcessId));
    if (!Process)
        return RtlGetLastNtStatus();

    /* The control routine is at the same address only in a process of the same kind */
    IsWow64Process(GetCurrentProcess(), &SelfWow64);
    IsWow64Process(Process, &TargetWow64);
    if (TargetWow64 != SelfWow64)
    {
        WARN("ConsoleControl: no control event for process %p of the other architecture\n", Info->ProcessId);
        CloseHandle(Process);
        return STATUS_NOT_SUPPORTED;
    }

    Thread = CreateRemoteThread(Process, NULL, 0, CtrlRoutine, UlongToPtr(Event), 0, NULL);
    if (!Thread)
    {
        NTSTATUS Status = RtlGetLastNtStatus();
        CloseHandle(Process);
        return Status;
    }

    if (!CcIsTerminatingEvent(Event))
    {
        CloseHandle(Thread);
        CloseHandle(Process);
        return STATUS_SUCCESS;
    }

    Pending = HeapAlloc(GetProcessHeap(), 0, sizeof(*Pending));
    if (Pending)
    {
        Pending->Process = Process;
        Pending->Thread = Thread;
        if (QueueUserWorkItem(CcFinishEndTask, Pending, WT_EXECUTELONGFUNCTION))
            return STATUS_SUCCESS;
        HeapFree(GetProcessHeap(), 0, Pending);
    }

    /* No worker: wait here */
    if (WaitForSingleObject(Thread, CC_TERMINATE_TIMEOUT) != WAIT_OBJECT_0)
        TerminateProcess(Process, STATUS_CONTROL_C_EXIT);
    CloseHandle(Thread);
    CloseHandle(Process);
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
WINAPI
ConsoleControl(
    _In_ ULONG Command,
    _In_reads_bytes_opt_(Length) PVOID Information,
    _In_ DWORD Length)
{
    CC_END_TASK_INFO EndTask;

    switch (Command)
    {
        case CC_END_TASK:
            if (!Information || Length != sizeof(EndTask))
                return STATUS_INVALID_PARAMETER;
            _SEH2_TRY
            {
                EndTask = *(volatile CC_END_TASK_INFO *)Information;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
            return CcEndTask(&EndTask);

        /* Window and caret bookkeeping of a console window: nothing to do here */
        case CC_NOTIFY_CONSOLE_APPLICATION:
        case CC_SET_CARET_INFO:
        case CC_SET_FOREGROUND:
        case CC_SET_WINDOW_OWNER:
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

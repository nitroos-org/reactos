/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What a user-mode program learns about the ends of a named pipe: the session ids, the process ids
 *              and the computer name of the client (kernel32), the query and the set request of the client
 *              process (NtFsControlFile). Statuses, last errors, sizes and ids; the bytes of the empty record are
 *              looked at by NpfsClientProcessRecord. Every call of a kernel32 function runs under an exception
 *              handler so that a function that raises is a failure of its cell. The same source runs as a
 *              32-bit program on a 64-bit system (the results are those of the 64-bit program). Measured on
 *              Windows 10 (64-bit); the sizes of the client process record on a native 32-bit system are
 *              not measured and are traced only.
 */

#include <apitest.h>
#include <ndk/ntndk.h>
#include <pseh/pseh2.h>

typedef BOOL (WINAPI *PGET_ID)(HANDLE, PULONG);
typedef BOOL (WINAPI *PGET_NAME_W)(HANDLE, LPWSTR, ULONG);
typedef BOOL (WINAPI *PGET_NAME_A)(HANDLE, LPSTR, ULONG);

static PGET_ID pClientSession, pServerSession, pClientProcess, pServerProcess;
static PGET_NAME_W pNameW;
static PGET_NAME_A pNameA;
typedef BOOL (WINAPI *PIS_WOW64)(HANDLE, PBOOL);

/* The driver is the native system's: 64-bit for a 64-bit program and for a 32-bit program under WoW64, where the
   record is 16 bytes up to its Buffer and 56 in all (two pointers, DataLength, Buffer[17]). On a native 32-bit
   system the same layout is 8 and 44 bytes; that is not measured on 32-bit Windows and is traced only. */
static ULONG g_RecordMinimum = 16;
static ULONG g_RecordSize = 56;
static BOOL g_Measured = TRUE;

static
void
GetRecordSizes(void)
{
    PIS_WOW64 pIsWow64Process = (PIS_WOW64)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process");
    BOOL Wow64 = FALSE;

    if (pIsWow64Process)
        pIsWow64Process(GetCurrentProcess(), &Wow64);
    g_Measured = sizeof(PVOID) == 8 || Wow64;
    g_RecordMinimum = g_Measured ? 16 : 8;
    g_RecordSize = g_Measured ? 56 : 44;
}

static ULONG g_Raised;
static ULONG g_Session;

#define NOT_SET 0xCCCCCCCC

#define CALL_SAFE(Ret, Call)                                                \
    do {                                                                    \
        g_Raised = 0;                                                       \
        SetLastError(0xDEAD);                                               \
        _SEH2_TRY { (Ret) = (Call); }                                       \
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)                             \
        { g_Raised = _SEH2_GetExceptionCode(); (Ret) = FALSE; }             \
        _SEH2_END;                                                          \
    } while (0)

/* A call that gives a number: TRUE and Value, or FALSE and the error with Output untouched */
static
void
CheckId(PCSTR Cell, PCSTR Fn, PGET_ID pFn, HANDLE Handle, BOOL ExpRet, ULONG Expected)
{
    ULONG Id = NOT_SET, Error;
    BOOL Ret;

    CALL_SAFE(Ret, pFn(Handle, &Id));
    Error = GetLastError();
    ok(g_Raised == 0, "%s: %s raised 0x%08lX\n", Cell, Fn, g_Raised);
    if (g_Raised) return;
    ok(Ret == ExpRet, "%s: %s returned %d, error %lu\n", Cell, Fn, Ret, Error);
    if (Ret && ExpRet)
        ok(Id == Expected, "%s: %s gave %lu, expected %lu\n", Cell, Fn, Id, Expected);
    if (!Ret && !ExpRet)
    {
        ok(Error == Expected, "%s: %s error %lu, expected %lu\n", Cell, Fn, Error, Expected);
        ok(Id == NOT_SET, "%s: %s wrote %lu\n", Cell, Fn, Id);
    }
}

/* The computer name calls: always FALSE here, with the error of the size 256, 2 and 0 byte buffer (W) and of the
   256, 2 and 0 byte buffer (A); the buffer is not written */
static
void
CheckNames(PCSTR Cell, HANDLE Handle, ULONG ErrW, ULONG ErrA, ULONG ErrA0)
{
    static const ULONG Sizes[3] = { 256, 2, 0 };
    WCHAR NameW[128];
    CHAR NameA[256];
    BOOL Ret;
    ULONG i, Error, Expected;

    for (i = 0; i < 3; i++)
    {
        RtlFillMemory(NameW, sizeof(NameW), 0xCC);
        CALL_SAFE(Ret, pNameW(Handle, NameW, Sizes[i]));
        Error = GetLastError();
        ok(g_Raised == 0, "%s: W(%lu) raised 0x%08lX\n", Cell, Sizes[i], g_Raised);
        ok(!Ret && Error == ErrW, "%s: W(%lu) returned %d, error %lu, expected %lu\n", Cell, Sizes[i], Ret, Error, ErrW);
        ok(NameW[0] == 0xCCCC, "%s: W(%lu) wrote the buffer\n", Cell, Sizes[i]);

        RtlFillMemory(NameA, sizeof(NameA), 0xCC);
        Expected = Sizes[i] == 0 ? ErrA0 : ErrA;
        CALL_SAFE(Ret, pNameA(Handle, NameA, Sizes[i]));
        Error = GetLastError();
        ok(g_Raised == 0, "%s: A(%lu) raised 0x%08lX\n", Cell, Sizes[i], g_Raised);
        ok(!Ret && Error == Expected, "%s: A(%lu) returned %d, error %lu, expected %lu\n", Cell, Sizes[i], Ret, Error, Expected);
        ok((UCHAR)NameA[0] == 0xCC, "%s: A(%lu) wrote the buffer\n", Cell, Sizes[i]);
    }
}

/* The query with an output of Length bytes */
static
void
CheckQuery(PCSTR Cell, HANDLE Handle, ULONG Length, NTSTATUS ExpStatus, ULONG ExpInfo, BOOL Sized)
{
    UCHAR Out[72];
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    RtlFillMemory(Out, sizeof(Out), 0xCC);
    Iosb.Information = 0x12345678;
    Status = NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_QUERY_CLIENT_PROCESS, NULL, 0, Out, Length);
    if (Sized && !g_Measured)
    {
        /* the record is made of pointer-sized fields: 8 and 44 bytes natively on 32-bit, not measured there */
        trace("not measured on 32-bit Windows: %s: query(%lu) status 0x%08lX (%s), information %lu (%s)\n", Cell, Length,
              (ULONG)Status, Status == ExpStatus ? "as the layout gives" : "differs from the layout",
              (ULONG)Iosb.Information, Iosb.Information == ExpInfo ? "as the layout gives" : "differs from the layout");
        return;
    }
    ok(Status == ExpStatus, "%s: query(%lu) status 0x%08lX, expected 0x%08lX\n", Cell, Length, (ULONG)Status, (ULONG)ExpStatus);
    ok(Iosb.Information == ExpInfo, "%s: query(%lu) information %lu, expected %lu\n", Cell, Length,
       (ULONG)Iosb.Information, ExpInfo);
}

static
void
CheckQueries(PCSTR Cell, HANDLE Handle, NTSTATUS Failure)
{
    static const ULONG Lengths[] = { 0, 4, 8, 15, 16, 43, 44, 55, 56, 64 };
    ULONG i;

    if (Failure != STATUS_SUCCESS)
    {
        /* measured with outputs of the smallest and of the full record (16 and 56 bytes on 64-bit) */
        CheckQuery(Cell, Handle, g_RecordMinimum, Failure, 0x12345678, FALSE);
        CheckQuery(Cell, Handle, g_RecordSize, Failure, 0x12345678, FALSE);
        return;
    }

    for (i = 0; i < RTL_NUMBER_OF(Lengths); i++)
    {
        if (Lengths[i] < g_RecordMinimum)
            CheckQuery(Cell, Handle, Lengths[i], STATUS_INVALID_PARAMETER, 0x12345678, TRUE);
        else
            CheckQuery(Cell, Handle, Lengths[i], STATUS_SUCCESS,
                       Lengths[i] < g_RecordSize ? g_RecordMinimum : g_RecordSize, TRUE);
    }
}

/* Setting the client process from user mode is not supported, whatever the length and the end */
static
void
CheckSet(PCSTR Cell, HANDLE Handle)
{
    static const ULONG Lengths[] = { 0, 8, 43, 44, 55, 56, 64 };
    UCHAR In[72];
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Lengths); i++)
    {
        RtlZeroMemory(In, sizeof(In));
        *(PULONG)(In + sizeof(PVOID)) = GetCurrentProcessId();
        Iosb.Information = 0x12345678;
        Status = NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_SET_CLIENT_PROCESS,
                                 Lengths[i] ? In : NULL, Lengths[i], NULL, 0);
        ok(Status == STATUS_NOT_SUPPORTED, "%s: set(%lu) status 0x%08lX\n", Cell, Lengths[i], (ULONG)Status);
        ok(Iosb.Information == 0x12345678, "%s: set(%lu) information %lu\n", Cell, Lengths[i], (ULONG)Iosb.Information);
    }
}

/* The calls on the client end of a pipe the server has disconnected: all of them fail as not connected */
static
void
CheckDisconnectedClientEnd(PCSTR Cell, HANDLE Client)
{
    CheckId(Cell, "ClientSessionId", pClientSession, Client, FALSE, ERROR_PIPE_NOT_CONNECTED);
    CheckId(Cell, "ServerSessionId", pServerSession, Client, FALSE, ERROR_PIPE_NOT_CONNECTED);
    CheckId(Cell, "ClientProcessId", pClientProcess, Client, FALSE, ERROR_PIPE_NOT_CONNECTED);
    CheckId(Cell, "ServerProcessId", pServerProcess, Client, FALSE, ERROR_PIPE_NOT_CONNECTED);
    CheckNames(Cell, Client, ERROR_PIPE_NOT_CONNECTED, ERROR_PIPE_NOT_CONNECTED, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries(Cell, Client, STATUS_PIPE_DISCONNECTED);
}

/* Child of the other-process cells: argv = exe, test, "child", pipe name, mode, event 1, event 2, server pid */
static
void
RunChild(PCSTR Mode, ULONG ServerPid)
{
    char **argv;
    HANDLE hPipe;
    HANDLE hEvent1, hEvent2;
    WCHAR WideName[MAX_PATH];

    ULONG i;

    winetest_get_mainargs(&argv);
    /* the pipe name is plain ASCII */
    for (i = 0; i < MAX_PATH - 1 && argv[3][i]; i++)
        WideName[i] = (UCHAR)argv[3][i];
    WideName[i] = UNICODE_NULL;
    hEvent1 = (HANDLE)(ULONG_PTR)strtoul(argv[5], NULL, 16);
    hEvent2 = (HANDLE)(ULONG_PTR)strtoul(argv[6], NULL, 16);
    hPipe = CreateFileW(WideName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (hPipe == INVALID_HANDLE_VALUE)
    {
        ok(0, "The child could not open the pipe: %lu\n", GetLastError());
        ExitProcess(winetest_get_failures());
    }

    /* the client end, in the client's own process: its own id as the client, the server's as the server */
    CheckId("child", "ClientProcessId", pClientProcess, hPipe, TRUE, GetCurrentProcessId());
    CheckId("child", "ServerProcessId", pServerProcess, hPipe, TRUE, ServerPid);
    CheckId("child", "ClientSessionId", pClientSession, hPipe, TRUE, g_Session);
    CheckId("child", "ServerSessionId", pServerSession, hPipe, TRUE, g_Session);
    CheckNames("child", hPipe, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries("child", hPipe, STATUS_SUCCESS);
    CheckSet("child", hPipe);

    SetEvent(hEvent1);
    if (!strcmp(Mode, "exit"))
    {
        /* gone with the end still open: it is closed by the exit of the process */
        ExitProcess(winetest_get_failures());
    }
    ok(WaitForSingleObject(hEvent2, 30000) == WAIT_OBJECT_0, "The server did not disconnect\n");
    CheckDisconnectedClientEnd("child, disconnected", hPipe);
    CloseHandle(hPipe);
    ExitProcess(winetest_get_failures());
}

static
void
TestOtherProcess(PCSTR Mode)
{
    static const WCHAR PipeFormat[] = L"\\\\.\\pipe\\NpfsPciOther%lu";
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    WCHAR PipeName[64], Exe[MAX_PATH], Command[MAX_PATH + 160];
    HANDLE hServer, hEvent1, hEvent2;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD ExitCode = 0xCCCC, Wait;
    char Cell[32];
    BOOL Ret;

    sprintf(Cell, "other process, %s", Mode);
    _snwprintf(PipeName, RTL_NUMBER_OF(PipeName), PipeFormat, GetCurrentProcessId());
    hServer = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                               1, 256, 256, 0, NULL);
    hEvent1 = CreateEventW(&Sa, TRUE, FALSE, NULL);
    hEvent2 = CreateEventW(&Sa, TRUE, FALSE, NULL);
    if (hServer == INVALID_HANDLE_VALUE || !hEvent1 || !hEvent2)
    {
        skip("Failed to create the pipe or the events\n");
        return;
    }
    GetModuleFileNameW(NULL, Exe, RTL_NUMBER_OF(Exe));
    _snwprintf(Command, RTL_NUMBER_OF(Command), L"\"%ls\" NpfsPipeClientInfo child \"%ls\" %S %lx %lx %lu",
               Exe, PipeName, Mode, (ULONG)(ULONG_PTR)hEvent1, (ULONG)(ULONG_PTR)hEvent2, GetCurrentProcessId());
    Ret = CreateProcessW(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi);
    if (!Ret)
    {
        skip("Failed to start the client process: %lu\n", GetLastError());
        CloseHandle(hServer);
        CloseHandle(hEvent1);
        CloseHandle(hEvent2);
        return;
    }

    /* the client connected and made its own calls */
    ok(WaitForSingleObject(hEvent1, 30000) == WAIT_OBJECT_0, "%s: the client did not connect\n", Cell);

    if (!strcmp(Mode, "close"))
    {
        CheckId(Cell, "ClientProcessId", pClientProcess, hServer, TRUE, Pi.dwProcessId);
        CheckId(Cell, "ServerProcessId", pServerProcess, hServer, TRUE, GetCurrentProcessId());
        CheckId(Cell, "ClientSessionId", pClientSession, hServer, TRUE, g_Session);
        CheckId(Cell, "ServerSessionId", pServerSession, hServer, TRUE, g_Session);
        CheckNames(Cell, hServer, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
        CheckQueries(Cell, hServer, STATUS_SUCCESS);

        ok(DisconnectNamedPipe(hServer), "DisconnectNamedPipe failed: %lu\n", GetLastError());
        CheckId(Cell, "ClientProcessId after disconnect", pClientProcess, hServer, FALSE, ERROR_NOT_FOUND);
        CheckId(Cell, "ServerProcessId after disconnect", pServerProcess, hServer, TRUE, GetCurrentProcessId());
        SetEvent(hEvent2);
    }
    else
    {
        /* the client process ends with its end of the pipe open: its id is still given */
        Wait = WaitForSingleObject(Pi.hProcess, 30000);
        ok(Wait == WAIT_OBJECT_0, "%s: the client did not end\n", Cell);
        Sleep(200);
        CheckId(Cell, "ClientProcessId after exit", pClientProcess, hServer, TRUE, Pi.dwProcessId);
        CheckId(Cell, "ServerProcessId after exit", pServerProcess, hServer, TRUE, GetCurrentProcessId());
        CheckQueries(Cell, hServer, STATUS_SUCCESS);
    }

    Wait = WaitForSingleObject(Pi.hProcess, 30000);
    ok(Wait == WAIT_OBJECT_0, "%s: the client did not end\n", Cell);
    GetExitCodeProcess(Pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "%s: the client reported %lu failures\n", Cell, ExitCode);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    CloseHandle(hServer);
    CloseHandle(hEvent1);
    CloseHandle(hEvent2);
}

START_TEST(NpfsPipeClientInfo)
{
    static const WCHAR PipeFormat[] = L"\\\\.\\pipe\\NpfsPciPipe%lu";
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    HANDLE hServer, hClient, hRead, hWrite, hFile;
    WCHAR PipeName[64];
    ULONG Pid = GetCurrentProcessId();
    char **argv;
    int argc;
    BOOL Ret;

    GetRecordSizes();
    pClientSession = (PGET_ID)GetProcAddress(hKernel32, "GetNamedPipeClientSessionId");
    pServerSession = (PGET_ID)GetProcAddress(hKernel32, "GetNamedPipeServerSessionId");
    pClientProcess = (PGET_ID)GetProcAddress(hKernel32, "GetNamedPipeClientProcessId");
    pServerProcess = (PGET_ID)GetProcAddress(hKernel32, "GetNamedPipeServerProcessId");
    pNameW = (PGET_NAME_W)GetProcAddress(hKernel32, "GetNamedPipeClientComputerNameW");
    pNameA = (PGET_NAME_A)GetProcAddress(hKernel32, "GetNamedPipeClientComputerNameA");
    if (!pClientSession || !pServerSession || !pClientProcess || !pServerProcess || !pNameW || !pNameA)
    {
        skip("The named pipe client functions are not exported\n");
        return;
    }
    g_Session = NOT_SET;
    ProcessIdToSessionId(Pid, &g_Session);

    argc = winetest_get_mainargs(&argv);
    if (argc >= 8 && !strcmp(argv[2], "child"))
    {
        RunChild(argv[4], strtoul(argv[7], NULL, 10));
        return;
    }

    _snwprintf(PipeName, RTL_NUMBER_OF(PipeName), PipeFormat, Pid);
    hServer = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                               1, 256, 256, 0, NULL);
    if (hServer == INVALID_HANDLE_VALUE)
    {
        skip("Failed to create the named pipe: 0x%08lX\n", GetLastError());
        return;
    }

    /* The server end before a client connects */
    CheckId("no client", "ClientSessionId", pClientSession, hServer, FALSE, ERROR_NOT_FOUND);
    CheckId("no client", "ServerSessionId", pServerSession, hServer, TRUE, g_Session);
    CheckId("no client", "ClientProcessId", pClientProcess, hServer, FALSE, ERROR_NOT_FOUND);
    CheckId("no client", "ServerProcessId", pServerProcess, hServer, TRUE, Pid);
    CheckNames("no client", hServer, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries("no client", hServer, STATUS_SUCCESS);

    hClient = CreateFileW(PipeName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (hClient == INVALID_HANDLE_VALUE)
    {
        skip("Failed to connect to the named pipe: 0x%08lX\n", GetLastError());
        CloseHandle(hServer);
        return;
    }

    /* A client of this process, both ends */
    CheckId("local server end", "ClientSessionId", pClientSession, hServer, TRUE, g_Session);
    CheckId("local server end", "ServerSessionId", pServerSession, hServer, TRUE, g_Session);
    CheckId("local server end", "ClientProcessId", pClientProcess, hServer, TRUE, Pid);
    CheckId("local server end", "ServerProcessId", pServerProcess, hServer, TRUE, Pid);
    CheckNames("local server end", hServer, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries("local server end", hServer, STATUS_SUCCESS);
    CheckSet("local server end", hServer);
    CheckId("local client end", "ClientSessionId", pClientSession, hClient, TRUE, g_Session);
    CheckId("local client end", "ServerSessionId", pServerSession, hClient, TRUE, g_Session);
    CheckId("local client end", "ClientProcessId", pClientProcess, hClient, TRUE, Pid);
    CheckId("local client end", "ServerProcessId", pServerProcess, hClient, TRUE, Pid);
    CheckNames("local client end", hClient, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries("local client end", hClient, STATUS_SUCCESS);
    CheckSet("local client end", hClient);
    /* and the queries are unchanged after the set requests */
    CheckQueries("after set", hServer, STATUS_SUCCESS);

    /* The result pointer: NULL is an access violation for the client session (no check), a failure for the server one;
       the name calls look at the pipe first, and an A buffer size of 0 fails at once */
    CALL_SAFE(Ret, pClientSession(hServer, NULL));
    ok(g_Raised == EXCEPTION_ACCESS_VIOLATION, "ClientSessionId(NULL) raised 0x%08lX\n", g_Raised);
    CALL_SAFE(Ret, pServerSession(hServer, NULL));
    ok(g_Raised == 0 && !Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "ServerSessionId(NULL): raised 0x%08lX, returned %d, error %lu\n", g_Raised, Ret, GetLastError());
    CALL_SAFE(Ret, pNameW(hServer, NULL, 256));
    ok(g_Raised == 0 && !Ret && GetLastError() == ERROR_PIPE_LOCAL, "W(NULL, 256): raised 0x%08lX, %d, error %lu\n",
       g_Raised, Ret, GetLastError());
    CALL_SAFE(Ret, pNameW(hServer, NULL, 0));
    ok(g_Raised == 0 && !Ret && GetLastError() == ERROR_PIPE_LOCAL, "W(NULL, 0): raised 0x%08lX, %d, error %lu\n",
       g_Raised, Ret, GetLastError());
    CALL_SAFE(Ret, pNameA(hServer, NULL, 256));
    ok(g_Raised == 0 && !Ret && GetLastError() == ERROR_PIPE_LOCAL, "A(NULL, 256): raised 0x%08lX, %d, error %lu\n",
       g_Raised, Ret, GetLastError());
    CALL_SAFE(Ret, pNameA(hServer, NULL, 0));
    ok(g_Raised == 0 && !Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "A(NULL, 0): raised 0x%08lX, %d, error %lu\n", g_Raised, Ret, GetLastError());

    /* The server disconnects: the server end has no client any more but keeps its own ids; the client end,
       with its handle still open, fails every call as not connected */
    ok(DisconnectNamedPipe(hServer), "DisconnectNamedPipe failed: %lu\n", GetLastError());
    CheckId("disconnected server end", "ClientSessionId", pClientSession, hServer, FALSE, ERROR_NOT_FOUND);
    CheckId("disconnected server end", "ServerSessionId", pServerSession, hServer, TRUE, g_Session);
    CheckId("disconnected server end", "ClientProcessId", pClientProcess, hServer, FALSE, ERROR_NOT_FOUND);
    CheckId("disconnected server end", "ServerProcessId", pServerProcess, hServer, TRUE, Pid);
    CheckNames("disconnected server end", hServer, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
    CheckQueries("disconnected server end", hServer, STATUS_SUCCESS);
    CheckDisconnectedClientEnd("disconnected client end", hClient);
    CloseHandle(hClient);
    CloseHandle(hServer);

    /* An anonymous pipe answers like any other pipe */
    if (CreatePipe(&hRead, &hWrite, NULL, 0))
    {
        CheckId("anonymous read end", "ClientSessionId", pClientSession, hRead, TRUE, g_Session);
        CheckId("anonymous read end", "ServerSessionId", pServerSession, hRead, TRUE, g_Session);
        CheckId("anonymous write end", "ClientSessionId", pClientSession, hWrite, TRUE, g_Session);
        CheckId("anonymous write end", "ServerSessionId", pServerSession, hWrite, TRUE, g_Session);
        CheckNames("anonymous read end", hRead, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
        CheckNames("anonymous write end", hWrite, ERROR_PIPE_LOCAL, ERROR_PIPE_LOCAL, ERROR_INSUFFICIENT_BUFFER);
        CloseHandle(hRead);
        CloseHandle(hWrite);
    }
    else
    {
        skip("CreatePipe failed: %lu\n", GetLastError());
    }

    /* A handle that is not a pipe, and an invalid one */
    hFile = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        CheckId("non-pipe", "ClientSessionId", pClientSession, hFile, FALSE, ERROR_INVALID_FUNCTION);
        CheckId("non-pipe", "ServerSessionId", pServerSession, hFile, FALSE, ERROR_INVALID_FUNCTION);
        CheckNames("non-pipe", hFile, ERROR_INVALID_FUNCTION, ERROR_INVALID_FUNCTION, ERROR_INSUFFICIENT_BUFFER);
        CloseHandle(hFile);
    }
    else
    {
        skip("Failed to open NUL: %lu\n", GetLastError());
    }
    CheckId("invalid handle", "ClientSessionId", pClientSession, INVALID_HANDLE_VALUE, FALSE, ERROR_INVALID_HANDLE);
    CheckId("invalid handle", "ServerSessionId", pServerSession, INVALID_HANDLE_VALUE, FALSE, ERROR_INVALID_HANDLE);
    CheckNames("invalid handle", INVALID_HANDLE_VALUE, ERROR_INVALID_HANDLE, ERROR_INVALID_HANDLE,
               ERROR_INSUFFICIENT_BUFFER);

    /* A client in another process: the client closes its end after the server disconnected, and the client that
       ends with its end open */
    TestOtherProcess("close");
    TestOtherProcess("exit");
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Waits on console handles made below kernel32: NtWaitForSingleObject and a wait completion packet
 *              (the way a runtime watches its console input on an I/O completion port) on console input and
 *              output handles, duplicated, closed and inherited ones; the value of a closed console handle in the calls
 *              that take a file, a pipe, a mailslot or an object to wait for
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 in a console window: an input handle is signaled while input is queued and not
 * signaled once the queue is empty, an output handle is not signaled, and both can be associated with a wait
 * completion packet. (A pseudo console answers the output handle as signaled; the rows need a console window.)
 */

#include "precomp.h"
#include <stdlib.h>

typedef NTSTATUS (NTAPI *FN_NtCreateWaitCompletionPacket)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *FN_NtAssociateWaitCompletionPacket)(HANDLE, HANDLE, HANDLE, PVOID, PVOID, NTSTATUS,
                                                            ULONG_PTR, PBOOLEAN);

typedef BOOL (WINAPI *FN_InitializeProcThreadAttributeList)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
typedef BOOL (WINAPI *FN_UpdateProcThreadAttribute)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR, PVOID, SIZE_T,
                                                    PVOID, PSIZE_T);
typedef VOID (WINAPI *FN_DeleteProcThreadAttributeList)(LPPROC_THREAD_ATTRIBUTE_LIST);

#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif

static FN_NtCreateWaitCompletionPacket pNtCreateWaitCompletionPacket;
static FN_NtAssociateWaitCompletionPacket pNtAssociateWaitCompletionPacket;
static FN_InitializeProcThreadAttributeList pInitializeProcThreadAttributeList;
static FN_UpdateProcThreadAttribute pUpdateProcThreadAttribute;
static FN_DeleteProcThreadAttributeList pDeleteProcThreadAttributeList;

/* the wait status of Handle right now: STATUS_SUCCESS, STATUS_TIMEOUT or an error */
static NTSTATUS Poll(HANDLE Handle)
{
    LARGE_INTEGER Zero;

    Zero.QuadPart = 0;
    return NtWaitForSingleObject(Handle, FALSE, &Zero);
}

/* associates a new wait completion packet with Handle: the status, whether it was signaled already, and whether
 * the packet reached the port within Timeout */
static NTSTATUS Associate(HANDLE Handle, BOOLEAN *Signaled, BOOL *Queued, DWORD Timeout)
{
    HANDLE Packet = NULL, Port;
    NTSTATUS Status;
    DWORD Bytes;
    ULONG_PTR Key;
    LPOVERLAPPED Overlapped;

    *Signaled = FALSE;
    *Queued = FALSE;
    Port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    if (!Port)
        return STATUS_UNSUCCESSFUL;
    Status = pNtCreateWaitCompletionPacket(&Packet, GENERIC_ALL, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = pNtAssociateWaitCompletionPacket(Packet, Port, Handle, (PVOID)0x18, (PVOID)0x19, STATUS_SUCCESS,
                                                  0, Signaled);
        if (NT_SUCCESS(Status))
            *Queued = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, Timeout) && Key == 0x18;
        CloseHandle(Packet);
    }
    CloseHandle(Port);
    return Status;
}

static void QueueKey(HANDLE Input)
{
    INPUT_RECORD Record;
    DWORD Written = 0;

    ZeroMemory(&Record, sizeof(Record));
    Record.EventType = KEY_EVENT;
    Record.Event.KeyEvent.bKeyDown = TRUE;
    Record.Event.KeyEvent.wRepeatCount = 1;
    Record.Event.KeyEvent.uChar.UnicodeChar = L'k';
    ok(WriteConsoleInputW(Input, &Record, 1, &Written) && Written == 1, "WriteConsoleInputW failed: %lu\n", GetLastError());
}

static HANDLE OpenConsoleFile(PCWSTR Name, BOOL Inherit)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, Inherit };

    return CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Sa, OPEN_EXISTING, 0, NULL);
}

static void TestInput(PCSTR What, HANDLE Input)
{
    BOOLEAN Signaled;
    BOOL Queued;
    NTSTATUS Status;

    FlushConsoleInputBuffer(Input);
    ok(Poll(Input) == STATUS_TIMEOUT, "%s, nothing queued: wait status 0x%08lx\n", What, Poll(Input));
    Status = Associate(Input, &Signaled, &Queued, 100);
    ok(Status == STATUS_SUCCESS, "%s, nothing queued: associate status 0x%08lx\n", What, Status);
    ok(!Signaled && !Queued, "%s, nothing queued: signaled %d, packet queued %d\n", What, Signaled, Queued);

    QueueKey(Input);
    ok(Poll(Input) == STATUS_SUCCESS, "%s, a key queued: wait status 0x%08lx\n", What, Poll(Input));
    Status = Associate(Input, &Signaled, &Queued, 1000);
    ok(Status == STATUS_SUCCESS, "%s, a key queued: associate status 0x%08lx\n", What, Status);
    ok(Queued, "%s, a key queued: the packet did not reach the port\n", What);
    FlushConsoleInputBuffer(Input);
    ok(Poll(Input) == STATUS_TIMEOUT, "%s, flushed: wait status 0x%08lx\n", What, Poll(Input));
}

static void TestOutput(PCSTR What, HANDLE Output)
{
    BOOLEAN Signaled;
    BOOL Queued;
    NTSTATUS Status;

    ok(Poll(Output) == STATUS_TIMEOUT, "%s: wait status 0x%08lx\n", What, Poll(Output));
    Status = Associate(Output, &Signaled, &Queued, 100);
    ok(Status == STATUS_SUCCESS, "%s: associate status 0x%08lx\n", What, Status);
    ok(!Signaled && !Queued, "%s: signaled %d, packet queued %d\n", What, Signaled, Queued);
}

/* a child that got an inherited console input handle: exit code 0 if it can wait on it and associate it */
static int Child(HANDLE Input)
{
    BOOLEAN Signaled;
    BOOL Queued;
    NTSTATUS Status = Poll(Input);

    if (Status != STATUS_SUCCESS && Status != STATUS_TIMEOUT)
        return 1;
    if (!NT_SUCCESS(Associate(Input, &Signaled, &Queued, 0)))
        return 2;
    return 0;
}

/* a child that did not inherit handles: exit code 0 if its standard input works as a console handle and can be
 * waited on and associated */
static int StdChild(void)
{
    HANDLE Input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD Mode;

    if (!GetConsoleMode(Input, &Mode))
        return 3;
    return Child(Input);
}

/* the parent's standard input reaches a child created without handle inheritance */
static void RunStdChild(void)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    DWORD Exit = 0xdead;
    BOOL Created;

    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" ConsoleWaitHandle stdchild", Path);
    ZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    Created = CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi);
    ok(Created, "not inheriting: CreateProcess failed: %lu\n", GetLastError());
    if (Created)
    {
        ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "not inheriting: the child did not exit\n");
        GetExitCodeProcess(Pi.hProcess, &Exit);
        ok(Exit == 0, "not inheriting: child exit code %lu (1 = cannot wait on its standard input, "
           "2 = cannot associate it, 3 = not a console handle)\n", Exit);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
}

static void RunChild(PCSTR What, HANDLE Input, BOOL UseList)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOEXW Si;
    PROCESS_INFORMATION Pi;
    SIZE_T Size = 0;
    DWORD Exit = 0xdead;
    BOOL Created;

    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" ConsoleWaitHandle child %Ix", Path, (ULONG_PTR)Input);
    ZeroMemory(&Si, sizeof(Si));
    Si.StartupInfo.cb = sizeof(Si.StartupInfo);
    if (UseList)
    {
        if (!pInitializeProcThreadAttributeList || !pUpdateProcThreadAttribute || !pDeleteProcThreadAttributeList)
        {
            skip("%s: no attribute lists\n", What);
            return;
        }
        Si.StartupInfo.cb = sizeof(Si);
        pInitializeProcThreadAttributeList(NULL, 1, 0, &Size);
        Si.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Si.lpAttributeList ||
            !pInitializeProcThreadAttributeList(Si.lpAttributeList, 1, 0, &Size) ||
            !pUpdateProcThreadAttribute(Si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Input, sizeof(Input),
                                        NULL, NULL))
        {
            ok(0, "%s: attribute list failed: %lu\n", What, GetLastError());
            return;
        }
    }
    Created = CreateProcessW(NULL, Command, NULL, NULL, TRUE, UseList ? EXTENDED_STARTUPINFO_PRESENT : 0, NULL, NULL,
                             &Si.StartupInfo, &Pi);
    ok(Created, "%s: CreateProcess failed: %lu\n", What, GetLastError());
    if (Created)
    {
        ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "%s: the child did not exit\n", What);
        GetExitCodeProcess(Pi.hProcess, &Exit);
        ok(Exit == 0, "%s: child exit code %lu (1 = cannot wait on the handle, 2 = cannot associate it)\n", What, Exit);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
    if (Si.lpAttributeList)
    {
        pDeleteProcThreadAttributeList(Si.lpAttributeList);
        HeapFree(GetProcessHeap(), 0, Si.lpAttributeList);
    }
}

/*
 * The value of a closed console handle. The kernel ignores the two low bits of a handle, and the number that is left
 * goes to the next handle that is opened, so a call that hands the value on would act on that object. Every call for
 * files and pipes, and a wait on such a value when it is a standard handle, must answer as for a closed handle, whatever
 * has the number now.
 */

typedef BOOL (WINAPI *FN_GetFileInformationByHandleEx)(HANDLE, DWORD, PVOID, DWORD);
typedef BOOL (WINAPI *FN_SetFileInformationByHandle)(HANDLE, DWORD, PVOID, DWORD);
typedef DWORD (WINAPI *FN_GetFinalPathNameByHandleW)(HANDLE, PWSTR, DWORD, DWORD);
typedef BOOL (WINAPI *FN_GetVolumeInformationByHandleW)(HANDLE, PWSTR, DWORD, PDWORD, PDWORD, PDWORD, PWSTR, DWORD);
typedef HANDLE (WINAPI *FN_ReOpenFile)(HANDLE, DWORD, DWORD, DWORD);
typedef BOOL (WINAPI *FN_CancelIoEx)(HANDLE, LPOVERLAPPED);
typedef BOOL (WINAPI *FN_SetFileCompletionNotificationModes)(HANDLE, UCHAR);
typedef DWORD (WINAPI *FN_MsgWaitForMultipleObjectsEx)(DWORD, const HANDLE *, DWORD, DWORD, DWORD);

static FN_GetFileInformationByHandleEx pGetFileInformationByHandleEx;
static FN_SetFileInformationByHandle pSetFileInformationByHandle;
static FN_GetFinalPathNameByHandleW pGetFinalPathNameByHandleW;
static FN_GetVolumeInformationByHandleW pGetVolumeInformationByHandleW;
static FN_ReOpenFile pReOpenFile;
static FN_CancelIoEx pCancelIoEx;
static FN_SetFileCompletionNotificationModes pSetFileCompletionNotificationModes;
static FN_MsgWaitForMultipleObjectsEx pMsgWaitForMultipleObjectsEx;

#define FILE_BASIC_INFO_CLASS       0 /* FileBasicInfo */
#define FILE_STANDARD_INFO_CLASS    1 /* FileStandardInfo */
#ifndef FILE_SKIP_SET_EVENT_ON_HANDLE
#define FILE_SKIP_SET_EVENT_ON_HANDLE 2
#endif

/* A second handle to the object of Source under the number of Dead; NULL if the number does not come up. The kernel may
 * give out a free number again at once or as the last one. */
static HANDLE TakeNumber(HANDLE Dead, HANDLE Source)
{
    static HANDLE Other[4096];
    HANDLE Wanted = (HANDLE)((ULONG_PTR)Dead & ~(ULONG_PTR)3), Found = NULL;
    ULONG Count, Try;

    /* a thread of the thread pool may have the number for a moment */
    for (Try = 0; !Found && Try < 50; ++Try)
    {
        if (Try)
            Sleep(10);
        Count = 0;
        while (!Found && Count < _countof(Other) &&
               DuplicateHandle(GetCurrentProcess(), Source, GetCurrentProcess(), &Other[Count], 0, FALSE, DUPLICATE_SAME_ACCESS))
        {
            if (Other[Count] == Wanted)
                Found = Wanted;
            else
                ++Count;
        }
        while (Count)
            CloseHandle(Other[--Count]);
    }
    return Found;
}

/* the value of a console handle that is closed */
static HANDLE DeadConsoleHandle(PCWSTR Name)
{
    HANDLE Handle = OpenConsoleFile(Name, FALSE);

    ok(Handle != INVALID_HANDLE_VALUE && CloseHandle(Handle), "%ls: error %lu\n", Name, GetLastError());
    return Handle;
}

#define ok_dead(Call, Failure) \
    do { \
        SetLastError(0xdeadbeef); \
        ok((Call) == (Failure) && GetLastError() == ERROR_INVALID_HANDLE, "%s: " #Call ": no failure with error 6 (%lu)\n", \
           What, GetLastError()); \
    } while (0)

static LONG DeadCallbacks;

static VOID CALLBACK DeadCallback(PVOID Context, BOOLEAN TimedOut)
{
    InterlockedIncrement(&DeadCallbacks);
}

static VOID CALLBACK LiveCallback(PVOID Context, BOOLEAN TimedOut)
{
    SetEvent(Context);
}

static VOID CALLBACK DeadCompletion(DWORD Error, DWORD Bytes, LPOVERLAPPED Overlapped)
{
}

/* Pool: also the calls that start the thread pool, which opens handles of its own */
static void CheckDeadFile(PCSTR What, HANDLE Dead, BOOL Pool)
{
    LARGE_INTEGER Size;
    FILE_STANDARD_INFORMATION Standard;
    FILE_BASIC_INFORMATION Basic;
    WCHAR Path[MAX_PATH];
    OVERLAPPED Overlapped;
    FILETIME Time;
    CHAR Buffer[16];
    DWORD Bytes, Serial;
    USHORT Compression;
    HANDLE Port, Mapping;

    ok_dead(GetFileType(Dead), FILE_TYPE_UNKNOWN);
    ok_dead(GetFileSize(Dead, NULL), INVALID_FILE_SIZE);
    ok_dead(GetFileSizeEx(Dead, &Size), FALSE);
    ok_dead(pGetFileInformationByHandleEx(Dead, FILE_STANDARD_INFO_CLASS, &Standard, sizeof(Standard)), FALSE);
    ZeroMemory(&Basic, sizeof(Basic));
    ok_dead(pSetFileInformationByHandle(Dead, FILE_BASIC_INFO_CLASS, &Basic, sizeof(Basic)), FALSE);
    ok_dead(pGetFinalPathNameByHandleW(Dead, Path, _countof(Path), 0), 0);
    ok_dead(pGetVolumeInformationByHandleW(Dead, NULL, 0, &Serial, NULL, NULL, NULL, 0), FALSE);
    ok_dead(pReOpenFile(Dead, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0), INVALID_HANDLE_VALUE);
    ok_dead(DeviceIoControl(Dead, FSCTL_GET_COMPRESSION, NULL, 0, &Compression, sizeof(Compression), &Bytes, NULL), FALSE);
    Size.QuadPart = 0;
    ok_dead(SetFilePointerEx(Dead, Size, NULL, FILE_BEGIN), FALSE);
    ok_dead(SetEndOfFile(Dead), FALSE);
    ok_dead(LockFile(Dead, 0, 0, 1, 0), FALSE);
    ok_dead(UnlockFile(Dead, 0, 0, 1, 0), FALSE);
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    ok_dead(LockFileEx(Dead, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &Overlapped), FALSE);
    ok_dead(UnlockFileEx(Dead, 0, 1, 0, &Overlapped), FALSE);
    ok_dead(GetFileTime(Dead, NULL, NULL, &Time), FALSE);
    ZeroMemory(&Time, sizeof(Time));
    ok_dead(SetFileTime(Dead, NULL, NULL, &Time), FALSE);
    ok_dead(SetFileShortNameW(Dead, L"CWHSHORT.TMP"), FALSE);
    ok_dead(CancelIo(Dead), FALSE);
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    ok_dead(pCancelIoEx(Dead, &Overlapped), FALSE);
    ok_dead(pCancelIoEx(Dead, NULL), FALSE);
    ok_dead(pSetFileCompletionNotificationModes(Dead, FILE_SKIP_SET_EVENT_ON_HANDLE), FALSE);
    ok_dead(ReadFileEx(Dead, Buffer, sizeof(Buffer), &Overlapped, DeadCompletion), FALSE);
    ok_dead(WriteFileEx(Dead, Buffer, sizeof(Buffer), &Overlapped, DeadCompletion), FALSE);
    /* sizes given: without a file this would be a section of the page file */
    SetLastError(0xdeadbeef);
    Mapping = CreateFileMappingW(Dead, NULL, PAGE_READONLY, 0, 1, NULL);
    ok(!Mapping && GetLastError() == ERROR_INVALID_HANDLE, "%s: CreateFileMappingW: %p, error %lu\n", What, Mapping, GetLastError());
    if (Mapping)
        CloseHandle(Mapping);
    /* last: a file stays with its port */
    if (Pool)
        ok_dead(BindIoCompletionCallback(Dead, DeadCompletion, 0), FALSE);
    SetLastError(0xdeadbeef);
    Port = CreateIoCompletionPort(Dead, NULL, 0, 1);
    ok(!Port && GetLastError() == ERROR_INVALID_HANDLE, "%s: CreateIoCompletionPort: %p, error %lu\n", What, Port, GetLastError());
    if (Port)
        CloseHandle(Port);
}

static void CheckDeadPipe(PCSTR What, HANDLE Dead)
{
    DWORD Value, Mode = PIPE_READMODE_BYTE;
    CHAR Out[4];

    ok_dead(GetFileType(Dead), FILE_TYPE_UNKNOWN);
    ok_dead(WriteConsoleW(Dead, L"x", 1, &Value, NULL), FALSE);
    ok_dead(PeekNamedPipe(Dead, NULL, 0, NULL, &Value, NULL), FALSE);
    ok_dead(GetNamedPipeInfo(Dead, &Value, NULL, NULL, NULL), FALSE);
    ok_dead(GetNamedPipeHandleStateW(Dead, &Value, NULL, NULL, NULL, NULL, 0), FALSE);
    ok_dead(SetNamedPipeHandleState(Dead, &Mode, NULL, NULL), FALSE);
    ok_dead(TransactNamedPipe(Dead, "x", 1, Out, sizeof(Out), &Value, NULL), FALSE);
    ok_dead(ConnectNamedPipe(Dead, NULL), FALSE);
    ok_dead(DisconnectNamedPipe(Dead), FALSE);
}

static void CheckDeadMailslot(PCSTR What, HANDLE Dead)
{
    DWORD Value;

    ok_dead(GetMailslotInfo(Dead, &Value, NULL, NULL, NULL), FALSE);
    ok_dead(SetMailslotInfo(Dead, 0), FALSE);
}

/* Signal and Done: events that were there before the console handle was closed, so that they do not have its number.
 * A live handle with its two low bits set can be waited on, as the kernel32 test sync of Wine checks. */
static void CheckDeadWaits(PCSTR What, HANDLE Dead, HANDLE Signal, HANDLE Done, BOOL Pool)
{
    HANDLE Handles[10], Wait, Live, Saved = GetStdHandle(STD_OUTPUT_HANDLE);
    ULONG i;

    ResetEvent(Signal);
    ResetEvent(Done);
    ok(SetStdHandle(STD_OUTPUT_HANDLE, Dead), "%s: SetStdHandle failed: %lu\n", What, GetLastError());
    ok_dead(WaitForSingleObject(Dead, 0), WAIT_FAILED);
    ok_dead(WaitForSingleObject((HANDLE)(ULONG_PTR)STD_OUTPUT_HANDLE, 0), WAIT_FAILED);
    ok_dead(WaitForSingleObjectEx(Dead, 0, TRUE), WAIT_FAILED);
    /* the call has a buffer of its own for up to eight handles */
    for (i = 0; i < _countof(Handles); ++i)
        Handles[i] = Signal;
    Handles[1] = Dead;
    ok_dead(WaitForMultipleObjects(2, Handles, FALSE, 0), WAIT_FAILED);
    ok_dead(WaitForMultipleObjectsEx(_countof(Handles), Handles, FALSE, 0, TRUE), WAIT_FAILED);
    ok_dead(SignalObjectAndWait(Signal, Dead, 0, FALSE), WAIT_FAILED);
    ok_dead(pMsgWaitForMultipleObjectsEx(1, &Dead, 0, 0, 0), WAIT_FAILED);

    if (!Pool)
    {
        SetStdHandle(STD_OUTPUT_HANDLE, Saved);
        return;
    }

    /* A callback does not come for the dead value: the live wait that is registered after it is answered, and both are
     * gone with their callbacks before the count is read */
    DeadCallbacks = 0;
    Wait = Live = NULL;
    RegisterWaitForSingleObject(&Wait, Dead, DeadCallback, NULL, INFINITE, WT_EXECUTEONLYONCE);
    SetEvent(Signal);
    ok(RegisterWaitForSingleObject(&Live, Signal, LiveCallback, Done, INFINITE, WT_EXECUTEONLYONCE),
       "%s: RegisterWaitForSingleObject failed: %lu\n", What, GetLastError());
    ok(WaitForSingleObject(Done, 30000) == WAIT_OBJECT_0, "%s: no callback for the live event\n", What);
    if (Wait)
        UnregisterWaitEx(Wait, INVALID_HANDLE_VALUE);
    if (Live)
        UnregisterWaitEx(Live, INVALID_HANDLE_VALUE);
    ok(DeadCallbacks == 0, "%s: %ld callbacks for a dead handle\n", What, DeadCallbacks);
    SetStdHandle(STD_OUTPUT_HANDLE, Saved);

    /* a live handle with its low bits set, which looks like the value of a console handle */
    SetEvent(Signal);
    Live = (HANDLE)((ULONG_PTR)Signal | 3);
    ok(WaitForSingleObject(Live, 0) == WAIT_OBJECT_0, "%s: a live event with its low bits set: error %lu\n", What, GetLastError());
    ok(pMsgWaitForMultipleObjectsEx(1, &Live, 0, 0, 0) == WAIT_OBJECT_0, "%s: MsgWaitForMultipleObjectsEx, a live event with its low bits set: error %lu\n", What,
       GetLastError());
    ResetEvent(Signal);
}

/* The calls that change or lock a file, for a live handle with its low bits set: they answer as for the handle itself */
static void CheckLiveFile(HANDLE Object, int Bits)
{
    HANDLE Handle = (HANDLE)((ULONG_PTR)Object | Bits);
    LARGE_INTEGER Ten, Size;
    FILETIME Set = {0, 0x01d00000 + Bits}, Read;
    OVERLAPPED Overlapped;
    BOOL Plain, Marked;
    DWORD Error, Value;

    Ten.QuadPart = 10;
    ok(SetFilePointerEx(Handle, Ten, NULL, FILE_BEGIN) && SetFilePointer(Object, 0, NULL, FILE_CURRENT) == 10,
       "bits %d: SetFilePointerEx: error %lu\n", Bits, GetLastError());
    ok(SetEndOfFile(Handle) && GetFileSizeEx(Object, &Size) && Size.QuadPart == 10, "bits %d: SetEndOfFile: error %lu\n", Bits, GetLastError());
    ok(LockFile(Handle, 0, 0, 4, 0), "bits %d: LockFile: error %lu\n", Bits, GetLastError());
    ok(UnlockFile(Handle, 0, 0, 4, 0), "bits %d: UnlockFile: error %lu\n", Bits, GetLastError());
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    ok(LockFileEx(Handle, LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK, 0, 4, 0, &Overlapped),
       "bits %d: LockFileEx: error %lu\n", Bits, GetLastError());
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    ok(UnlockFileEx(Handle, 0, 4, 0, &Overlapped), "bits %d: UnlockFileEx: error %lu\n", Bits, GetLastError());
    ok(SetFileTime(Handle, NULL, NULL, &Set), "bits %d: SetFileTime: error %lu\n", Bits, GetLastError());
    ok(GetFileTime(Handle, NULL, NULL, &Read) && !CompareFileTime(&Read, &Set), "bits %d: GetFileTime: error %lu\n", Bits, GetLastError());
    /* It needs a file system with short names, and a right */
    SetLastError(0xdeadbeef);
    Plain = SetFileShortNameW(Object, L"CWHSHORT.TMP");
    Error = GetLastError();
    SetLastError(0xdeadbeef);
    Marked = SetFileShortNameW(Handle, L"CWHSHORT.TMP");
    ok(Marked == Plain && GetLastError() == Error, "bits %d: SetFileShortNameW: %d, error %lu, expected %d, %lu\n",
       Bits, Marked, GetLastError(), Plain, Error);
    SetLastError(0xdeadbeef);
    Marked = SetFileShortNameA(Handle, "CWHSHORT.TMP");
    ok(Marked == Plain && GetLastError() == Error, "bits %d: SetFileShortNameA: %d, error %lu, expected %d, %lu\n",
       Bits, Marked, GetLastError(), Plain, Error);
    ok(SetHandleInformation(Handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) && GetHandleInformation(Object, &Value) &&
       Value == HANDLE_FLAG_INHERIT, "bits %d: SetHandleInformation: error %lu\n", Bits, GetLastError());
    ok(SetHandleInformation(Handle, HANDLE_FLAG_INHERIT, 0), "bits %d: SetHandleInformation: error %lu\n", Bits, GetLastError());
}

/* a live handle with its two low bits set is the same handle, although it looks like the value of a console handle */
static void TestLiveHandles(void)
{
    WCHAR Path[MAX_PATH], File[MAX_PATH];
    FILE_STANDARD_INFORMATION Standard;
    LARGE_INTEGER Size;
    HANDLE Object, Handle, Read, Write, Copy;
    BY_HANDLE_FILE_INFORMATION Info;
    CHAR Buffer[4];
    DWORD Value;

    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"cwh", 0, File);
    Object = CreateFileW(File, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(Object != INVALID_HANDLE_VALUE, "%ls: error %lu\n", File, GetLastError());
    SetFilePointer(Object, 32, NULL, FILE_BEGIN);
    SetEndOfFile(Object);
    Handle = (HANDLE)((ULONG_PTR)Object | 3);
    ok(GetFileType(Handle) == FILE_TYPE_DISK, "file: GetFileType %lu, error %lu\n", GetFileType(Handle), GetLastError());
    ok(GetFileSize(Handle, NULL) == 32, "file: GetFileSize: error %lu\n", GetLastError());
    ok(GetFileSizeEx(Handle, &Size) && Size.QuadPart == 32, "file: GetFileSizeEx: error %lu\n", GetLastError());
    ok(pGetFileInformationByHandleEx(Handle, FILE_STANDARD_INFO_CLASS, &Standard, sizeof(Standard)),
       "file: GetFileInformationByHandleEx: error %lu\n", GetLastError());
    ok(CancelIo(Handle), "file: CancelIo: error %lu\n", GetLastError());
    ok(GetFileInformationByHandle(Handle, &Info) && Info.nFileSizeLow == 32, "file: GetFileInformationByHandle: error %lu\n", GetLastError());
    ok(SetFilePointer(Handle, 0, NULL, FILE_BEGIN) == 0, "file: SetFilePointer: error %lu\n", GetLastError());
    ok(WriteFile(Handle, "ab", 2, &Value, NULL) && Value == 2, "file: WriteFile: error %lu\n", GetLastError());
    ok(FlushFileBuffers(Handle), "file: FlushFileBuffers: error %lu\n", GetLastError());
    ok(SetFilePointer(Handle, 0, NULL, FILE_BEGIN) == 0, "file: SetFilePointer: error %lu\n", GetLastError());
    ok(ReadFile(Handle, Buffer, 2, &Value, NULL) && Value == 2 && !memcmp(Buffer, "ab", 2), "file: ReadFile: error %lu\n", GetLastError());
    ok(GetHandleInformation(Handle, &Value) && !Value, "file: GetHandleInformation: error %lu\n", GetLastError());
    ok(DuplicateHandle(GetCurrentProcess(), Handle, GetCurrentProcess(), &Copy, 0, FALSE, DUPLICATE_SAME_ACCESS) &&
       GetFileType(Copy) == FILE_TYPE_DISK && CloseHandle(Copy), "file: DuplicateHandle: error %lu\n", GetLastError());
    for (Value = 1; Value <= 3; ++Value)
        CheckLiveFile(Object, Value);
    /* it closes the file, which is not open under its own value then */
    ok(CloseHandle(Handle), "file: CloseHandle: error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(GetFileType(Object) == FILE_TYPE_UNKNOWN && GetLastError() == ERROR_INVALID_HANDLE, "file: open after CloseHandle\n");

    ok(CreatePipe(&Read, &Write, NULL, 0), "CreatePipe: error %lu\n", GetLastError());
    Handle = (HANDLE)((ULONG_PTR)Read | 3);
    ok(GetFileType(Handle) == FILE_TYPE_PIPE, "pipe: GetFileType %lu, error %lu\n", GetFileType(Handle), GetLastError());
    ok(PeekNamedPipe(Handle, NULL, 0, NULL, &Value, NULL), "pipe: PeekNamedPipe: error %lu\n", GetLastError());
    ok(GetNamedPipeInfo(Handle, &Value, NULL, NULL, NULL), "pipe: GetNamedPipeInfo: error %lu\n", GetLastError());
    ok(GetNamedPipeHandleStateA(Handle, &Value, NULL, NULL, NULL, NULL, 0), "pipe: GetNamedPipeHandleState: error %lu\n", GetLastError());
    Handle = (HANDLE)((ULONG_PTR)Write | 3);
    SetLastError(0xdeadbeef);
    ok(!SetEndOfFile(Handle) && GetLastError() == ERROR_INVALID_PARAMETER, "pipe: SetEndOfFile: error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!LockFile(Handle, 0, 0, 4, 0) && GetLastError() == ERROR_INVALID_FUNCTION, "pipe: LockFile: error %lu\n", GetLastError());
    ok(SetHandleInformation(Handle, HANDLE_FLAG_INHERIT, 0), "pipe: SetHandleInformation: error %lu\n", GetLastError());
    CloseHandle(Read);
    CloseHandle(Write);
}

static void TestDeadHandle(PCWSTR Name)
{
    HANDLE Saved = GetStdHandle(STD_ERROR_HANDLE), Dead, Object, Taken, Client, Signal, Done, Holder;
    HANDLE Kept[8];
    ULONG KeptCount = 0;
    WCHAR Path[MAX_PATH], File[MAX_PATH];
    CHAR What[64];
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll"), User32 = LoadLibraryW(L"user32.dll");

    pGetFileInformationByHandleEx = (FN_GetFileInformationByHandleEx)GetProcAddress(Kernel32, "GetFileInformationByHandleEx");
    pSetFileInformationByHandle = (FN_SetFileInformationByHandle)GetProcAddress(Kernel32, "SetFileInformationByHandle");
    pGetFinalPathNameByHandleW = (FN_GetFinalPathNameByHandleW)GetProcAddress(Kernel32, "GetFinalPathNameByHandleW");
    pGetVolumeInformationByHandleW = (FN_GetVolumeInformationByHandleW)GetProcAddress(Kernel32, "GetVolumeInformationByHandleW");
    pReOpenFile = (FN_ReOpenFile)GetProcAddress(Kernel32, "ReOpenFile");
    pCancelIoEx = (FN_CancelIoEx)GetProcAddress(Kernel32, "CancelIoEx");
    pSetFileCompletionNotificationModes = (FN_SetFileCompletionNotificationModes)GetProcAddress(Kernel32, "SetFileCompletionNotificationModes");
    pMsgWaitForMultipleObjectsEx = (FN_MsgWaitForMultipleObjectsEx)GetProcAddress(User32, "MsgWaitForMultipleObjectsEx");
    if (!pGetVolumeInformationByHandleW || !pSetFileInformationByHandle || !pMsgWaitForMultipleObjectsEx)
    {
        skip("no file calls by handle\n");
        return;
    }

    Signal = CreateEventW(NULL, TRUE, FALSE, NULL);
    Done = CreateEventW(NULL, TRUE, FALSE, NULL);

    /* The number of the closed handle, that is its value without the two low bits, is not the test's to choose: the
     * process may hold it for something else. Another closed value is used then; the earlier ones are opened again and
     * kept, so that they are not given out once more. */
    for (;;)
    {
        Dead = DeadConsoleHandle(Name);
        if (Dead == INVALID_HANDLE_VALUE)
            goto Cleanup;
        if (!((ULONG_PTR)Dead & 3))
        {
            skip("console handles are handles of the kernel here\n");
            goto Cleanup;
        }

        /* The calls refuse a dead value that is a standard handle. Another one is the same value as a live handle with
         * its two low bits set. */
        ok(SetStdHandle(STD_ERROR_HANDLE, Dead), "SetStdHandle failed: %lu\n", GetLastError());

        /* the number names nothing */
        StringCchPrintfA(What, _countof(What), "closed %ls", Name);
        CheckDeadFile(What, Dead, FALSE);
        CheckDeadPipe(What, Dead);
        CheckDeadMailslot(What, Dead);
        CheckDeadWaits(What, Dead, Signal, Done, FALSE);

        /* An event has the number while the next object is opened, so that the object does not get it by itself */
        Holder = TakeNumber(Dead, Signal);
        if (Holder || KeptCount == _countof(Kept))
            break;

        trace("%ls: the number of the closed handle %p is in use\n", Name, Dead);
        SetStdHandle(STD_ERROR_HANDLE, Saved);
        Kept[KeptCount] = OpenConsoleFile(Name, FALSE);
        if (Kept[KeptCount] == INVALID_HANDLE_VALUE)
            break;
        ++KeptCount;
    }
    ok(Holder != NULL, "the number of the closed handle did not come up\n");
    if (!Holder)
        goto Cleanup;

    /* it names a file */
    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"cwh", 0, File);
    Object = CreateFileW(File, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OVERLAPPED, NULL);
    ok(Object != INVALID_HANDLE_VALUE, "%ls: error %lu\n", File, GetLastError());
    SetFilePointer(Object, 32, NULL, FILE_BEGIN);
    SetEndOfFile(Object);
    CloseHandle(Holder);
    Taken = TakeNumber(Dead, Object);
    ok(Taken != NULL, "the number of the closed handle did not come up for a file\n");
    if (Taken)
    {
        ok(GetFileType(Taken) == FILE_TYPE_DISK, "the file under the number: error %lu\n", GetLastError());
        StringCchPrintfA(What, _countof(What), "closed %ls, now a file", Name);
        CheckDeadFile(What, Dead, TRUE);
        /* not a standard handle either */
        SetStdHandle(STD_ERROR_HANDLE, Saved);
        ok_dead(pCancelIoEx(Dead, NULL), FALSE);
        SetStdHandle(STD_ERROR_HANDLE, Dead);
        CloseHandle(Taken);
    }
    Holder = TakeNumber(Dead, Signal);
    CloseHandle(Object);

    /* a pipe */
    StringCchPrintfW(Path, _countof(Path), L"\\\\.\\pipe\\cwh%lx", GetCurrentProcessId());
    Object = CreateNamedPipeW(Path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT, 1, 64, 64, 0, NULL);
    Client = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(Object != INVALID_HANDLE_VALUE && Client != INVALID_HANDLE_VALUE, "pipe: error %lu\n", GetLastError());
    CloseHandle(Holder);
    Taken = TakeNumber(Dead, Object);
    ok(Taken != NULL, "the number of the closed handle did not come up for a pipe\n");
    if (Taken)
    {
        ok(GetFileType(Taken) == FILE_TYPE_PIPE, "the pipe under the number: error %lu\n", GetLastError());
        StringCchPrintfA(What, _countof(What), "closed %ls, now a pipe", Name);
        CheckDeadPipe(What, Dead);
        CloseHandle(Taken);
    }
    Holder = TakeNumber(Dead, Signal);
    CloseHandle(Client);
    CloseHandle(Object);

    StringCchPrintfW(Path, _countof(Path), L"\\\\.\\mailslot\\cwh%lx", GetCurrentProcessId());
    Object = CreateMailslotW(Path, 0, 0, NULL);
    ok(Object != INVALID_HANDLE_VALUE, "mailslot: error %lu\n", GetLastError());
    CloseHandle(Holder);
    Taken = TakeNumber(Dead, Object);
    ok(Taken != NULL, "the number of the closed handle did not come up for a mailslot\n");
    if (Taken)
    {
        StringCchPrintfA(What, _countof(What), "closed %ls, now a mailslot", Name);
        CheckDeadMailslot(What, Dead);
        CloseHandle(Taken);
    }
    Holder = TakeNumber(Dead, Signal);
    CloseHandle(Object);

    /* an event that is signaled */
    Object = CreateEventW(NULL, TRUE, TRUE, NULL);
    CloseHandle(Holder);
    Taken = TakeNumber(Dead, Object);
    ok(Taken != NULL, "the number of the closed handle did not come up for an event\n");
    if (Taken)
    {
        ok(WaitForSingleObject(Taken, 0) == WAIT_OBJECT_0, "the event under the number: error %lu\n", GetLastError());
        StringCchPrintfA(What, _countof(What), "closed %ls, now an event", Name);
        CheckDeadWaits(What, Dead, Signal, Done, TRUE);
        CloseHandle(Taken);
    }
    CloseHandle(Object);

Cleanup:
    SetStdHandle(STD_ERROR_HANDLE, Saved);
    while (KeptCount)
        CloseHandle(Kept[--KeptCount]);
    CloseHandle(Done);
    CloseHandle(Signal);
}

START_TEST(ConsoleWaitHandle)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    HANDLE Input, Output, Duplicate;
    char **argv;
    int argc;

    pNtCreateWaitCompletionPacket = (FN_NtCreateWaitCompletionPacket)GetProcAddress(Ntdll, "NtCreateWaitCompletionPacket");
    pNtAssociateWaitCompletionPacket =
        (FN_NtAssociateWaitCompletionPacket)GetProcAddress(Ntdll, "NtAssociateWaitCompletionPacket");
    pInitializeProcThreadAttributeList = (FN_InitializeProcThreadAttributeList)
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "InitializeProcThreadAttributeList");
    pUpdateProcThreadAttribute = (FN_UpdateProcThreadAttribute)
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "UpdateProcThreadAttribute");
    pDeleteProcThreadAttributeList = (FN_DeleteProcThreadAttributeList)
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "DeleteProcThreadAttributeList");
    if (!pNtCreateWaitCompletionPacket || !pNtAssociateWaitCompletionPacket)
    {
        skip("no wait completion packets\n");
        return;
    }

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(Child((HANDLE)(ULONG_PTR)_strtoui64(argv[3], NULL, 16)));
    if (argc >= 3 && !strcmp(argv[2], "stdchild"))
        ExitProcess(StdChild());

    if (!GetConsoleWindow() && !AllocConsole())
    {
        skip("no console\n");
        return;
    }

    Input = OpenConsoleFile(L"CONIN$", TRUE);
    Output = OpenConsoleFile(L"CONOUT$", FALSE);
    ok(Input != INVALID_HANDLE_VALUE && Output != INVALID_HANDLE_VALUE, "CONIN$ / CONOUT$ failed: %lu\n", GetLastError());
    if (Input == INVALID_HANDLE_VALUE || Output == INVALID_HANDLE_VALUE)
        return;

    TestInput("CONIN$", Input);
    TestOutput("CONOUT$", Output);
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_CHAR)
        TestInput("standard input", GetStdHandle(STD_INPUT_HANDLE));

    ok(DuplicateHandle(GetCurrentProcess(), Input, GetCurrentProcess(), &Duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS),
       "DuplicateHandle failed: %lu\n", GetLastError());
    TestInput("duplicated CONIN$", Duplicate);
    ok(CloseHandle(Duplicate), "CloseHandle failed: %lu\n", GetLastError());
    ok(Poll(Duplicate) == STATUS_INVALID_HANDLE, "closed CONIN$ duplicate: wait status 0x%08lx\n", Poll(Duplicate));
    ok(Poll(Input) == STATUS_TIMEOUT, "CONIN$ after its duplicate was closed: wait status 0x%08lx\n", Poll(Input));

    RunChild("inherited CONIN$", Input, FALSE);
    RunChild("CONIN$ in a handle list", Input, TRUE);
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_CHAR)
        RunStdChild();

    CloseHandle(Output);
    CloseHandle(Input);

    TestDeadHandle(L"CONIN$");
    TestDeadHandle(L"CONOUT$");
    TestLiveHandles();
}

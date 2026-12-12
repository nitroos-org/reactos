/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Waits on console handles made below kernel32: NtWaitForSingleObject and a wait completion packet
 *              (the way a runtime watches its console input on an I/O completion port) on console input and
 *              output handles, duplicated, closed and inherited ones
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
}

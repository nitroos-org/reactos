/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The subsystem server keeps no handle of a new process whose registration it refuses
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#define WIN32_NO_STATUS
#include <apitest.h>
#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <reactos/subsys/csr/csr.h>
#include <reactos/subsys/win/basemsg.h>

/* The registrations of one shape. Each has a process and a thread handle in the server. */
#define ROUNDS  40

/* What the server may open and close for others meanwhile */
#define NOISE   20

typedef NTSTATUS (NTAPI *PRTL_CREATE_USER_THREAD)(HANDLE, PSECURITY_DESCRIPTOR, BOOLEAN, ULONG, SIZE_T, SIZE_T,
                                                  PTHREAD_START_ROUTINE, PVOID, PHANDLE, PCLIENT_ID);

static PRTL_CREATE_USER_THREAD pRtlCreateUserThread;

/* The number of handles of the subsystem server of our session, -1 if it was not found */
static LONG HandlesOfServer(void)
{
    ULONG Size = 0x40000;
    PSYSTEM_PROCESS_INFORMATION Buffer, Info;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"csrss.exe");
    NTSTATUS Status;
    LONG Count = -1;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer) return -1;
        Status = NtQuerySystemInformation(SystemProcessInformation, Buffer, Size, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH) break;
        HeapFree(GetProcessHeap(), 0, Buffer);
        Size *= 2;
    }
    if (NT_SUCCESS(Status))
    {
        for (Info = Buffer; ; Info = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Info + Info->NextEntryOffset))
        {
            if (Info->SessionId == NtCurrentPeb()->SessionId && RtlEqualUnicodeString(&Info->ImageName, &Name, TRUE))
                Count = Info->HandleCount;
            if (!Info->NextEntryOffset) break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Count;
}

/* The least of a few looks: a handle that is open for a moment only does not count */
static LONG ServerHandles(void)
{
    LONG Count, Least = MAXLONG;
    ULONG i;

    for (i = 0; i < 10; i++)
    {
        Count = HandlesOfServer();
        if (Count < Least) Least = Count;
        Sleep(50);
    }
    return Least;
}

/* A process of our image that nobody registered */
static NTSTATUS CreateBareProcess(PHANDLE Process, PVOID *Entry)
{
    WCHAR Self[MAX_PATH];
    HANDLE File, Section;
    SECTION_IMAGE_INFORMATION ImageInfo;
    NTSTATUS Status;

    GetModuleFileNameW(NULL, Self, MAX_PATH);
    File = CreateFileW(Self, GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) return STATUS_UNSUCCESSFUL;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, NULL, PAGE_EXECUTE, SEC_IMAGE, File);
    CloseHandle(File);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQuerySection(Section, SectionImageInformation, &ImageInfo, sizeof(ImageInfo), NULL);
    if (NT_SUCCESS(Status))
    {
        *Entry = ImageInfo.TransferAddress;
        Status = NtCreateProcessEx(Process, PROCESS_ALL_ACCESS, NULL, NtCurrentProcess(), 0, Section, NULL, NULL, FALSE);
    }
    NtClose(Section);
    return Status;
}

static NTSTATUS Register(HANDLE Process, HANDLE Thread, PCLIENT_ID ClientId)
{
    BASE_API_MESSAGE ApiMessage;
    PBASE_CREATE_PROCESS Request = &ApiMessage.Data.CreateProcessRequest;

    RtlZeroMemory(&ApiMessage, sizeof(ApiMessage));
    /* Bit 1: a program without a console */
    Request->ProcessHandle = (HANDLE)((ULONG_PTR)Process | 2);
    Request->ThreadHandle = Thread;
    Request->ClientId = *ClientId;
#ifdef _WIN64
    Request->ProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
#else
    Request->ProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
#endif
    CsrClientCallServer((PCSR_API_MESSAGE)&ApiMessage, NULL,
                        CSR_CREATE_API_NUMBER(BASESRV_SERVERDLL_INDEX, BasepCreateProcess),
                        sizeof(*Request));
    return ApiMessage.Status;
}

/* Registers a process with a thread that has ended; with OtherThread the process itself is still there */
static BOOL RefusedRegistration(BOOL OtherThread)
{
    HANDLE Process, Thread, Other = NULL;
    CLIENT_ID ClientId, OtherId;
    PVOID Entry;
    NTSTATUS Status;
    BOOL Refused = FALSE;

    Status = CreateBareProcess(&Process, &Entry);
    ok(NT_SUCCESS(Status), "no process: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status)) return FALSE;

    Status = pRtlCreateUserThread(Process, NULL, TRUE, 0, 0, 0, (PTHREAD_START_ROUTINE)Entry, NULL, &Thread, &ClientId);
    if (NT_SUCCESS(Status) && OtherThread)
        Status = pRtlCreateUserThread(Process, NULL, TRUE, 0, 0, 0, (PTHREAD_START_ROUTINE)Entry, NULL, &Other, &OtherId);
    ok(NT_SUCCESS(Status), "no thread: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        NtTerminateThread(Thread, STATUS_SUCCESS);
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the thread did not end\n");
        if (OtherThread)
        {
            ok(WaitForSingleObject(Process, 0) == WAIT_TIMEOUT, "the process has ended\n");
        }

        Status = Register(Process, Thread, &ClientId);
        Refused = !NT_SUCCESS(Status);
        ok(Refused, "registered: 0x%lx\n", Status);
        NtClose(Thread);
        if (Other) NtClose(Other);
    }
    NtTerminateProcess(Process, STATUS_SUCCESS);
    NtClose(Process);
    return Refused;
}

static void TestRefused(BOOL OtherThread)
{
    LONG Before, After;
    ULONG i;

    Before = ServerHandles();
    ok(Before > 0, "no handle count\n");
    for (i = 0; i < ROUNDS; i++)
    {
        if (!RefusedRegistration(OtherThread)) break;
    }
    After = ServerHandles();
    trace("other thread %d: %ld handles, then %ld\n", OtherThread, Before, After);
    ok(After < Before + NOISE, "%lu registrations refused: the server has %ld handles, had %ld\n", i, After, Before);
}

/* The server lets go of a process that was registered and has ended, and closes nothing twice */
static void TestRegistered(void)
{
    WCHAR CommandLine[] = L"cmd.exe /c exit 7";
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    LONG Before, After;
    DWORD Code;
    ULONG i;

    Before = ServerHandles();
    for (i = 0; i < 10; i++)
    {
        if (!CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
        {
            ok(0, "CreateProcessW: %lu\n", GetLastError());
            break;
        }
        ok(WaitForSingleObject(ProcessInfo.hProcess, 20000) == WAIT_OBJECT_0, "the child did not end\n");
        Code = 0;
        GetExitCodeProcess(ProcessInfo.hProcess, &Code);
        ok(Code == 7, "the child ended with %lu\n", Code);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
    After = ServerHandles();
    trace("registered: %ld handles, then %ld\n", Before, After);
    ok(After < Before + NOISE, "%lu processes ended: the server has %ld handles, had %ld\n", i, After, Before);
}

START_TEST(FailedRegistration)
{
    /* The NDK declares another form for this version */
    pRtlCreateUserThread = (PRTL_CREATE_USER_THREAD)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlCreateUserThread");
    if (!pRtlCreateUserThread)
    {
        skip("no RtlCreateUserThread\n");
        return;
    }

    TestRefused(FALSE);
    TestRefused(TRUE);
    TestRegistered();
}

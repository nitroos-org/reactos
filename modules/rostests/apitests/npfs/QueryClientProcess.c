/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Named Pipe File System (NPFS) FSCTL_PIPE_QUERY_CLIENT_PROCESS contract test.
 *              Output buffers smaller than the two leading pointer-sized fields (16 bytes on a 64-bit
 *              system) are rejected without a write; from user mode the record is empty (the process ids
 *              are read with GetNamedPipeClientProcessId and GetNamedPipeServerProcessId), 16 bytes up to
 *              an output of 55 bytes and 56 bytes from there, for a 32-bit caller as well. The same source
 *              runs as a 32-bit program on a 64-bit system. Measured on Windows 10 (64-bit). The record is
 *              made of pointer-sized fields (two pointers, DataLength, Buffer[17]), so a native 32-bit
 *              system has 8 and 44 bytes; those sizes are not measured on 32-bit Windows and are traced only.
 */

#include <apitest.h>
#include <ndk/ntndk.h>

/* The record of a 64-bit system: two pointer-sized fields, DataLength, Buffer[17] */
#define RECORD_SIZE_64   56
#define RECORD_MINIMUM_64 16
#define RECORD_SIZE_32   44
#define RECORD_MINIMUM_32 8

typedef BOOL (WINAPI *PGET_PIPE_ID)(HANDLE, PULONG);
typedef BOOL (WINAPI *PIS_WOW64)(HANDLE, PBOOL);

static ULONG RECORD_SIZE;
static ULONG RECORD_MINIMUM;
static BOOL Measured;

/* The driver is the native system's: 64-bit for a 64-bit program and for a 32-bit program under WoW64 */
static
void
GetRecordSizes(void)
{
    PIS_WOW64 pIsWow64Process = (PIS_WOW64)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process");
    BOOL Wow64 = FALSE;

    if (pIsWow64Process)
        pIsWow64Process(GetCurrentProcess(), &Wow64);
    Measured = sizeof(PVOID) == 8 || Wow64;
    RECORD_SIZE = Measured ? RECORD_SIZE_64 : RECORD_SIZE_32;
    RECORD_MINIMUM = Measured ? RECORD_MINIMUM_64 : RECORD_MINIMUM_32;
}

/* The sizes are asserted where they are measured and traced on a native 32-bit system */
static
void
CheckSized(BOOL Condition, PCSTR What, ULONG Length, ULONG Value)
{
    if (Measured)
        ok(Condition, "%s (length %lu): got 0x%lx\n", What, Length, Value);
    else
        trace("not measured on 32-bit Windows: %s (length %lu): got 0x%lx, %s\n", What, Length, Value,
              Condition ? "as the layout gives" : "differs from the layout");
}

START_TEST(NpfsQueryClientProcess)
{
    NTSTATUS Status;
    HANDLE hPipe, hClient;
    IO_STATUS_BLOCK Iosb;
    UCHAR Out[RECORD_SIZE_64 + 8];
    ULONG Length, i, Id;
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    PGET_PIPE_ID pGetClientId = (PGET_PIPE_ID)GetProcAddress(hKernel32, "GetNamedPipeClientProcessId");
    PGET_PIPE_ID pGetServerId = (PGET_PIPE_ID)GetProcAddress(hKernel32, "GetNamedPipeServerProcessId");
    BOOL Ret;

    GetRecordSizes();
    hPipe = CreateNamedPipeW(L"\\\\.\\pipe\\NpfsQcpApiTestPipe",
                             PIPE_ACCESS_DUPLEX,
                             PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                             1, 256, 256, 0, NULL);
    if (hPipe == INVALID_HANDLE_VALUE)
    {
        skip("Failed to create the named pipe: 0x%08lX\n", GetLastError());
        return;
    }

    hClient = CreateFileW(L"\\\\.\\pipe\\NpfsQcpApiTestPipe", GENERIC_READ | GENERIC_WRITE,
                          0, NULL, OPEN_EXISTING, 0, NULL);
    if (hClient == INVALID_HANDLE_VALUE)
    {
        skip("Failed to connect to the named pipe: 0x%08lX\n", GetLastError());
        CloseHandle(hPipe);
        return;
    }

    /* Every length below the two leading fields is rejected without writing (on 64-bit, lengths 8..15 used to
       pass the check and overflow the buffer; a 32-bit caller has no smaller form) */
    for (Length = 0; Length < RECORD_MINIMUM; Length++)
    {
        RtlFillMemory(Out, sizeof(Out), 0xCC);
        Iosb.Information = 0x12345678;
        Status = NtFsControlFile(hPipe, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_QUERY_CLIENT_PROCESS,
                                 NULL, 0, Out, Length);
        CheckSized(Status == STATUS_INVALID_PARAMETER, "status of a short output", Length, (ULONG)Status);
        CheckSized(Iosb.Information == 0x12345678, "information of a short output", Length, (ULONG)Iosb.Information);
        for (i = 0; i < sizeof(Out) && Out[i] == 0xCC; i++) { }
        ok(i == sizeof(Out), "Output buffer modified on failure (length %lu)\n", Length);
    }

    /* The two leading fields up to one byte less than the record: those bytes are reported; the process is not
       in the record */
    for (Length = RECORD_MINIMUM; Length < RECORD_SIZE; Length += 13)
    {
        RtlFillMemory(Out, sizeof(Out), 0xCC);
        Status = NtFsControlFile(hPipe, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_QUERY_CLIENT_PROCESS,
                                 NULL, 0, Out, Length);
        CheckSized(Status == STATUS_SUCCESS, "status of the leading fields", Length, (ULONG)Status);
        CheckSized(Iosb.Information == RECORD_MINIMUM, "information of the leading fields", Length,
                   (ULONG)Iosb.Information);
        for (i = RECORD_MINIMUM; i < sizeof(Out) && Out[i] == 0xCC; i++) { }
        CheckSized(i == sizeof(Out), "output past the leading fields", Length, i);
    }

    /* Full size and more: the whole record is reported, nothing beyond it */
    for (Length = RECORD_SIZE; Length <= RECORD_SIZE + 8; Length += 8)
    {
        RtlFillMemory(Out, sizeof(Out), 0xCC);
        Status = NtFsControlFile(hPipe, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_QUERY_CLIENT_PROCESS,
                                 NULL, 0, Out, Length);
        CheckSized(Status == STATUS_SUCCESS, "status of the full record", Length, (ULONG)Status);
        CheckSized(Iosb.Information == RECORD_SIZE, "information of the full record", Length,
                   (ULONG)Iosb.Information);
        for (i = RECORD_SIZE; i < sizeof(Out) && Out[i] == 0xCC; i++) { }
        CheckSized(i == sizeof(Out), "output past the record", Length, i);
    }

    /* The process ids are those of kernel32's calls, not of the record */
    if (!pGetClientId || !pGetServerId)
    {
        skip("GetNamedPipeClientProcessId is not available\n");
    }
    else
    {
        Id = 0xCCCCCCCC;
        Ret = pGetClientId(hPipe, &Id);
        ok(Ret, "GetNamedPipeClientProcessId failed, error %lu\n", GetLastError());
        ok_eq_ulong(Id, GetCurrentProcessId());
        Id = 0xCCCCCCCC;
        Ret = pGetServerId(hPipe, &Id);
        ok(Ret, "GetNamedPipeServerProcessId failed, error %lu\n", GetLastError());
        ok_eq_ulong(Id, GetCurrentProcessId());
    }

    CloseHandle(hClient);
    CloseHandle(hPipe);
}

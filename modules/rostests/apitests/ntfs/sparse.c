/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: FSCTL_SET_SPARSE marks a stream sparse and takes the mark away; a marked stream keeps the mark,
 *              its data and its writes (rows measured on Windows: success with no input and with TRUE, the attribute
 *              0x200 then shows, FALSE takes it away from a file without holes, a read-only handle is refused, a
 *              directory is a bad parameter; SET_ZERO_DATA on a marked file succeeds and reads back zeros)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winioctl.h>

#ifndef FSCTL_SET_ZERO_DATA
#define FSCTL_SET_ZERO_DATA CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 50, METHOD_BUFFERED, FILE_WRITE_DATA)
#define FSCTL_QUERY_ALLOCATED_RANGES CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 51, METHOD_NEITHER, FILE_READ_DATA)
typedef struct _FILE_ZERO_DATA_INFORMATION
{
    LARGE_INTEGER FileOffset;
    LARGE_INTEGER BeyondFinalZero;
} FILE_ZERO_DATA_INFORMATION;
typedef struct _FILE_ALLOCATED_RANGE_BUFFER
{
    LARGE_INTEGER FileOffset;
    LARGE_INTEGER Length;
} FILE_ALLOCATED_RANGE_BUFFER;
#endif

#define SP_MB (1024 * 1024)

static BYTE SpBuf[SP_MB];

static HANDLE SpOpen(PCWSTR Name, DWORD Access, DWORD Disposition)
{
    WCHAR Path[MAX_PATH];
    HANDLE H;

    NtPath(Path, Name);
    H = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, Disposition,
                    FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(H != INVALID_HANDLE_VALUE, "Opening %ls: %lu\n", Path, GetLastError());
    return H;
}

static BOOL SpWrite(HANDLE H, LONGLONG Off, DWORD Len, BYTE Fill)
{
    LARGE_INTEGER Li;
    DWORD Done = 0;

    memset(SpBuf, Fill, Len);
    Li.QuadPart = Off;
    return SetFilePointerEx(H, Li, NULL, FILE_BEGIN) && WriteFile(H, SpBuf, Len, &Done, NULL) && Done == Len;
}

/* the bytes [Off, Off + Len) all equal Fill */
static BOOL SpAll(HANDLE H, LONGLONG Off, DWORD Len, BYTE Fill)
{
    LARGE_INTEGER Li;
    DWORD Done = 0, i;

    Li.QuadPart = Off;
    if (!SetFilePointerEx(H, Li, NULL, FILE_BEGIN) || !ReadFile(H, SpBuf, Len, &Done, NULL) || Done != Len)
        return FALSE;
    for (i = 0; i < Len; i++)
        if (SpBuf[i] != Fill)
            return FALSE;
    return TRUE;
}

static BOOL SpMark(HANDLE H, const BYTE *In, DWORD InLen, DWORD *Error)
{
    DWORD Ret = 0;
    BOOL Ok;

    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_SET_SPARSE, (PVOID)In, InLen, NULL, 0, &Ret, NULL);
    *Error = Ok ? 0 : GetLastError();
    return Ok;
}

static DWORD SpAttributes(PCWSTR Name)
{
    WCHAR Path[MAX_PATH];
    NtPath(Path, Name);
    return GetFileAttributesW(Path);
}

/* 0x200 in every place a program reads the attributes of Name (H: an open handle to it) */
static VOID SpAttributeEverywhere(PCSTR Row, PCWSTR Name, HANDLE H, BOOLEAN Sparse)
{
    static const FILE_INFORMATION_CLASS Classes[] = { FileDirectoryInformation, FileFullDirectoryInformation,
                                                      FileBothDirectoryInformation, FileIdBothDirectoryInformation };
    WCHAR Path[MAX_PATH], Dir[MAX_PATH];
    WIN32_FIND_DATAW Fd;
    FILE_BASIC_INFORMATION Basic;
    FILE_NETWORK_OPEN_INFORMATION Net;
    FILE_ATTRIBUTE_TAG_INFORMATION Tag;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Mask;
    HANDLE Find, DirH;
    NTSTATUS Status;
    ULONG Got, i;
    static ULONG Entry[1024];

    NtPath(Path, Name);
    Got = GetFileAttributesW(Path);
    ok((Got != INVALID_FILE_ATTRIBUTES && (Got & FILE_ATTRIBUTE_SPARSE_FILE)) == Sparse, "%s: GetFileAttributes 0x%lx\n", Row, Got);
    Find = FindFirstFileW(Path, &Fd);
    ok(Find != INVALID_HANDLE_VALUE, "%s: FindFirstFile %lu\n", Row, GetLastError());
    if (Find != INVALID_HANDLE_VALUE)
    {
        ok(!!(Fd.dwFileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) == Sparse, "%s: FindFirstFile 0x%lx\n", Row, Fd.dwFileAttributes);
        FindClose(Find);
    }
    Status = NtQueryInformationFile(H, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);
    ok(NT_SUCCESS(Status) && !!(Basic.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) == Sparse, "%s: basic 0x%08lx 0x%lx\n", Row,
       Status, Basic.FileAttributes);
    Status = NtQueryInformationFile(H, &Iosb, &Net, sizeof(Net), FileNetworkOpenInformation);
    ok(NT_SUCCESS(Status) && !!(Net.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) == Sparse, "%s: network open 0x%08lx 0x%lx\n",
       Row, Status, Net.FileAttributes);
    Status = NtQueryInformationFile(H, &Iosb, &Tag, sizeof(Tag), FileAttributeTagInformation);
    ok(NT_SUCCESS(Status) && !!(Tag.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) == Sparse, "%s: attribute tag 0x%08lx 0x%lx\n",
       Row, Status, Tag.FileAttributes);
    wcscpy(Dir, NtTestDir());
    DirH = CreateFileW(Dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(DirH != INVALID_HANDLE_VALUE, "%s: directory open %lu\n", Row, GetLastError());
    if (DirH == INVALID_HANDLE_VALUE)
        return;
    RtlInitUnicodeString(&Mask, Name);
    for (i = 0; i < sizeof(Classes) / sizeof(Classes[0]); i++)
    {
        ULONG Attrs = 0;
        Status = NtQueryDirectoryFile(DirH, NULL, NULL, NULL, &Iosb, Entry, sizeof(Entry), Classes[i], TRUE, &Mask, TRUE);
        if (NT_SUCCESS(Status))
            Attrs = ((PFILE_DIRECTORY_INFORMATION)Entry)->FileAttributes;   /* the same place in all four classes */
        ok(NT_SUCCESS(Status) && !!(Attrs & FILE_ATTRIBUTE_SPARSE_FILE) == Sparse, "%s: directory class %d 0x%08lx 0x%lx\n",
           Row, Classes[i], Status, Attrs);
    }
    CloseHandle(DirH);
}

/* The mark, its input forms, the refusals */
static VOID SpMarkRows(VOID)
{
    BYTE True1 = 1;
    DWORD Error;
    HANDLE H, R, D;
    WCHAR Path[MAX_PATH];

    H = SpOpen(L"m1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, 4096, 0x5A), "write %lu\n", GetLastError());
    SpAttributeEverywhere("before the mark", L"m1.bin", H, FALSE);
    ok(SpMark(H, NULL, 0, &Error), "no input: error %lu\n", Error);
    SpAttributeEverywhere("marked, no input", L"m1.bin", H, TRUE);
    ok(SpAll(H, 0, 4096, 0x5A), "marked: data changed\n");
    ok(SpMark(H, &True1, 1, &Error), "TRUE on a marked file: error %lu\n", Error);
    CloseHandle(H);
    R = SpOpen(L"m1.bin", GENERIC_READ, OPEN_EXISTING);
    if (R != INVALID_HANDLE_VALUE)
    {
        SpAttributeEverywhere("after the close", L"m1.bin", R, TRUE);
        CloseHandle(R);
    }

    H = SpOpen(L"m2.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H != INVALID_HANDLE_VALUE)
    {
        ok(SpMark(H, &True1, 1, &Error), "TRUE: error %lu\n", Error);
        ok(SpAttributes(L"m2.bin") & FILE_ATTRIBUTE_SPARSE_FILE, "TRUE: attributes 0x%lx\n", SpAttributes(L"m2.bin"));
        CloseHandle(H);
    }
    H = SpOpen(L"m3.bin", GENERIC_WRITE, CREATE_ALWAYS);
    if (H != INVALID_HANDLE_VALUE)
        CloseHandle(H);
    R = SpOpen(L"m3.bin", GENERIC_READ, OPEN_EXISTING);
    if (R != INVALID_HANDLE_VALUE)
    {
        ok(!SpMark(R, NULL, 0, &Error) && Error == ERROR_ACCESS_DENIED, "read-only handle: error %lu\n", Error);
        ok(!(SpAttributes(L"m3.bin") & FILE_ATTRIBUTE_SPARSE_FILE), "read-only handle: attributes 0x%lx\n", SpAttributes(L"m3.bin"));
        CloseHandle(R);
    }
    /* measured: FILE_WRITE_ATTRIBUTES, FILE_WRITE_DATA or FILE_APPEND_DATA alone is enough; read rights alone are not */
    {
        static const struct { DWORD Access; DWORD Error; } Acc[] = {
            { FILE_WRITE_ATTRIBUTES | SYNCHRONIZE, 0 }, { FILE_WRITE_DATA | SYNCHRONIZE, 0 },
            { FILE_APPEND_DATA | SYNCHRONIZE, 0 }, { FILE_READ_DATA | SYNCHRONIZE, ERROR_ACCESS_DENIED },
            { FILE_READ_ATTRIBUTES | SYNCHRONIZE, ERROR_ACCESS_DENIED } };
        static const DWORD Lens[] = { 2, 4, 8 };
        static const BYTE Keep[] = { 2, 255 };
        BYTE In[8] = { 1 }, Zero0 = 0;
        WCHAR Name[32] = { 0 };
        ULONG i;

        for (i = 0; i < sizeof(Acc) / sizeof(Acc[0]); i++)
        {
            _snwprintf(Name, 31, L"a%lu.bin", i);
            H = SpOpen(Name, GENERIC_WRITE, CREATE_ALWAYS);
            if (H != INVALID_HANDLE_VALUE)
                CloseHandle(H);
            H = SpOpen(Name, Acc[i].Access, OPEN_EXISTING);
            if (H == INVALID_HANDLE_VALUE)
                continue;
            ok(SpMark(H, NULL, 0, &Error) == !Acc[i].Error && Error == Acc[i].Error, "access 0x%lx: error %lu, expected %lu\n",
               Acc[i].Access, Error, Acc[i].Error);
            CloseHandle(H);
            ok(!!(SpAttributes(Name) & FILE_ATTRIBUTE_SPARSE_FILE) == !Acc[i].Error, "access 0x%lx: attributes 0x%lx\n",
               Acc[i].Access, SpAttributes(Name));
        }
        for (i = 0; i < sizeof(Lens) / sizeof(Lens[0]); i++)
        {
            _snwprintf(Name, 31, L"l%lu.bin", Lens[i]);
            H = SpOpen(Name, GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
            if (H == INVALID_HANDLE_VALUE)
                continue;
            ok(SpMark(H, In, Lens[i], &Error), "input of %lu bytes: error %lu\n", Lens[i], Error);
            CloseHandle(H);
            ok(SpAttributes(Name) & FILE_ATTRIBUTE_SPARSE_FILE, "input of %lu bytes: attributes 0x%lx\n", Lens[i], SpAttributes(Name));
        }
        for (i = 0; i < sizeof(Keep) / sizeof(Keep[0]); i++)
        {
            _snwprintf(Name, 31, L"v%u.bin", Keep[i]);
            H = SpOpen(Name, GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
            if (H == INVALID_HANDLE_VALUE)
                continue;
            ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
            ok(SpMark(H, &Keep[i], 1, &Error), "input %u: error %lu\n", Keep[i], Error);
            CloseHandle(H);
            ok(SpAttributes(Name) & FILE_ATTRIBUTE_SPARSE_FILE, "input %u: attributes 0x%lx\n", Keep[i], SpAttributes(Name));
        }
        H = SpOpen(L"never.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
        if (H != INVALID_HANDLE_VALUE)
        {
            ok(SpWrite(H, 0, 4096, 0x5A), "write %lu\n", GetLastError());
            ok(SpMark(H, &Zero0, 1, &Error), "FALSE on a file never marked: error %lu\n", Error);
            CloseHandle(H);
            ok(!(SpAttributes(L"never.bin") & FILE_ATTRIBUTE_SPARSE_FILE), "never marked: attributes 0x%lx\n",
               SpAttributes(L"never.bin"));
        }
    }
    NtPath(Path, L"d1");
    ok(CreateDirectoryW(Path, NULL), "CreateDirectory %lu\n", GetLastError());
    D = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(D != INVALID_HANDLE_VALUE, "directory open %lu\n", GetLastError());
    if (D != INVALID_HANDLE_VALUE)
    {
        ok(!SpMark(D, NULL, 0, &Error) && Error == ERROR_INVALID_PARAMETER, "directory: error %lu\n", Error);
        CloseHandle(D);
    }
}

/* A marked file keeps the mark through writes, growth and a reopen, and opens for writing */
static VOID SpKeepRows(VOID)
{
    FILE_ALLOCATED_RANGE_BUFFER In, Out[4];
    LARGE_INTEGER Size;
    DWORD Error, Ret = 0;
    HANDLE H;

    H = SpOpen(L"k1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, SP_MB, 0x5A), "write %lu\n", GetLastError());
    ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
    ok(SpWrite(H, 0, SP_MB, 0x5B), "write over the marked file %lu\n", GetLastError());
    ok(FlushFileBuffers(H), "flush %lu\n", GetLastError());
    In.FileOffset.QuadPart = 0;
    In.Length.QuadPart = 4 * SP_MB;
    memset(Out, 0x77, sizeof(Out));
    ok(DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, &In, sizeof(In), Out, sizeof(Out), &Ret, NULL), "ranges %lu\n",
       GetLastError());
    ok(Ret == sizeof(Out[0]) && Out[0].FileOffset.QuadPart == 0 && Out[0].Length.QuadPart == SP_MB,
       "ranges: %lu bytes, [%I64d,+%I64d)\n", Ret, Out[0].FileOffset.QuadPart, Out[0].Length.QuadPart);
    CloseHandle(H);
    H = SpOpen(L"k1.bin", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpAttributes(L"k1.bin") & FILE_ATTRIBUTE_SPARSE_FILE, "after the reopen: attributes 0x%lx\n", SpAttributes(L"k1.bin"));
    ok(SpAll(H, 0, SP_MB, 0x5B), "after the reopen: data\n");
    /* growth through the end of file and through a write past it */
    Size.QuadPart = 2 * SP_MB;
    ok(SetFilePointerEx(H, Size, NULL, FILE_BEGIN) && SetEndOfFile(H), "grow %lu\n", GetLastError());
    ok(SpWrite(H, 3 * SP_MB, 4096, 0x5C), "write past the end %lu\n", GetLastError());
    CloseHandle(H);
    H = SpOpen(L"k1.bin", GENERIC_READ, OPEN_EXISTING);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(GetFileSizeEx(H, &Size) && Size.QuadPart == 3 * SP_MB + 4096, "size %I64d\n", Size.QuadPart);
    ok(SpAttributes(L"k1.bin") & FILE_ATTRIBUTE_SPARSE_FILE, "after the growth: attributes 0x%lx\n", SpAttributes(L"k1.bin"));
    ok(SpAll(H, 0, SP_MB, 0x5B), "after the growth: old data\n");
    ok(SpAll(H, SP_MB, SP_MB, 0), "after the growth: [1M,2M) zero\n");
    ok(SpAll(H, 2 * SP_MB, SP_MB, 0), "after the growth: [2M,3M) zero\n");
    ok(SpAll(H, 3 * SP_MB, 4096, 0x5C), "after the growth: the write past the end\n");
    CloseHandle(H);
}

/* SET_ZERO_DATA on a marked file: success, zeros, the size unchanged (whether clusters are given back is not checked) */
static VOID SpZeroRows(VOID)
{
    FILE_ZERO_DATA_INFORMATION Z;
    LARGE_INTEGER Size;
    DWORD Error, Ret = 0;
    HANDLE H;

    H = SpOpen(L"z1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, SP_MB, 0x5A), "write %lu\n", GetLastError());
    ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
    Z.FileOffset.QuadPart = 64 * 1024;
    Z.BeyondFinalZero.QuadPart = 128 * 1024;
    ok(DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, sizeof(Z), NULL, 0, &Ret, NULL), "zero %lu\n", GetLastError());
    Z.FileOffset.QuadPart = 4 * SP_MB;
    Z.BeyondFinalZero.QuadPart = 5 * SP_MB;
    ok(DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, sizeof(Z), NULL, 0, &Ret, NULL), "zero beyond the end %lu\n", GetLastError());
    ok(GetFileSizeEx(H, &Size) && Size.QuadPart == SP_MB, "size %I64d\n", Size.QuadPart);
    ok(SpAll(H, 0, 64 * 1024, 0x5A), "before the range\n");
    ok(SpAll(H, 64 * 1024, 64 * 1024, 0), "the range\n");
    ok(SpAll(H, 128 * 1024, SP_MB - 128 * 1024, 0x5A), "after the range\n");
    ok(SpAttributes(L"z1.bin") & FILE_ATTRIBUTE_SPARSE_FILE, "attributes 0x%lx\n", SpAttributes(L"z1.bin"));
    CloseHandle(H);
}

/* Truncation of a marked file keeps the mark (measured: to 1 MiB + 3, 100 and 0) */
static VOID SpTruncRows(VOID)
{
    static const LONGLONG To[] = { SP_MB + 3, 100, 0 };
    LARGE_INTEGER Size;
    DWORD Error, i;
    HANDLE H;

    for (i = 0; i < sizeof(To) / sizeof(To[0]); i++)
    {
        H = SpOpen(L"t1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
        if (H == INVALID_HANDLE_VALUE)
            return;
        ok(SpWrite(H, 0, SP_MB, 0x5A) && SpWrite(H, SP_MB, SP_MB, 0x5A), "write %lu\n", GetLastError());
        ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
        Size.QuadPart = To[i];
        ok(SetFilePointerEx(H, Size, NULL, FILE_BEGIN) && SetEndOfFile(H), "truncate to %I64d: %lu\n", To[i], GetLastError());
        CloseHandle(H);
        H = SpOpen(L"t1.bin", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
        if (H == INVALID_HANDLE_VALUE)
            return;
        ok(GetFileSizeEx(H, &Size) && Size.QuadPart == To[i], "size %I64d, expected %I64d\n", Size.QuadPart, To[i]);
        ok(!To[i] || SpAll(H, 0, (DWORD)min(To[i], SP_MB), 0x5A), "truncated to %I64d: data\n", To[i]);
        ok(SpAttributes(L"t1.bin") & FILE_ATTRIBUTE_SPARSE_FILE, "truncated to %I64d: attributes 0x%lx\n", To[i],
           SpAttributes(L"t1.bin"));
        ok(SpWrite(H, 0, 4096, 0x5D) && SpAll(H, 0, 4096, 0x5D), "truncated to %I64d: write %lu\n", To[i], GetLastError());
        CloseHandle(H);
    }
}

/* FALSE takes the mark away from a file without holes; the data stays and the file stays writable */
static VOID SpClearRows(VOID)
{
    BYTE False0 = 0;
    DWORD Error;
    HANDLE H;

    H = SpOpen(L"c1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, 200000, 0x5A), "write %lu\n", GetLastError());
    ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
    ok(SpMark(H, &False0, 1, &Error), "FALSE: error %lu\n", Error);
    SpAttributeEverywhere("cleared", L"c1.bin", H, FALSE);
    ok(SpAll(H, 0, 200000, 0x5A), "cleared: data\n");
    ok(SpWrite(H, 200000, 4096, 0x5B), "cleared: write %lu\n", GetLastError());
    CloseHandle(H);
    ok(!(SpAttributes(L"c1.bin") & FILE_ATTRIBUTE_SPARSE_FILE), "after the close: attributes 0x%lx\n", SpAttributes(L"c1.bin"));
}

/*
 * The sizes a program reads (measured with 4 KiB clusters): FileStandardInformation and FileCompressionInformation
 * of marked files written before or after the mark, of a plain file and of an empty one.  Not checked: the allocation
 * of a non-resident marked file that Windows rounds to a 64 KiB unit (2000 bytes written after the mark: 65536 there,
 * one cluster here).  A todo: the allocation of a 700-byte stream, which Windows keeps resident (704).
 */
static VOID SpSize(PCSTR Row, PCWSTR Name, LONGLONG Alloc, LONGLONG Comp, BOOL Todo)
{
    FILE_STANDARD_INFORMATION Std;
    FILE_COMPRESSION_INFORMATION C;
    IO_STATUS_BLOCK Iosb;
    WCHAR Path[MAX_PATH];
    DWORD Hi = 0, Lo;
    NTSTATUS Status;
    HANDLE H;

    H = SpOpen(Name, GENERIC_READ, OPEN_EXISTING);
    if (H == INVALID_HANDLE_VALUE)
        return;
    Status = NtQueryInformationFile(H, &Iosb, &Std, sizeof(Std), FileStandardInformation);
    ok(NT_SUCCESS(Status), "%s: standard 0x%08lx\n", Row, Status);
    if (Alloc >= 0)
        todo_ros_if(Todo)
        ok(Std.AllocationSize.QuadPart == Alloc, "%s: allocation %I64d, expected %I64d\n", Row, Std.AllocationSize.QuadPart, Alloc);
    memset(&C, 0x55, sizeof(C));
    Status = NtQueryInformationFile(H, &Iosb, &C, sizeof(C), FileCompressionInformation);
    ok(NT_SUCCESS(Status) && C.CompressedFileSize.QuadPart == Comp && C.CompressionFormat == 0 && C.CompressionUnitShift == 0 &&
       C.ChunkShift == 0 && C.ClusterShift == 0, "%s: compression 0x%08lx size %I64d format %u shifts %u %u %u, expected size %I64d\n",
       Row, Status, C.CompressedFileSize.QuadPart, C.CompressionFormat, C.CompressionUnitShift, C.ChunkShift, C.ClusterShift, Comp);
    CloseHandle(H);
    NtPath(Path, Name);
    SetLastError(0xdeadbeef);
    Lo = GetCompressedFileSizeW(Path, &Hi);
    ok((((ULONGLONG)Hi << 32) | Lo) == (ULONGLONG)Comp, "%s: GetCompressedFileSize %I64u error %lu\n", Row,
       ((ULONGLONG)Hi << 32) | Lo, GetLastError());
}

static VOID SpSizeRows(VOID)
{
    /* Todo: a 700-byte stream does not fit in a record that also holds the file's own security descriptor, so it is
     * non-resident here (one cluster); Windows keeps it in the record */
    static const struct { PCWSTR Name; DWORD Before, After; LONGLONG Alloc, Comp; BOOL Todo; } Rows[] = {
        { L"s0.bin", 0, 0, 0, 0, FALSE },
        { L"s100.bin", 100, 0, 104, 100, FALSE },
        { L"s700.bin", 700, 0, 704, 700, TRUE },
        { L"s0w100.bin", 0, 100, 104, 100, FALSE },
        { L"s0w2000.bin", 0, 2000, -1, 2000, FALSE },
        { L"s1m.bin", SP_MB, 0, SP_MB, SP_MB, FALSE } };
    DWORD Error, i;
    HANDLE H;

    for (i = 0; i < sizeof(Rows) / sizeof(Rows[0]); i++)
    {
        char Row[64];
        H = SpOpen(Rows[i].Name, GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
        if (H == INVALID_HANDLE_VALUE)
            continue;
        ok(!Rows[i].Before || SpWrite(H, 0, Rows[i].Before, 0x5A), "write %lu\n", GetLastError());
        ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
        ok(!Rows[i].After || SpWrite(H, 0, Rows[i].After, 0x5A), "write %lu\n", GetLastError());
        CloseHandle(H);
        sprintf(Row, "marked, %lu before, %lu after", Rows[i].Before, Rows[i].After);
        SpSize(Row, Rows[i].Name, Rows[i].Alloc, Rows[i].Comp, Rows[i].Todo);
    }
    H = SpOpen(L"plain.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H != INVALID_HANDLE_VALUE)
    {
        ok(SpWrite(H, 0, SP_MB, 0x5A), "write %lu\n", GetLastError());
        CloseHandle(H);
        SpSize("plain 1 MiB", L"plain.bin", SP_MB, SP_MB, FALSE);
    }
    H = SpOpen(L"empty.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H != INVALID_HANDLE_VALUE)
    {
        CloseHandle(H);
        SpSize("plain empty", L"empty.bin", 0, 0, FALSE);
    }
}

/* FILE_ATTRIBUTE_SPARSE_FILE given to CreateFile or SetFileAttributes marks nothing (measured; SetFileAttributes succeeds) */
static VOID SpAttrRows(VOID)
{
    WCHAR Path[MAX_PATH];
    HANDLE H;

    NtPath(Path, L"ac.bin");
    H = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE,
                    NULL);
    ok(H != INVALID_HANDLE_VALUE, "create %lu\n", GetLastError());
    if (H != INVALID_HANDLE_VALUE)
        CloseHandle(H);
    ok(!(SpAttributes(L"ac.bin") & FILE_ATTRIBUTE_SPARSE_FILE), "CreateFile: attributes 0x%lx\n", SpAttributes(L"ac.bin"));
    ok(SetFileAttributesW(Path, FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE), "SetFileAttributes %lu\n", GetLastError());
    ok(!(SpAttributes(L"ac.bin") & FILE_ATTRIBUTE_SPARSE_FILE), "SetFileAttributes: attributes 0x%lx\n", SpAttributes(L"ac.bin"));
}

/* Files whose base record holds more and more other attributes: the mark (8 more bytes in the data attribute's
   header) also fits when the record is full, and every stream keeps its data */
static VOID SpFullRecordRows(VOID)
{
    WCHAR Name[64] = { 0 }, Stream[80] = { 0 };
    DWORD Error, Count, i;
    HANDLE H, S;
    char Data[48];

    for (Count = 0; Count <= 24; Count += 2)
    {
        _snwprintf(Name, 63, L"f%lu.bin", Count);
        H = SpOpen(Name, GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
        if (H == INVALID_HANDLE_VALUE)
            return;
        ok(SpWrite(H, 0, 65536, 0x5A), "%ls: write %lu\n", Name, GetLastError());
        CloseHandle(H);
        for (i = 0; i < Count; i++)
        {
            DWORD Done;
            _snwprintf(Stream, 79, L"%ls:s%02lu", Name, i);
            S = SpOpen(Stream, GENERIC_WRITE, CREATE_ALWAYS);
            if (S == INVALID_HANDLE_VALUE)
                break;
            memset(Data, 'a' + (char)i, sizeof(Data));
            ok(WriteFile(S, Data, sizeof(Data), &Done, NULL), "%ls: write %lu\n", Stream, GetLastError());
            CloseHandle(S);
        }
        H = SpOpen(Name, GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
        if (H == INVALID_HANDLE_VALUE)
            return;
        ok(SpMark(H, NULL, 0, &Error), "%ls (%lu streams): mark error %lu\n", Name, Count, Error);
        CloseHandle(H);
        H = SpOpen(Name, GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
        if (H == INVALID_HANDLE_VALUE)
            return;
        ok(SpAttributes(Name) & FILE_ATTRIBUTE_SPARSE_FILE, "%ls: attributes 0x%lx\n", Name, SpAttributes(Name));
        ok(SpAll(H, 0, 65536, 0x5A), "%ls: data\n", Name);
        ok(SpWrite(H, 65536, 65536, 0x5B) && SpAll(H, 65536, 65536, 0x5B), "%ls: write after the mark %lu\n", Name, GetLastError());
        CloseHandle(H);
        for (i = 0; i < Count; i++)
        {
            DWORD Done = 0, j;
            BOOL Same = TRUE;
            _snwprintf(Stream, 79, L"%ls:s%02lu", Name, i);
            S = SpOpen(Stream, GENERIC_READ, OPEN_EXISTING);
            if (S == INVALID_HANDLE_VALUE)
                break;
            memset(Data, 0, sizeof(Data));
            ok(ReadFile(S, Data, sizeof(Data), &Done, NULL) && Done == sizeof(Data), "%ls: read %lu\n", Stream, GetLastError());
            for (j = 0; j < sizeof(Data); j++)
                Same = Same && Data[j] == 'a' + (char)i;
            ok(Same, "%ls: data changed\n", Stream);
            CloseHandle(S);
        }
    }
}

/*
 * A named stream marked keeps its data and stays writable; the stream shows the attribute, the file's unnamed stream
 * does not (measured: by path n1.bin:s 0x220, n1.bin 0x20; fsutil on n1.bin says not sparse).  What a directory listing
 * shows for the file is not measured on Windows: here the file's own attributes ($STANDARD_INFORMATION, which carries the
 * sparse attribute while one of its streams is marked).
 */
static VOID SpStreamRows(VOID)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    WIN32_FIND_DATAW Fd;
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Mask;
    NTSTATUS Status;
    HANDLE Find, DirH;
    DWORD Error;
    HANDLE H, S;
    ULONG Attrs;
    static ULONG Entry[1024];

    H = SpOpen(L"n1.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, 4096, 0x5A), "write %lu\n", GetLastError());
    CloseHandle(H);
    S = SpOpen(L"n1.bin:s", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (S == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(S, 0, 100000, 0x5B), "stream write %lu\n", GetLastError());
    ok(SpMark(S, NULL, 0, &Error), "stream mark: error %lu\n", Error);
    ok(SpWrite(S, 100000, 4096, 0x5C), "stream write after the mark %lu\n", GetLastError());
    CloseHandle(S);
    ok(SpAttributes(L"n1.bin:s") == (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE),
       "named stream marked: stream attributes 0x%lx\n", SpAttributes(L"n1.bin:s"));
    ok(SpAttributes(L"n1.bin") == FILE_ATTRIBUTE_ARCHIVE, "named stream marked: file attributes 0x%lx\n",
       SpAttributes(L"n1.bin"));
    S = SpOpen(L"n1.bin:s", GENERIC_READ, OPEN_EXISTING);
    if (S != INVALID_HANDLE_VALUE)
    {
        ok(SpAll(S, 0, 100000, 0x5B) && SpAll(S, 100000, 4096, 0x5C), "stream data\n");
        Status = NtQueryInformationFile(S, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);
        ok(NT_SUCCESS(Status) && Basic.FileAttributes == (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE),
           "stream handle: 0x%08lx 0x%lx\n", Status, Basic.FileAttributes);
        CloseHandle(S);
    }
    H = SpOpen(L"n1.bin", GENERIC_READ, OPEN_EXISTING);
    if (H != INVALID_HANDLE_VALUE)
    {
        ok(SpAll(H, 0, 4096, 0x5A), "unnamed data\n");
        Status = NtQueryInformationFile(H, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);
        ok(NT_SUCCESS(Status) && Basic.FileAttributes == FILE_ATTRIBUTE_ARCHIVE, "file handle: 0x%08lx 0x%lx\n", Status,
           Basic.FileAttributes);
        CloseHandle(H);
    }
    NtPath(Path, L"n1.bin");
    Find = FindFirstFileW(Path, &Fd);
    ok(Find != INVALID_HANDLE_VALUE, "FindFirstFile %lu\n", GetLastError());
    if (Find != INVALID_HANDLE_VALUE)
    {
        ok(Fd.dwFileAttributes == (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE),
           "named stream marked: FindFirstFile 0x%lx\n", Fd.dwFileAttributes);
        FindClose(Find);
    }
    DirH = CreateFileW(NtTestDir(), FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(DirH != INVALID_HANDLE_VALUE, "directory open %lu\n", GetLastError());
    if (DirH == INVALID_HANDLE_VALUE)
        return;
    RtlInitUnicodeString(&Mask, L"n1.bin");
    Status = NtQueryDirectoryFile(DirH, NULL, NULL, NULL, &Iosb, Entry, sizeof(Entry), FileIdBothDirectoryInformation, TRUE,
                                  &Mask, TRUE);
    Attrs = NT_SUCCESS(Status) ? ((PFILE_DIRECTORY_INFORMATION)Entry)->FileAttributes : 0;   /* the same place in every class */
    ok(NT_SUCCESS(Status) && Attrs == (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ARCHIVE),
       "named stream marked: FileIdBothDirectoryInformation 0x%08lx 0x%lx\n", Status, Attrs);
    CloseHandle(DirH);
}

/*
 * Clusters allocated ahead of a growing file are given back when it is marked: its allocation is then the clusters its
 * data takes (as for any marked file written before the mark).
 */
static VOID SpAheadRows(VOID)
{
    FILE_STANDARD_INFORMATION Std;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    DWORD Error;
    HANDLE H;

    H = SpOpen(L"ah.bin", GENERIC_READ | GENERIC_WRITE, CREATE_ALWAYS);
    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(SpWrite(H, 0, SP_MB, 0x5A), "write %lu\n", GetLastError());
    ok(SpWrite(H, SP_MB, 65536, 0x5B), "append %lu\n", GetLastError());
    ok(SpMark(H, NULL, 0, &Error), "mark: error %lu\n", Error);
    Status = NtQueryInformationFile(H, &Iosb, &Std, sizeof(Std), FileStandardInformation);
    ok(NT_SUCCESS(Status) && Std.AllocationSize.QuadPart == SP_MB + 65536, "allocation 0x%08lx %I64d\n", Status,
       Std.AllocationSize.QuadPart);
    ok(SpAll(H, 0, SP_MB, 0x5A) && SpAll(H, SP_MB, 65536, 0x5B), "data\n");
    CloseHandle(H);
}

START_TEST(NtfsSparse)
{
    if (!NtInit("NtfsSparse"))
        return;
    SpMarkRows();
    SpKeepRows();
    SpZeroRows();
    SpTruncRows();
    SpClearRows();
    SpSizeRows();
    SpAttrRows();
    SpFullRecordRows();
    SpStreamRows();
    SpAheadRows();
    NtCleanup();
}

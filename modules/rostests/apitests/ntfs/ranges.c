/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: FSCTL_QUERY_ALLOCATED_RANGES and FSCTL_SET_ZERO_DATA on files that are not sparse (rows measured on
 *              Windows: the asked range clipped to the file size, parameter errors, the access each needs, zeros written
 *              without changing size or file position)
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

#define RG_SIZE 1000000

static HANDLE RgMake(PCWSTR Name, LONGLONG Size, DWORD Access)
{
    WCHAR Path[MAX_PATH];
    HANDLE H;
    static BYTE Data[65536];
    LONGLONG Left = Size;
    DWORD Done;

    NtPath(Path, Name);
    H = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    CREATE_ALWAYS, 0, NULL);
    ok(H != INVALID_HANDLE_VALUE, "Creating %ls: %lu\n", Path, GetLastError());
    if (H == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;
    memset(Data, 0xAA, sizeof(Data));
    while (Left > 0)
    {
        DWORD Chunk = Left > (LONGLONG)sizeof(Data) ? sizeof(Data) : (DWORD)Left;
        ok(WriteFile(H, Data, Chunk, &Done, NULL) && Done == Chunk, "Write: %lu\n", GetLastError());
        Left -= Chunk;
    }
    ok(FlushFileBuffers(H), "FlushFileBuffers: %lu\n", GetLastError());
    CloseHandle(H);
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

/* One query; Expect < 0: the call fails with Error; else it succeeds and returns Expect bytes (0 or 16) with the range
   [ExpOff, +ExpLen) */
static VOID RgQuery(PCSTR Name, HANDLE H, LONGLONG Off, LONGLONG Len, DWORD OutSize, LONG Expect, DWORD Error, LONGLONG ExpOff,
                    LONGLONG ExpLen)
{
    FILE_ALLOCATED_RANGE_BUFFER In, Out[4];
    DWORD Ret = 0xdead;
    BOOL Ok;

    In.FileOffset.QuadPart = Off;
    In.Length.QuadPart = Len;
    memset(Out, 0x77, sizeof(Out));
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, &In, sizeof(In), OutSize ? Out : NULL, OutSize, &Ret, NULL);
    if (Expect < 0)
    {
        ok(!Ok && GetLastError() == Error, "%s: query returned %d, error %lu, expected error %lu\n", Name, Ok, GetLastError(), Error);
        return;
    }
    ok(Ok, "%s: query failed, error %lu\n", Name, GetLastError());
    ok(Ret == (DWORD)Expect, "%s: %lu bytes returned, expected %ld\n", Name, Ret, Expect);
    if (Ok && Expect == 16)
        ok(Out[0].FileOffset.QuadPart == ExpOff && Out[0].Length.QuadPart == ExpLen, "%s: range [%I64d,+%I64d), expected [%I64d,+%I64d)\n",
           Name, Out[0].FileOffset.QuadPart, Out[0].Length.QuadPart, ExpOff, ExpLen);
}

static VOID RgQueryRows(VOID)
{
    HANDLE H = RgMake(L"q1.bin", RG_SIZE, GENERIC_READ);
    FILE_ALLOCATED_RANGE_BUFFER In;
    DWORD Ret;
    BOOL Ok;

    if (H == INVALID_HANDLE_VALUE)
        return;
    RgQuery("whole", H, 0, RG_SIZE, 64, 16, 0, 0, RG_SIZE);
    RgQuery("inside", H, 100, 100, 64, 16, 0, 100, 100);
    RgQuery("past the end", H, 900000, 500000, 64, 16, 0, 900000, 100000);
    RgQuery("at the end", H, RG_SIZE, 10, 64, 0, 0, 0, 0);
    RgQuery("beyond the end", H, 2000000, 10, 64, 0, 0, 0, 0);
    RgQuery("length 0", H, 100, 0, 64, 0, 0, 0, 0);
    RgQuery("length 2^40", H, 0, 1LL << 40, 64, 16, 0, 0, RG_SIZE);
    RgQuery("negative offset", H, -1, 10, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
    RgQuery("negative length", H, 0, -1, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
    RgQuery("both negative", H, -1, -1, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
    RgQuery("offset + length overflow", H, 0x7fffffffffffffffLL, 10, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
    RgQuery("length max", H, 10, 0x7fffffffffffffffLL, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
    RgQuery("output 0", H, 0, 1000, 0, -1, ERROR_INSUFFICIENT_BUFFER, 0, 0);
    RgQuery("output 8", H, 0, 1000, 8, -1, ERROR_INSUFFICIENT_BUFFER, 0, 0);
    RgQuery("output 15", H, 0, 1000, 15, -1, ERROR_INSUFFICIENT_BUFFER, 0, 0);
    RgQuery("output 16", H, 0, 1000, 16, 16, 0, 0, 1000);
    In.FileOffset.QuadPart = 0;
    In.Length.QuadPart = 1000;
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, &In, 15, &In, 16, &Ret, NULL);
    ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "input 15: %d, error %lu\n", Ok, GetLastError());
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, &In, 0, &In, 16, &Ret, NULL);
    ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "input 0: %d, error %lu\n", Ok, GetLastError());
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, NULL, 16, &In, 16, &Ret, NULL);
    ok(!Ok && GetLastError() == ERROR_INVALID_USER_BUFFER, "NULL input: %d, error %lu\n", Ok, GetLastError());
    CloseHandle(H);

    H = RgMake(L"q2.bin", 100, GENERIC_READ);
    RgQuery("resident", H, 0, 4096, 64, 16, 0, 0, 100);
    RgQuery("resident inside", H, 50, 10, 64, 16, 0, 50, 10);
    CloseHandle(H);
    H = RgMake(L"q3.bin", 0, GENERIC_READ);
    RgQuery("empty", H, 0, 4096, 64, 0, 0, 0, 0);
    CloseHandle(H);
}

static VOID RgQueryAccess(VOID)
{
    static const DWORD Access[] = { GENERIC_READ, GENERIC_WRITE, FILE_APPEND_DATA, FILE_WRITE_ATTRIBUTES, FILE_READ_ATTRIBUTES, FILE_WRITE_DATA, FILE_READ_DATA };
    static const BOOLEAN Allowed[] = { TRUE, FALSE, FALSE, FALSE, FALSE, FALSE, TRUE };
    WCHAR Path[MAX_PATH];
    HANDLE H;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Access); i++)
    {
        H = RgMake(L"q4.bin", 20000, Access[i]);
        if (H == INVALID_HANDLE_VALUE)
            continue;
        if (Allowed[i])
            RgQuery("access allowed", H, 0, 20000, 64, 16, 0, 0, 20000);
        else
            RgQuery("access denied", H, 0, 20000, 64, -1, ERROR_ACCESS_DENIED, 0, 0);
        CloseHandle(H);
    }
    NtPath(Path, L"qdir");
    ok(CreateDirectoryW(Path, NULL), "CreateDirectory: %lu\n", GetLastError());
    H = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (H != INVALID_HANDLE_VALUE)
    {
        RgQuery("directory", H, 0, 100, 64, -1, ERROR_INVALID_PARAMETER, 0, 0);
        CloseHandle(H);
    }
}

/* Zeros and 0xAA counted in [Off, Off+Len) of the file, read through a new handle */
static VOID RgCount(PCSTR Name, PCWSTR File, LONGLONG Off, DWORD Len, DWORD ExpRead, DWORD ExpZero, DWORD ExpAA)
{
    WCHAR Path[MAX_PATH];
    HANDLE H;
    PBYTE Buf = HeapAlloc(GetProcessHeap(), 0, Len ? Len : 1);
    LARGE_INTEGER Li;
    DWORD Got = 0, i, Z = 0, A = 0;

    NtPath(Path, File);
    H = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(H != INVALID_HANDLE_VALUE, "%s: reopen: %lu\n", Name, GetLastError());
    if (H != INVALID_HANDLE_VALUE)
    {
        Li.QuadPart = Off;
        SetFilePointerEx(H, Li, NULL, FILE_BEGIN);
        ReadFile(H, Buf, Len, &Got, NULL);
        for (i = 0; i < Got; i++)
        {
            if (Buf[i] == 0)
                Z++;
            else if (Buf[i] == 0xAA)
                A++;
        }
        ok(Got == ExpRead && Z == ExpZero && A == ExpAA, "%s: read %lu, %lu zero, %lu 0xAA; expected %lu, %lu, %lu\n", Name, Got, Z, A,
           ExpRead, ExpZero, ExpAA);
        CloseHandle(H);
    }
    HeapFree(GetProcessHeap(), 0, Buf);
}

/* One zero-data call; Error 0: it succeeds. The file size must not change either way. */
static VOID RgZero(PCSTR Name, HANDLE H, LONGLONG A, LONGLONG B, DWORD Error)
{
    FILE_ZERO_DATA_INFORMATION Z;
    LARGE_INTEGER Before, After;
    DWORD Ret = 0xdead;
    BOOL Ok;

    Z.FileOffset.QuadPart = A;
    Z.BeyondFinalZero.QuadPart = B;
    GetFileSizeEx(H, &Before);
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, sizeof(Z), NULL, 0, &Ret, NULL);
    if (Error)
        ok(!Ok && GetLastError() == Error, "%s: zero data returned %d, error %lu, expected %lu\n", Name, Ok, GetLastError(), Error);
    else
    {
        ok(Ok, "%s: zero data failed, error %lu\n", Name, GetLastError());
        ok(Ret == 0, "%s: %lu bytes returned\n", Name, Ret);
    }
    GetFileSizeEx(H, &After);
    ok(After.QuadPart == Before.QuadPart, "%s: file size %I64d -> %I64d\n", Name, Before.QuadPart, After.QuadPart);
}

static VOID RgZeroRows(VOID)
{
    HANDLE H = RgMake(L"z1.bin", RG_SIZE, GENERIC_READ | GENERIC_WRITE);
    FILE_ZERO_DATA_INFORMATION Z;
    LARGE_INTEGER Pos, Now;
    DWORD Ret;
    BOOL Ok;

    if (H == INVALID_HANDLE_VALUE)
        return;
    RgZero("range", H, 1000, 2000, 0);
    RgCount("after range", L"z1.bin", 900, 1200, 1200, 1000, 200);
    RgZero("empty range", H, 500000, 500000, 0);
    RgCount("after empty", L"z1.bin", 499990, 20, 20, 0, 20);
    RgZero("offset above end", H, 5000, 4000, ERROR_INVALID_PARAMETER);
    RgCount("after reversed", L"z1.bin", 3990, 1200, 1200, 0, 1200);
    RgZero("negative offset", H, -1, 100, ERROR_INVALID_PARAMETER);
    RgZero("negative end", H, 0, -1, ERROR_INVALID_PARAMETER);
    RgZero("both negative", H, -1, -1, ERROR_INVALID_PARAMETER);
    RgZero("to the maximum", H, 0, 0x7fffffffffffffffLL, 0);
    RgCount("after maximum", L"z1.bin", RG_SIZE - 10, 20, 10, 10, 0);
    CloseHandle(H);

    H = RgMake(L"z2.bin", RG_SIZE, GENERIC_READ | GENERIC_WRITE);
    if (H != INVALID_HANDLE_VALUE)
    {
        RgZero("past the end", H, 999900, 1000100, 0);
        RgCount("after past the end", L"z2.bin", 999890, 220, 110, 100, 10);
        RgZero("beyond the end", H, 2000000, 3000000, 0);
        RgZero("at the end", H, RG_SIZE, 1000100, 0);
        RgZero("whole file", H, 0, RG_SIZE, 0);
        RgCount("after whole file", L"z2.bin", 0, RG_SIZE, RG_SIZE, RG_SIZE, 0);
        CloseHandle(H);
    }

    /* the input: shorter than 16 bytes is a bad parameter, longer is read as the first 16 */
    H = RgMake(L"z3.bin", 100000, GENERIC_READ | GENERIC_WRITE);
    if (H != INVALID_HANDLE_VALUE)
    {
        Z.FileOffset.QuadPart = 10;
        Z.BeyondFinalZero.QuadPart = 20;
        SetLastError(0xdeadbeef);
        Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, 15, NULL, 0, &Ret, NULL);
        ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "input 15: %d, error %lu\n", Ok, GetLastError());
        SetLastError(0xdeadbeef);
        Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, 0, NULL, 0, &Ret, NULL);
        ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "input 0: %d, error %lu\n", Ok, GetLastError());
        SetLastError(0xdeadbeef);
        Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, NULL, 16, NULL, 0, &Ret, NULL);
        ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "NULL input: %d, error %lu\n", Ok, GetLastError());
        RgCount("after bad inputs", L"z3.bin", 0, 100, 100, 0, 100);
        Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Z, 17, NULL, 0, &Ret, NULL);
        ok(Ok, "input 17: %lu\n", GetLastError());
        RgCount("after input 17", L"z3.bin", 0, 100, 100, 10, 90);
        /* the 24-byte form: Flags 0 and every bit but the lowest are accepted, bit 0 (keep cached data) is refused */
        {
            struct { FILE_ZERO_DATA_INFORMATION Z; DWORD Flags; DWORD Pad; } Ex;

            Ex.Z.FileOffset.QuadPart = 30;
            Ex.Z.BeyondFinalZero.QuadPart = 40;
            Ex.Pad = 0;
            Ex.Flags = 1;
            SetLastError(0xdeadbeef);
            Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Ex, 24, NULL, 0, &Ret, NULL);
            ok(!Ok && GetLastError() == ERROR_ACCESS_DENIED, "flags 1: %d, error %lu\n", Ok, GetLastError());
            RgCount("after flags 1", L"z3.bin", 0, 100, 100, 10, 90);
            /* shorter than 24 bytes there is no Flags field: the 20 bytes of the same input are a plain request */
            Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Ex, 20, NULL, 0, &Ret, NULL);
            ok(Ok, "flags 1 in 20 bytes: %lu\n", GetLastError());
            RgCount("after 20 bytes", L"z3.bin", 0, 100, 100, 20, 80);
            Ex.Flags = 0x80000006;
            Ok = DeviceIoControl(H, FSCTL_SET_ZERO_DATA, &Ex, 24, NULL, 0, &Ret, NULL);
            ok(Ok, "flags 0x80000006: %lu\n", GetLastError());
            RgCount("after flags 0x80000006", L"z3.bin", 0, 100, 100, 20, 80);
        }
        CloseHandle(H);
    }

    /* a small file kept in its record, and a range reaching past its end */
    H = RgMake(L"z4.bin", 100, GENERIC_READ | GENERIC_WRITE);
    if (H != INVALID_HANDLE_VALUE)
    {
        RgZero("resident range", H, 10, 20, 0);
        RgCount("after resident range", L"z4.bin", 0, 100, 100, 10, 90);
        RgZero("resident past the end", H, 0, 4096, 0);
        RgCount("after resident whole", L"z4.bin", 0, 200, 100, 100, 0);
        CloseHandle(H);
    }

    /* the file position is not moved, also on a synchronous handle */
    H = RgMake(L"z6.bin", 200000, GENERIC_READ | GENERIC_WRITE);
    if (H != INVALID_HANDLE_VALUE)
    {
        Pos.QuadPart = 777;
        SetFilePointerEx(H, Pos, NULL, FILE_BEGIN);
        RgZero("pointer", H, 5000, 6000, 0);
        Pos.QuadPart = 0;
        SetFilePointerEx(H, Pos, &Now, FILE_CURRENT);
        ok(Now.QuadPart == 777, "file position after zero data: %I64d\n", Now.QuadPart);
        CloseHandle(H);
    }
}

static VOID RgZeroAccess(VOID)
{
    static const DWORD Access[] = { GENERIC_READ, GENERIC_WRITE, FILE_APPEND_DATA, FILE_WRITE_ATTRIBUTES, FILE_READ_ATTRIBUTES, FILE_WRITE_DATA, FILE_READ_DATA };
    static const BOOLEAN Allowed[] = { FALSE, TRUE, FALSE, FALSE, FALSE, TRUE, FALSE };
    WCHAR Path[MAX_PATH];
    HANDLE H;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Access); i++)
    {
        H = RgMake(L"z5.bin", 20000, Access[i]);
        if (H == INVALID_HANDLE_VALUE)
            continue;
        RgZero("access", H, 100, 200, Allowed[i] ? 0 : ERROR_ACCESS_DENIED);
        CloseHandle(H);
        RgCount("after access", L"z5.bin", 90, 120, 120, Allowed[i] ? 100 : 0, Allowed[i] ? 20 : 120);
    }
    NtPath(Path, L"qdir");
    H = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (H != INVALID_HANDLE_VALUE)
    {
        RgZero("directory", H, 0, 100, ERROR_INVALID_PARAMETER);
        CloseHandle(H);
    }
}

/* Zero data against byte-range locks (measured on Windows: a lock of another handle anywhere in the clipped range, shared or
   exclusive, gives error 33 and no byte changes; a lock of the calling handle, or one past the clipped range, does not) */
static VOID RgLockRow(PCSTR Name, LONGLONG ZA, LONGLONG ZB, LONGLONG LockOff, DWORD LockLen, BOOL Exclusive, BOOL Own, DWORD Error,
                      DWORD ExpZero)
{
    HANDLE A = RgMake(L"lk.bin", RG_SIZE, GENERIC_READ | GENERIC_WRITE), B;
    WCHAR Path[MAX_PATH];
    OVERLAPPED Ov;

    if (A == INVALID_HANDLE_VALUE)
        return;
    NtPath(Path, L"lk.bin");
    B = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(B != INVALID_HANDLE_VALUE, "%s: second handle: %lu\n", Name, GetLastError());
    memset(&Ov, 0, sizeof(Ov));
    Ov.Offset = (DWORD)LockOff;
    Ov.OffsetHigh = (DWORD)(LockOff >> 32);
    ok(LockFileEx(Own ? A : B, (Exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0) | LOCKFILE_FAIL_IMMEDIATELY, 0, LockLen, 0, &Ov),
       "%s: LockFileEx: %lu\n", Name, GetLastError());
    RgZero(Name, A, ZA, ZB, Error);
    UnlockFileEx(Own ? A : B, 0, LockLen, 0, &Ov);
    CloseHandle(B);
    CloseHandle(A);
    RgCount(Name, L"lk.bin", 0, RG_SIZE, RG_SIZE, ExpZero, RG_SIZE - ExpZero);
}

static VOID RgLockRows(VOID)
{
    RgLockRow("lock in the middle", 0, RG_SIZE, 500000, 4096, TRUE, FALSE, ERROR_LOCK_VIOLATION, 0);
    RgLockRow("lock at the start", 0, RG_SIZE, 0, 4096, TRUE, FALSE, ERROR_LOCK_VIOLATION, 0);
    RgLockRow("lock at the end", 0, RG_SIZE, RG_SIZE - 4096, 4096, TRUE, FALSE, ERROR_LOCK_VIOLATION, 0);
    RgLockRow("lock on the last byte", 0, RG_SIZE, RG_SIZE - 1, 1, TRUE, FALSE, ERROR_LOCK_VIOLATION, 0);
    RgLockRow("shared lock in the middle", 0, RG_SIZE, 500000, 4096, FALSE, FALSE, ERROR_LOCK_VIOLATION, 0);
    RgLockRow("own lock in the middle", 0, RG_SIZE, 500000, 4096, TRUE, TRUE, 0, RG_SIZE);
    RgLockRow("lock after the range", 0, 100000, 500000, 4096, TRUE, FALSE, 0, 100000);
    RgLockRow("lock before the range", 800000, RG_SIZE, 500000, 4096, TRUE, FALSE, 0, 200000);
    RgLockRow("lock past the end, range past the end", 0, 2 * RG_SIZE, 1500000, 4096, TRUE, FALSE, 0, RG_SIZE);
}

/* Bad and empty buffers of the query (measured on Windows: unreadable input and unwritable output are ERROR_INVALID_USER_BUFFER;
   a non-zero output length is probed before the answer is looked at; an empty answer succeeds with 0 bytes whatever the output
   length; a non-empty answer needs 16 bytes) */
static VOID RgPtrRow(PCSTR Name, HANDLE H, LONGLONG Off, LONGLONG Len, PVOID In, DWORD InSize, PVOID Out, DWORD OutSize, DWORD Error)
{
    FILE_ALLOCATED_RANGE_BUFFER Good;
    DWORD Ret = 0xdead;
    BOOL Ok;

    Good.FileOffset.QuadPart = Off;
    Good.Length.QuadPart = Len;
    SetLastError(0xdeadbeef);
    Ok = DeviceIoControl(H, FSCTL_QUERY_ALLOCATED_RANGES, In ? In : &Good, InSize, Out, OutSize, &Ret, NULL);
    if (Error)
        ok(!Ok && GetLastError() == Error, "%s: query returned %d, error %lu, expected %lu\n", Name, Ok, GetLastError(), Error);
    else
        ok(Ok && Ret == 0, "%s: query returned %d, error %lu, %lu bytes, expected success with 0\n", Name, Ok, GetLastError(), Ret);
}

static VOID RgPointerRows(VOID)
{
    HANDLE H = RgMake(L"pq.bin", RG_SIZE, GENERIC_READ), E;
    PVOID Ro = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
    PVOID Kernel = (PVOID)(ULONG_PTR)(sizeof(PVOID) == 8 ? 0xFFFFF78000000000ULL : 0x80001000UL);
    FILE_ALLOCATED_RANGE_BUFFER Out[4];
    DWORD S = sizeof(FILE_ALLOCATED_RANGE_BUFFER);

    if (H == INVALID_HANDLE_VALUE)
        return;
    ok(Ro != NULL, "VirtualAlloc: %lu\n", GetLastError());
    RgPtrRow("input 0x1", H, 0, 1000, (PVOID)1, S, Out, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("input 0x10", H, 0, 1000, (PVOID)0x10, S, Out, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("input kernel", H, 0, 1000, Kernel, S, Out, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output 0x10", H, 0, 1000, NULL, S, (PVOID)0x10, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output kernel", H, 0, 1000, NULL, S, Kernel, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output read-only page", H, 0, 1000, NULL, S, Ro, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output 0x10 length 8, non-empty answer", H, 0, 1000, NULL, S, (PVOID)0x10, 8, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output NULL length 64, non-empty answer", H, 0, 1000, NULL, S, NULL, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("output NULL length 0, non-empty answer", H, 0, 1000, NULL, S, NULL, 0, ERROR_INSUFFICIENT_BUFFER);
    RgPtrRow("output valid length 8, non-empty answer", H, 0, 1000, NULL, S, Out, 8, ERROR_INSUFFICIENT_BUFFER);
    RgPtrRow("input read-only page", H, 0, 1000, Ro, S, Out, 64, 0);
    /* an empty answer */
    RgPtrRow("empty: output NULL length 0", H, RG_SIZE, 10, NULL, S, NULL, 0, 0);
    RgPtrRow("empty: length 0, output NULL length 0", H, 0, 0, NULL, S, NULL, 0, 0);
    RgPtrRow("empty: output valid length 8", H, RG_SIZE, 10, NULL, S, Out, 8, 0);
    RgPtrRow("empty: output 0x10 length 8", H, RG_SIZE, 10, NULL, S, (PVOID)0x10, 8, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("empty: output read-only page", H, RG_SIZE, 10, NULL, S, Ro, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("empty: output NULL length 64", H, RG_SIZE, 10, NULL, S, NULL, 64, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("empty: input 0x10, output NULL length 0", H, 0, 0, (PVOID)0x10, S, NULL, 0, ERROR_INVALID_USER_BUFFER);
    RgPtrRow("empty: input of 8 bytes, output NULL length 0", H, 0, 0, NULL, 8, NULL, 0, ERROR_INVALID_PARAMETER);
    CloseHandle(H);
    E = RgMake(L"pq0.bin", 0, GENERIC_READ);
    RgPtrRow("empty file: output NULL length 0", E, 0, 4096, NULL, S, NULL, 0, 0);
    RgPtrRow("empty file: output read-only page", E, 0, 4096, NULL, S, Ro, 64, ERROR_INVALID_USER_BUFFER);
    CloseHandle(E);
    VirtualFree(Ro, 0, MEM_RELEASE);
}

START_TEST(NtfsAllocatedRanges)
{
    if (!NtInit("NtfsAllocatedRanges"))
        return;
    RgQueryRows();
    RgQueryAccess();
    RgZeroRows();
    RgZeroAccess();
    RgLockRows();
    RgPointerRows();
    NtCleanup();
}

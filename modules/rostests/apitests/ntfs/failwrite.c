/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: a cached write that would extend a file and fails leaves the file at its old size, with
 *              nothing of the write readable, also while a view of the file is mapped
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define FW_OLD 4096
#define FW_LEN 65536

/* The file of FW_OLD bytes of 0x11, flushed; with Map a read-only view of it stays mapped (Mapping/View out). */
static HANDLE FwCreate(PCWSTR Path, BOOLEAN Map, PHANDLE Mapping, PVOID *View)
{
    HANDLE H;
    BYTE Data[FW_OLD];
    DWORD Done = 0;

    *Mapping = NULL;
    *View = NULL;
    H = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    ok(H != INVALID_HANDLE_VALUE, "Creating %ls: %lu\n", Path, GetLastError());
    if (H == INVALID_HANDLE_VALUE)
        return NULL;
    memset(Data, 0x11, sizeof(Data));
    ok(WriteFile(H, Data, sizeof(Data), &Done, NULL) && Done == sizeof(Data), "First write: %lu\n", GetLastError());
    ok(FlushFileBuffers(H), "FlushFileBuffers: %lu\n", GetLastError());
    if (Map)
    {
        *Mapping = CreateFileMappingW(H, NULL, PAGE_READONLY, 0, 0, NULL);
        ok(*Mapping != NULL, "CreateFileMapping: %lu\n", GetLastError());
        if (*Mapping)
        {
            *View = MapViewOfFile(*Mapping, FILE_MAP_READ, 0, 0, 0);
            ok(*View != NULL, "MapViewOfFile: %lu\n", GetLastError());
        }
    }
    return H;
}

/* After the failed write: the size is FW_OLD, a read from FW_OLD returns nothing, the view still shows the old data;
   the handles are closed and the size is checked again through a new handle. */
static VOID FwCheckAndClose(PCWSTR Path, PCSTR Name, HANDLE H, HANDLE Mapping, PVOID View)
{
    LARGE_INTEGER Size;
    PBYTE Read;
    DWORD Got = 1, i, Bad = 0;

    Size.QuadPart = -1;
    GetFileSizeEx(H, &Size);
    ok(Size.QuadPart == FW_OLD, "%s: size after the failed write %I64d\n", Name, Size.QuadPart);
    Read = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FW_LEN);
    SetFilePointer(H, FW_OLD, NULL, FILE_BEGIN);
    ok(ReadFile(H, Read, FW_LEN, &Got, NULL), "%s: read past the old end: %lu\n", Name, GetLastError());
    ok(Got == 0, "%s: a read past the old end returned %lu bytes\n", Name, Got);
    if (View)
    {
        for (i = 0; i < FW_OLD; i++)
            if (((PBYTE)View)[i] != 0x11)
                Bad++;
        ok(Bad == 0, "%s: %lu bytes of the view changed\n", Name, Bad);
    }
    if (View)
        UnmapViewOfFile(View);
    if (Mapping)
        CloseHandle(Mapping);
    CloseHandle(H);
    H = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(H != INVALID_HANDLE_VALUE, "%s: reopen: %lu\n", Name, GetLastError());
    if (H != INVALID_HANDLE_VALUE)
    {
        Size.QuadPart = -1;
        GetFileSizeEx(H, &Size);
        ok(Size.QuadPart == FW_OLD, "%s: size after the close %I64d\n", Name, Size.QuadPart);
        /* A later growth over the range of the failed write shows zeros, never what the write had copied */
        Size.QuadPart = FW_OLD + FW_LEN;
        ok(SetFilePointerEx(H, Size, NULL, FILE_BEGIN) && SetEndOfFile(H), "%s: growth: %lu\n", Name, GetLastError());
        SetFilePointer(H, FW_OLD, NULL, FILE_BEGIN);
        Got = 0;
        ok(ReadFile(H, Read, FW_LEN, &Got, NULL) && Got == FW_LEN, "%s: read of the growth: %lu, %lu bytes\n", Name, GetLastError(), Got);
        for (i = 0, Bad = 0; i < Got; i++)
            if (Read[i])
                Bad++;
        ok(Bad == 0, "%s: %lu bytes of the growth are not zero\n", Name, Bad);
        CloseHandle(H);
    }
    HeapFree(GetProcessHeap(), 0, Read);
    DeleteFileW(Path);
}

/* An extending write from a buffer whose second page is not accessible: it fails with ERROR_INVALID_USER_BUFFER
   and writes nothing (measured on Windows 10, with and without the view) */
static VOID FwBadBuffer(BOOLEAN Map)
{
    WCHAR Path[MAX_PATH];
    HANDLE H, Mapping;
    PVOID View;
    PBYTE Buffer;
    DWORD Done = 1, Old;
    BOOL Ok;
    PCSTR Name = Map ? "bad buffer, mapped" : "bad buffer";

    NtPath(Path, Map ? L"badbuf-map.bin" : L"badbuf.bin");
    H = FwCreate(Path, Map, &Mapping, &View);
    if (!H)
        return;
    Buffer = VirtualAlloc(NULL, FW_LEN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc: %lu\n", GetLastError());
    if (!Buffer)
    {
        CloseHandle(H);
        return;
    }
    memset(Buffer, 0xAB, FW_LEN);
    ok(VirtualProtect(Buffer + 4096, 4096, PAGE_NOACCESS, &Old), "VirtualProtect: %lu\n", GetLastError());
    SetFilePointer(H, FW_OLD, NULL, FILE_BEGIN);
    SetLastError(0xdeadbeef);
    Ok = WriteFile(H, Buffer, FW_LEN, &Done, NULL);
    ok(!Ok && GetLastError() == ERROR_INVALID_USER_BUFFER, "%s: WriteFile %d, error %lu\n", Name, Ok, GetLastError());
    ok(Done == 0, "%s: %lu bytes written\n", Name, Done);
    FwCheckAndClose(Path, Name, H, Mapping, View);
    VirtualFree(Buffer, 0, MEM_RELEASE);
}

/* An extending write whose growth needs more clusters than the volume has free: it fails with ERROR_DISK_FULL and
   the file keeps its size */
static VOID FwDiskFull(BOOLEAN Map)
{
    WCHAR Path[MAX_PATH];
    HANDLE H, Mapping;
    PVOID View;
    BYTE Data[4096];
    ULARGE_INTEGER Free, Total, TotalFree;
    LARGE_INTEGER Offset;
    DWORD Done = 1;
    BOOL Ok;
    PCSTR Name = Map ? "disk full, mapped" : "disk full";

    NtPath(Path, Map ? L"full-map.bin" : L"full.bin");
    ok(GetDiskFreeSpaceExW(NtTestDir(), &Free, &Total, &TotalFree), "GetDiskFreeSpaceEx: %lu\n", GetLastError());
    H = FwCreate(Path, Map, &Mapping, &View);
    if (!H)
        return;
    memset(Data, 0xCD, sizeof(Data));
    Offset.QuadPart = (LONGLONG)((TotalFree.QuadPart + (64 << 20)) & ~(ULONGLONG)0xFFFF);
    ok(SetFilePointerEx(H, Offset, NULL, FILE_BEGIN), "%s: SetFilePointerEx: %lu\n", Name, GetLastError());
    SetLastError(0xdeadbeef);
    Ok = WriteFile(H, Data, sizeof(Data), &Done, NULL);
    ok(!Ok && GetLastError() == ERROR_DISK_FULL, "%s: WriteFile at %I64d %d, error %lu\n", Name, Offset.QuadPart, Ok, GetLastError());
    ok(Done == 0, "%s: %lu bytes written\n", Name, Done);
    FwCheckAndClose(Path, Name, H, Mapping, View);
}

START_TEST(NtfsFailedExtendingWrite)
{
    if (!NtInit("NtfsFailedExtendingWrite"))
        return;
    FwBadBuffer(FALSE);
    FwBadBuffer(TRUE);
    FwDiskFull(FALSE);
    FwDiskFull(TRUE);
    NtCleanup();
}

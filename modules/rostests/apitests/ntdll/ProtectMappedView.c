/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Protection changes on pages of mapped views: pagefile-backed sections and data files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The rows marked "measured" were measured on Windows: VirtualProtect of page 1 of a 64 KB view of a pagefile-backed
 * section, then VirtualQuery, on Windows Server 2022 (64-bit and 32-bit processes); the same and more (data file
 * views, copy-on-write views, reserved sections, ranges, guard and caching modifiers, two views, two processes, a
 * race) on Windows 10 19045. The rows marked "not measured" are what this kernel guarantees.
 */

#include "precomp.h"

#define VIEW_SIZE 0x10000

typedef enum _MAPPING_KIND
{
    PagefileBacked,
    DataFile
} MAPPING_KIND;

static const char *KindName[] = { "pagefile", "data file" };

typedef struct _MAPPING
{
    HANDLE File;
    HANDLE Section;
    PUCHAR View;
} MAPPING, *PMAPPING;

static
BOOL
OpenMapping(
    _Out_ PMAPPING Mapping,
    _In_ MAPPING_KIND Kind,
    _In_ DWORD SectionProtect,
    _In_ DWORD MapAccess)
{
    Mapping->File = INVALID_HANDLE_VALUE;
    Mapping->Section = NULL;
    Mapping->View = NULL;

    if (Kind == DataFile)
    {
        WCHAR Directory[MAX_PATH], Path[MAX_PATH];
        DWORD Access = GENERIC_READ | GENERIC_WRITE;
        static UCHAR Zero[0x1000];
        DWORD Written, i;

        if (SectionProtect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
            Access |= GENERIC_EXECUTE;
        if (!GetTempPathW(RTL_NUMBER_OF(Directory), Directory) ||
            !GetTempFileNameW(Directory, L"pmv", 0, Path))
        {
            return FALSE;
        }
        Mapping->File = CreateFileW(Path,
                                    Access,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL,
                                    CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                                    NULL);
        if (Mapping->File == INVALID_HANDLE_VALUE)
            return FALSE;
        for (i = 0; i < VIEW_SIZE / sizeof(Zero); i++)
        {
            if (!WriteFile(Mapping->File, Zero, sizeof(Zero), &Written, NULL) || (Written != sizeof(Zero)))
                return FALSE;
        }
    }

    Mapping->Section = CreateFileMappingW(Mapping->File, NULL, SectionProtect, 0, VIEW_SIZE, NULL);
    if (Mapping->Section == NULL)
        return FALSE;
    Mapping->View = MapViewOfFile(Mapping->Section, MapAccess, 0, 0, 0);
    return (Mapping->View != NULL);
}

static
VOID
CloseMapping(
    _Inout_ PMAPPING Mapping)
{
    if (Mapping->View != NULL)
        ok(UnmapViewOfFile(Mapping->View), "UnmapViewOfFile failed: %lu\n", GetLastError());
    if (Mapping->Section != NULL)
        CloseHandle(Mapping->Section);
    if (Mapping->File != INVALID_HANDLE_VALUE)
        CloseHandle(Mapping->File);
    Mapping->View = NULL;
    Mapping->Section = NULL;
    Mapping->File = INVALID_HANDLE_VALUE;
}

#define CheckQuery(View, Offset, AllocationProtect, Protect, Size) \
    CheckQuery_(__FILE__, __LINE__, View, Offset, AllocationProtect, Protect, Size)

static
VOID
CheckQuery_(
    _In_ const char *File,
    _In_ int Line,
    _In_ PUCHAR View,
    _In_ SIZE_T Offset,
    _In_ DWORD AllocationProtect,
    _In_ DWORD Protect,
    _In_ SIZE_T Size)
{
    MEMORY_BASIC_INFORMATION Info;
    SIZE_T Length;

    Length = VirtualQuery(View + Offset, &Info, sizeof(Info));
    ok_(File, Line)(Length == sizeof(Info), "VirtualQuery returned %Iu, error %lu\n", Length, GetLastError());
    if (Length != sizeof(Info))
        return;
    ok_(File, Line)(Info.Protect == Protect, "+0x%Ix: Protect 0x%lx, expected 0x%lx\n", Offset, Info.Protect, Protect);
    ok_(File, Line)(Info.BaseAddress == View + Offset, "+0x%Ix: BaseAddress %p, expected %p\n",
                    Offset, Info.BaseAddress, View + Offset);
    ok_(File, Line)(Info.AllocationBase == View, "+0x%Ix: AllocationBase %p, expected %p\n",
                    Offset, Info.AllocationBase, View);
    ok_(File, Line)(Info.AllocationProtect == AllocationProtect, "+0x%Ix: AllocationProtect 0x%lx, expected 0x%lx\n",
                    Offset, Info.AllocationProtect, AllocationProtect);
    ok_(File, Line)(Info.State == MEM_COMMIT, "+0x%Ix: State 0x%lx\n", Offset, Info.State);
    ok_(File, Line)(Info.RegionSize == Size, "+0x%Ix: RegionSize 0x%Ix, expected 0x%Ix\n",
                    Offset, Info.RegionSize, Size);
    ok_(File, Line)(Info.Type == MEM_MAPPED, "+0x%Ix: Type 0x%lx\n", Offset, Info.Type);
}

/* The exception a one byte access raises (STATUS_SUCCESS if none) */
static
NTSTATUS
TryWrite(
    _In_ volatile UCHAR *Address,
    _In_ UCHAR Value)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        *Address = Value;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

static
NTSTATUS
TryRead(
    _In_ volatile UCHAR *Address,
    _Out_ PUCHAR Value)
{
    NTSTATUS Status = STATUS_SUCCESS;

    *Value = 0xEE;
    _SEH2_TRY
    {
        *Value = *Address;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

/* The byte at Address, 0xEE if reading it raised an exception */
static
UCHAR
SafeRead(
    _In_ volatile UCHAR *Address)
{
    UCHAR Value;

    TryRead(Address, &Value);
    return Value;
}

/*
 * Measured (pagefile): the old protection is the view's, the page becomes its own region with the new protection,
 * the neighbours keep the view's, a second call returns the new value as the old one, putting the old value back
 * merges the region again. The same for a data file view (measured on Windows 10 19045).
 */
static
VOID
TestApplyRow(
    _In_ MAPPING_KIND Kind,
    _In_ DWORD SectionProtect,
    _In_ DWORD MapAccess,
    _In_ DWORD ViewProtect,
    _In_ DWORD NewProtect,
    _In_ BOOL Touch)
{
    MAPPING Mapping;
    DWORD Old, Old2;
    BOOL Ret;

    if (!OpenMapping(&Mapping, Kind, SectionProtect, MapAccess))
    {
        skip("%s mapping 0x%lx/0x%lx failed: %lu\n", KindName[Kind], SectionProtect, MapAccess, GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    /* The same rows for a resident page and for one that was never touched */
    if (Touch)
    {
        UCHAR Value;
        ok_ntstatus(TryRead(Mapping.View + 0x1000, &Value), STATUS_SUCCESS);
    }

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    Ret = VirtualProtect(Mapping.View + 0x1000, 0x1000, NewProtect, &Old);
    ok(Ret, "%s 0x%lx -> 0x%lx: VirtualProtect failed: %lu\n", KindName[Kind], ViewProtect, NewProtect, GetLastError());
    ok(Old == ViewProtect, "%s 0x%lx -> 0x%lx: old 0x%lx\n", KindName[Kind], ViewProtect, NewProtect, Old);
    if (!Ret)
    {
        CloseMapping(&Mapping);
        return;
    }
    CheckQuery(Mapping.View, 0x1000, ViewProtect, NewProtect, 0x1000);
    CheckQuery(Mapping.View, 0, ViewProtect, ViewProtect, 0x1000);
    CheckQuery(Mapping.View, 0x2000, ViewProtect, ViewProtect, 0xE000);

    Old2 = 0xDEAD;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, NewProtect, &Old2), "2nd VirtualProtect failed: %lu\n",
       GetLastError());
    ok(Old2 == NewProtect, "%s 0x%lx -> 0x%lx: 2nd old 0x%lx\n", KindName[Kind], ViewProtect, NewProtect, Old2);

    Old2 = 0xDEAD;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, Old, &Old2), "restore failed: %lu\n", GetLastError());
    ok(Old2 == NewProtect, "%s 0x%lx -> 0x%lx: restore old 0x%lx\n", KindName[Kind], ViewProtect, NewProtect, Old2);
    CheckQuery(Mapping.View, 0x1000, ViewProtect, ViewProtect, 0xF000);
    CheckQuery(Mapping.View, 0, ViewProtect, ViewProtect, 0x10000);

    CloseMapping(&Mapping);
}

/* Measured: refused with error 87, the old protection is 1, nothing changed; the same for a data file view */
static
VOID
TestRefusedRow(
    _In_ MAPPING_KIND Kind,
    _In_ DWORD SectionProtect,
    _In_ DWORD MapAccess,
    _In_ DWORD ViewProtect,
    _In_ DWORD NewProtect)
{
    MAPPING Mapping;
    DWORD Old = 0xDEAD;
    BOOL Ret;

    if (!OpenMapping(&Mapping, Kind, SectionProtect, MapAccess))
    {
        skip("%s mapping 0x%lx/0x%lx failed: %lu\n", KindName[Kind], SectionProtect, MapAccess, GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    SetLastError(0xDEADBEEF);
    Ret = VirtualProtect(Mapping.View + 0x1000, 0x1000, NewProtect, &Old);
    ok(!Ret, "%s 0x%lx -> 0x%lx: VirtualProtect succeeded\n", KindName[Kind], ViewProtect, NewProtect);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s 0x%lx -> 0x%lx: error %lu\n",
       KindName[Kind], ViewProtect, NewProtect, GetLastError());
    ok(Old == PAGE_NOACCESS, "%s 0x%lx -> 0x%lx: old 0x%lx\n", KindName[Kind], ViewProtect, NewProtect, Old);
    CheckQuery(Mapping.View, 0x1000, ViewProtect, ViewProtect, 0xF000);

    CloseMapping(&Mapping);
}

/*
 * Accesses after a change: a write to a read-only page faults (measured: the process exits with 0xC0000005), and a
 * read of a no-access page (not measured); a guard page raises STATUS_GUARD_PAGE_VIOLATION once and then has the
 * protection without the guard (not measured on a view). A resident page and an untouched one.
 */
static
VOID
TestAccess(
    _In_ MAPPING_KIND Kind)
{
    MAPPING Mapping;
    DWORD Old;
    UCHAR Value;
    SIZE_T Page;

    if (!OpenMapping(&Mapping, Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("%s mapping failed: %lu\n", KindName[Kind], GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    /* Page 1 resident (written), page 3 untouched */
    Mapping.View[0x1000] = 0x5A;
    for (Page = 0x1000; Page <= 0x3000; Page += 0x2000)
    {
        ok(VirtualProtect(Mapping.View + Page, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
           GetLastError());
        ok_ntstatus(TryWrite(Mapping.View + Page, 0x11), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(TryRead(Mapping.View + Page, &Value), STATUS_SUCCESS);
        ok_hex(Value, (Page == 0x1000) ? 0x5A : 0);
        ok_ntstatus(TryWrite(Mapping.View + Page, 0x11), STATUS_ACCESS_VIOLATION);

        ok(VirtualProtect(Mapping.View + Page, 0x1000, PAGE_NOACCESS, &Old), "VirtualProtect failed: %lu\n",
           GetLastError());
        ok_hex(Old, PAGE_READONLY);
        ok_ntstatus(TryRead(Mapping.View + Page, &Value), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(TryWrite(Mapping.View + Page, 0x11), STATUS_ACCESS_VIOLATION);

        /* Data file views have no guard pages (an access raises an access violation and the guard stays):
           not measured on Windows, not checked here */
        if (Kind == DataFile)
        {
            ok(VirtualProtect(Mapping.View + Page, 0x1000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n",
               GetLastError());
            ok_hex(SafeRead(Mapping.View + Page), (Page == 0x1000) ? 0x5A : 0);
            continue;
        }

        ok(VirtualProtect(Mapping.View + Page, 0x1000, PAGE_READWRITE | PAGE_GUARD, &Old),
           "VirtualProtect failed: %lu\n", GetLastError());
        ok_hex(Old, PAGE_NOACCESS);
        CheckQuery(Mapping.View, Page, PAGE_READWRITE, PAGE_READWRITE | PAGE_GUARD, 0x1000);
        ok_ntstatus(TryRead(Mapping.View + Page, &Value), STATUS_GUARD_PAGE_VIOLATION);
        CheckQuery(Mapping.View, Page, PAGE_READWRITE, PAGE_READWRITE, (Page == 0x1000) ? 0xF000 : 0xD000);
        ok_ntstatus(TryRead(Mapping.View + Page, &Value), STATUS_SUCCESS);
        ok_hex(Value, (Page == 0x1000) ? 0x5A : 0);
        ok_ntstatus(TryWrite(Mapping.View + Page, 0x22), STATUS_SUCCESS);
        ok_hex(SafeRead(Mapping.View + Page), 0x22);

        /* A guard on an untouched page goes with a write too */
        ok(VirtualProtect(Mapping.View + Page + 0x1000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &Old),
           "VirtualProtect failed: %lu\n", GetLastError());
        ok_ntstatus(TryWrite(Mapping.View + Page + 0x1000, 0x33), STATUS_GUARD_PAGE_VIOLATION);
        ok_ntstatus(TryWrite(Mapping.View + Page + 0x1000, 0x33), STATUS_SUCCESS);
        ok_hex(SafeRead(Mapping.View + Page + 0x1000), 0x33);
    }

    /* The old protection is that of the first page of the range (documented); one call covers pages that differ */
    ok(VirtualProtect(Mapping.View + 0x5000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok(VirtualProtect(Mapping.View + 0x6000, 0x1000, PAGE_NOACCESS, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok(VirtualProtect(Mapping.View + 0x5000, 0x3000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_READONLY);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
    ok_ntstatus(TryWrite(Mapping.View + 0x6000, 0x44), STATUS_SUCCESS);

    /* Caching attributes cannot be given to the pages of a view, pagefile-backed or data file (Windows 10, measured
       for data file views: ERROR_INVALID_PARAMETER, the protection unchanged) */
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READWRITE | PAGE_NOCACHE, &Old),
       "PAGE_NOCACHE accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "PAGE_NOCACHE: error %lu\n", GetLastError());
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);

    CloseMapping(&Mapping);
}

/* Not measured: a page made write-copy in a read-write view becomes a private copy when written */
static
VOID
TestWriteCopy(
    _In_ MAPPING_KIND Kind)
{
    MAPPING Mapping;
    PUCHAR View2;
    DWORD Old;
    UCHAR Value;

    if (!OpenMapping(&Mapping, Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("%s mapping failed: %lu\n", KindName[Kind], GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    View2 = MapViewOfFile(Mapping.Section, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    ok(View2 != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (View2 == NULL)
    {
        CloseMapping(&Mapping);
        return;
    }

    /* Page 1 resident, page 2 untouched */
    Mapping.View[0x1000] = 1;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x2000, PAGE_WRITECOPY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_WRITECOPY, 0x2000);

    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 2), STATUS_SUCCESS);
    ok_ntstatus(TryWrite(Mapping.View + 0x2000, 7), STATUS_SUCCESS);
    ok_hex(View2[0x1000], 1);
    ok_hex(View2[0x2000], 0);
    View2[0x1000] = 3;
    View2[0x2000] = 8;
    ok_hex(SafeRead(Mapping.View + 0x1000), 2);
    ok_hex(SafeRead(Mapping.View + 0x2000), 7);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READWRITE, 0xF000);

    /* A change on the private copy */
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 9), STATUS_ACCESS_VIOLATION);
    ok_hex(SafeRead(Mapping.View + 0x1000), 2);

    /* Out of reach and out of the working set, then back: the copy keeps its data */
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_NOACCESS, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryRead(Mapping.View + 0x1000, &Value), STATUS_ACCESS_VIOLATION);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_NOACCESS);
    ok_hex(SafeRead(Mapping.View + 0x1000), 2);
    ok_hex(View2[0x1000], 3);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 4), STATUS_SUCCESS);
    ok_hex(View2[0x1000], 3);

    ok(UnmapViewOfFile(View2), "UnmapViewOfFile failed: %lu\n", GetLastError());
    CloseMapping(&Mapping);
}

/* Measured: the protection is per view (two views of one section in one process) */
static
VOID
TestPerView(
    _In_ MAPPING_KIND Kind)
{
    MAPPING Mapping;
    PUCHAR View2;
    DWORD Old;

    if (!OpenMapping(&Mapping, Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("%s mapping failed: %lu\n", KindName[Kind], GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    View2 = MapViewOfFile(Mapping.Section, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    ok(View2 != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (View2 == NULL)
    {
        CloseMapping(&Mapping);
        return;
    }

    View2[0x1000] = 1;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 2), STATUS_ACCESS_VIOLATION);
    ok_ntstatus(TryWrite(View2 + 0x1000, 3), STATUS_SUCCESS);
    ok_hex(SafeRead(Mapping.View + 0x1000), 3);
    CheckQuery(View2, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READONLY, 0x1000);

    ok(UnmapViewOfFile(View2), "UnmapViewOfFile failed: %lu\n", GetLastError());
    CloseMapping(&Mapping);
}

/*
 * Measured: the protection is per process (here a view of the same section in a suspended child), and a write of
 * the child's read-only page from outside fails (WriteProcessMemory). Not measured: NtReadVirtualMemory /
 * NtWriteVirtualMemory directly.
 */
static
VOID
TestPerProcess(VOID)
{
    MAPPING Mapping;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Path[MAX_PATH];
    PVOID ChildView = NULL, Address;
    SIZE_T ViewSize = 0, Size;
    ULONG Old;
    NTSTATUS Status;
    MEMORY_BASIC_INFORMATION Info;
    UCHAR Buffer[4] = { 0x77, 0x77, 0x77, 0x77 };

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
    if (!CreateProcessW(Path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcess failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    Status = NtMapViewOfSection(Mapping.Section, ProcessInfo.hProcess, &ChildView, 0, 0, NULL, &ViewSize,
                                ViewUnmap, 0, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Mapping.View[0x1000] = 0x5A;

        Address = (PUCHAR)ChildView + 0x1000;
        Size = 0x1000;
        Status = NtProtectVirtualMemory(ProcessInfo.hProcess, &Address, &Size, PAGE_READONLY, &Old);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Old, PAGE_READWRITE);

        Status = NtQueryVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, MemoryBasicInformation,
                                      &Info, sizeof(Info), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Info.Protect, PAGE_READONLY);
        ok(Info.RegionSize == 0x1000, "RegionSize 0x%Ix\n", Info.RegionSize);

        /* Ours is unchanged */
        CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
        ok_ntstatus(TryWrite(Mapping.View + 0x1000, 0x5B), STATUS_SUCCESS);

        /* The child's page is read-only for a write from outside (measured: WriteProcessMemory returns 0 with
           error 998), and readable */
        Status = NtWriteVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, Buffer, 1, &Size);
        ok(!NT_SUCCESS(Status), "NtWriteVirtualMemory to a read-only page: 0x%lx\n", Status);
        ok_hex(SafeRead(Mapping.View + 0x1000), 0x5B);
        Size = 0xDEAD;
        SetLastError(0xDEADBEEF);
        ok(!WriteProcessMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, Buffer, 1, &Size),
           "WriteProcessMemory to a read-only page succeeded\n");
        ok(GetLastError() == ERROR_NOACCESS, "error %lu\n", GetLastError());
        ok_hex(SafeRead(Mapping.View + 0x1000), 0x5B);
        Status = NtQueryVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, MemoryBasicInformation,
                                      &Info, sizeof(Info), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Info.Protect, PAGE_READONLY);
        Status = NtReadVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, Buffer, 1, &Size);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Buffer[0], 0x5B);

        Address = (PUCHAR)ChildView + 0x1000;
        Size = 0x1000;
        Status = NtProtectVirtualMemory(ProcessInfo.hProcess, &Address, &Size, PAGE_NOACCESS, &Old);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Old, PAGE_READONLY);
        Status = NtReadVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, Buffer, 1, &Size);
        ok(!NT_SUCCESS(Status), "NtReadVirtualMemory of a no-access page: 0x%lx\n", Status);

        Status = NtUnmapViewOfSection(ProcessInfo.hProcess, ChildView);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    TerminateProcess(ProcessInfo.hProcess, 0);
    WaitForSingleObject(ProcessInfo.hProcess, 10000);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    CloseMapping(&Mapping);
}

/*
 * Not measured: the kernel writing into a page made read-only fails: a copy from process memory into it, and a
 * non-cached file read (its buffer is probed and locked for write access).
 */
static
VOID
TestKernelWrites(VOID)
{
    MAPPING Mapping;
    WCHAR Directory[MAX_PATH], Path[MAX_PATH];
    UCHAR Source[16];
    HANDLE File;
    DWORD Old, Done = 0;
    SIZE_T Size;
    NTSTATUS Status;
    BOOL Ret;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    Mapping.View[0x1000] = 0x5A;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());

    memset(Source, 0x66, sizeof(Source));
    Status = NtReadVirtualMemory(NtCurrentProcess(), Source, Mapping.View + 0x1000, sizeof(Source), &Size);
    ok(!NT_SUCCESS(Status), "NtReadVirtualMemory into a read-only page: 0x%lx\n", Status);
    ok_hex(SafeRead(Mapping.View + 0x1000), 0x5A);

    if (GetTempPathW(RTL_NUMBER_OF(Directory), Directory) && GetTempFileNameW(Directory, L"pmv", 0, Path))
    {
        static UCHAR Data[0x1000];

        memset(Data, 0x66, sizeof(Data));
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            WriteFile(File, Data, sizeof(Data), &Done, NULL);
            CloseHandle(File);
        }
        File = CreateFileW(Path, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                           FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        ok(File != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
        if (File != INVALID_HANDLE_VALUE)
        {
            Ret = ReadFile(File, Mapping.View + 0x1000, 0x1000, &Done, NULL);
            ok(!Ret, "ReadFile into a read-only page succeeded (%lu bytes)\n", Done);
            ok_hex(SafeRead(Mapping.View + 0x1000), 0x5A);
            CloseHandle(File);
        }
    }

    CloseMapping(&Mapping);
}

/* Not measured: a range over two views is refused (as one over two allocations of any kind: Windows Server 2022) */
static
VOID
TestRanges(VOID)
{
    MAPPING Mapping, Mapping2;
    PUCHAR Base;
    DWORD Old;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    if (!OpenMapping(&Mapping2, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping2);
        CloseMapping(&Mapping);
        return;
    }

    /* Two adjacent views */
    UnmapViewOfFile(Mapping.View);
    UnmapViewOfFile(Mapping2.View);
    Base = VirtualAlloc(NULL, 2 * VIEW_SIZE, MEM_RESERVE, PAGE_NOACCESS);
    ok(Base != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    VirtualFree(Base, 0, MEM_RELEASE);
    Mapping.View = MapViewOfFileEx(Mapping.Section, FILE_MAP_ALL_ACCESS, 0, 0, 0, Base);
    Mapping2.View = MapViewOfFileEx(Mapping2.Section, FILE_MAP_ALL_ACCESS, 0, 0, 0, Base + VIEW_SIZE);
    if ((Mapping.View == Base) && (Mapping2.View == Base + VIEW_SIZE))
    {
        ok(!VirtualProtect(Base + VIEW_SIZE - 0x1000, 0x2000, PAGE_READONLY, &Old), "a range over two views\n");
        CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, VIEW_SIZE);
        CheckQuery(Mapping2.View, 0, PAGE_READWRITE, PAGE_READWRITE, VIEW_SIZE);
    }
    else
    {
        skip("adjacent views not mapped (%p %p, base %p)\n", Mapping.View, Mapping2.View, Base);
    }
    CloseMapping(&Mapping2);
    CloseMapping(&Mapping);
}

#ifdef _M_AMD64
typedef VOID (*PCODE_FUNCTION)(VOID);

static
NTSTATUS
TryCall(
    _In_ PCODE_FUNCTION Function)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        Function();
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

/* No-execute: code runs only from a page whose protection allows it (always on in 64-bit processes) */
static
VOID
TestExecute(VOID)
{
    MAPPING Mapping;
    DWORD Old;
    PCODE_FUNCTION Function;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_EXECUTE_READWRITE, FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    Mapping.View[0x1000] = 0xC3; /* ret */
    Function = (PCODE_FUNCTION)(Mapping.View + 0x1000);
    FlushInstructionCache(GetCurrentProcess(), Mapping.View + 0x1000, 1);

    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_EXECUTE_READ, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryCall(Function), STATUS_SUCCESS);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 0xC3), STATUS_ACCESS_VIOLATION);

    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryCall(Function), STATUS_ACCESS_VIOLATION);

    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryCall(Function), STATUS_ACCESS_VIOLATION);

    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_EXECUTE, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_ntstatus(TryCall(Function), STATUS_SUCCESS);

    CloseMapping(&Mapping);
}
#endif

/* Unmapping gives back what the changes took: the pool quota of the table and the commit of write-copy pages */
static
VOID
TestNoLeak(VOID)
{
    VM_COUNTERS Before, After;
    NTSTATUS Status;
    ULONG i;

    RtlZeroMemory(&Before, sizeof(Before));
    for (i = 0; i < 201; i++)
    {
        MAPPING Mapping;
        DWORD Old;

        if (i == 1)
        {
            Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Before, sizeof(Before), NULL);
            ok_ntstatus(Status, STATUS_SUCCESS);
        }
        if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
        {
            skip("mapping failed: %lu\n", GetLastError());
            CloseMapping(&Mapping);
            return;
        }
        Mapping.View[0x3000] = 1;
        VirtualProtect(Mapping.View + 0x3000, 0x1000, PAGE_READONLY, &Old);
        VirtualProtect(Mapping.View + 0x5000, 0x2000, PAGE_WRITECOPY, &Old);
        Mapping.View[0x5000] = 2;
        VirtualProtect(Mapping.View + 0x8000, 0x1000, PAGE_NOACCESS, &Old);
        CloseMapping(&Mapping);
    }
    Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(After.QuotaNonPagedPoolUsage == Before.QuotaNonPagedPoolUsage, "non-paged quota %Iu -> %Iu\n",
       Before.QuotaNonPagedPoolUsage, After.QuotaNonPagedPoolUsage);
    ok(After.PagefileUsage == Before.PagefileUsage, "commit %Iu -> %Iu\n", Before.PagefileUsage, After.PagefileUsage);
}

/*
 * Writers on other processors against the protection change: once VirtualProtect has returned with a read-only or
 * no-access protection, no write to the page succeeds until it is made writable again.
 */
#define RACE_WRITERS 3

static volatile LONG RaceStop;
static volatile LONG RacePeriod;
static PUCHAR RacePage;
static volatile LONG RaceViolations, RaceWrites, RaceFaults, RaceChanged;

static
DWORD
WINAPI
RaceWriter(
    _In_ PVOID Parameter)
{
    ULONG Index = (ULONG)(ULONG_PTR)Parameter;
    UCHAR Value = 0;

    while (!RaceStop)
    {
        LONG Period = RacePeriod;

        MemoryBarrier();
        if (TryWrite(RacePage + Index * 64, ++Value) == STATUS_SUCCESS)
        {
            MemoryBarrier();
            /* An odd period is one the main thread entered after VirtualProtect returned with no write access:
               still in it after the write, the write happened while the page was not writable */
            if ((Period & 1) && (RacePeriod == Period))
                InterlockedIncrement(&RaceViolations);
            InterlockedIncrement(&RaceWrites);
        }
        else
        {
            InterlockedIncrement(&RaceFaults);
        }
    }
    return 0;
}

static
VOID
RunRace(
    _In_ ULONG Seconds)
{
    MAPPING Mapping;
    HANDLE Threads[RACE_WRITERS];
    ULONG i, Cycles = 0;
    DWORD Old, Start;
    SYSTEM_INFO SystemInfo;

    GetSystemInfo(&SystemInfo);
    trace("race: %lu processors, %lu s\n", SystemInfo.dwNumberOfProcessors, Seconds);
    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    RacePage = Mapping.View + 0x1000;
    RaceStop = 0;
    RacePeriod = 0;
    RaceViolations = RaceWrites = RaceFaults = RaceChanged = 0;
    for (i = 0; i < RACE_WRITERS; i++)
        Threads[i] = CreateThread(NULL, 0, RaceWriter, (PVOID)(ULONG_PTR)i, 0, NULL);

    Start = GetTickCount();
    while (GetTickCount() - Start < Seconds * 1000)
    {
        BOOL ReadOnly = !(Cycles & 1);
        UCHAR Before[RACE_WRITERS], After[RACE_WRITERS];

        /* Writable: the even period starts before the page can be written; the writers write */
        InterlockedExchange(&RacePeriod, 2 * Cycles + 2);
        ok(VirtualProtect(RacePage, 0x1000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n", GetLastError());
        Sleep(0);

        /* Then read-only or no-access, alternately: the odd period starts once the call has returned */
        ok(VirtualProtect(RacePage, 0x1000, ReadOnly ? PAGE_READONLY : PAGE_NOACCESS, &Old),
           "VirtualProtect failed: %lu\n", GetLastError());
        InterlockedExchange(&RacePeriod, 2 * Cycles + 3);

        /* Read-only: what the writers wrote cannot change any more */
        if (ReadOnly)
        {
            for (i = 0; i < RACE_WRITERS; i++)
                Before[i] = ((volatile UCHAR *)RacePage)[i * 64];
            Sleep(0);
            for (i = 0; i < RACE_WRITERS; i++)
                After[i] = ((volatile UCHAR *)RacePage)[i * 64];
            for (i = 0; i < RACE_WRITERS; i++)
            {
                if (Before[i] != After[i])
                    InterlockedIncrement(&RaceChanged);
            }
        }
        else
        {
            Sleep(0);
        }
        Cycles++;
    }

    RaceStop = 1;
    WaitForMultipleObjects(RACE_WRITERS, Threads, TRUE, INFINITE);
    for (i = 0; i < RACE_WRITERS; i++)
        CloseHandle(Threads[i]);

    ok(RaceViolations == 0, "%ld writes succeeded on a page that was not writable\n", RaceViolations);
    ok(RaceChanged == 0, "a read-only page changed %ld times\n", RaceChanged);
    ok(RaceWrites != 0, "no write succeeded\n");
    ok(RaceFaults != 0, "no write faulted\n");
    trace("race: %lu cycles, %ld writes, %ld faults, %ld violations, %ld changes\n", Cycles, RaceWrites, RaceFaults,
          RaceViolations, RaceChanged);
    CloseMapping(&Mapping);
}

#define CheckState(View, Offset, AllocationProtect, State, Protect, Size) \
    CheckState_(__FILE__, __LINE__, View, Offset, AllocationProtect, State, Protect, Size)

static
VOID
CheckState_(
    _In_ const char *File,
    _In_ int Line,
    _In_ PUCHAR View,
    _In_ SIZE_T Offset,
    _In_ DWORD AllocationProtect,
    _In_ DWORD State,
    _In_ DWORD Protect,
    _In_ SIZE_T Size)
{
    MEMORY_BASIC_INFORMATION Info;

    if (VirtualQuery(View + Offset, &Info, sizeof(Info)) != sizeof(Info))
    {
        ok_(File, Line)(0, "VirtualQuery failed: %lu\n", GetLastError());
        return;
    }
    ok_(File, Line)(Info.BaseAddress == View + Offset, "+0x%Ix: BaseAddress %p\n", Offset, Info.BaseAddress);
    ok_(File, Line)(Info.AllocationProtect == AllocationProtect, "+0x%Ix: AllocationProtect 0x%lx\n",
                    Offset, Info.AllocationProtect);
    ok_(File, Line)(Info.State == State, "+0x%Ix: State 0x%lx, expected 0x%lx\n", Offset, Info.State, State);
    ok_(File, Line)(Info.Protect == Protect, "+0x%Ix: Protect 0x%lx, expected 0x%lx\n", Offset, Info.Protect, Protect);
    ok_(File, Line)(Info.RegionSize == Size, "+0x%Ix: RegionSize 0x%Ix, expected 0x%Ix\n",
                    Offset, Info.RegionSize, Size);
}

/*
 * Measured: a copy-on-write view (FILE_MAP_COPY): a written page is a private read-write copy; made read-only it
 * keeps its data and cannot be written, and it cannot be made read-write again (more than the view allows); another
 * page can be made write-copy again
 */
static
VOID
TestCopyView(
    _In_ MAPPING_KIND Kind)
{
    MAPPING Mapping;
    PUCHAR Copy;
    DWORD Old;

    if (!OpenMapping(&Mapping, Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("%s mapping failed: %lu\n", KindName[Kind], GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    Mapping.View[0x1000] = 'o';
    Copy = MapViewOfFile(Mapping.Section, FILE_MAP_COPY, 0, 0, 0);
    ok(Copy != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (Copy == NULL)
    {
        CloseMapping(&Mapping);
        return;
    }

    CheckQuery(Copy, 0, PAGE_WRITECOPY, PAGE_WRITECOPY, 0x10000);
    CheckQuery(Copy, 0x1000, PAGE_WRITECOPY, PAGE_WRITECOPY, 0xF000);
    ok_hex(SafeRead(Copy + 0x1000), 'o');
    ok_ntstatus(TryWrite(Copy + 0x1000, 'W'), STATUS_SUCCESS);
    CheckQuery(Copy, 0, PAGE_WRITECOPY, PAGE_WRITECOPY, 0x1000);
    CheckQuery(Copy, 0x1000, PAGE_WRITECOPY, PAGE_READWRITE, 0x1000);
    CheckQuery(Copy, 0x2000, PAGE_WRITECOPY, PAGE_WRITECOPY, 0xE000);
    ok_hex(SafeRead(Copy + 0x1000), 'W');
    ok_hex(SafeRead(Mapping.View + 0x1000), 'o');

    Old = 0xDEAD;
    ok(VirtualProtect(Copy + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckQuery(Copy, 0, PAGE_WRITECOPY, PAGE_WRITECOPY, 0x1000);
    CheckQuery(Copy, 0x1000, PAGE_WRITECOPY, PAGE_READONLY, 0x1000);
    CheckQuery(Copy, 0x2000, PAGE_WRITECOPY, PAGE_WRITECOPY, 0xE000);
    ok_hex(SafeRead(Copy + 0x1000), 'W');
    ok_ntstatus(TryWrite(Copy + 0x1000, 'X'), STATUS_ACCESS_VIOLATION);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Copy + 0x1000, 0x1000, PAGE_READWRITE, &Old), "read-write accepted on a copy view\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    ok_hex(Old, PAGE_NOACCESS);
    CheckQuery(Copy, 0x1000, PAGE_WRITECOPY, PAGE_READONLY, 0x1000);
    ok_hex(SafeRead(Copy + 0x1000), 'W');
    ok_hex(SafeRead(Mapping.View + 0x1000), 'o');

    Old = 0xDEAD;
    ok(VirtualProtect(Copy + 0x2000, 0x1000, PAGE_WRITECOPY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_WRITECOPY);
    CheckQuery(Copy, 0x2000, PAGE_WRITECOPY, PAGE_WRITECOPY, 0xE000);

    ok(UnmapViewOfFile(Copy), "UnmapViewOfFile failed: %lu\n", GetLastError());
    CloseMapping(&Mapping);
}

/*
 * Measured: a range over pages of which only some are resident; the old protection is the first page's (also when
 * it is no-access); a range that runs past the end of the view is refused (error 487)
 */
static
VOID
TestPartialRanges(VOID)
{
    MAPPING Mapping;
    DWORD Old;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    ok_ntstatus(TryWrite(Mapping.View + 0x2000, 1), STATUS_SUCCESS);
    Old = 0xDEAD;
    ok(VirtualProtect(Mapping.View, 0x4000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READONLY, 0x4000);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READONLY, 0x3000);
    CheckQuery(Mapping.View, 0x2000, PAGE_READWRITE, PAGE_READONLY, 0x2000);
    CheckQuery(Mapping.View, 0x3000, PAGE_READWRITE, PAGE_READONLY, 0x1000);
    CheckQuery(Mapping.View, 0x4000, PAGE_READWRITE, PAGE_READWRITE, 0xC000);
    ok_ntstatus(TryWrite(Mapping.View + 0x2000, 2), STATUS_ACCESS_VIOLATION);
    ok_ntstatus(TryWrite(Mapping.View + 0x3000, 2), STATUS_ACCESS_VIOLATION);

    Old = 0xDEAD;
    ok(VirtualProtect(Mapping.View, 0x4000, PAGE_READWRITE, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_READONLY);
    ok(VirtualProtect(Mapping.View, 0x1000, PAGE_NOACCESS, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    Old = 0xDEAD;
    ok(VirtualProtect(Mapping.View, 0x2000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_NOACCESS);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READONLY, 0x2000);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READONLY, 0x1000);
    CheckQuery(Mapping.View, 0x2000, PAGE_READWRITE, PAGE_READWRITE, 0xE000);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0xF000, 0x2000, PAGE_READWRITE, &Old), "a range past the view's end\n");
    ok(GetLastError() == ERROR_INVALID_ADDRESS, "error %lu\n", GetLastError());
    ok_hex(Old, PAGE_NOACCESS);

    CloseMapping(&Mapping);
}

/*
 * Measured: a guard page reports 0x104, raises STATUS_GUARD_PAGE_VIOLATION once, then is read-write and merges
 * with its neighbours; caching modifiers are refused with error 87 (the old protection then is 1). Not matched:
 * Windows also leaves the old protection untouched for PAGE_NOACCESS | PAGE_GUARD and writes 1 for
 * PAGE_WRITECOMBINE (the protection checks of NtProtectVirtualMemory, for every kind of memory)
 */
static
VOID
TestModifiers(VOID)
{
    MAPPING Mapping;
    DWORD Old;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    Old = 0xDEAD;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x1000);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READWRITE | PAGE_GUARD, 0x1000);
    CheckQuery(Mapping.View, 0x2000, PAGE_READWRITE, PAGE_READWRITE, 0xE000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 1), STATUS_GUARD_PAGE_VIOLATION);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
    CheckQuery(Mapping.View, 0x1000, PAGE_READWRITE, PAGE_READWRITE, 0xF000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 1), STATUS_SUCCESS);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x2000, 0x1000, PAGE_READWRITE | PAGE_NOCACHE, &Old), "PAGE_NOCACHE accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    ok_hex(Old, PAGE_NOACCESS);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x3000, 0x1000, PAGE_READWRITE | PAGE_WRITECOMBINE, &Old),
       "PAGE_WRITECOMBINE accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    trace("PAGE_WRITECOMBINE: old 0x%lx (Windows 10 19045: 1)\n", Old);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x4000, 0x1000, PAGE_NOACCESS | PAGE_GUARD, &Old), "NOACCESS|GUARD accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    trace("PAGE_NOACCESS | PAGE_GUARD: old 0x%lx (Windows 10 19045: untouched)\n", Old);

    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x5000, 0x1000, PAGE_GUARD, &Old), "PAGE_GUARD alone accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    ok_hex(Old, 0xDEAD);

    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
    CloseMapping(&Mapping);
}

/*
 * Measured: a view of a reserved (SEC_RESERVE) pagefile-backed section. A page committed with VirtualAlloc gets the
 * protection of the commit; a committed page can be made read-only; a page of a view cannot be decommitted; the
 * commit protection cannot exceed the view's
 */
static
VOID
TestReserved(VOID)
{
    MAPPING Mapping;
    DWORD Old;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE | SEC_RESERVE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }

    CheckState(Mapping.View, 0, PAGE_READWRITE, MEM_RESERVE, 0, 0x10000);
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_RESERVE, 0, 0xF000);
    ok_ntstatus(TryWrite(Mapping.View, 1), STATUS_ACCESS_VIOLATION);

    ok(VirtualAlloc(Mapping.View + 0x1000, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n",
       GetLastError());
    CheckState(Mapping.View, 0, PAGE_READWRITE, MEM_RESERVE, 0, 0x1000);
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_COMMIT, PAGE_READWRITE, 0x1000);
    CheckState(Mapping.View, 0x2000, PAGE_READWRITE, MEM_RESERVE, 0, 0xE000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 3), STATUS_SUCCESS);

    Old = 0xDEAD;
    ok(VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_COMMIT, PAGE_READONLY, 0x1000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 4), STATUS_ACCESS_VIOLATION);
    ok_hex(SafeRead(Mapping.View + 0x1000), 3);

    /* A commit of a committed (and resident) page gives it the commit's protection too (the kernel32 winetest's
       mapping rows, validated on Windows) */
    ok(VirtualAlloc(Mapping.View + 0x1000, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n",
       GetLastError());
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_COMMIT, PAGE_READWRITE, 0x1000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 5), STATUS_SUCCESS);
    ok(VirtualAlloc(Mapping.View + 0x1000, 0x1000, MEM_COMMIT, PAGE_READONLY) != NULL, "commit failed: %lu\n",
       GetLastError());
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_COMMIT, PAGE_READONLY, 0x1000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 4), STATUS_ACCESS_VIOLATION);
    ok_hex(SafeRead(Mapping.View + 0x1000), 5);

    /* An access to a reserved page first, then the commit: the page has the commit's protection */
    ok_ntstatus(TryWrite(Mapping.View + 0x3000, 1), STATUS_ACCESS_VIOLATION);
    ok(VirtualAlloc(Mapping.View + 0x3000, 0x1000, MEM_COMMIT, PAGE_READONLY) != NULL, "commit failed: %lu\n",
       GetLastError());
    CheckState(Mapping.View, 0x2000, PAGE_READWRITE, MEM_RESERVE, 0, 0x1000);
    CheckState(Mapping.View, 0x3000, PAGE_READWRITE, MEM_COMMIT, PAGE_READONLY, 0x1000);
    CheckState(Mapping.View, 0x4000, PAGE_READWRITE, MEM_RESERVE, 0, 0xC000);
    ok_ntstatus(TryWrite(Mapping.View + 0x3000, 1), STATUS_ACCESS_VIOLATION);
    ok_hex(SafeRead(Mapping.View + 0x3000), 0);

    /* Measured: an uncommitted page, or a range with one, cannot be changed (error 487), and nothing changes */
    Old = 0xDEAD;
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x2000, 0x1000, PAGE_READONLY, &Old), "an uncommitted page was changed\n");
    ok(GetLastError() == ERROR_INVALID_ADDRESS, "error %lu\n", GetLastError());
    ok_hex(Old, PAGE_NOACCESS);
    SetLastError(0xDEADBEEF);
    ok(!VirtualProtect(Mapping.View + 0x1000, 0x2000, PAGE_READWRITE, &Old),
       "a range with an uncommitted page was changed\n");
    ok(GetLastError() == ERROR_INVALID_ADDRESS, "error %lu\n", GetLastError());
    CheckState(Mapping.View, 0x1000, PAGE_READWRITE, MEM_COMMIT, PAGE_READONLY, 0x1000);
    CheckState(Mapping.View, 0x2000, PAGE_READWRITE, MEM_RESERVE, 0, 0x1000);
    ok_ntstatus(TryWrite(Mapping.View + 0x1000, 4), STATUS_ACCESS_VIOLATION);

    SetLastError(0xDEADBEEF);
    ok(!VirtualFree(Mapping.View + 0x1000, 0x1000, MEM_DECOMMIT), "a page of a view was decommitted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    SetLastError(0xDEADBEEF);
    ok(VirtualAlloc(Mapping.View + 0x5000, 0x1000, MEM_COMMIT, PAGE_EXECUTE_READWRITE) == NULL,
       "an execute commit in a read-write view\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    CheckState(Mapping.View, 0x5000, PAGE_READWRITE, MEM_RESERVE, 0, 0xB000);

    CloseMapping(&Mapping);
}

#ifdef _WIN64
/*
 * The protection table costs one byte per page of the view, in non-paged pool charged to the process (a 4 TB view
 * would need 1 GB). A change that needs a table that cannot be charged or allocated fails and changes nothing: the
 * change of a protection, and a commit with another protection than the view's. (The pool quota limit of a process
 * is raised while the system has pool to give, so only a table this size fails deterministically.)
 */
static
VOID
TestQuota(VOID)
{
    HANDLE Section;
    LARGE_INTEGER MaximumSize;
    PVOID View = NULL, Address;
    SIZE_T ViewSize = 0, RegionSize;
    ULONG Old;
    NTSTATUS Status;
    VM_COUNTERS Before, After;

    MaximumSize.QuadPart = 4ULL * 1024 * 1024 * 1024 * 1024;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE, SEC_RESERVE, NULL);
    if (!NT_SUCCESS(Status))
    {
        skip("4 TB reserved section: 0x%lx\n", Status);
        return;
    }
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &View, 0, 0, NULL, &ViewSize, ViewUnmap, 0,
                                PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        skip("4 TB view: 0x%lx\n", Status);
        NtClose(Section);
        return;
    }
    ok(VirtualAlloc(View, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n", GetLastError());
    ok_ntstatus(TryWrite(View, 1), STATUS_SUCCESS);
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Before, sizeof(Before), NULL);

    Address = View;
    RegionSize = PAGE_SIZE;
    Old = 0xDEAD;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_READONLY, &Old);
    ok((Status == STATUS_QUOTA_EXCEEDED) || (Status == STATUS_INSUFFICIENT_RESOURCES),
       "protection change with a 1 GB table: 0x%lx\n", Status);
    CheckQuery((PUCHAR)View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x1000);
    ok_ntstatus(TryWrite(View, 2), STATUS_SUCCESS);

    Address = (PUCHAR)View + PAGE_SIZE;
    RegionSize = PAGE_SIZE;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Address, 0, &RegionSize, MEM_COMMIT, PAGE_READONLY);
    ok((Status == STATUS_QUOTA_EXCEEDED) || (Status == STATUS_INSUFFICIENT_RESOURCES),
       "commit with a 1 GB table: 0x%lx\n", Status);
    CheckState((PUCHAR)View, PAGE_SIZE, PAGE_READWRITE, MEM_RESERVE, 0, ViewSize - PAGE_SIZE);

    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
    ok(After.QuotaNonPagedPoolUsage == Before.QuotaNonPagedPoolUsage, "quota %Iu -> %Iu\n",
       Before.QuotaNonPagedPoolUsage, After.QuotaNonPagedPoolUsage);

    NtUnmapViewOfSection(NtCurrentProcess(), View);
    NtClose(Section);
}

/* The cost of the table, for a view of 64 GB: 16 MB of non-paged pool quota, given back with the view */
static
VOID
TestLargeView(VOID)
{
    HANDLE Section;
    LARGE_INTEGER MaximumSize;
    PVOID View = NULL;
    SIZE_T ViewSize = 0;
    DWORD Old;
    NTSTATUS Status;
    VM_COUNTERS Before, During, After;

    MaximumSize.QuadPart = 64ULL * 1024 * 1024 * 1024;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE, SEC_RESERVE, NULL);
    if (!NT_SUCCESS(Status))
    {
        skip("64 GB reserved section: 0x%lx\n", Status);
        return;
    }
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &View, 0, 0, NULL, &ViewSize, ViewUnmap, 0,
                                PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        skip("64 GB view: 0x%lx\n", Status);
        NtClose(Section);
        return;
    }
    ok(VirtualAlloc(View, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n", GetLastError());
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Before, sizeof(Before), NULL);
    ok(VirtualProtect(View, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &During, sizeof(During), NULL);
    ok(During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage >= ViewSize / PAGE_SIZE,
       "table of a 64 GB view: %Iu bytes of quota\n", During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage);
    ok(During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage <= ViewSize / PAGE_SIZE + PAGE_SIZE,
       "table of a 64 GB view: %Iu bytes of quota\n", During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage);
    trace("table of a 64 GB view: %Iu bytes of non-paged pool quota\n",
          During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage);
    NtUnmapViewOfSection(NtCurrentProcess(), View);
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
    ok(After.QuotaNonPagedPoolUsage + ViewSize / PAGE_SIZE <= During.QuotaNonPagedPoolUsage,
       "quota %Iu -> %Iu after the unmap\n", During.QuotaNonPagedPoolUsage, After.QuotaNonPagedPoolUsage);
    NtClose(Section);
}

/*
 * Not measured: the tables of all views together are bounded (an eighth of the non-paged pool's maximum). Views of
 * 64 GB, one page of each made read-only, until a change is refused: what this process holds stays under an eighth of
 * the physical memory, the refusal is STATUS_INSUFFICIENT_RESOURCES and changes nothing, and all of it goes with the
 * views.
 */
static
VOID
TestTableBound(VOID)
{
    HANDLE Section;
    LARGE_INTEGER MaximumSize;
    static PVOID Views[256];
    PVOID Address;
    SIZE_T ViewSize, RegionSize;
    ULONG Old, Count = 0, i;
    NTSTATUS Status = STATUS_SUCCESS;
    VM_COUNTERS Before, During, After;
    MEMORYSTATUSEX Memory = { sizeof(Memory) };

    MaximumSize.QuadPart = 64ULL * 1024 * 1024 * 1024;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE, SEC_RESERVE, NULL);
    if (!NT_SUCCESS(Status))
    {
        skip("64 GB reserved section: 0x%lx\n", Status);
        return;
    }
    GlobalMemoryStatusEx(&Memory);
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Before, sizeof(Before), NULL);
    for (i = 0; i < RTL_NUMBER_OF(Views); i++)
    {
        Views[i] = NULL;
        ViewSize = 0;
        Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Views[i], 0, 0, NULL, &ViewSize, ViewUnmap, 0,
                                    PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
        {
            Views[i] = NULL;
            break;
        }
        if (VirtualAlloc(Views[i], 0x1000, MEM_COMMIT, PAGE_READWRITE) == NULL)
            break;
        Address = Views[i];
        RegionSize = PAGE_SIZE;
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_READONLY, &Old);
        if (!NT_SUCCESS(Status))
        {
            ok_ntstatus(Status, STATUS_INSUFFICIENT_RESOURCES);
            CheckQuery((PUCHAR)Views[i], 0, PAGE_READWRITE, PAGE_READWRITE, 0x1000);
            ok_ntstatus(TryWrite(Views[i], 1), STATUS_SUCCESS);
            break;
        }
        Count++;
    }
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &During, sizeof(During), NULL);
    trace("%lu views of 64 GB with a table: %Iu MB of non-paged pool quota (physical memory %I64u MB), last 0x%lx\n",
          Count, (During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage) >> 20, Memory.ullTotalPhys >> 20,
          Status);
    ok(During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage <= Memory.ullTotalPhys / 8,
       "tables of %lu views: %Iu bytes, physical memory %I64u\n", Count,
       During.QuotaNonPagedPoolUsage - Before.QuotaNonPagedPoolUsage, Memory.ullTotalPhys);
    for (i = 0; i < RTL_NUMBER_OF(Views); i++)
    {
        if (Views[i] != NULL)
            NtUnmapViewOfSection(NtCurrentProcess(), Views[i]);
    }
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
    ok(After.QuotaNonPagedPoolUsage == Before.QuotaNonPagedPoolUsage, "quota %Iu -> %Iu\n",
       Before.QuotaNonPagedPoolUsage, After.QuotaNonPagedPoolUsage);
    NtClose(Section);
}
#endif

/*
 * Not measured: MEM_COMMIT with PAGE_WRITECOPY in a read-write view of a reserved section commits pages that each can
 * become a private copy: they are charged like pages made write-copy by NtProtectVirtualMemory, once, and the charge
 * goes with the view. A write makes a private copy: the section keeps its data.
 */
static
VOID
TestWriteCopyCommit(VOID)
{
    HANDLE Section;
    LARGE_INTEGER MaximumSize;
    PUCHAR View = NULL, Other = NULL;
    PVOID Address;
    SIZE_T ViewSize = 0, OtherSize = 0, RegionSize;
    ULONG Old, i;
    NTSTATUS Status;
    VM_COUNTERS Before, During, After;

    MaximumSize.QuadPart = 0x100000;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE, SEC_RESERVE, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), (PVOID *)&View, 0, 0, NULL, &ViewSize, ViewUnmap, 0,
                                PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), (PVOID *)&Other, 0, 0, NULL, &OtherSize, ViewUnmap, 0,
                                PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);

    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Before, sizeof(Before), NULL);
    Address = View;
    RegionSize = 16 * PAGE_SIZE;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Address, 0, &RegionSize, MEM_COMMIT, PAGE_WRITECOPY);
    if (!NT_SUCCESS(Status))
    {
        trace("MEM_COMMIT PAGE_WRITECOPY in a read-write view: 0x%lx\n", Status);
    }
    else
    {
        NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &During, sizeof(During), NULL);
        ok(During.PagefileUsage - Before.PagefileUsage == 16 * PAGE_SIZE, "commit +%Iu, expected +%lu\n",
           During.PagefileUsage - Before.PagefileUsage, 16 * PAGE_SIZE);
        CheckState(View, 0, PAGE_READWRITE, MEM_COMMIT, PAGE_WRITECOPY, 16 * PAGE_SIZE);
        for (i = 0; i < 16; i++)
            ok_ntstatus(TryWrite(View + i * PAGE_SIZE, 0x5A), STATUS_SUCCESS);
        ok(Other[0] == 0 && Other[15 * PAGE_SIZE] == 0, "the section was written: 0x%x 0x%x\n", Other[0],
           Other[15 * PAGE_SIZE]);
        CheckState(View, 0, PAGE_READWRITE, MEM_COMMIT, PAGE_READWRITE, 16 * PAGE_SIZE);

        /* Charged once: the same pages made write-copy again cost nothing more */
        Address = View;
        RegionSize = 16 * PAGE_SIZE;
        Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, PAGE_WRITECOPY, &Old);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
        ok(After.PagefileUsage == During.PagefileUsage, "commit %Iu -> %Iu\n", During.PagefileUsage,
           After.PagefileUsage);
    }
    NtUnmapViewOfSection(NtCurrentProcess(), View);
    NtUnmapViewOfSection(NtCurrentProcess(), Other);
    NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &After, sizeof(After), NULL);
    /* The write-copy charge (16 pages) went; the page tables the writes made in a new range may stay */
    ok(After.PagefileUsage < Before.PagefileUsage + 16 * PAGE_SIZE, "commit %Iu -> %Iu after the unmap\n",
       Before.PagefileUsage, After.PagefileUsage);
    NtClose(Section);
}

/*
 * Not measured: a page that copy-on-write made private, then given PAGE_GUARD: one STATUS_GUARD_PAGE_VIOLATION, after
 * which neither the query nor the old protection of the next change shows the guard.
 */
static
VOID
TestGuardOnCopy(VOID)
{
    MAPPING Mapping;
    PUCHAR Copy;
    UCHAR Value;
    DWORD Old;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("no mapping: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    Copy = MapViewOfFile(Mapping.Section, FILE_MAP_COPY, 0, 0, 0);
    ok(Copy != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (Copy == NULL)
    {
        CloseMapping(&Mapping);
        return;
    }
    ok_ntstatus(TryWrite(Copy + PAGE_SIZE, 0x77), STATUS_SUCCESS);
    ok(VirtualProtect(Copy + PAGE_SIZE, PAGE_SIZE, PAGE_WRITECOPY | PAGE_GUARD, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok(Old == PAGE_READWRITE, "old 0x%lx\n", Old);
    CheckQuery(Copy, PAGE_SIZE, PAGE_WRITECOPY, PAGE_READWRITE | PAGE_GUARD, PAGE_SIZE);
    ok_ntstatus(TryRead(Copy + PAGE_SIZE, &Value), STATUS_GUARD_PAGE_VIOLATION);
    ok_ntstatus(TryRead(Copy + PAGE_SIZE, &Value), STATUS_SUCCESS);
    ok(Value == 0x77, "the private copy has 0x%x\n", Value);
    CheckQuery(Copy, PAGE_SIZE, PAGE_WRITECOPY, PAGE_READWRITE, PAGE_SIZE);
    ok(VirtualProtect(Copy + PAGE_SIZE, PAGE_SIZE, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n",
       GetLastError());
    ok(Old == PAGE_READWRITE, "old 0x%lx after the guard went\n", Old);
    ok(Mapping.View[PAGE_SIZE] == 0, "the section was written: 0x%x\n", Mapping.View[PAGE_SIZE]);
    UnmapViewOfFile(Copy);
    CloseMapping(&Mapping);
}

/*
 * Not measured: what this kernel guarantees. A protection set on a page of a page-file-backed view stays the protection of
 * that page when the working set is trimmed and the memory is pushed hard enough that the page may go through the page file,
 * and the value of the page stays what was written. Done for a page of a shared view and for a private copy made by writing
 * to a copy-on-write view; the sequence changes the protection after each trim.
 */
static
VOID
TrimAndPush(VOID)
{
    MEMORYSTATUSEX Status;
    PVOID Blocks[128];
    SIZE_T Piece = 16 * 1024 * 1024, Want, Total = 0;
    ULONG Count = 0, i;

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    Status.dwLength = sizeof(Status);
    if (!GlobalMemoryStatusEx(&Status))
        return;
    /* a little more than the free physical memory, not more than 3/4 of what the commit limit still allows */
    Want = (SIZE_T)Status.ullAvailPhys + 32 * 1024 * 1024;
    if (Want > (SIZE_T)(Status.ullAvailPageFile / 4 * 3))
        Want = (SIZE_T)(Status.ullAvailPageFile / 4 * 3);
    while (Total < Want && Count < RTL_NUMBER_OF(Blocks))
    {
        PUCHAR Block = VirtualAlloc(NULL, Piece, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        SIZE_T Offset;

        if (Block == NULL)
            break;
        for (Offset = 0; Offset < Piece; Offset += PAGE_SIZE)
            Block[Offset] = (UCHAR)(Offset >> 12);
        Blocks[Count++] = Block;
        Total += Piece;
    }
    for (i = 0; i < Count; i++)
        VirtualFree(Blocks[i], 0, MEM_RELEASE);
}

static
VOID
CheckReprotectSequence(
    _In_ PUCHAR View,
    _In_ PUCHAR Section,
    _In_ DWORD AllocationProtect,
    _In_ DWORD Writable,
    _In_ SIZE_T WritableSize)
{
    PUCHAR Page = View + PAGE_SIZE;
    UCHAR Value;
    DWORD Old;

    ok_ntstatus(TryWrite(Page, 0x42), STATUS_SUCCESS);
    ok_ntstatus(TryWrite(Page + PAGE_SIZE - 1, 0x4A), STATUS_SUCCESS);

    TrimAndPush();
    ok_ntstatus(TryRead(Page, &Value), STATUS_SUCCESS);
    ok(Value == 0x42, "after the trim the first byte is 0x%x\n", Value);

    ok(VirtualProtect(Page, PAGE_SIZE, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    TrimAndPush();
    CheckQuery(View, PAGE_SIZE, AllocationProtect, PAGE_READONLY, PAGE_SIZE);
    ok_ntstatus(TryWrite(Page, 0x99), STATUS_ACCESS_VIOLATION);
    ok_ntstatus(TryRead(Page, &Value), STATUS_SUCCESS);
    ok(Value == 0x42, "read-only: the first byte is 0x%x\n", Value);
    ok(SafeRead(Page + PAGE_SIZE - 1) == 0x4A, "read-only: the last byte is 0x%x\n", SafeRead(Page + PAGE_SIZE - 1));

    ok(VirtualProtect(Page, PAGE_SIZE, Writable, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok(Old == PAGE_READONLY, "old 0x%lx\n", Old);
    TrimAndPush();
    /* the shared view: the page has the protection of the rest of the view again, so the region is the rest of the view; the private
       copy: its own region */
    CheckQuery(View, PAGE_SIZE, AllocationProtect, PAGE_READWRITE, WritableSize);
    ok_ntstatus(TryWrite(Page, 0x43), STATUS_SUCCESS);
    TrimAndPush();
    ok_ntstatus(TryRead(Page, &Value), STATUS_SUCCESS);
    ok(Value == 0x43, "read-write: the first byte is 0x%x\n", Value);

    ok(VirtualProtect(Page, PAGE_SIZE, PAGE_NOACCESS, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    TrimAndPush();
    CheckQuery(View, PAGE_SIZE, AllocationProtect, PAGE_NOACCESS, PAGE_SIZE);
    ok_ntstatus(TryRead(Page, &Value), STATUS_ACCESS_VIOLATION);
    ok_ntstatus(TryWrite(Page, 0x98), STATUS_ACCESS_VIOLATION);

    ok(VirtualProtect(Page, PAGE_SIZE, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok(Old == PAGE_NOACCESS, "old 0x%lx\n", Old);
    TrimAndPush();
    ok_ntstatus(TryWrite(Page, 0x97), STATUS_ACCESS_VIOLATION);
    ok_ntstatus(TryRead(Page, &Value), STATUS_SUCCESS);
    ok(Value == 0x43, "after no-access and read-only the first byte is 0x%x\n", Value);
    ok(SafeRead(Page + PAGE_SIZE - 1) == 0x4A, "the last byte is 0x%x\n", SafeRead(Page + PAGE_SIZE - 1));

    /* the neighbours kept the protection of the view */
    ok_ntstatus(TryWrite(View, 0x11), STATUS_SUCCESS);
    ok_ntstatus(TryWrite(View + 2 * PAGE_SIZE, 0x12), STATUS_SUCCESS);
    if (Section != NULL)
    {
        /* a private copy never reached the section */
        ok(Section[PAGE_SIZE] == 0 && Section[2 * PAGE_SIZE] == 0 && Section[0] == 0, "the section was written: 0x%x 0x%x 0x%x\n",
           Section[0], Section[PAGE_SIZE], Section[2 * PAGE_SIZE]);
    }
}

static
VOID
TestReprotectKeptAfterTrim(VOID)
{
    MAPPING Mapping;
    PUCHAR Copy;

    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("no mapping: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    /* a page of the shared view */
    CheckReprotectSequence(Mapping.View, NULL, PAGE_READWRITE, PAGE_READWRITE, VIEW_SIZE - PAGE_SIZE);
    CloseMapping(&Mapping);

    /* a private copy of a copy-on-write view */
    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE, FILE_MAP_ALL_ACCESS))
    {
        skip("no mapping: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    Copy = MapViewOfFile(Mapping.Section, FILE_MAP_COPY, 0, 0, 0);
    ok(Copy != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (Copy != NULL)
    {
        CheckReprotectSequence(Copy, Mapping.View, PAGE_WRITECOPY, PAGE_WRITECOPY, PAGE_SIZE);
        UnmapViewOfFile(Copy);
    }
    CloseMapping(&Mapping);
}

START_TEST(ProtectMappedView)
{
    static const DWORD ExecuteRows[] = { PAGE_READONLY, PAGE_EXECUTE_READ, PAGE_EXECUTE, PAGE_READWRITE };
    static const DWORD ReadWriteRows[] = { PAGE_READONLY, PAGE_NOACCESS, PAGE_WRITECOPY };
    static const DWORD NoExecuteRefused[] = { PAGE_EXECUTE, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE,
                                              PAGE_EXECUTE_WRITECOPY };
    ULONG Kind, i, Touch;

    for (Kind = PagefileBacked; Kind <= DataFile; Kind++)
    {
        for (Touch = 0; Touch <= 1; Touch++)
        {
            /* Measured: a view mapped with FILE_MAP_EXECUTE of an execute-read-write section */
            for (i = 0; i < RTL_NUMBER_OF(ExecuteRows); i++)
            {
                TestApplyRow(Kind, PAGE_EXECUTE_READWRITE, FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE,
                             PAGE_EXECUTE_READWRITE, ExecuteRows[i], Touch);
            }

            /* Measured: a read-write view */
            for (i = 0; i < RTL_NUMBER_OF(ReadWriteRows); i++)
                TestApplyRow(Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS, PAGE_READWRITE, ReadWriteRows[i], Touch);
        }

        /* Measured: no execute protection on a view without FILE_MAP_EXECUTE, no write on a view of a read-only
           section */
        for (i = 0; i < RTL_NUMBER_OF(NoExecuteRefused); i++)
            TestRefusedRow(Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS, PAGE_READWRITE, NoExecuteRefused[i]);
        TestRefusedRow(Kind, PAGE_READONLY, FILE_MAP_READ, PAGE_READONLY, PAGE_READWRITE);

        TestAccess(Kind);
        TestWriteCopy(Kind);
        TestCopyView(Kind);
        TestPerView(Kind);
    }

    TestPerProcess();
    TestKernelWrites();
    TestRanges();
    TestPartialRanges();
    TestModifiers();
    TestReserved();
#ifdef _M_AMD64
    TestExecute();
#endif
    TestNoLeak();
    TestWriteCopyCommit();
    TestGuardOnCopy();
#ifdef _WIN64
    TestLargeView();
    TestQuota();
    TestTableBound();
#endif
    RunRace(2);
}

/* The race alone, long enough for a multiprocessor run (4 processors post-land) */
START_TEST(ProtectMappedViewRace)
{
    RunRace(30);
}

/* The protection of a page set after a copy or a write stays in force through a trim and memory pressure */
START_TEST(ProtectMappedViewReprotect)
{
    TestReprotectKeptAfterTrim();
}

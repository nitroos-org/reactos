/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Protection changes on pages of mapped views: pagefile-backed sections and data files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The rows marked "measured" were measured on Windows Server 2022 (64-bit and 32-bit processes): VirtualProtect of
 * page 1 of a 64 KB view of a pagefile-backed section, then VirtualQuery. The other rows (data files, guard pages,
 * copies, other processes, ranges) are what this kernel guarantees; they are marked "not measured".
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

/*
 * Data file views (RosMm memory areas) report the base and size of the whole region they keep, whatever page of it
 * is queried; Windows has not been measured for them. Their rows check the protection of the queried page only.
 */
static BOOL QueryProtectionOnly;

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
    if (QueryProtectionOnly)
        return;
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
 * merges the region again. Data file: not measured, expected the same.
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

/* Measured (pagefile): refused with error 87, nothing changed. Data file: not measured, expected the same */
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

    /* Caching attributes cannot be given to the pages of a pagefile-backed view (unchanged; data file views accept
       them, not measured on Windows) */
    if (Kind == PagefileBacked)
    {
        ok(!VirtualProtect(Mapping.View + 0x1000, 0x1000, PAGE_READWRITE | PAGE_NOCACHE, &Old),
           "PAGE_NOCACHE accepted\n");
        CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READWRITE, 0x10000);
    }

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

/* Not measured: the protection is per view (two views of one section in one process) */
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
 * Not measured: the protection is per process (a view of the same section in a suspended child), and reads and
 * writes of the child's pages through NtReadVirtualMemory / NtWriteVirtualMemory follow the child's protection.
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

        /* The child's page is read-only for a write from outside, and readable */
        Status = NtWriteVirtualMemory(ProcessInfo.hProcess, (PUCHAR)ChildView + 0x1000, Buffer, 1, &Size);
        ok(!NT_SUCCESS(Status), "NtWriteVirtualMemory to a read-only page: 0x%lx\n", Status);
        ok_hex(SafeRead(Mapping.View + 0x1000), 0x5B);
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

/* Not measured: a range over two views, and pages of a reserved section that are not committed */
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

    /* SEC_RESERVE: only committed pages can be changed */
    if (!OpenMapping(&Mapping, PagefileBacked, PAGE_READWRITE | SEC_RESERVE, FILE_MAP_ALL_ACCESS))
    {
        skip("mapping failed: %lu\n", GetLastError());
        CloseMapping(&Mapping);
        return;
    }
    ok(!VirtualProtect(Mapping.View, 0x1000, PAGE_READONLY, &Old), "an uncommitted page was changed\n");
    ok(VirtualAlloc(Mapping.View, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n",
       GetLastError());
    ok(!VirtualProtect(Mapping.View, 0x2000, PAGE_READONLY, &Old), "a range with an uncommitted page was changed\n");
    ok(VirtualProtect(Mapping.View, 0x1000, PAGE_READONLY, &Old), "VirtualProtect failed: %lu\n", GetLastError());
    ok_hex(Old, PAGE_READWRITE);
    CheckQuery(Mapping.View, 0, PAGE_READWRITE, PAGE_READONLY, 0x1000);
    ok_ntstatus(TryWrite(Mapping.View, 1), STATUS_ACCESS_VIOLATION);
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

START_TEST(ProtectMappedView)
{
    static const DWORD ExecuteRows[] = { PAGE_READONLY, PAGE_EXECUTE_READ, PAGE_EXECUTE, PAGE_READWRITE };
    static const DWORD ReadWriteRows[] = { PAGE_READONLY, PAGE_NOACCESS, PAGE_WRITECOPY };
    static const DWORD NoExecuteRefused[] = { PAGE_EXECUTE, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE,
                                              PAGE_EXECUTE_WRITECOPY };
    ULONG Kind, i, Touch;

    for (Kind = PagefileBacked; Kind <= DataFile; Kind++)
    {
        QueryProtectionOnly = (Kind == DataFile);

        for (Touch = 0; Touch <= 1; Touch++)
        {
            /* Measured (pagefile): a view mapped with FILE_MAP_EXECUTE of an execute-read-write section. A data file
               view refuses the execute protections, and the view's own once a page was changed: not measured on
               Windows, not checked here */
            for (i = 0; (Kind == PagefileBacked) && (i < RTL_NUMBER_OF(ExecuteRows)); i++)
            {
                TestApplyRow(Kind, PAGE_EXECUTE_READWRITE, FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE,
                             PAGE_EXECUTE_READWRITE, ExecuteRows[i], Touch);
            }

            /* Measured (pagefile): a read-write view */
            for (i = 0; i < RTL_NUMBER_OF(ReadWriteRows); i++)
                TestApplyRow(Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS, PAGE_READWRITE, ReadWriteRows[i], Touch);
        }

        /* Measured (pagefile): no execute protection on a view without FILE_MAP_EXECUTE, no write on a view of a
           read-only section */
        for (i = 0; i < RTL_NUMBER_OF(NoExecuteRefused); i++)
            TestRefusedRow(Kind, PAGE_READWRITE, FILE_MAP_ALL_ACCESS, PAGE_READWRITE, NoExecuteRefused[i]);
        TestRefusedRow(Kind, PAGE_READONLY, FILE_MAP_READ, PAGE_READONLY, PAGE_READWRITE);

        TestAccess(Kind);
        TestWriteCopy(Kind);
        TestPerView(Kind);
    }
    QueryProtectionOnly = FALSE;

    TestPerProcess();
    TestKernelWrites();
    TestRanges();
#ifdef _M_AMD64
    TestExecute();
#endif
    TestNoLeak();
    RunRace(2);
}

/* The race alone, long enough for a multiprocessor run */
START_TEST(ProtectMappedViewRace)
{
    RunRace(30);
}

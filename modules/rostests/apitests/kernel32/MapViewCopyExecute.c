/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MapViewOfFile with FILE_MAP_COPY | FILE_MAP_EXECUTE: the view is PAGE_EXECUTE_WRITECOPY (not
 *              PAGE_NOACCESS), writes go to a private copy, the code in it can run
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(MapViewCopyExecute)
{
    static const DWORD ExecSections[] = { PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_WRITECOPY };
    static const char *Names[] = { "EXECUTE_READ", "EXECUTE_READWRITE", "EXECUTE_WRITECOPY" };
    UINT i;

    for (i = 0; i < _countof(ExecSections); i++)
    {
        HANDLE Map;
        PUCHAR Copy, Shared;
        MEMORY_BASIC_INFORMATION Info;
        DWORD Old;

        Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, ExecSections[i], 0, 0x2000, NULL);
        if (!Map)
        {
            skip("%s: CreateFileMapping failed %lu\n", Names[i], GetLastError());
            continue;
        }

        Copy = MapViewOfFile(Map, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0x2000);
        ok(Copy != NULL, "%s: MapViewOfFile(COPY|EXECUTE) failed %lu\n", Names[i], GetLastError());
        if (Copy)
        {
            memset(&Info, 0, sizeof(Info));
            ok(VirtualQuery(Copy, &Info, sizeof(Info)) == sizeof(Info), "%s: VirtualQuery %lu\n", Names[i], GetLastError());
            ok(Info.Protect == PAGE_EXECUTE_WRITECOPY, "%s: view protection 0x%lx, expected PAGE_EXECUTE_WRITECOPY\n",
               Names[i], Info.Protect);
            ok(Info.Type == MEM_MAPPED, "%s: type 0x%lx\n", Names[i], Info.Type);

            /* A write is private: a second view of the section does not see it */
            Copy[0] = 0xC3;
            Shared = MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0x2000);
            ok(Shared != NULL, "%s: second view failed %lu\n", Names[i], GetLastError());
            if (Shared)
            {
                ok(Shared[0] == 0, "%s: the write reached the section (0x%x)\n", Names[i], Shared[0]);
                UnmapViewOfFile(Shared);
            }
            ok(Copy[0] == 0xC3, "%s: the private copy lost the write\n", Names[i]);

            /* the byte is a return instruction: run it */
            ok(FlushInstructionCache(GetCurrentProcess(), Copy, 1), "FlushInstructionCache %lu\n", GetLastError());
            ((void (*)(void))Copy)();
            ok(TRUE, "%s: the code of the view ran\n", Names[i]);

            ok(VirtualProtect(Copy, 0x1000, PAGE_EXECUTE_READ, &Old), "%s: VirtualProtect failed %lu\n", Names[i], GetLastError());
            UnmapViewOfFile(Copy);
        }
        CloseHandle(Map);
    }
}

/* A write through Copy stays in Copy: a read view of the section and a second copy view see the old byte */
static
VOID
CheckPrivateWrite(HANDLE Map, PUCHAR Copy, ULONG Offset, PCSTR Name)
{
    PUCHAR Shared, Other;

    Copy[Offset] = 0xC3;
    Shared = MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0);
    ok(Shared != NULL, "%s: read view failed %lu\n", Name, GetLastError());
    if (Shared)
    {
        ok(Shared[Offset] == 0, "%s: the write reached the section (0x%x)\n", Name, Shared[Offset]);
        UnmapViewOfFile(Shared);
    }
    Other = MapViewOfFile(Map, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0);
    ok(Other != NULL, "%s: second copy view failed %lu\n", Name, GetLastError());
    if (Other)
    {
        ok(Other[Offset] == 0, "%s: the write reached another copy view (0x%x)\n", Name, Other[Offset]);
        UnmapViewOfFile(Other);
    }
    ok(Copy[Offset] == 0xC3, "%s: the private copy lost the write\n", Name);
    ok(FlushInstructionCache(GetCurrentProcess(), Copy + Offset, 1), "%s: FlushInstructionCache %lu\n", Name, GetLastError());
    ((void (*)(void))(Copy + Offset))();
}

/*
 * Who may get an execute-write-copy view, and what such a view can do that a read-execute view could not.
 * A section that cannot be executed refuses the view with ERROR_ACCESS_DENIED (Windows Server 2022, page-file
 * sections). The handle must grant SECTION_MAP_READ and SECTION_MAP_EXECUTE. A read-execute view made
 * PAGE_EXECUTE_WRITECOPY by VirtualProtect gives the same pages.
 */
START_TEST(MapViewCopyExecuteRights)
{
    static const DWORD NoExecSections[] = { PAGE_READONLY, PAGE_READWRITE, PAGE_WRITECOPY };
    static const struct { ACCESS_MASK Access; BOOL Maps; PCSTR Name; } Rights[] =
    {
        { SECTION_MAP_READ | SECTION_MAP_EXECUTE, TRUE, "MAP_READ|MAP_EXECUTE" },
        { SECTION_QUERY | SECTION_MAP_READ, FALSE, "QUERY|MAP_READ" },
        { SECTION_QUERY | SECTION_MAP_EXECUTE, FALSE, "QUERY|MAP_EXECUTE" },
        { SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE, FALSE, "QUERY|MAP_READ|MAP_WRITE" },
    };
    static const DWORD ReserveSections[] = { PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE };
    HANDLE Map, Dup, File;
    PUCHAR View;
    MEMORY_BASIC_INFORMATION Info;
    DWORD Old, Done;
    UCHAR Byte;
    WCHAR Path[MAX_PATH], Dir[MAX_PATH];
    UINT i;

    /* A read-execute view made execute-write-copy: writable and executable private pages without the new pair */
    Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READ, 0, 0x2000, NULL);
    ok(Map != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    if (Map)
    {
        View = MapViewOfFile(Map, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0x2000);
        ok(View != NULL, "read-execute view failed %lu\n", GetLastError());
        if (View)
        {
            ok(VirtualProtect(View, 0x1000, PAGE_EXECUTE_WRITECOPY, &Old),
               "VirtualProtect(PAGE_EXECUTE_WRITECOPY) of a read-execute view failed %lu\n", GetLastError());
            ok(Old == PAGE_EXECUTE_READ, "old protection 0x%lx\n", Old);
            CheckPrivateWrite(Map, View, 0, "reprotected read-execute view");
            UnmapViewOfFile(View);
        }
        CloseHandle(Map);
    }

    /* Sections that cannot be executed */
    for (i = 0; i < _countof(NoExecSections); i++)
    {
        Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, NoExecSections[i], 0, 0x2000, NULL);
        ok(Map != NULL, "0x%lx: CreateFileMapping failed %lu\n", NoExecSections[i], GetLastError());
        if (!Map)
            continue;
        SetLastError(0xdeadbeef);
        View = MapViewOfFile(Map, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0);
        ok(View == NULL, "0x%lx: COPY|EXECUTE view of a section that cannot be executed was mapped\n", NoExecSections[i]);
        ok(GetLastError() == ERROR_ACCESS_DENIED, "0x%lx: error %lu\n", NoExecSections[i], GetLastError());
        if (View)
            UnmapViewOfFile(View);
        CloseHandle(Map);
    }

    /* The rights of the handle: both map rights are needed, the write right is not enough */
    Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READ, 0, 0x2000, NULL);
    ok(Map != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    for (i = 0; Map && i < _countof(Rights); i++)
    {
        if (!DuplicateHandle(GetCurrentProcess(), Map, GetCurrentProcess(), &Dup, Rights[i].Access, FALSE, 0))
        {
            ok(FALSE, "%s: DuplicateHandle failed %lu\n", Rights[i].Name, GetLastError());
            continue;
        }
        SetLastError(0xdeadbeef);
        View = MapViewOfFile(Dup, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0);
        if (Rights[i].Maps)
        {
            ok(View != NULL, "%s: view failed %lu\n", Rights[i].Name, GetLastError());
            if (View)
            {
                ok(VirtualQuery(View, &Info, sizeof(Info)) == sizeof(Info), "VirtualQuery %lu\n", GetLastError());
                ok(Info.Protect == PAGE_EXECUTE_WRITECOPY, "%s: protection 0x%lx\n", Rights[i].Name, Info.Protect);
                CheckPrivateWrite(Map, View, 0x10, Rights[i].Name);
            }
        }
        else
        {
            ok(View == NULL, "%s: the view was mapped\n", Rights[i].Name);
            ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: error %lu\n", Rights[i].Name, GetLastError());
        }
        if (View)
            UnmapViewOfFile(View);
        CloseHandle(Dup);
    }
    if (Map)
        CloseHandle(Map);

    /* A reserved section: a page committed through the copy view is still copied on the first write */
    for (i = 0; i < _countof(ReserveSections); i++)
    {
        Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, ReserveSections[i] | SEC_RESERVE, 0, 0x2000, NULL);
        ok(Map != NULL, "0x%lx|SEC_RESERVE: CreateFileMapping failed %lu\n", ReserveSections[i], GetLastError());
        if (!Map)
            continue;
        View = MapViewOfFile(Map, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0);
        ok(View != NULL, "0x%lx|SEC_RESERVE: view failed %lu\n", ReserveSections[i], GetLastError());
        if (View)
        {
            ok(VirtualAlloc(View, 0x1000, MEM_COMMIT, PAGE_EXECUTE_WRITECOPY) == View,
               "0x%lx|SEC_RESERVE: MEM_COMMIT failed %lu\n", ReserveSections[i], GetLastError());
            ok(VirtualQuery(View, &Info, sizeof(Info)) == sizeof(Info), "VirtualQuery %lu\n", GetLastError());
            ok(Info.State == MEM_COMMIT && Info.Protect == PAGE_EXECUTE_WRITECOPY,
               "0x%lx|SEC_RESERVE: state 0x%lx protection 0x%lx\n", ReserveSections[i], Info.State, Info.Protect);
            if (Info.State == MEM_COMMIT && Info.Protect == PAGE_EXECUTE_WRITECOPY)
                CheckPrivateWrite(Map, View, 0x20, "SEC_RESERVE");
            UnmapViewOfFile(View);
        }
        CloseHandle(Map);
    }

    /* A file-backed section: the write never reaches the file */
    GetTempPathW(_countof(Dir), Dir);
    GetTempFileNameW(Dir, L"mvx", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        SetFilePointer(File, 0x2000, NULL, FILE_BEGIN);
        SetEndOfFile(File);
        Map = CreateFileMappingW(File, NULL, PAGE_EXECUTE_READ, 0, 0, NULL);
        ok(Map != NULL, "file CreateFileMapping failed %lu\n", GetLastError());
        if (Map)
        {
            View = MapViewOfFile(Map, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, 0);
            ok(View != NULL, "file view failed %lu\n", GetLastError());
            if (View)
            {
                ok(VirtualQuery(View, &Info, sizeof(Info)) == sizeof(Info), "VirtualQuery %lu\n", GetLastError());
                trace("file-backed COPY|EXECUTE view: protection 0x%lx\n", Info.Protect);
                CheckPrivateWrite(Map, View, 0x30, "file-backed");
                FlushViewOfFile(View, 0);
                UnmapViewOfFile(View);
            }
            CloseHandle(Map);
        }
        Byte = 0xFF;
        SetFilePointer(File, 0x30, NULL, FILE_BEGIN);
        ok(ReadFile(File, &Byte, 1, &Done, NULL) && Done == 1, "ReadFile failed %lu\n", GetLastError());
        ok(Byte == 0, "the write reached the file (0x%x)\n", Byte);
        CloseHandle(File);
        DeleteFileW(Path);
    }
}

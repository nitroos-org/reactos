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

/*
 * PROJECT:     NitroOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The types of the kernel for its PDB (symbols package only)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Never linked into an image. With NITRO_PDB_PUBLICS the symbols package (ninja nitro_symbols) compiles this file with
 * the definitions, include directories and options of each kernel image and with DWARF (-g), and sdk/tools/pdbtypes
 * turns that DWARF into the type records and global variable symbols of the kernel's PDB: the layouts are the ones the
 * compiler gave the kernel itself. See sdk/tools/pdbtypes/README.md.
 */

#include <ntoskrnl.h>
#include <windbgkd.h>
#include <wdbgexts.h>

/*
 * The session space: private to the memory manager (ARM3), so its header is not part of ntoskrnl.h. A debugger reads the
 * SessionId of a process from it (!process: _EPROCESS.Session -> _MM_SESSION_SPACE.SessionId).
 */
#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/*
 * The debugger extension counts the handles of a process through nt!_HANDLE_TABLE.FreeLists[].HandleCount (the table
 * of the Windows 10 kernel that it was written for). Our table keeps one counter, HandleCount. The type below is the
 * table with a FreeLists member added at offset 0 whose element has its HandleCount where our counter is; the symbols
 * package gives _HANDLE_TABLE this layout (nitro_pdb_types LAYOUT_OF _HANDLE_TABLE=_NITRO_KD_HANDLE_TABLE). The images
 * do not change.
 */
typedef struct _HANDLE_TABLE_FREE_LIST
{
    UCHAR HandleCountPad[FIELD_OFFSET(HANDLE_TABLE, HandleCount)];
    LONG HandleCount;
} HANDLE_TABLE_FREE_LIST, *PHANDLE_TABLE_FREE_LIST;

struct _NITRO_KD_HANDLE_TABLE
{
    union
    {
        struct _HANDLE_TABLE;
        HANDLE_TABLE_FREE_LIST FreeLists[1];
    };
};

C_ASSERT(sizeof(struct _NITRO_KD_HANDLE_TABLE) == sizeof(HANDLE_TABLE));
C_ASSERT(FIELD_OFFSET(struct _NITRO_KD_HANDLE_TABLE, FreeLists[0].HandleCount) == FIELD_OFFSET(HANDLE_TABLE, HandleCount));

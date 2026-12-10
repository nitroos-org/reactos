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

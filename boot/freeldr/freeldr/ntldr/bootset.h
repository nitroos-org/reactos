/*
 * PROJECT:     NitroOS boot loader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boot sets: a complete second copy of the files the system is booted from
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * Decides whether the system at BootPath (with a separator at the end) is started from a boot set, and if so makes the PE
 * loader take the files of the set and adds the option BOOTSET=NEW or BOOTSET=PREV for the kernel. BOOTSET=NONE says that
 * there is a switch file and no set is used. When the switch file names the new set the user is asked first, with a time limit.
 * Without a switch file nothing changes.
 */
VOID
WinLdrSelectBootSet(
    _In_ PCSTR BootPath,
    _Inout_updates_z_(BootOptionsSize) PSTR BootOptions,
    _In_ ULONG BootOptionsSize);

/* For a system that is never started from a boot set (Setup): removes the option, so that the kernel does not see one that
   this loader did not give */
VOID
WinLdrForgetBootSet(
    _Inout_updates_z_(BootOptionsSize) PSTR BootOptions,
    _In_ ULONG BootOptionsSize);

/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite: ZwQueryVirtualMemory of a user mapping of device memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * A driver maps device memory into the current process with an MDL (MmMapLockedPagesSpecifyCache, UserMode). The
 * frames of such a mapping have no entry in the PFN database: the local APIC page is used, which is there on
 * every machine of this port and is not read or written, only mapped and queried. The query must not touch a
 * PFN entry: a valid PTE named a NULL one. The mapping is reported as one page of committed memory of the
 * protection of the mapping (VirtualQuery in the test program, whose process the mapping is in).
 */
#define LOCAL_APIC_PHYSICAL 0xFEE00000ULL

START_TEST(MmQueryUserIoMapping)
{
    PMDL Mdl;
    PVOID UserVa = NULL;

    Mdl = IoAllocateMdl(NULL, PAGE_SIZE, FALSE, FALSE, NULL);
    if (skip(Mdl != NULL, "No MDL\n"))
        return;
    MmGetMdlPfnArray(Mdl)[0] = (PFN_NUMBER)(LOCAL_APIC_PHYSICAL >> PAGE_SHIFT);
    Mdl->MdlFlags |= MDL_PAGES_LOCKED | MDL_IO_SPACE;

    _SEH2_TRY
    {
        UserVa = MmMapLockedPagesSpecifyCache(Mdl, UserMode, MmNonCached, NULL, FALSE, NormalPagePriority);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        UserVa = NULL;
    }
    _SEH2_END;
    ok(UserVa != NULL, "MmMapLockedPagesSpecifyCache(UserMode) of the local APIC page failed\n");

    if (UserVa)
    {
        /* VirtualQuery in the process the mapping is in (the call-back runs in the test program) */
        Test_NtQueryVirtualMemory(UserVa, PAGE_SIZE, MEM_COMMIT, PAGE_READWRITE);
        MmUnmapLockedPages(UserVa, Mdl);
    }
    IoFreeMdl(Mdl);
}

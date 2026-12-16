/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtGetNlsSectionPtr gives a caller either a pointer and a size or neither: it does not report
 *              success and leave its outputs as they were
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * This system does not map the code page tables through this call: it fails with STATUS_NOT_IMPLEMENTED and clears
 * both outputs. Windows returns the mapped table for the section type 11 (VERIFY ON ORACLE for the codes of the other
 * types and of a bad output pointer).
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *PFN_NTGETNLSSECTIONPTR)(ULONG, ULONG, PVOID, PVOID *, PSIZE_T);

#define SENTINEL_PTR ((PVOID)(ULONG_PTR)0x12345678)
#define SENTINEL_SIZE ((SIZE_T)0x13579)

static void
CheckCall(PFN_NTGETNLSSECTIONPTR Func, ULONG Type, ULONG Id)
{
    PVOID Ptr = SENTINEL_PTR;
    SIZE_T Size = SENTINEL_SIZE;
    NTSTATUS Status;

    Status = Func(Type, Id, NULL, &Ptr, &Size);
    ok(!NT_SUCCESS(Status) || (Ptr != SENTINEL_PTR && Size != SENTINEL_SIZE),
       "type %lu id %lu: success (0x%08lx) with the outputs as they were (%p, %Iu)\n", Type, Id, Status, Ptr, Size);
    ok(Status == STATUS_NOT_IMPLEMENTED, "type %lu id %lu: status 0x%08lx\n", Type, Id, Status);
    ok(Ptr == NULL, "type %lu id %lu: pointer %p\n", Type, Id, Ptr);
    ok(Size == 0, "type %lu id %lu: size %Iu\n", Type, Id, Size);
}

START_TEST(NtGetNlsSectionPtr)
{
    PFN_NTGETNLSSECTIONPTR pNtGetNlsSectionPtr;
    PVOID Ptr = SENTINEL_PTR;
    SIZE_T Size = SENTINEL_SIZE;
    NTSTATUS Status;

    pNtGetNlsSectionPtr = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNlsSectionPtr");
    if (!pNtGetNlsSectionPtr)
    {
        skip("NtGetNlsSectionPtr is not exported\n");
        return;
    }

    /* the section types of the code page table (11) and of the others, with ids that exist and ids that do not */
    CheckCall(pNtGetNlsSectionPtr, 11, 437);
    CheckCall(pNtGetNlsSectionPtr, 11, 65001);
    CheckCall(pNtGetNlsSectionPtr, 11, 9999);
    CheckCall(pNtGetNlsSectionPtr, 10, 0);
    CheckCall(pNtGetNlsSectionPtr, 12, 1);
    CheckCall(pNtGetNlsSectionPtr, 99, 0);

    /* an output pointer that cannot be written is the caller's fault and gives an exception status, no fault */
    _SEH2_TRY
    {
        Status = pNtGetNlsSectionPtr(11, 437, NULL, NULL, &Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        ok(0, "the call raised 0x%08lx\n", Status);
    }
    _SEH2_END;
    ok(Status == STATUS_ACCESS_VIOLATION, "NULL pointer output: 0x%08lx\n", Status);

    _SEH2_TRY
    {
        Status = pNtGetNlsSectionPtr(11, 437, NULL, &Ptr, NULL);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        ok(0, "the call raised 0x%08lx\n", Status);
    }
    _SEH2_END;
    ok(Status == STATUS_ACCESS_VIOLATION, "NULL size output: 0x%08lx\n", Status);
}

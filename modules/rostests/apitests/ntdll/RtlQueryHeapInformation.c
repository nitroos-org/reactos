/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RtlQueryHeapInformation: the documented errors for a buffer that is too small, a buffer that is not
 *              there and a class that is not known, and the status of a bad pointer instead of a fault
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The arguments are those of the calls of the public Wine kernel32 heap test (a heap and HeapCompatibilityInformation
 * with: a 4 byte buffer and a length pointer; no buffer, length 0, with and without a length pointer; a buffer one byte
 * longer than needed and no length pointer; a NULL heap handle). The bad handle: Windows gives an access violation and
 * leaves the length alone (that test, Vista and later); ours reads the heap inside SEH and returns the exception code,
 * with no probe of the handle (VERIFY ON ORACLE for any handle value but NULL).
 */

#include "precomp.h"

START_TEST(RtlQueryHeapInformation)
{
    HANDLE Heap = RtlCreateHeap(HEAP_GROWABLE, NULL, 0, 0, NULL, NULL);
    ULONG Info = 0xdeadbeef;
    SIZE_T Length;
    NTSTATUS Status;

    ok(Heap != NULL, "RtlCreateHeap failed\n");
    if (!Heap)
        return;

    /* the answer */
    Length = 0;
    Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, &Info, sizeof(Info), &Length);
    ok(Status == STATUS_SUCCESS, "status 0x%08lx\n", Status);
    ok(Length == sizeof(ULONG), "length %Iu\n", Length);
    ok(Info == 0, "front end type %lu\n", Info);

    /* a buffer that is longer than needed, and no length pointer */
    Info = 0xdeadbeef;
    Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, &Info, sizeof(Info) + 1, NULL);
    ok(Status == STATUS_SUCCESS, "status 0x%08lx\n", Status);
    ok(Info == 0, "front end type %lu\n", Info);

    /* too small: the needed length, the buffer untouched */
    Info = 0xdeadbeef;
    Length = 0;
    Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, &Info, sizeof(Info) - 1, &Length);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "status 0x%08lx\n", Status);
    ok(Length == sizeof(ULONG), "length %Iu\n", Length);
    ok(Info == 0xdeadbeef, "the buffer changed: %lx\n", Info);

    /* no buffer with length 0: the needed length; with and without the length pointer */
    Length = 0;
    Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, NULL, 0, &Length);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "status 0x%08lx\n", Status);
    ok(Length == sizeof(ULONG), "length %Iu\n", Length);
    Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, NULL, 0, NULL);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "status 0x%08lx\n", Status);

    /* no buffer with a length that says there is one: the status of the fault, not a fault */
    Length = 0;
    _SEH2_TRY
    {
        Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, NULL, sizeof(ULONG), &Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        ok(0, "the call raised 0x%08lx\n", Status);
    }
    _SEH2_END;
    ok(Status == STATUS_ACCESS_VIOLATION, "NULL buffer: status 0x%08lx\n", Status);

    /* a length pointer that cannot be written */
    Info = 0xdeadbeef;
    _SEH2_TRY
    {
        Status = RtlQueryHeapInformation(Heap, HeapCompatibilityInformation, &Info, sizeof(Info), (PSIZE_T)(ULONG_PTR)4);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        ok(0, "the call raised 0x%08lx\n", Status);
    }
    _SEH2_END;
    ok(Status == STATUS_ACCESS_VIOLATION, "bad length pointer: status 0x%08lx\n", Status);

    /* a class that is not known (the classes that exist but are not served here included) */
    Info = 0xdeadbeef;
    Length = 0;
    Status = RtlQueryHeapInformation(Heap, (HEAP_INFORMATION_CLASS)0x7fff, &Info, sizeof(Info), &Length);
    ok(Status == STATUS_INVALID_INFO_CLASS, "unknown class: status 0x%08lx\n", Status);
    ok(Info == 0xdeadbeef && Length == 0, "unknown class: outputs changed\n");

    /* a NULL heap: the status of the fault, and the length is left alone */
    Length = 0;
    _SEH2_TRY
    {
        Status = RtlQueryHeapInformation(NULL, HeapCompatibilityInformation, &Info, sizeof(Info), &Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        ok(0, "the call raised 0x%08lx\n", Status);
    }
    _SEH2_END;
    ok(Status == STATUS_ACCESS_VIOLATION, "NULL heap: status 0x%08lx\n", Status);
    ok(Length == 0, "NULL heap: length %Iu\n", Length);

    RtlDestroyHeap(Heap);
}

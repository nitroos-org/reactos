/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A resource name is a string wherever in memory it is
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A resource ID is passed as a pointer value of at most 0xFFFF. A name whose address merely has zeroes in bits
 * 16 to 31, as 0x00000001`00001000 has, is a name. 64-bit only: a 32-bit process has no such address.
 */

#include "precomp.h"

#ifdef _WIN64
/* The type of a resource in this program's own testdata.rc */
static const WCHAR NamedType[] = L"HIGHADDRESSTYPE";
#endif

START_TEST(LdrResourceNameAddress)
{
#ifdef _WIN64
    PIMAGE_RESOURCE_DIRECTORY Low = NULL, High = NULL;
    LDR_RESOURCE_INFO Info = { 0 };
    HMODULE Module = GetModuleHandleW(NULL);
    PBYTE Base = NULL;
    ULONG_PTR Address;
    NTSTATUS Status;

    /* a multiple of 4 GB that is free */
    for (Address = 0x100000000; !Base && Address < 0x10000000000; Address += 0x100000000)
        Base = VirtualAlloc((PVOID)Address, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Base)
    {
        skip("no free address at a multiple of 4 GB\n");
        return;
    }
    wcscpy((PWSTR)(Base + 0x1000), NamedType);

    Info.Type = (ULONG_PTR)NamedType;
    Status = LdrFindResourceDirectory_U(Module, &Info, 1, &Low);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Info.Type = (ULONG_PTR)(Base + 0x1000);
    Status = LdrFindResourceDirectory_U(Module, &Info, 1, &High);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(High == Low, "type %S: directory %p, by the high name %p\n", NamedType, Low, High);

    VirtualFree(Base, 0, MEM_RELEASE);
#else
    skip("64-bit only\n");
#endif
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An atom name is a string wherever in memory it is
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * An integer atom is passed as a pointer whose value is at most 0xFFFF. A string whose address merely has
 * zeroes in bits 16 to 31, as 0x00000001`00001000 has, is a string. 64-bit only: a 32-bit process has no
 * such address.
 */

#include "precomp.h"

START_TEST(RtlAtomNameAddress)
{
#ifdef _WIN64
    static const WCHAR Name[] = L"ReactOSApiTestAtomNameAddress";
    PRTL_ATOM_TABLE Table = NULL;
    RTL_ATOM Atom = 0, Found = 0;
    PWCHAR Base = NULL, High;
    WCHAR Buffer[64];
    ULONG_PTR Address;
    ULONG Length = sizeof(Buffer);
    NTSTATUS Status;

    /* a multiple of 4 GB that is free */
    for (Address = 0x100000000; !Base && Address < 0x10000000000; Address += 0x100000000)
        Base = VirtualAlloc((PVOID)Address, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Base)
    {
        skip("no free address at a multiple of 4 GB\n");
        return;
    }
    High = Base + 0x1000 / sizeof(WCHAR);
    wcscpy(High, Name);

    Status = RtlCreateAtomTable(0, &Table);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = RtlAddAtomToAtomTable(Table, High, &Atom);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Atom >= 0xC000, "name at %p: atom %x\n", High, Atom);

        Status = RtlLookupAtomInAtomTable(Table, (PWSTR)Name, &Found);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Found == Atom, "found %x, added %x\n", Found, Atom);

        Found = 0;
        Status = RtlLookupAtomInAtomTable(Table, High, &Found);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Found == Atom, "name at %p: found %x, added %x\n", High, Found, Atom);

        Buffer[0] = UNICODE_NULL;
        Status = RtlQueryAtomInAtomTable(Table, Atom, NULL, NULL, Buffer, &Length);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(!wcscmp(Buffer, Name), "name %S\n", Buffer);

        RtlDestroyAtomTable(Table);
    }
    VirtualFree(Base, 0, MEM_RELEASE);
#else
    skip("64-bit only\n");
#endif
}

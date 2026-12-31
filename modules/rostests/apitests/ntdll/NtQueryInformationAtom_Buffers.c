/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test NtQueryInformationAtom with buffers of different sizes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define ATOM_NAME L"NtQueryInformationAtom buffers"

static RTL_ATOM TestAtom;

/* The global table still works: from another thread, within a time limit */
static DWORD WINAPI UseTable(PVOID Context)
{
    RTL_ATOM Atom = 0;
    NTSTATUS Status = NtAddAtom((PWSTR)ATOM_NAME, sizeof(ATOM_NAME) - sizeof(WCHAR), &Atom);

    if (!NT_SUCCESS(Status) || Atom != TestAtom)
        return 1;
    return NtDeleteAtom(Atom) != STATUS_SUCCESS;
}

static void CheckTable(int Line)
{
    DWORD Code = 99, Wait;
    HANDLE Thread = CreateThread(NULL, 0, UseTable, NULL, 0, NULL);

    ok_(__FILE__, Line)(Thread != NULL, "error %lu\n", GetLastError());
    if (!Thread)
        return;
    Wait = WaitForSingleObject(Thread, 10000);
    GetExitCodeThread(Thread, &Code);
    ok_(__FILE__, Line)(Wait == WAIT_OBJECT_0 && Code == 0, "wait %lx, exit code %lu\n", Wait, Code);
    CloseHandle(Thread);
}

START_TEST(NtQueryInformationAtom_Buffers)
{
    const ULONG NameBytes = sizeof(ATOM_NAME) - sizeof(WCHAR), Header = FIELD_OFFSET(ATOM_BASIC_INFORMATION, Name);
    PATOM_BASIC_INFORMATION Basic;
    PATOM_TABLE_INFORMATION Table;
    ULONG Length, Count, i, Room, PageSize = 4096;
    PUCHAR Pages;
    DWORD OldProtect;
    BOOL Found = FALSE;
    NTSTATUS Status;

    Status = NtAddAtom((PWSTR)ATOM_NAME, NameBytes, &TestAtom);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Pages = VirtualAlloc(NULL, 17 * PageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Pages != NULL, "error %lu\n", GetLastError());
    if (!NT_SUCCESS(Status) || !Pages)
        return;
    ok(VirtualProtect(Pages + 16 * PageSize, PageSize, PAGE_NOACCESS, &OldProtect), "error %lu\n", GetLastError());

    /* The buffer ends right before a page without access */
    Length = 0;
    Basic = (PVOID)(Pages + 16 * PageSize - ALIGN_UP_BY(Header + NameBytes + sizeof(WCHAR), sizeof(ULONG)));
    Status = NtQueryInformationAtom(TestAtom, AtomBasicInformation, Basic,
                                    ALIGN_UP_BY(Header + NameBytes + sizeof(WCHAR), sizeof(ULONG)), &Length);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_int(Length, Header + NameBytes + sizeof(WCHAR));
    ok_int(Basic->NameLength, NameBytes);
    ok(!memcmp(Basic->Name, ATOM_NAME, sizeof(ATOM_NAME)), "wrong name\n");
    ok(Basic->UsageCount >= 1, "count %u\n", Basic->UsageCount);
    CheckTable(__LINE__);

    /* The buffer goes on into that page */
    Basic = (PVOID)(Pages + 16 * PageSize - 16);
    Status = NtQueryInformationAtom(TestAtom, AtomBasicInformation, Basic, 512, &Length);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    CheckTable(__LINE__);

    /* A name that does not fit is cut. Every byte up to the returned length is a part of the name or zero */
    for (Room = 4; Room < 12; Room++)
    {
        Basic = (PVOID)Pages;
        FillMemory(Basic, Header + NameBytes + sizeof(WCHAR), 0xCC);
        Status = NtQueryInformationAtom(TestAtom, AtomBasicInformation, Basic, Header + Room, &Length);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Length <= Header + Room, "room %lu: length %lu\n", Room, Length);
        for (i = Header; i < Length; i++)
        {
            ok(Pages[i] == 0 || Pages[i] == ((PUCHAR)ATOM_NAME)[i - Header], "room %lu: byte %lu is %x\n",
               Room, i - Header, Pages[i]);
        }
        ok_hex(Pages[Header + Room], 0xCC);
    }

    /* A list that fits */
    Table = (PVOID)Pages;
    Status = NtQueryInformationAtom(0, AtomTableInformation, Table, 16 * PageSize, &Length);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_int(Length, FIELD_OFFSET(ATOM_TABLE_INFORMATION, Atoms) + Table->NumberOfAtoms * sizeof(RTL_ATOM));
        for (i = 0; i < Table->NumberOfAtoms; i++)
            Found |= Table->Atoms[i] == TestAtom;
        ok(Found, "atom %x is not in the list\n", TestAtom);
        Count = Table->NumberOfAtoms;

        /* A list that does not fit: the number of atoms is returned, nothing is written behind the buffer */
        FillMemory(Table, 64, 0xCC);
        Status = NtQueryInformationAtom(0, AtomTableInformation, Table, FIELD_OFFSET(ATOM_TABLE_INFORMATION, Atoms) + 4, &Length);
        ok(!NT_SUCCESS(Status), "status %lx\n", Status);
        ok(Table->NumberOfAtoms >= Count / 2 && Table->NumberOfAtoms < 0x4000, "count %lu, was %lu\n", Table->NumberOfAtoms, Count);
        ok_hex(Table->Atoms[2], 0xCCCC);
        CheckTable(__LINE__);
    }

    Status = NtQueryInformationAtom(0, AtomTableInformation, Pages + 16 * PageSize - 16, 512, &Length);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    CheckTable(__LINE__);

    ok_ntstatus(NtDeleteAtom(TestAtom), STATUS_SUCCESS);
    VirtualFree(Pages, 0, MEM_RELEASE);
}

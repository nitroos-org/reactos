/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for class 77 of NtQuerySystemInformation, SystemModuleInformationEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The answer is a list of entries, each of RTL_PROCESS_MODULE_INFORMATION_EX with a USHORT distance to the next
 * one in front, and a zero distance behind the last one. Measured on Windows 10 22H2 x64 with a High token, for a
 * 64-bit caller and for a 32-bit caller under WoW64 (S is the size of one entry of the caller: 320 and 300 bytes):
 *  - the length returned is the number of modules times S plus 2, in every call, and the number of modules is the
 *    one of class 11;
 *  - a buffer of that length or longer gets the whole list and STATUS_SUCCESS; so does one of 2 MiB, also with no
 *    pointer for the length;
 *  - a smaller buffer gets STATUS_INFO_LENGTH_MISMATCH. A 64-bit caller gets as many whole entries as fit in front
 *    of the zero distance, and the zero distance, if the buffer holds the 2 bytes of it (none in 0 and 1 bytes,
 *    only the 2 bytes up to S + 1 bytes, one entry from S + 2 bytes, two from 2 * S + 2 bytes ..., all but the last
 *    one in a buffer one byte short). A 32-bit caller gets nothing written, whatever the size;
 *  - every NextOffset is S; the base information is that of class 11 (with a 32-bit caller no Section, no MappedBase
 *    and the low 32 bits of the load address); the time stamp and the default base are 0.
 * Not measured: a caller below Medium integrity (the row below is for ReactOS only), the checksum of a module whose
 * image has none, a native 32-bit Windows.
 */

#include "precomp.h"

#define SENTINEL 0x5a

static
BOOLEAN
IsWow64(VOID)
{
    BOOL Wow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    return Wow64;
}

/* What the caller gets of a buffer of Size bytes in a list of Count entries: the number of bytes written */
static
ULONG
ExpectedWritten(
    _In_ ULONG Size,
    _In_ ULONG Count)
{
    const ULONG Entry = sizeof(RTL_PROCESS_MODULE_INFORMATION_EX);
    ULONG Needed = Count * Entry + sizeof(USHORT);
    ULONG Fit;

    if (Size >= Needed)
        return Needed;
    if (IsWow64() || Size < sizeof(USHORT))
        return 0;
    Fit = (Size - sizeof(USHORT)) / Entry;
    return Fit * Entry + sizeof(USHORT);
}

static
VOID
Test_Sizes(VOID)
{
    const ULONG Entry = sizeof(RTL_PROCESS_MODULE_INFORMATION_EX);
    ULONG Needed = 0, Count, i, j, Size, Length, Written, Sizes[24];
    NTSTATUS Status;
    PUCHAR Buffer;

    Status = NtQuerySystemInformation(SystemModuleInformationEx, NULL, 0, &Needed);
    ok(Status == STATUS_INFO_LENGTH_MISMATCH, "no buffer: status 0x%lx\n", (ULONG)Status);
    ok(Needed > sizeof(USHORT) && (Needed - sizeof(USHORT)) % Entry == 0, "length %lu is not a number of entries and 2\n",
       Needed);
    if (Status != STATUS_INFO_LENGTH_MISMATCH || Needed <= sizeof(USHORT))
        return;
    Count = (Needed - sizeof(USHORT)) / Entry;

    i = 0;
    Sizes[i++] = 0;
    Sizes[i++] = 1;
    Sizes[i++] = 2;
    Sizes[i++] = 3;
    Sizes[i++] = Entry - 1;
    Sizes[i++] = Entry;
    Sizes[i++] = Entry + 1;
    Sizes[i++] = Entry + 2;
    Sizes[i++] = Entry + 3;
    Sizes[i++] = 2 * Entry + 1;
    Sizes[i++] = 2 * Entry + 2;
    Sizes[i++] = Needed / 2;
    Sizes[i++] = Needed - 2 * Entry;
    Sizes[i++] = Needed - Entry - 1;
    Sizes[i++] = Needed - Entry;
    Sizes[i++] = Needed - Entry + 1;
    Sizes[i++] = Needed - Entry + 2;
    Sizes[i++] = Needed - 2;
    Sizes[i++] = Needed - 1;
    Sizes[i++] = Needed;
    Sizes[i++] = Needed + 1;
    Sizes[i++] = Needed + 16;

    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Needed + 16);
    if (!Buffer)
    {
        skip("no memory\n");
        return;
    }

    for (j = 0; j < i; j++)
    {
        Size = Sizes[j];
        Written = ExpectedWritten(Size, Count);
        RtlFillMemory(Buffer, Needed + 16, SENTINEL);
        Length = 0xBAADAD;
        Status = NtQuerySystemInformation(SystemModuleInformationEx, Size ? Buffer : NULL, Size, &Length);
        ok(Status == (Size >= Needed ? STATUS_SUCCESS : STATUS_INFO_LENGTH_MISMATCH), "size %lu: status 0x%lx\n",
           Size, (ULONG)Status);
        ok(Length == Needed, "size %lu: length %lu, expected %lu\n", Size, Length, Needed);

        /* Nothing is written but what is expected, and the written part is a list */
        {
            ULONG k;
            for (k = Written; k < Needed + 16 && Buffer[k] == SENTINEL; k++)
                ;
            ok(k == Needed + 16, "size %lu: byte %lu written behind the expected %lu\n", Size, k, Written);
        }
        if (Written >= sizeof(USHORT))
        {
            ULONG k, Entries = (Written - sizeof(USHORT)) / Entry;

            for (k = 0; k < Entries; k++)
                ok(*(USHORT *)(Buffer + k * Entry) == Entry, "size %lu: entry %lu has distance %u\n", Size, k,
                   *(USHORT *)(Buffer + k * Entry));
            ok(*(USHORT *)(Buffer + Entries * Entry) == 0, "size %lu: the list does not end with a zero distance\n", Size);
        }
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}

/* The entries are those of class 11, and the three fields behind them are as measured */
static
VOID
Test_Entries(VOID)
{
    ULONG Needed = 0, Needed11 = 0, i;
    PUCHAR Buffer, Buffer11;
    NTSTATUS Status;
    PRTL_PROCESS_MODULES Modules;

    NtQuerySystemInformation(SystemModuleInformationEx, NULL, 0, &Needed);
    NtQuerySystemInformation(SystemModuleInformation, NULL, 0, &Needed11);
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Needed + 16);
    Buffer11 = RtlAllocateHeap(RtlGetProcessHeap(), 0, Needed11 + 16);
    if (!Buffer || !Buffer11 || !Needed || !Needed11)
    {
        skip("no memory or no list\n");
        goto Done;
    }
    Status = NtQuerySystemInformation(SystemModuleInformationEx, Buffer, Needed, &Needed);
    ok(Status == STATUS_SUCCESS, "status 0x%lx\n", (ULONG)Status);
    Status = NtQuerySystemInformation(SystemModuleInformation, Buffer11, Needed11, &Needed11);
    ok(Status == STATUS_SUCCESS, "class 11: status 0x%lx\n", (ULONG)Status);
    if (Status != STATUS_SUCCESS)
        goto Done;

    Modules = (PRTL_PROCESS_MODULES)Buffer11;
    ok((Needed - sizeof(USHORT)) / sizeof(RTL_PROCESS_MODULE_INFORMATION_EX) == Modules->NumberOfModules,
       "the lists have %lu and %lu modules\n",
       (ULONG)((Needed - sizeof(USHORT)) / sizeof(RTL_PROCESS_MODULE_INFORMATION_EX)), Modules->NumberOfModules);

    for (i = 0; i < Modules->NumberOfModules && i < (Needed - sizeof(USHORT)) / sizeof(RTL_PROCESS_MODULE_INFORMATION_EX); i++)
    {
        PRTL_PROCESS_MODULE_INFORMATION_EX Ex = (PRTL_PROCESS_MODULE_INFORMATION_EX)Buffer + i;
        PRTL_PROCESS_MODULE_INFORMATION Mi = &Modules->Modules[i];

        ok(Ex->BaseInfo.ImageSize == Mi->ImageSize, "entry %lu: size 0x%lx, class 11 has 0x%lx\n", i,
           Ex->BaseInfo.ImageSize, Mi->ImageSize);
        ok(Ex->BaseInfo.Flags == Mi->Flags, "entry %lu: flags\n", i);
        ok(Ex->BaseInfo.LoadCount == Mi->LoadCount, "entry %lu: load count\n", i);
        ok(Ex->BaseInfo.LoadOrderIndex == Mi->LoadOrderIndex, "entry %lu: load order index\n", i);
        ok(Ex->BaseInfo.OffsetToFileName == Mi->OffsetToFileName, "entry %lu: name offset\n", i);
        ok(!strcmp((const char *)Ex->BaseInfo.FullPathName, (const char *)Mi->FullPathName), "entry %lu: path\n", i);
        ok(Ex->BaseInfo.ImageBase == Mi->ImageBase, "entry %lu: base %p, class 11 has %p\n", i, Ex->BaseInfo.ImageBase,
           Mi->ImageBase);
        ok(Ex->TimeDateStamp == 0, "entry %lu: time stamp 0x%lx\n", i, Ex->TimeDateStamp);
        ok(Ex->DefaultBase == NULL, "entry %lu: default base %p\n", i, Ex->DefaultBase);
    }
Done:
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    if (Buffer11)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer11);
}

static
VOID
Test_NoLengthPointer(VOID)
{
    ULONG Needed = 0;
    PUCHAR Buffer;
    NTSTATUS Status;

    NtQuerySystemInformation(SystemModuleInformationEx, NULL, 0, &Needed);
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, 0x200000);
    if (!Buffer)
    {
        skip("no memory\n");
        return;
    }
    RtlFillMemory(Buffer, 0x200000, SENTINEL);
    Status = NtQuerySystemInformation(SystemModuleInformationEx, Buffer, 0x200000, NULL);
    ok(Status == STATUS_SUCCESS, "2 MiB, no length: status 0x%lx\n", (ULONG)Status);
    ok(Needed && Needed < 0x200000 && Buffer[Needed] == SENTINEL && Buffer[Needed - 1] != SENTINEL, "2 MiB: the list is not %lu bytes\n", Needed);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}

START_TEST(NtQuerySystemModuleListEx)
{
    Test_Sizes();
    Test_Entries();
    Test_NoLengthPointer();
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A write watch region whose bits cannot be had counts every page of that part as written only until reset
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The bits of a write watch region are kept in pages of nonpaged pool, one page for 128 MB, allocated when the first
 * page of those 128 MB is written. When such a page cannot be had, the pages of that part count as written (never
 * fewer pages than were written), but a reset of the part has to forget them again, a write after the reset has to
 * try again, and a reset of a few pages of the part has to work as soon as a page can be had.
 *
 * The failure is made on demand by a one-shot value of a debug build of the kernel, under
 * HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management:
 *   WriteWatchInjectChunkFailAt = N | (L << 16)   the pages of bits taken after the next MEM_WRITE_WATCH allocation,
 *                                                 number N and the L - 1 after it, cannot be had
 * The kernel sets the value back to 0 when it takes it; a kernel that does not know it leaves it, and the test skips.
 */

#include "precomp.h"

#define PG          4096
#define CHUNK       (128 * 1024 * 1024)
#define CHUNK_PAGES (CHUNK / PG)
#define REGION      (2 * CHUNK)

static const WCHAR KeyPath[] = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
static const WCHAR ValueName[] = L"WriteWatchInjectChunkFailAt";

static BOOL
SetFailAt(DWORD Value)
{
    HKEY Key;
    LONG Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_SET_VALUE, &Key);

    if (Error != ERROR_SUCCESS)
        return FALSE;
    Error = RegSetValueExW(Key, ValueName, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
    RegCloseKey(Key);
    return Error == ERROR_SUCCESS;
}

static DWORD
GetFailAt(void)
{
    HKEY Key;
    DWORD Value = 0, Size = sizeof(Value), Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExW(Key, ValueName, NULL, &Type, (BYTE *)&Value, &Size) != ERROR_SUCCESS || Type != REG_DWORD)
        Value = 0;
    RegCloseKey(Key);
    return Value;
}

static BOOL
Reported(PVOID *Pages, ULONG_PTR Count, PVOID Page)
{
    ULONG_PTR i;

    for (i = 0; i < Count; i++)
        if (Pages[i] == Page) return TRUE;
    return FALSE;
}

static ULONG_PTR
Written(PUCHAR Base, SIZE_T Size, PVOID *Pages, ULONG_PTR Capacity)
{
    ULONG_PTR Count = Capacity;
    ULONG Granularity = 0;

    if (GetWriteWatch(0, Base, Size, Pages, &Count, &Granularity) != 0)
        return (ULONG_PTR)-1;
    return Count;
}

/* A region of two parts with one page committed in each; the Nth page of bits after this call cannot be had.
   NULL: the kernel does not know the value (or the region cannot be made) */
static PUCHAR
MakeRegion(DWORD FailAt)
{
    PUCHAR Base;

    if (!SetFailAt(FailAt))
    {
        skip("the kernel debug value cannot be set: %lu\n", GetLastError());
        return NULL;
    }
    Base = VirtualAlloc(NULL, REGION, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (!Base)
    {
        skip("MEM_WRITE_WATCH is not supported: %lu\n", GetLastError());
        return NULL;
    }
    if (GetFailAt() != 0)
    {
        SetFailAt(0);
        skip("this kernel does not fail a page of bits on demand\n");
        VirtualFree(Base, 0, MEM_RELEASE);
        return NULL;
    }
    ok(VirtualAlloc(Base, PG, MEM_COMMIT, PAGE_READWRITE) == Base, "commit of the first page failed: %lu\n", GetLastError());
    ok(VirtualAlloc(Base + CHUNK, PG, MEM_COMMIT, PAGE_READWRITE) == Base + CHUNK, "commit of the second page failed: %lu\n", GetLastError());
    return Base;
}

/* The page of bits of the second part cannot be had, nor can the pages of bits that a reset of the whole part would
   take for its pages one by one (one attempt for each of the 32768 pages) */
static void
TestResetForgetsPart(PVOID *Pages, ULONG_PTR Capacity)
{
    PUCHAR Base = MakeRegion(2 | ((1 + CHUNK_PAGES) << 16));
    ULONG_PTR AfterWrites, AfterReset, AfterFirstWrite, AfterSecondWrite;
    DWORD ResetError;

    if (!Base)
        return;

    Base[0] = 1;
    Base[CHUNK] = 1;
    AfterWrites = Written(Base, REGION, Pages, Capacity);
    ok(AfterWrites != (ULONG_PTR)-1, "GetWriteWatch failed: %lu\n", GetLastError());
    ok(AfterWrites != (ULONG_PTR)-1 && Reported(Pages, AfterWrites, Base),
       "the page written in the part with bits was not reported\n");
    ok(AfterWrites != (ULONG_PTR)-1 && Reported(Pages, AfterWrites, Base + CHUNK),
       "the page written in the part without bits was not reported\n");

    /* A reset of the whole region forgets every page, those that could not be counted as well */
    ResetError = ResetWriteWatch(Base, REGION);
    ok(ResetError == 0, "ResetWriteWatch failed: %lu\n", ResetError);
    AfterReset = Written(Base, REGION, Pages, Capacity);
    ok(AfterReset == 0, "after a reset of the whole region %Id pages are reported, expected 0\n", (SSIZE_T)AfterReset);

    /* The part that has its bits reports exactly what was written */
    Base[0] = 2;
    AfterFirstWrite = Written(Base, REGION, Pages, Capacity);
    ok(AfterFirstWrite == 1 && Pages[0] == Base, "after one write %Id pages are reported, expected 1\n", (SSIZE_T)AfterFirstWrite);

    /* A write to the second part tries again, and now the page of bits can be had */
    Base[CHUNK] = 2;
    AfterSecondWrite = Written(Base, REGION, Pages, Capacity);
    ok(AfterSecondWrite == 2, "after a write to each part %Id pages are reported, expected 2\n", (SSIZE_T)AfterSecondWrite);
    ok(AfterSecondWrite == 2 && Reported(Pages, 2, Base) && Reported(Pages, 2, Base + CHUNK),
       "the pages reported are not the two that were written\n");

    VirtualFree(Base, 0, MEM_RELEASE);
}

/* The page of bits of the second part cannot be had, and a reset of its first page only needs one */
static void
TestResetOfAFewPages(PVOID *Pages, ULONG_PTR Capacity)
{
    PUCHAR Base = MakeRegion(1);
    ULONG_PTR Count;
    DWORD ResetError;

    if (!Base)
        return;

    Base[CHUNK] = 1;
    Count = Written(Base, REGION, Pages, Capacity);
    ok(Count != (ULONG_PTR)-1 && Reported(Pages, Count, Base + CHUNK), "the page written was not reported\n");

    ResetError = ResetWriteWatch(Base + CHUNK, PG);
    ok(ResetError == 0, "ResetWriteWatch failed: %lu\n", ResetError);
    Count = Written(Base + CHUNK, CHUNK, Pages, Capacity);
    ok(Count == CHUNK_PAGES - 1, "after a reset of the first page of the part %Id pages are reported, expected %d\n",
       (SSIZE_T)Count, CHUNK_PAGES - 1);
    ok(Count != (ULONG_PTR)-1 && !Reported(Pages, Count, Base + CHUNK), "the page that was reset is still reported\n");

    VirtualFree(Base, 0, MEM_RELEASE);
}

START_TEST(WriteWatchChunks)
{
    ULONG_PTR Capacity = 2 * CHUNK_PAGES;
    PVOID *Pages = VirtualAlloc(NULL, Capacity * sizeof(PVOID), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

    ok(Pages != NULL, "VirtualAlloc of the result array failed: %lu\n", GetLastError());
    if (!Pages)
        return;
    ZeroMemory(Pages, Capacity * sizeof(PVOID));

    TestResetForgetsPart(Pages, Capacity);
    TestResetOfAFewPages(Pages, Capacity);

    VirtualFree(Pages, 0, MEM_RELEASE);
}

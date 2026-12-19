/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Written pages of a writable shared section of a DLL while memory is short: the page-out takes them
 *              (to the paging file) and they read back with what was written
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * PRIVATE pressure row: run alone it does not make the page-out take the pages on a 1 GB guest; with other processes
 * holding memory (two memhog processes, 700 and 350 MB, in the gate) it does. Each round says which pages were taken,
 * by the page fault of their first read, and a control read of a page nothing touched must fault.
 */

#include "precomp.h"

#include <winuser.h>

#define SHRPAGE_DLL_ID  110
#define SHRPAGE_PAGES   17      /* of the shared section; the last one is never touched (the control) */
#define WRITTEN_PAGES   16
#define PRESSURE_SECONDS 12
#define ROUNDS          2

static volatile LONG g_Stop;

static BOOL ExtractDll(PCWSTR Path)
{
    HRSRC hRsrc = FindResourceW(NULL, MAKEINTRESOURCEW(SHRPAGE_DLL_ID), (PCWSTR)RT_RCDATA);
    HGLOBAL hGlobal = hRsrc ? LoadResource(NULL, hRsrc) : NULL;
    PVOID Data = hGlobal ? LockResource(hGlobal) : NULL;
    DWORD Size = hRsrc ? SizeofResource(NULL, hRsrc) : 0, Written = 0;
    HANDLE hFile;
    BOOL Ret;

    if (!Data)
        return FALSE;
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Ret = WriteFile(hFile, Data, Size, &Written, NULL) && Written == Size;
    CloseHandle(hFile);
    return Ret;
}

/* Commits and keeps touching about the physical memory and some more, so that the balancer pages out user pages */
static DWORD WINAPI PressureThread(PVOID Param)
{
    MEMORYSTATUSEX Ms;
    PUCHAR Chunks[128];
    ULONG Count = 0, i;
    SIZE_T Offset, ChunkSize = 32 * 1024 * 1024;
    ULONGLONG Wanted;

    UNREFERENCED_PARAMETER(Param);
    Ms.dwLength = sizeof(Ms);
    GlobalMemoryStatusEx(&Ms);
    Wanted = min(Ms.ullTotalPhys + (128ULL << 20), Ms.ullAvailPageFile / 2);
    while (Count < _countof(Chunks) && (ULONGLONG)Count * ChunkSize < Wanted && !g_Stop)
    {
        Chunks[Count] = VirtualAlloc(NULL, ChunkSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!Chunks[Count])
            break;
        Count++;
    }
    trace("pressure: %lu MB of %I64u MB physical\n", (ULONG)(Count * (ChunkSize >> 20)), Ms.ullTotalPhys >> 20);
    while (!g_Stop)
    {
        for (i = 0; i < Count && !g_Stop; i++)
        {
            for (Offset = 0; Offset < ChunkSize && !g_Stop; Offset += PAGE_SIZE)
                Chunks[i][Offset]++;
        }
    }
    for (i = 0; i < Count; i++)
        VirtualFree(Chunks[i], 0, MEM_RELEASE);
    return 0;
}

/* The page fault count of this process (VM_COUNTERS.PageFaultCount) */
static ULONG FaultCount(void)
{
    VM_COUNTERS Counters;

    if (!NT_SUCCESS(NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Counters, sizeof(Counters), NULL)))
        return 0;
    return Counters.PageFaultCount;
}

/* Read one byte and say whether the read faulted; only this thread runs when it is called */
static BOOLEAN ReadFaults(PUCHAR Page, PUCHAR Value)
{
    ULONG Before = FaultCount();

    *Value = *(volatile UCHAR *)(Page + 256);
    return FaultCount() != Before;
}

static UCHAR PageValue(ULONG Round, ULONG Page)
{
    return (UCHAR)(0x31 + Round * 0x40 + Page);
}

START_TEST(SharedDllPageOut)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HMODULE hMod;
    PIMAGE_NT_HEADERS NtHeaders;
    PIMAGE_SECTION_HEADER Section;
    PUCHAR *Pointer, Data = NULL;
    HANDLE Thread;
    ULONG Round, Page, i, Out, OutTotal = 0, Bad;
    UCHAR Value;
    BOOLEAN Found = FALSE;

    GetTempPathW(_countof(Dir), Dir);
    GetTempFileNameW(Dir, L"shp", 0, Path);
    ok(ExtractDll(Path), "shrpage_dll.dll could not be written to %ls\n", Path);
    hMod = LoadLibraryW(Path);
    ok(hMod != NULL, "LoadLibrary failed with %lu\n", GetLastError());
    if (!hMod)
    {
        DeleteFileW(Path);
        return;
    }

    /* The section is writable and shared */
    NtHeaders = RtlImageNtHeader(hMod);
    Section = IMAGE_FIRST_SECTION(NtHeaders);
    for (i = 0; i < NtHeaders->FileHeader.NumberOfSections; i++, Section++)
    {
        if (strncmp((const char *)Section->Name, ".kshr", IMAGE_SIZEOF_SHORT_NAME) == 0)
        {
            Found = TRUE;
            ok((Section->Characteristics & (IMAGE_SCN_MEM_SHARED | IMAGE_SCN_MEM_WRITE)) == (IMAGE_SCN_MEM_SHARED | IMAGE_SCN_MEM_WRITE),
               "section characteristics 0x%lx\n", Section->Characteristics);
            Data = (PUCHAR)hMod + Section->VirtualAddress;
        }
    }
    ok(Found, "no .kshr section\n");
    Pointer = (PUCHAR *)GetProcAddress(hMod, "ShrPagePointer");
    ok(Pointer != NULL && Data != NULL && *Pointer == Data, "ShrPagePointer %p, section at %p\n", Pointer ? *Pointer : NULL, Data);
    if (!Found || !Data)
        goto Done;

    for (Round = 0; Round < ROUNDS; Round++)
    {
        /* Write every byte of the pages (the last page stays untouched) */
        for (Page = 0; Page < WRITTEN_PAGES; Page++)
            memset(Data + Page * PAGE_SIZE, PageValue(Round, Page), PAGE_SIZE);

        g_Stop = 0;
        Thread = CreateThread(NULL, 0, PressureThread, NULL, 0, NULL);
        ok(Thread != NULL, "round %lu: CreateThread failed %lu\n", Round, GetLastError());
        Sleep(PRESSURE_SECONDS * 1000);
        g_Stop = 1;
        if (Thread)
        {
            ok(WaitForSingleObject(Thread, 60000) == WAIT_OBJECT_0, "round %lu: pressure thread did not finish\n", Round);
            CloseHandle(Thread);
        }

        /* Control of the method (first round): the first read of the page nothing touched faults */
        if (Round == 0)
        {
            ok(ReadFaults(Data + WRITTEN_PAGES * PAGE_SIZE, &Value), "the first read of the untouched page did not fault\n");
        }

        /* Which pages the page-out took: their first read faults */
        Out = 0;
        for (Page = 0; Page < WRITTEN_PAGES; Page++)
        {
            if (ReadFaults(Data + Page * PAGE_SIZE, &Value))
                Out++;
        }
        trace("round %lu: %lu of %u written pages paged out\n", Round, Out, WRITTEN_PAGES);
        OutTotal += Out;

        /* Every byte reads back */
        for (Page = 0; Page < WRITTEN_PAGES; Page++)
        {
            for (i = 0, Bad = 0; i < PAGE_SIZE; i++)
                Bad += (Data[Page * PAGE_SIZE + i] != PageValue(Round, Page));
            ok(Bad == 0, "round %lu: page %lu lost its write (%lu bytes differ, first 0x%x, expected 0x%x)\n",
               Round, Page, Bad, Data[Page * PAGE_SIZE], PageValue(Round, Page));
        }
    }

    /* A soft check: the read-back was shown only for pages the page-out took */
    if (OutTotal == 0)
        skip("the page-out took no written page in any round: the read-back was not shown\n");

Done:
    FreeLibrary(hMod);
    DeleteFileW(Path);
}

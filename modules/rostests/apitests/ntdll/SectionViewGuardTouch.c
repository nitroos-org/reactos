/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A guard page of a section view, in memory or not: the first touch raises
 *              STATUS_GUARD_PAGE_VIOLATION and removes the guard, the second touch succeeds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <pseh/pseh2.h>

#define VIEW_PAGES  4
#define GUARD_PAGE  1

typedef struct _TOUCH_RESULT
{
    NTSTATUS Status;
    ULONG NumberParameters;
    ULONG_PTR Information[2];
} TOUCH_RESULT;

static LONG Capture(PEXCEPTION_POINTERS Pointers, TOUCH_RESULT *Result)
{
    PEXCEPTION_RECORD Record = Pointers->ExceptionRecord;

    Result->Status = Record->ExceptionCode;
    Result->NumberParameters = Record->NumberParameters;
    if (Record->NumberParameters >= 2)
    {
        Result->Information[0] = Record->ExceptionInformation[0];
        Result->Information[1] = Record->ExceptionInformation[1];
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static void Touch(PUCHAR Address, BOOLEAN Write, UCHAR Value, PUCHAR Read, TOUCH_RESULT *Result)
{
    RtlZeroMemory(Result, sizeof(*Result));
    _SEH2_TRY
    {
        if (Write)
            *(volatile UCHAR *)Address = Value;
        else
            *Read = *(volatile UCHAR *)Address;
    }
    _SEH2_EXCEPT(Capture(_SEH2_GetExceptionInformation(), Result))
    {
    }
    _SEH2_END;
}

static void RunCase(BOOLEAN FileBacked, BOOLEAN Resident, BOOLEAN Write)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    char What[64];
    HANDLE File = INVALID_HANDLE_VALUE, Mapping;
    PUCHAR View, Page;
    MEMORY_BASIC_INFORMATION Mbi;
    TOUCH_RESULT Result;
    DWORD Old;
    UCHAR Value = 0, Content;
    ULONG i;

    sprintf(What, "%s view, %s, %s", FileBacked ? "file" : "page-file", Resident ? "resident" : "untouched",
            Write ? "write" : "read");

    if (FileBacked)
    {
        GetTempPathW(_countof(Dir), Dir);
        GetTempFileNameW(Dir, L"svg", 0, Path);
        File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        ok(File != INVALID_HANDLE_VALUE, "%s: CreateFile failed %lu\n", What, GetLastError());
        if (File == INVALID_HANDLE_VALUE)
            return;
    }

    Mapping = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, VIEW_PAGES * PAGE_SIZE, NULL);
    ok(Mapping != NULL, "%s: CreateFileMapping failed %lu\n", What, GetLastError());
    if (!Mapping)
        goto CloseFile;
    View = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
    ok(View != NULL, "%s: MapViewOfFile failed %lu\n", What, GetLastError());
    if (!View)
        goto CloseMapping;
    Page = View + GUARD_PAGE * PAGE_SIZE;

    /* Resident: the page is written, then read back, before the guard is set. Untouched: the page was never
       touched and holds zeros. */
    Content = 0;
    if (Resident)
    {
        Content = 0x5a;
        for (i = 0; i < PAGE_SIZE; i++)
            Page[i] = Content;
        ok(Page[PAGE_SIZE - 1] == Content, "%s: page holds 0x%x\n", What, Page[PAGE_SIZE - 1]);
    }

    ok(VirtualProtect(Page, PAGE_SIZE, PAGE_READWRITE | PAGE_GUARD, &Old), "%s: VirtualProtect failed %lu\n",
       What, GetLastError());
    ok(Old == PAGE_READWRITE, "%s: old protection 0x%lx\n", What, Old);
    ok(VirtualQuery(Page, &Mbi, sizeof(Mbi)) == sizeof(Mbi), "%s: VirtualQuery failed %lu\n", What, GetLastError());
    ok(Mbi.Protect == (PAGE_READWRITE | PAGE_GUARD), "%s: protection 0x%lx after the guard\n", What, Mbi.Protect);

    /* First touch, at the start of the page: the guard page status with the access type and the address, and the
       guard is gone */
    Touch(Page, Write, 0x77, &Value, &Result);
    ok(Result.Status == STATUS_GUARD_PAGE_VIOLATION, "%s: first touch raised 0x%lx\n", What, Result.Status);
    if (Result.Status == STATUS_GUARD_PAGE_VIOLATION)
    {
        ok(Result.NumberParameters >= 2, "%s: %lu exception parameters\n", What, Result.NumberParameters);
        ok(Result.Information[0] == (Write ? 1 : 0), "%s: access type %Iu\n", What, Result.Information[0]);
        ok(Result.Information[1] == (ULONG_PTR)Page, "%s: address %p, expected %p\n", What,
           (PVOID)Result.Information[1], Page);
    }
    ok(VirtualQuery(Page, &Mbi, sizeof(Mbi)) == sizeof(Mbi), "%s: VirtualQuery failed %lu\n", What, GetLastError());
    ok(Mbi.Protect == PAGE_READWRITE, "%s: protection 0x%lx after the first touch\n", What, Mbi.Protect);

    /* Then a read and a write: both succeed; the content is the page's */
    Value = 0xee;
    Touch(Page, FALSE, 0, &Value, &Result);
    ok(Result.Status == STATUS_SUCCESS, "%s: read after the first touch raised 0x%lx\n", What, Result.Status);
    if (Result.Status == STATUS_SUCCESS)
        ok(Value == Content, "%s: read 0x%x, expected 0x%x\n", What, Value, Content);
    Touch(Page, TRUE, 0x77, &Value, &Result);
    ok(Result.Status == STATUS_SUCCESS, "%s: write after the first touch raised 0x%lx\n", What, Result.Status);
    /* The page is read directly only when the write above went through (else the read would fault here) */
    if (Result.Status == STATUS_SUCCESS)
    {
        ok(Page[0] == 0x77, "%s: page holds 0x%x after the write\n", What, Page[0]);
        ok(Page[1] == Content && Page[PAGE_SIZE - 1] == Content, "%s: page content lost\n", What);
    }

    /* Whatever happened above, leave the page plain before the unmap */
    VirtualProtect(Page, PAGE_SIZE, PAGE_READWRITE, &Old);
    ok(UnmapViewOfFile(View), "%s: UnmapViewOfFile failed %lu\n", What, GetLastError());
CloseMapping:
    CloseHandle(Mapping);
CloseFile:
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
}

START_TEST(SectionViewGuardTouch)
{
    ULONG FileBacked, Resident, Write;

    for (FileBacked = 0; FileBacked < 2; FileBacked++)
        for (Resident = 0; Resident < 2; Resident++)
            for (Write = 0; Write < 2; Write++)
                RunCase((BOOLEAN)FileBacked, (BOOLEAN)Resident, (BOOLEAN)Write);
}

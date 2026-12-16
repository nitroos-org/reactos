/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A page of an image view made no access or guard and then writable, or given a writable protection
 *              with a modifier bit, is still copied on write: another view of the same image keeps the original bytes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static void CheckOne(HANDLE Section, ULONG Between, const char *What)
{
    PVOID A = NULL, B = NULL;
    SIZE_T SizeA = 0, SizeB = 0;
    NTSTATUS Status;
    ULONG Old;
    UCHAR Orig, Seen;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &A, 0, 0, NULL, &SizeA, ViewUnmap, 0, PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "%s: first view 0x%lx\n", What, Status);
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &B, 0, 0, NULL, &SizeB, ViewUnmap, 0, PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "%s: second view 0x%lx\n", What, Status);
    if (A && B && A != B)
    {
        /* Both views map the same shared page of the headers */
        Orig = ((volatile UCHAR *)A)[0x41];
        Seen = ((volatile UCHAR *)B)[0x41];
        ok(Orig == Seen, "%s: views differ before the change\n", What);

        ok(VirtualProtect(A, PAGE_SIZE, Between, &Old), "%s: VirtualProtect(0x%lx) failed %lu\n", What, Between, GetLastError());
        ok(VirtualProtect(A, PAGE_SIZE, PAGE_READWRITE, &Old), "%s: VirtualProtect(RW) failed %lu\n", What, GetLastError());
        ((volatile UCHAR *)A)[0x41] = (UCHAR)~Orig;

        ok(((volatile UCHAR *)A)[0x41] == (UCHAR)~Orig, "%s: the write did not stay in the first view\n", What);
        ok(((volatile UCHAR *)B)[0x41] == Orig, "%s: the write reached the second view\n", What);
    }
    if (A) NtUnmapViewOfSection(NtCurrentProcess(), A);
    if (B) NtUnmapViewOfSection(NtCurrentProcess(), B);
}

/*
 * A writable protection with a modifier bit: VirtualProtect refuses PAGE_NOCACHE on an image view (Windows 10,
 * measured: ERROR_INVALID_PARAMETER, the protection unchanged). Where it is taken, a write through the first view must
 * still stay in it: the second view and a view mapped afterwards keep the original byte. The Windows status of
 * the write case is VERIFY ON ORACLE (Windows refuses the call).
 */
static void CheckModifier(HANDLE Section, ULONG Protect, const char *What)
{
    PVOID A = NULL, B = NULL, C = NULL;
    SIZE_T SizeA = 0, SizeB = 0, SizeC = 0;
    MEMORY_BASIC_INFORMATION Before, After;
    NTSTATUS Status;
    ULONG Old;
    BOOL Ret;
    UCHAR Orig;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &A, 0, 0, NULL, &SizeA, ViewUnmap, 0, PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "%s: first view 0x%lx\n", What, Status);
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &B, 0, 0, NULL, &SizeB, ViewUnmap, 0, PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "%s: second view 0x%lx\n", What, Status);
    if (A && B && A != B)
    {
        Orig = ((volatile UCHAR *)A)[0x41];
        ok(((volatile UCHAR *)B)[0x41] == Orig, "%s: views differ before the change\n", What);
        ok(VirtualQuery(A, &Before, sizeof(Before)) == sizeof(Before), "%s: VirtualQuery failed %lu\n", What,
           GetLastError());

        SetLastError(0xdeadbeef);
        Ret = VirtualProtect(A, PAGE_SIZE, Protect, &Old);
        ok(!Ret, "%s: VirtualProtect(0x%lx) succeeded\n", What, Protect);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s: error %lu\n", What, GetLastError());
        ok(VirtualQuery(A, &After, sizeof(After)) == sizeof(After), "%s: VirtualQuery failed %lu\n", What,
           GetLastError());
        ok(After.Protect == Before.Protect, "%s: protection 0x%lx, was 0x%lx\n", What, After.Protect, Before.Protect);

        if (Ret)
        {
            ((volatile UCHAR *)A)[0x41] = (UCHAR)~Orig;
            ok(((volatile UCHAR *)A)[0x41] == (UCHAR)~Orig, "%s: the write did not stay in the first view\n", What);
        }
        ok(((volatile UCHAR *)B)[0x41] == Orig, "%s: the write reached the second view\n", What);

        Status = NtMapViewOfSection(Section, NtCurrentProcess(), &C, 0, 0, NULL, &SizeC, ViewUnmap, 0,
                                    PAGE_READWRITE);
        ok(NT_SUCCESS(Status), "%s: third view 0x%lx\n", What, Status);
        if (C)
            ok(((volatile UCHAR *)C)[0x41] == Orig, "%s: the write reached a view mapped afterwards\n", What);
    }
    if (A) NtUnmapViewOfSection(NtCurrentProcess(), A);
    if (B) NtUnmapViewOfSection(NtCurrentProcess(), B);
    if (C) NtUnmapViewOfSection(NtCurrentProcess(), C);
}

START_TEST(SectionImageProtectCopy)
{
    WCHAR Source[MAX_PATH], Temp[MAX_PATH], Name[MAX_PATH];
    HANDLE File, Section;
    NTSTATUS Status;

    /* A private copy of a system DLL, so that nothing else maps the same image */
    GetSystemDirectoryW(Source, _countof(Source));
    wcscat(Source, L"\\version.dll");
    GetTempPathW(_countof(Temp), Temp);
    GetTempFileNameW(Temp, L"sic", 0, Name);
    ok(CopyFileW(Source, Name, FALSE), "CopyFile failed %lu\n", GetLastError());

    File = CreateFileW(Name, GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
    {
        DeleteFileW(Name);
        return;
    }
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, NULL, PAGE_EXECUTE_READ, SEC_IMAGE, File);
    ok(NT_SUCCESS(Status), "NtCreateSection 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        CheckOne(Section, PAGE_NOACCESS, "no access");
        CheckOne(Section, PAGE_READONLY | PAGE_GUARD, "guard");
        CheckOne(Section, PAGE_READWRITE | PAGE_GUARD, "read-write guard");
        CheckModifier(Section, PAGE_READWRITE | PAGE_NOCACHE, "read-write no cache");
        CheckModifier(Section, PAGE_EXECUTE_READWRITE | PAGE_NOCACHE, "execute read-write no cache");
        NtClose(Section);
    }
    CloseHandle(File);
    DeleteFileW(Name);
}

/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Pages written in a shared writable section of an image stay while a section or a view of it remains
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test writes a small image file with one shared writable section (IMAGE_SCN_MEM_SHARED) of SHR_PAGES pages: its
 * file content is 1 in the first dword of the first page and 0 elsewhere. A value written through one view must be
 * seen through every other view of the same image, also after the view (or the process) that wrote it went away, as
 * long as a section object or a view of the image remains.
 */

#include "precomp.h"

#define SHR_PAGES   64
#define SHR_RVA     0x2000
#define SHR_RAW     0x600
#define FILE_ALIGN  0x200
#define CHILD_VAR   L"SECTION_SHARED_IMAGE_PAGES_CHILD"
#define CHURN_VAR   L"SECTION_SHARED_IMAGE_PAGES_CHURN"
#define CHURN_LOOPS 1000

static BOOLEAN WriteImage(PCWSTR Path)
{
    ULONG FileSize = SHR_RAW + SHR_PAGES * PAGE_SIZE;
    PUCHAR Image = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FileSize);
    PIMAGE_DOS_HEADER Dos = (PIMAGE_DOS_HEADER)Image;
    PIMAGE_NT_HEADERS Nt;
    PIMAGE_SECTION_HEADER Sections;
    HANDLE File;
    DWORD Written;
    BOOL Ok;

    if (!Image)
        return FALSE;

    Dos->e_magic = IMAGE_DOS_SIGNATURE;
    Dos->e_lfanew = 0x80;
    Nt = (PIMAGE_NT_HEADERS)(Image + Dos->e_lfanew);
    Nt->Signature = IMAGE_NT_SIGNATURE;
#ifdef _M_AMD64
    Nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
#else
    Nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
#endif
    Nt->FileHeader.NumberOfSections = 2;
    Nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER);
    Nt->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_DLL;
    Nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC;
    Nt->OptionalHeader.AddressOfEntryPoint = 0;
    Nt->OptionalHeader.BaseOfCode = 0x1000;
    Nt->OptionalHeader.ImageBase = 0x10000000;
    Nt->OptionalHeader.SectionAlignment = PAGE_SIZE;
    Nt->OptionalHeader.FileAlignment = FILE_ALIGN;
    Nt->OptionalHeader.MajorOperatingSystemVersion = 4;
    Nt->OptionalHeader.MajorSubsystemVersion = 4;
    Nt->OptionalHeader.SizeOfImage = SHR_RVA + SHR_PAGES * PAGE_SIZE;
    Nt->OptionalHeader.SizeOfHeaders = 0x400;
    Nt->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
    Nt->OptionalHeader.DllCharacteristics = IMAGE_DLLCHARACTERISTICS_NX_COMPAT;
    Nt->OptionalHeader.SizeOfStackReserve = 0x100000;
    Nt->OptionalHeader.SizeOfStackCommit = 0x1000;
    Nt->OptionalHeader.SizeOfHeapReserve = 0x100000;
    Nt->OptionalHeader.SizeOfHeapCommit = 0x1000;
    Nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;

    Sections = IMAGE_FIRST_SECTION(Nt);
    memcpy(Sections[0].Name, ".text", 5);
    Sections[0].Misc.VirtualSize = 0x10;
    Sections[0].VirtualAddress = 0x1000;
    Sections[0].SizeOfRawData = FILE_ALIGN;
    Sections[0].PointerToRawData = 0x400;
    Sections[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
    Image[0x400] = 0xC3; /* ret */

    memcpy(Sections[1].Name, ".shr", 4);
    Sections[1].Misc.VirtualSize = SHR_PAGES * PAGE_SIZE;
    Sections[1].VirtualAddress = SHR_RVA;
    Sections[1].SizeOfRawData = SHR_PAGES * PAGE_SIZE;
    Sections[1].PointerToRawData = SHR_RAW;
    Sections[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE |
                                  IMAGE_SCN_MEM_SHARED;
    *(PULONG)(Image + SHR_RAW) = 1;

    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    Ok = (File != INVALID_HANDLE_VALUE) && WriteFile(File, Image, FileSize, &Written, NULL) && (Written == FileSize);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    HeapFree(GetProcessHeap(), 0, Image);
    return Ok;
}

static HANDLE OpenImageSection(PCWSTR Path)
{
    HANDLE File, Section = NULL;
    NTSTATUS Status;

    File = CreateFileW(Path, GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "opening the image failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, NULL, PAGE_EXECUTE_READ, SEC_IMAGE, File);
    ok(NT_SUCCESS(Status), "NtCreateSection(SEC_IMAGE): 0x%lx\n", Status);
    CloseHandle(File);
    return NT_SUCCESS(Status) ? Section : NULL;
}

static PUCHAR MapImage(HANDLE Section)
{
    PVOID Base = NULL;
    SIZE_T Size = 0;
    NTSTATUS Status;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &Size, ViewShare, 0, PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "NtMapViewOfSection: 0x%lx\n", Status);
    return NT_SUCCESS(Status) ? Base : NULL;
}

static void UnmapImage(PUCHAR Base)
{
    NTSTATUS Status = NtUnmapViewOfSection(NtCurrentProcess(), Base);
    ok(Status == STATUS_SUCCESS, "NtUnmapViewOfSection: 0x%lx\n", Status);
}

static volatile ULONG *ShrPage(PUCHAR Base, ULONG i)
{
    return (volatile ULONG *)(Base + SHR_RVA + i * PAGE_SIZE);
}

static void WritePages(PUCHAR Base, ULONG Salt)
{
    ULONG i;
    for (i = 0; i < SHR_PAGES; i++)
        *ShrPage(Base, i) = Salt ^ i;
}

static void TouchPages(PUCHAR Base)
{
    ULONG i;
    for (i = 0; i < SHR_PAGES; i++)
        (void)*ShrPage(Base, i);
}

static void CheckPages(PUCHAR Base, ULONG Salt, const char *Case)
{
    ULONG i, Seen = 0, FileContent = 0;

    for (i = 0; i < SHR_PAGES; i++)
    {
        ULONG Value = *ShrPage(Base, i);
        if (Value == (Salt ^ i))
            Seen++;
        else if (Value == (i == 0 ? 1u : 0u))
            FileContent++;
    }
    ok(Seen == SHR_PAGES, "%s: %lu of %u written pages seen (%lu with the file's content)\n", Case, Seen, SHR_PAGES,
       FileContent);
}

static ULONG NewSalt(void)
{
    static ULONG Count;
    return ((GetTickCount() + ++Count) * 2654435761u) | 0x10000u;
}

/* In the child: map the image, write, and exit with the view mapped */
static void RunChild(PCWSTR Value)
{
    WCHAR Path[MAX_PATH];
    ULONG Salt;
    HANDLE Section;
    PUCHAR Base;

    if (swscanf(Value, L"%lu %259[^\n]", &Salt, Path) != 2)
        ExitProcess(2);
    Section = OpenImageSection(Path);
    Base = Section ? MapImage(Section) : NULL;
    if (!Base)
        ExitProcess(3);
    WritePages(Base, Salt);
    ExitProcess(0);
}

/* In the child: create and close sections of the image CHURN_LOOPS times, with a view each time if asked to */
static void RunChurn(PCWSTR Value)
{
    WCHAR Path[MAX_PATH];
    ULONG WithView, i;

    if (swscanf(Value, L"%lu %259[^\n]", &WithView, Path) != 2)
        ExitProcess(2);
    for (i = 0; i < CHURN_LOOPS; i++)
    {
        HANDLE Section = OpenImageSection(Path);
        if (!Section)
            ExitProcess(3);
        if (WithView)
        {
            PUCHAR Base = MapImage(Section);
            if (!Base)
                ExitProcess(4);
            (void)*ShrPage(Base, 0);
            UnmapImage(Base);
        }
        NtClose(Section);
    }
    ExitProcess(0);
}

/* Start this test in another process with the environment variable Var set to Value */
static HANDLE StartChild(PCWSTR Var, PCWSTR Value)
{
    WCHAR Self[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;

    GetModuleFileNameW(NULL, Self, _countof(Self));
    StringCbPrintfW(Command, sizeof(Command), L"\"%s\" SectionSharedImagePages", Self);
    SetEnvironmentVariableW(Var, Value);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        SetEnvironmentVariableW(Var, NULL);
        return NULL;
    }
    SetEnvironmentVariableW(Var, NULL);
    CloseHandle(ProcessInfo.hThread);
    return ProcessInfo.hProcess;
}

static void EndChild(HANDLE Process, const char *What)
{
    DWORD ExitCode = 1;

    ok(WaitForSingleObject(Process, 120000) == WAIT_OBJECT_0, "the %s process did not end\n", What);
    GetExitCodeProcess(Process, &ExitCode);
    ok(ExitCode == 0, "the %s process ended with %lu\n", What, ExitCode);
    CloseHandle(Process);
}

static void WriteInChild(PCWSTR ImagePath, ULONG Salt)
{
    WCHAR Value[MAX_PATH + 32];
    HANDLE Process;

    StringCbPrintfW(Value, sizeof(Value), L"%lu %s", Salt, ImagePath);
    Process = StartChild(CHILD_VAR, Value);
    if (Process)
        EndChild(Process, "writer");
}

/*
 * The last view of the image goes (no section object is left) while another process keeps creating and closing
 * sections of it, with or without a view: the unmap returns, and the other process is not held up
 */
static void UnmapWhileOtherProcessChurns(PCWSTR ImagePath, ULONG WithView)
{
    WCHAR Value[MAX_PATH + 32];
    HANDLE Section, Process;
    PUCHAR A;
    DWORD Start, Took;

    Section = OpenImageSection(ImagePath);
    if (!Section)
        return;
    A = MapImage(Section);
    NtClose(Section);
    if (!A)
        return;
    WritePages(A, NewSalt());

    StringCbPrintfW(Value, sizeof(Value), L"%lu %s", WithView, ImagePath);
    Process = StartChild(CHURN_VAR, Value);
    if (!Process)
    {
        UnmapImage(A);
        return;
    }
    Sleep(20);
    Start = GetTickCount();
    UnmapImage(A);
    Took = GetTickCount() - Start;
    ok(Took < 30000, "unmapping the last view took %lu ms while another process %s\n", Took,
       WithView ? "mapped views" : "created sections");
    EndChild(Process, WithView ? "mapping" : "section creating");
}

START_TEST(SectionSharedImagePages)
{
    WCHAR Path[MAX_PATH], Name[MAX_PATH], Value[MAX_PATH + 32];
    HANDLE Section;
    PUCHAR A, B;
    ULONG Salt;

    if (GetEnvironmentVariableW(CHILD_VAR, Value, _countof(Value)))
    {
        RunChild(Value);
        return;
    }
    if (GetEnvironmentVariableW(CHURN_VAR, Value, _countof(Value)))
    {
        RunChurn(Value);
        return;
    }

    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"shr", 0, Name);
    if (!WriteImage(Name))
    {
        skip("cannot write the test image\n");
        DeleteFileW(Name);
        return;
    }
    Section = OpenImageSection(Name);
    if (!Section)
    {
        DeleteFileW(Name);
        return;
    }

    /* Two views; the reader has touched every page: written through A, A unmapped, read through B */
    Salt = NewSalt();
    A = MapImage(Section);
    B = MapImage(Section);
    if (A && B)
    {
        TouchPages(B);
        WritePages(A, Salt);
        UnmapImage(A);
        CheckPages(B, Salt, "two views, reader touched");
        UnmapImage(B);
    }

    /* Two views; the reader has not touched the pages */
    Salt = NewSalt();
    A = MapImage(Section);
    B = MapImage(Section);
    if (A && B)
    {
        WritePages(A, Salt);
        UnmapImage(A);
        CheckPages(B, Salt, "two views, reader untouched");
        UnmapImage(B);
    }

    /* No view at all between the write and the read: the section object alone keeps the pages */
    Salt = NewSalt();
    A = MapImage(Section);
    if (A)
    {
        WritePages(A, Salt);
        UnmapImage(A);
        B = MapImage(Section);
        if (B)
        {
            CheckPages(B, Salt, "one view after another, section kept");
            UnmapImage(B);
        }
    }

    /* The writer is another process that exits without unmapping; this process holds an untouched view */
    Salt = NewSalt();
    B = MapImage(Section);
    if (B)
    {
        WriteInChild(Name, Salt);
        CheckPages(B, Salt, "writer process, reader untouched");
        UnmapImage(B);
    }

    /* The same, the reader has touched every page before */
    Salt = NewSalt();
    B = MapImage(Section);
    if (B)
    {
        TouchPages(B);
        WriteInChild(Name, Salt);
        CheckPages(B, Salt, "writer process, reader touched");
        UnmapImage(B);
    }

    /* The writer process exits; no view anywhere in between, only this section object */
    Salt = NewSalt();
    WriteInChild(Name, Salt);
    B = MapImage(Section);
    if (B)
    {
        CheckPages(B, Salt, "writer process, section only");
        UnmapImage(B);
    }

    NtClose(Section);

    /* No section and no view left: a new section starts from the file again */
    Section = OpenImageSection(Name);
    if (Section)
    {
        B = MapImage(Section);
        if (B)
        {
            /* What Windows shows here is not measured (VERIFY ON ORACLE): reported, not checked */
            trace("new section after the last one: page 0 0x%lx, page 1 0x%lx (file content: 0x1, 0x0)\n",
                  *ShrPage(B, 0), *ShrPage(B, 1));
            UnmapImage(B);
        }
        NtClose(Section);
    }

    /* The last view goes while another process creates and closes sections of the image, without and with views */
    UnmapWhileOtherProcessChurns(Name, 0);
    UnmapWhileOtherProcessChurns(Name, 1);

    /* No section and no view of the image is left: nothing holds the file any more */
    ok(DeleteFileW(Name), "deleting the image file failed: %lu\n", GetLastError());
}

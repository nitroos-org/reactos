/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A write-copy view of a file keeps what was written to it private, through working set trims and memory pressure
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The documented contract of FILE_MAP_COPY: a write makes a private copy of the page for the process. The copy keeps
 * the data written to it, and nothing written to it reaches the file or the other views of the file. Checked after
 * the working set was emptied and the memory was pushed hard enough that the pages may go through the paging file:
 * for a view of a section made from a writable handle, and for a PAGE_WRITECOPY section of a handle that can only
 * read the file.
 */

#include "precomp.h"

#define FILE_PAGES  64
#define FILE_BYTES  (FILE_PAGES * 0x1000)

#define SALT_FILE   0x11
#define SALT_FIRST  0x22
#define SALT_SECOND 0x33

/* How long each push touches its memory: four pushes, so the test stays well under half a minute */
#define PUSH_MS     5000

static
UCHAR
PatternByte(
    _In_ SIZE_T Offset,
    _In_ UCHAR Salt)
{
    return (UCHAR)((Offset >> 12) * 31 + (Offset & 0xFFF) * 7 + Salt);
}

static
VOID
FillPattern(
    _Out_writes_bytes_(Size) volatile UCHAR *Buffer,
    _In_ SIZE_T Size,
    _In_ UCHAR Salt)
{
    SIZE_T i;

    for (i = 0; i < Size; i++)
        Buffer[i] = PatternByte(i, Salt);
}

/* The number of pages that do not hold the pattern exactly */
static
ULONG
PagesNotMatching(
    _In_reads_bytes_(Size) const volatile UCHAR *Buffer,
    _In_ SIZE_T Size,
    _In_ UCHAR Salt)
{
    SIZE_T Page, i;
    ULONG Count = 0;

    for (Page = 0; Page < Size; Page += 0x1000)
    {
        for (i = Page; i < Page + 0x1000 && i < Size; i++)
        {
            if (Buffer[i] != PatternByte(i, Salt))
            {
                Count++;
                break;
            }
        }
    }
    return Count;
}

/*
 * Empty the working set, then commit a little more than the available physical memory (not more than 3/4 of what the
 * commit limit still allows) and keep touching it for PUSH_MS, so that the balancer pages out user pages; then give it
 * back. On a guest whose commit limit is not much above its memory this is what makes the pages of the view go out.
 */
static
VOID
TrimAndPush(VOID)
{
    MEMORYSTATUSEX Status;
    PUCHAR Blocks[128];
    SIZE_T Piece = 32 * 1024 * 1024, Offset;
    ULONGLONG Want;
    ULONG Count = 0, i;
    DWORD Start;

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    Status.dwLength = sizeof(Status);
    if (!GlobalMemoryStatusEx(&Status))
        return;
    Want = min(Status.ullAvailPhys + (64ULL << 20), Status.ullAvailPageFile / 4 * 3);
    while (Count < RTL_NUMBER_OF(Blocks) && (ULONGLONG)Count * Piece < Want)
    {
        Blocks[Count] = VirtualAlloc(NULL, Piece, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (Blocks[Count] == NULL)
            break;
        Count++;
    }
    Start = GetTickCount();
    do
    {
        for (i = 0; i < Count; i++)
        {
            for (Offset = 0; Offset < Piece; Offset += 0x1000)
                Blocks[i][Offset]++;
        }
    } while (GetTickCount() - Start < PUSH_MS);
    for (i = 0; i < Count; i++)
        VirtualFree(Blocks[i], 0, MEM_RELEASE);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    trace("pushed %lu MB for %u s (%I64u MB physical, %I64u MB available before)\n",
          (ULONG)(Count * (Piece >> 20)), PUSH_MS / 1000, Status.ullTotalPhys >> 20, Status.ullAvailPhys >> 20);
}

/* The pages of the view that are in the working set (K32QueryWorkingSetEx), MAXULONG if that cannot be asked */
static
ULONG
PagesResident(
    _In_ PUCHAR View)
{
    typedef struct _WS_EX_ENTRY
    {
        PVOID VirtualAddress;
        ULONG_PTR Attributes; /* bit 0: valid */
    } WS_EX_ENTRY;
    typedef BOOL (WINAPI *PFN_QUERY_WORKING_SET_EX)(HANDLE, PVOID, DWORD);
    PFN_QUERY_WORKING_SET_EX pQueryWorkingSetEx;
    WS_EX_ENTRY Entries[FILE_PAGES];
    ULONG i, Count = 0;

    pQueryWorkingSetEx = (PFN_QUERY_WORKING_SET_EX)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                  "K32QueryWorkingSetEx");
    if (pQueryWorkingSetEx == NULL)
        return MAXULONG;
    for (i = 0; i < FILE_PAGES; i++)
    {
        Entries[i].VirtualAddress = View + i * 0x1000;
        Entries[i].Attributes = 0;
    }
    if (!pQueryWorkingSetEx(GetCurrentProcess(), Entries, sizeof(Entries)))
        return MAXULONG;
    for (i = 0; i < FILE_PAGES; i++)
    {
        if (Entries[i].Attributes & 1)
            Count++;
    }
    return Count;
}

static
BOOL
MakeFile(
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    WCHAR Directory[MAX_PATH];
    static UCHAR Data[FILE_BYTES];
    HANDLE File;
    DWORD Written = 0;
    BOOL Ret;

    if (!GetTempPathW(MAX_PATH, Directory) || !GetTempFileNameW(Directory, L"wcv", 0, Path))
        return FALSE;
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    FillPattern(Data, FILE_BYTES, SALT_FILE);
    Ret = WriteFile(File, Data, FILE_BYTES, &Written, NULL) && (Written == FILE_BYTES);
    CloseHandle(File);
    return Ret;
}

/* The pages of the file on disk that do not hold its original pattern, read through a new handle */
static
ULONG
FilePagesChanged(
    _In_ PCWSTR Path)
{
    PUCHAR Data;
    HANDLE File;
    DWORD Read = 0;
    ULONG Bad;

    /* Not cached: what is on the disk (the buffer is page aligned, as a read that bypasses the cache needs) */
    Data = VirtualAlloc(NULL, FILE_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Data != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (Data == NULL)
        return FILE_PAGES;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    ok(File != INVALID_HANDLE_VALUE, "opening the file again failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
    {
        VirtualFree(Data, 0, MEM_RELEASE);
        return FILE_PAGES;
    }
    ok(ReadFile(File, Data, FILE_BYTES, &Read, NULL), "ReadFile failed: %lu\n", GetLastError());
    ok(Read == FILE_BYTES, "read %lu bytes\n", Read);
    CloseHandle(File);
    Bad = PagesNotMatching(Data, FILE_BYTES, SALT_FILE);
    VirtualFree(Data, 0, MEM_RELEASE);
    return Bad;
}

static
VOID
CheckWriteCopy(
    _In_ PCSTR Name,
    _In_ PCWSTR Path,
    _In_ PUCHAR Copy,
    _In_ PUCHAR Plain)
{
    ULONG Bad;

    ok(PagesNotMatching(Copy, FILE_BYTES, SALT_FILE) == 0, "%s: the write-copy view does not show the file\n", Name);
    ok(PagesNotMatching(Plain, FILE_BYTES, SALT_FILE) == 0, "%s: the read-only view does not show the file\n", Name);

    /* Write every byte, then let the pages go */
    FillPattern(Copy, FILE_BYTES, SALT_FIRST);
    TrimAndPush();
    trace("%s: %lu of %u pages of the write-copy view resident after the push\n", Name, PagesResident(Copy), FILE_PAGES);
    Bad = PagesNotMatching(Copy, FILE_BYTES, SALT_FIRST);
    ok(Bad == 0, "%s: %lu of %u pages of the write-copy view lost the first write\n", Name, Bad, FILE_PAGES);
    Bad = PagesNotMatching(Plain, FILE_BYTES, SALT_FILE);
    ok(Bad == 0, "%s: after the first write %lu pages of the read-only view changed\n", Name, Bad);

    /* Write again, over the pages that came back */
    FillPattern(Copy, FILE_BYTES, SALT_SECOND);
    TrimAndPush();
    trace("%s: %lu of %u pages of the write-copy view resident after the push\n", Name, PagesResident(Copy), FILE_PAGES);
    Bad = PagesNotMatching(Copy, FILE_BYTES, SALT_SECOND);
    ok(Bad == 0, "%s: %lu of %u pages of the write-copy view lost the second write\n", Name, Bad, FILE_PAGES);
    Bad = PagesNotMatching(Plain, FILE_BYTES, SALT_FILE);
    ok(Bad == 0, "%s: after the second write %lu pages of the read-only view changed\n", Name, Bad);

    /* Nothing of it reaches the file */
    ok(FlushViewOfFile(Plain, 0), "%s: FlushViewOfFile failed: %lu\n", Name, GetLastError());
    Bad = FilePagesChanged(Path);
    ok(Bad == 0, "%s: %lu pages of the file on disk changed\n", Name, Bad);

    /* And the write-copy view still has its own data */
    Bad = PagesNotMatching(Copy, FILE_BYTES, SALT_SECOND);
    ok(Bad == 0, "%s: at the end %lu pages of the write-copy view lost the second write\n", Name, Bad);
}

/* A view mapped FILE_MAP_COPY of a section made from a handle that can write the file */
static
VOID
TestWritableHandle(VOID)
{
    WCHAR Path[MAX_PATH];
    HANDLE File, Section;
    PUCHAR Copy, Plain;

    if (!MakeFile(Path))
    {
        skip("cannot make the file: %lu\n", GetLastError());
        return;
    }
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
    {
        DeleteFileW(Path);
        return;
    }
    Section = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(Section != NULL, "CreateFileMappingW failed: %lu\n", GetLastError());
    Copy = Section ? MapViewOfFile(Section, FILE_MAP_COPY, 0, 0, 0) : NULL;
    Plain = Section ? MapViewOfFile(Section, FILE_MAP_READ, 0, 0, 0) : NULL;
    ok(Copy != NULL && Plain != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (Copy != NULL && Plain != NULL)
        CheckWriteCopy("writable handle", Path, Copy, Plain);
    if (Copy != NULL)
        UnmapViewOfFile(Copy);
    if (Plain != NULL)
        UnmapViewOfFile(Plain);
    if (Section != NULL)
        CloseHandle(Section);
    CloseHandle(File);
    ok(FilePagesChanged(Path) == 0, "writable handle: the file changed after the views were unmapped\n");
    DeleteFileW(Path);
}

/* A PAGE_WRITECOPY section of a handle that can only read the file: no handle of the process can write it */
static
VOID
TestReadOnlyHandle(VOID)
{
    WCHAR Path[MAX_PATH];
    HANDLE File, Section;
    PUCHAR Copy, Plain;

    if (!MakeFile(Path))
    {
        skip("cannot make the file: %lu\n", GetLastError());
        return;
    }
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
    {
        DeleteFileW(Path);
        return;
    }
    Section = CreateFileMappingW(File, NULL, PAGE_WRITECOPY, 0, 0, NULL);
    ok(Section != NULL, "CreateFileMappingW failed: %lu\n", GetLastError());
    Copy = Section ? MapViewOfFile(Section, FILE_MAP_COPY, 0, 0, 0) : NULL;
    Plain = Section ? MapViewOfFile(Section, FILE_MAP_READ, 0, 0, 0) : NULL;
    ok(Copy != NULL && Plain != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (Copy != NULL && Plain != NULL)
        CheckWriteCopy("read-only handle", Path, Copy, Plain);
    if (Copy != NULL)
        UnmapViewOfFile(Copy);
    if (Plain != NULL)
        UnmapViewOfFile(Plain);
    if (Section != NULL)
        CloseHandle(Section);
    CloseHandle(File);
    ok(FilePagesChanged(Path) == 0, "read-only handle: the file changed after the views were unmapped\n");
    DeleteFileW(Path);
}

START_TEST(WriteCopyView)
{
    TestWritableHandle();
    TestReadOnlyHandle();
}

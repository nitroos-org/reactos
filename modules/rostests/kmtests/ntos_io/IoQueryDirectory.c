/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Directory queries and file locks of kernel-mode callers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

#define TAG_AUX_BUFFER 'UBOI' /* the I/O manager's copy of the file name */
#define SHORT_QUERIES 200

static const PCWSTR FileNames[] = { L"kmtone.txt", L"kmttwo.txt", L"kmtthree.dat" };
#define ONE   0x1
#define TWO   0x2
#define THREE 0x4
#define OTHER 0x8

static
NTSTATUS
CreateTestFile(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Name,
    _In_ ULONG Options,
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING NameString;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;

    RtlInitUnicodeString(&NameString, Name);
    InitializeObjectAttributes(&Attributes, &NameString, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, Root, NULL);
    return ZwCreateFile(Handle,
                        FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE,
                        &Attributes,
                        &Iosb,
                        NULL,
                        FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_OPEN_IF,
                        Options | FILE_DELETE_ON_CLOSE | FILE_SYNCHRONOUS_IO_NONALERT,
                        NULL,
                        0);
}

/* Lists the directory on a handle of its own; returns the status that ended the listing and the names seen */
static
NTSTATUS
ListDirectory(
    _In_ PCWSTR DirectoryName,
    _In_opt_ PUNICODE_STRING Pattern,
    _In_ BOOLEAN SingleEntry,
    _Out_ PULONG Seen)
{
    static ULONGLONG Buffer[128];
    PFILE_NAMES_INFORMATION Info;
    UNICODE_STRING NameString, EntryName;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;
    ULONG i;

    *Seen = 0;
    RtlInitUnicodeString(&NameString, DirectoryName);
    InitializeObjectAttributes(&Attributes, &NameString, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_LIST_DIRECTORY | SYNCHRONIZE,
                        &Attributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return Status;

    for (;;)
    {
        Status = ZwQueryDirectoryFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer),
                                      FileNamesInformation, SingleEntry, Pattern, FALSE);
        if (!NT_SUCCESS(Status))
            break;

        Info = (PFILE_NAMES_INFORMATION)Buffer;
        for (;;)
        {
            EntryName.Buffer = Info->FileName;
            EntryName.Length = EntryName.MaximumLength = (USHORT)Info->FileNameLength;
            for (i = 0; i < RTL_NUMBER_OF(FileNames); i++)
            {
                RtlInitUnicodeString(&NameString, FileNames[i]);
                if (RtlEqualUnicodeString(&EntryName, &NameString, TRUE))
                    break;
            }
            if (i < RTL_NUMBER_OF(FileNames))
                *Seen |= 1 << i;
            else if (Info->FileName[0] != L'.')
                *Seen |= OTHER;

            if (!Info->NextEntryOffset)
                break;
            Info = (PFILE_NAMES_INFORMATION)((PUCHAR)Info + Info->NextEntryOffset);
        }
    }

    ZwClose(Handle);
    return Status;
}

static
VOID
TestPattern(
    _In_ PCWSTR DirectoryName)
{
    static const struct
    {
        PCWSTR Text;
        USHORT Length;
        ULONG Seen;
        NTSTATUS Status;
    } Tests[] =
    {
        { NULL,              0,                    ONE | TWO | THREE, STATUS_NO_MORE_FILES },
        { L"",               0,                    ONE | TWO | THREE, STATUS_NO_MORE_FILES },
        { L"*",              1 * sizeof(WCHAR),    ONE | TWO | THREE, STATUS_NO_MORE_FILES },
        { L"kmttwo.txt",     10 * sizeof(WCHAR),   TWO,               STATUS_NO_MORE_FILES },
        { L"KMTTWO.TXT",     10 * sizeof(WCHAR),   TWO,               STATUS_NO_MORE_FILES },
        { L"*.txt",          5 * sizeof(WCHAR),    ONE | TWO,         STATUS_NO_MORE_FILES },
        { L"*.dat",          5 * sizeof(WCHAR),    THREE,             STATUS_NO_MORE_FILES },
        /* Length ends the string, not a zero */
        { L"kmttwo.txt.not", 10 * sizeof(WCHAR),   TWO,               STATUS_NO_MORE_FILES },
        { L"kmtnone.txt",    11 * sizeof(WCHAR),   0,                 STATUS_NO_SUCH_FILE },
        { L"*.not",          5 * sizeof(WCHAR),    0,                 STATUS_NO_SUCH_FILE },
    };
    UNICODE_STRING Pattern;
    NTSTATUS Status;
    ULONG i, Single, Seen;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        Pattern.Buffer = (PWCHAR)Tests[i].Text;
        Pattern.Length = Pattern.MaximumLength = Tests[i].Length;
        for (Single = 0; Single < 2; Single++)
        {
            Status = ListDirectory(DirectoryName, Tests[i].Text ? &Pattern : NULL, (BOOLEAN)Single, &Seen);
            ok(Status == Tests[i].Status, "Test %lu.%lu: status 0x%lx, expected 0x%lx\n",
               i, Single, Status, Tests[i].Status);
            ok(Seen == Tests[i].Seen, "Test %lu.%lu: names 0x%lx, expected 0x%lx\n",
               i, Single, Seen, Tests[i].Seen);
        }
    }
}

/* Blocks of the tag in use, or 0 without the information */
static
ULONG
CountPoolBlocks(
    _In_ ULONG Tag)
{
    PSYSTEM_POOLTAG_INFORMATION Info;
    ULONG Length = 256 * 1024, Count = 0, i;
    NTSTATUS Status;

    Info = ExAllocatePoolWithTag(PagedPool, Length, 'dQmK');
    if (skip(Info != NULL, "No memory for the pool tags\n"))
        return 0;
    Status = ZwQuerySystemInformation(SystemPoolTagInformation, Info, Length, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < Info->Count; i++)
        {
            if (Info->TagInfo[i].TagUlong == Tag)
                Count += Info->TagInfo[i].NonPagedAllocs - Info->TagInfo[i].NonPagedFrees;
        }
    }
    ExFreePoolWithTag(Info, 'dQmK');
    return Count;
}

/* A query that is refused for its length keeps no copy of the file name */
static
VOID
TestShortLength(
    _In_ HANDLE Directory)
{
    UNICODE_STRING Pattern = RTL_CONSTANT_STRING(L"*.txt");
    ULONGLONG Buffer[1];
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status = STATUS_SUCCESS;
    LONG Before, After;
    ULONG i;

    Before = CountPoolBlocks(TAG_AUX_BUFFER);
    for (i = 0; i < SHORT_QUERIES; i++)
    {
        Status = ZwQueryDirectoryFile(Directory, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer),
                                      FileNamesInformation, TRUE, &Pattern, TRUE);
    }
    ok_eq_hex(Status, STATUS_INFO_LENGTH_MISMATCH);
    After = CountPoolBlocks(TAG_AUX_BUFFER);
    ok(After - Before < SHORT_QUERIES / 2, "%ld blocks more after %d refused queries\n",
       After - Before, SHORT_QUERIES);
}

/* A lock that is refused for its event keeps no reference to the file.
 * There is no ZwLockFile: this runs on a system thread, where the previous mode is KernelMode. */
static KSTART_ROUTINE TestLockEvent;
static
VOID
NTAPI
TestLockEvent(
    _In_ PVOID File)
{
    OBJECT_BASIC_INFORMATION Before, After;
    LARGE_INTEGER Offset, Length;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i;

    Offset.QuadPart = 0;
    Length.QuadPart = 1;
    Status = ZwQueryObject(File, ObjectBasicInformation, &Before, sizeof(Before), NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    for (i = 0; i < 10; i++)
    {
        /* The file handle is no event */
        Status = NtLockFile(File, File, NULL, NULL, &Iosb, &Offset, &Length, 0, TRUE, TRUE);
        ok_eq_hex(Status, STATUS_OBJECT_TYPE_MISMATCH);
    }
    Status = ZwQueryObject(File, ObjectBasicInformation, &After, sizeof(After), NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(After.PointerCount, Before.PointerCount);
}

START_TEST(IoQueryDirectory)
{
    static const WCHAR DirectoryName[] = L"\\SystemRoot\\KmtQueryDirectory";
    HANDLE Directory, Files[RTL_NUMBER_OF(FileNames)] = { NULL };
    NTSTATUS Status;
    ULONG i;

    Status = CreateTestFile(NULL, DirectoryName, FILE_DIRECTORY_FILE, &Directory);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No test directory\n"))
        return;

    for (i = 0; i < RTL_NUMBER_OF(FileNames); i++)
    {
        Status = CreateTestFile(Directory, FileNames[i], FILE_NON_DIRECTORY_FILE, &Files[i]);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            Files[i] = NULL;
    }

    TestPattern(DirectoryName);
    TestShortLength(Directory);
    if (!skip(Files[0] != NULL, "No test file\n"))
        KmtFinishThread(KmtStartThread(TestLockEvent, Files[0]), NULL);

    for (i = 0; i < RTL_NUMBER_OF(FileNames); i++)
    {
        if (Files[i])
            ZwClose(Files[i]);
    }
    ZwClose(Directory);
}

/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     File system controls of the btrfs driver: buffers of the caller and results.
 *              Needs a writable btrfs volume with a drive letter
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <winbase.h>
#include <winuser.h>
#include <winioctl.h>
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <btrfsioctl.h>

/* Missing in winioctl.h */
#ifndef FSCTL_QUERY_ALLOCATED_RANGES
#define FSCTL_QUERY_ALLOCATED_RANGES CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 51, METHOD_NEITHER, FILE_READ_DATA)
#endif
#ifndef FSCTL_IS_VOLUME_MOUNTED
#define FSCTL_IS_VOLUME_MOUNTED CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 10, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif
#ifndef FSCTL_INVALIDATE_VOLUMES
#define FSCTL_INVALIDATE_VOLUMES CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 21, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif
#ifndef FSCTL_GET_OBJECT_ID
#define FSCTL_GET_OBJECT_ID CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 39, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif
#ifndef FSCTL_CREATE_OR_GET_OBJECT_ID
#define FSCTL_CREATE_OR_GET_OBJECT_ID CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 48, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif

typedef struct _ALLOCATED_RANGE
{
    LARGE_INTEGER FileOffset;
    LARGE_INTEGER Length;
} ALLOCATED_RANGE;

#define MANAGE_VOLUME_PRIVILEGE 28

#define CLUSTERS 16
#define OBJECT_ID_SIZE 64

static HANDLE File, Volume;
static WCHAR Drive[] = L"?:\\";
static PUCHAR NoAccess, ReadOnly;

static
NTSTATUS
Control(
    _In_ HANDLE Handle,
    _In_ ULONG Code,
    _In_opt_ PVOID In,
    _In_ ULONG InLength,
    _Out_opt_ PVOID Out,
    _In_ ULONG OutLength,
    _Out_ PULONG_PTR Information)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    IoStatus.Information = 0x5A5A5A5A;
    Status = NtFsControlFile(Handle, NULL, NULL, NULL, &IoStatus, Code, In, InLength, Out, OutLength);
    *Information = IoStatus.Information;
    return Status;
}

static
BOOL
FindVolumeOfType(VOID)
{
    WCHAR Name[MAX_PATH];

    for (Drive[0] = L'C'; Drive[0] <= L'Z'; Drive[0]++)
    {
        if (GetDriveTypeW(Drive) == DRIVE_FIXED &&
            GetVolumeInformationW(Drive, NULL, 0, NULL, NULL, NULL, Name, _countof(Name)) &&
            !_wcsicmp(Name, L"Btrfs"))
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* A request with a bad buffer is refused, and the lock of the file is free afterwards */
static
VOID
TestBadBuffers(
    _In_ ULONG Code,
    _In_ PVOID In,
    _In_ ULONG InLength,
    _In_ ULONG OutLength)
{
    static UCHAR Good[0x1000];
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONG i, Written;
    UCHAR Byte = 1;
    struct { PVOID In, Out; } Cases[] =
    {
        { In, NoAccess },
        { In, ReadOnly },
        { NoAccess, Good },
        { In, NoAccess - 8 },       /* starts in a good page */
        { NoAccess - 4, Good },
    };

    for (i = 0; i < _countof(Cases); i++)
    {
        Status = Control(File, Code, Cases[i].In, InLength, Cases[i].Out, OutLength, &Information);
        ok(Status == STATUS_ACCESS_VIOLATION, "0x%lx, case %lu: 0x%lx\n", Code, i, Status);

        /* needs the lock exclusively */
        SetFilePointer(File, 0, NULL, FILE_BEGIN);
        ok(WriteFile(File, &Byte, 1, &Written, NULL), "0x%lx, case %lu: error %lu\n", Code, i, GetLastError());
    }

    Status = Control(File, Code, NULL, 0, Good, OutLength, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx, no input: 0x%lx\n", Code, Status);
    Status = Control(File, Code, In, InLength, NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx, no output: 0x%lx\n", Code, Status);
}

static
VOID
TestRanges(
    _In_ ULONG Size)
{
    ALLOCATED_RANGE In, Out[2];
    STARTING_VCN_INPUT_BUFFER Start;
    union
    {
        RETRIEVAL_POINTERS_BUFFER Pointers;
        UCHAR Raw[0x400];
    } Map;
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONG i;

    In.FileOffset.QuadPart = 0;
    In.Length.QuadPart = Size;
    FillMemory(Out, sizeof(Out), 0xA5);
    Status = Control(File, FSCTL_QUERY_ALLOCATED_RANGES, &In, sizeof(In), Out, sizeof(Out), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Information == sizeof(Out[0]), "%Iu\n", Information);
    ok(Out[0].FileOffset.QuadPart == 0, "%I64d\n", Out[0].FileOffset.QuadPart);
    ok(Out[0].Length.QuadPart == Size, "%I64d\n", Out[0].Length.QuadPart);
    ok(Out[1].Length.QuadPart == 0xA5A5A5A5A5A5A5A5, "written behind the result\n");
    Status = Control(File, FSCTL_QUERY_ALLOCATED_RANGES, &In, sizeof(In), Out, sizeof(Out[0]) - 1, &Information);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "0x%lx\n", Status);
    TestBadBuffers(FSCTL_QUERY_ALLOCATED_RANGES, &In, sizeof(In), sizeof(Out));

    Start.StartingVcn.QuadPart = 0;
    FillMemory(&Map, sizeof(Map), 0xA5);
    Status = Control(File, FSCTL_GET_RETRIEVAL_POINTERS, &Start, sizeof(Start), &Map, sizeof(Map), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    if (Status == STATUS_SUCCESS)
    {
        ok(Map.Pointers.ExtentCount != 0, "no extent\n");
        ok(Map.Pointers.StartingVcn.QuadPart == 0, "%I64d\n", Map.Pointers.StartingVcn.QuadPart);
        ok(Map.Pointers.Extents[0].Lcn.QuadPart > 0, "%I64d\n", Map.Pointers.Extents[0].Lcn.QuadPart);
        ok(Information > FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) && Information <= sizeof(Map), "%Iu\n", Information);
        for (i = (ULONG)Information; i < sizeof(Map) && Map.Raw[i] == 0xA5; i++);
        ok(i == sizeof(Map), "byte %lu behind the result was written\n", i);
    }
    TestBadBuffers(FSCTL_GET_RETRIEVAL_POINTERS, &Start, sizeof(Start), sizeof(Map));

    Start.StartingVcn.QuadPart = -1;
    Status = Control(File, FSCTL_GET_RETRIEVAL_POINTERS, &Start, sizeof(Start), &Map, sizeof(Map), &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Start.StartingVcn.QuadPart = 0x10000000;
    Status = Control(File, FSCTL_GET_RETRIEVAL_POINTERS, &Start, sizeof(Start), &Map, sizeof(Map), &Information);
    ok(Status == STATUS_END_OF_FILE, "0x%lx\n", Status);
}

static
VOID
TestBuffered(VOID)
{
    static const CHAR Name[] = "trusted.requests", Value[] = "value";
    static const ULONG Codes[] = { FSCTL_GET_OBJECT_ID, FSCTL_CREATE_OR_GET_OBJECT_ID };
    btrfs_get_file_ids Ids;
    ULONG_PTR Information;
    NTSTATUS Status;
    UCHAR Buffer[0x200], Set[0x40];
    btrfs_set_xattr *Attribute;
    ULONG i, j, Offset;
    BOOL Found = FALSE;

    Status = Control(File, FSCTL_BTRFS_GET_FILE_IDS, NULL, 0, &Ids, sizeof(Ids), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_GET_FILE_IDS, NULL, 0, &Ids, sizeof(Ids), &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "volume: 0x%lx\n", Status);

    for (i = 0; i < _countof(Codes); i++)
    {
        FillMemory(Buffer, sizeof(Buffer), 0xA5);
        Status = Control(File, Codes[i], NULL, 0, Buffer, sizeof(Buffer), &Information);
        ok(Status == STATUS_SUCCESS, "%lu: 0x%lx\n", i, Status);
        ok(Information == OBJECT_ID_SIZE, "%lu: %Iu\n", i, Information);
        ok(!memcmp(Buffer, &Ids.inode, 8), "%lu: wrong inode\n", i);
        ok(!memcmp(Buffer + 8, &Ids.subvol, 8), "%lu: wrong subvolume\n", i);
        for (j = 16; j < OBJECT_ID_SIZE && Buffer[j] == 0; j++);
        ok(j == OBJECT_ID_SIZE, "%lu: byte %lu is not zero\n", i, j);
        for (; j < sizeof(Buffer) && Buffer[j] == 0xA5; j++);
        ok(j == sizeof(Buffer), "%lu: byte %lu was written\n", i, j);
        Status = Control(File, Codes[i], NULL, 0, Buffer, OBJECT_ID_SIZE - 1, &Information);
        ok(Status == STATUS_INVALID_PARAMETER, "%lu: 0x%lx\n", i, Status);
        Status = Control(Volume, Codes[i], NULL, 0, Buffer, sizeof(Buffer), &Information);
        ok(Status == STATUS_INVALID_PARAMETER, "%lu, volume: 0x%lx\n", i, Status);
    }

    /* integrity information: algorithm, reserved, flags, two sizes */
    FillMemory(Buffer, sizeof(Buffer), 0xA5);
    Status = Control(File, CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 159, METHOD_BUFFERED, FILE_ANY_ACCESS), NULL, 0, Buffer, 16, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Information == 16, "%Iu\n", Information);
    ok(((PULONG)Buffer)[0] == 0 && ((PULONG)Buffer)[1] == 0, "0x%lx 0x%lx\n", ((PULONG)Buffer)[0], ((PULONG)Buffer)[1]);
    ok(((PULONG)Buffer)[2] == 4096 && ((PULONG)Buffer)[3] == 4096, "%lu %lu\n", ((PULONG)Buffer)[2], ((PULONG)Buffer)[3]);

    ZeroMemory(Set, sizeof(Set));
    Attribute = (btrfs_set_xattr *)Set;
    Attribute->namelen = sizeof(Name) - 1;
    Attribute->valuelen = sizeof(Value) - 1;
    CopyMemory(Attribute->data, Name, sizeof(Name) - 1);
    CopyMemory(Attribute->data + sizeof(Name) - 1, Value, sizeof(Value) - 1);
    Status = Control(File, FSCTL_BTRFS_SET_XATTR, Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    FillMemory(Buffer, sizeof(Buffer), 0xA5);
    Status = Control(File, FSCTL_BTRFS_GET_XATTRS, NULL, 0, Buffer, sizeof(Buffer), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    for (Offset = 0; Offset + 4 <= Information && Information <= sizeof(Buffer); Offset += 4 + Attribute->namelen + Attribute->valuelen)
    {
        Attribute = (btrfs_set_xattr *)(Buffer + Offset);
        if (Attribute->namelen == 0)
            break;
        if (Attribute->namelen == sizeof(Name) - 1 && Attribute->valuelen == sizeof(Value) - 1 &&
            !memcmp(Attribute->data, Name, sizeof(Name) - 1) &&
            !memcmp(Attribute->data + sizeof(Name) - 1, Value, sizeof(Value) - 1))
        {
            Found = TRUE;
        }
    }
    ok(Offset + 4 == Information, "list ends at %lu, length %Iu\n", Offset, Information);
    ok(Found, "attribute not found\n");
    ok(Information < sizeof(Buffer) && Buffer[Information] == 0xA5, "written behind the result\n");
    Status = Control(File, FSCTL_BTRFS_GET_XATTRS, NULL, 0, Buffer, 5, &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);
    ok(Information == 0, "%Iu\n", Information);
}

/* Inode information and snapshots: answered for files and directories, refused for the volume, which has no inode and is in no subvolume */
static
VOID
TestVolumeHandle(VOID)
{
    static const WCHAR Name[] = L"requests.snap", SourceName[] = L"requests.src";
    WCHAR Path[MAX_PATH], SourcePath[MAX_PATH];
    ULONGLONG Buffer[0x10];
    btrfs_create_snapshot *Create = (btrfs_create_snapshot *)Buffer;
    btrfs_create_subvol *CreateSource = (btrfs_create_subvol *)Buffer;
    btrfs_set_inode_info Set;
    btrfs_inode_info Info, After;
    btrfs_get_file_ids Ids;
    HANDLE Directory, Source, NoWrite;
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONG i;

    Status = Control(File, FSCTL_BTRFS_GET_FILE_IDS, NULL, 0, &Ids, sizeof(Ids), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);

    /* Reading: with the full structure and with the two shorter ones */
    Status = Control(File, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &Info, sizeof(Info), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Info.subvol == Ids.subvol && Info.inode == Ids.inode && !Info.top, "%I64x %I64x %d\n", Info.subvol, Info.inode, Info.top);
    ok(Info.type == BTRFS_FT_REG_FILE, "%u\n", Info.type);
    FillMemory(&After, sizeof(After), 0xA5);
    Status = Control(Volume, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &After, sizeof(After), &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &After, FIELD_OFFSET(btrfs_inode_info, sparse_size), &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &After, FIELD_OFFSET(btrfs_inode_info, disk_size_zstd), &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    for (i = 0; i < sizeof(After) && ((PUCHAR)&After)[i] == 0xA5; i++);
    ok(i == sizeof(After), "byte %lu was written\n", i);
    Status = Control(Volume, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &After, FIELD_OFFSET(btrfs_inode_info, disk_size_zstd) - 1, &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);

    /* Writing: nothing to change, then the flags the file has */
    ZeroMemory(&Set, sizeof(Set));
    Status = Control(File, FSCTL_BTRFS_SET_INODE_INFO, &Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_SET_INODE_INFO, &Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Set.flags_changed = TRUE;
    Set.flags = Info.flags;
    Status = Control(File, FSCTL_BTRFS_SET_INODE_INFO, &Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_SET_INODE_INFO, &Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);

    /* A volume handle without the access for the request hears about the access first */
    wsprintfW(Path, L"\\\\.\\%c:", Drive[0]);
    NoWrite = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(NoWrite != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    Status = Control(NoWrite, FSCTL_BTRFS_SET_INODE_INFO, &Set, sizeof(Set), NULL, 0, &Information);
    ok(Status == STATUS_ACCESS_DENIED, "0x%lx\n", Status);
    CloseHandle(NoWrite);

    wsprintfW(Path, L"%s", Drive);
    Directory = CreateFileW(Path, GENERIC_READ | FILE_ADD_SUBDIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(Directory != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    Status = Control(Directory, FSCTL_BTRFS_GET_INODE_INFO, NULL, 0, &Info, sizeof(Info), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Info.top && Info.type == BTRFS_FT_DIR && Info.subvol == Ids.subvol, "%d %u %I64x\n", Info.top, Info.type, Info.subvol);

    /* An empty subvolume to make the snapshot of */
    wsprintfW(SourcePath, L"%s%s", Drive, SourceName);
    RemoveDirectoryW(SourcePath);
    ZeroMemory(Buffer, sizeof(Buffer));
    CreateSource->namelen = sizeof(SourceName) - sizeof(WCHAR);
    CopyMemory(CreateSource->name, SourceName, CreateSource->namelen);
    Status = Control(Directory, FSCTL_BTRFS_CREATE_SUBVOL, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    Source = CreateFileW(SourcePath, GENERIC_READ | FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(Source != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());

    /* The volume as the source, the volume as the place, a file as the source, then the subvolume */
    wsprintfW(Path, L"%s%s", Drive, Name);
    RemoveDirectoryW(Path);
    ZeroMemory(Buffer, sizeof(Buffer));
    Create->namelen = sizeof(Name) - sizeof(WCHAR);
    CopyMemory(Create->name, Name, Create->namelen);
    Create->subvol = Volume;
    Status = Control(Directory, FSCTL_BTRFS_CREATE_SNAPSHOT, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_CREATE_SNAPSHOT, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    Create->subvol = File;
    Status = Control(Directory, FSCTL_BTRFS_CREATE_SNAPSHOT, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    ok(GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES, "a snapshot was made\n");
    Create->subvol = Source;
    Status = Control(Directory, FSCTL_BTRFS_CREATE_SNAPSHOT, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    CloseHandle(Source);
    CloseHandle(Directory);
    ok(RemoveDirectoryW(Path), "error %lu\n", GetLastError());
    ok(RemoveDirectoryW(SourcePath), "error %lu\n", GetLastError());
}

static
NTSTATUS
SetInformation(
    _In_ HANDLE Handle,
    _In_ FILE_INFORMATION_CLASS Class,
    _In_ PVOID Data,
    _In_ ULONG Length)
{
    IO_STATUS_BLOCK IoStatus;

    return NtSetInformationFile(Handle, &IoStatus, Data, Length, Class);
}

/* File information: set for a file, refused for the volume */
static
VOID
TestSetInformation(VOID)
{
    static const WCHAR Name[] = L"requests.new";
    struct
    {
        FILE_RENAME_INFORMATION Info;       /* FILE_LINK_INFORMATION has the same fields */
        WCHAR Rest[_countof(Name)];
    } Rename;
    FILE_BASIC_INFORMATION Basic;
    FILE_DISPOSITION_INFORMATION Disposition;
    FILE_ALLOCATION_INFORMATION Allocation;
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    FILE_VALID_DATA_LENGTH_INFORMATION ValidLength;
    FILE_POSITION_INFORMATION Position;
    struct { FILE_INFORMATION_CLASS Class; PVOID Data; ULONG Length; } Cases[] =
    {
        { FileBasicInformation, &Basic, sizeof(Basic) },
        { FileAllocationInformation, &Allocation, sizeof(Allocation) },
        { FileEndOfFileInformation, &EndOfFile, sizeof(EndOfFile) },
        { FileRenameInformation, &Rename, sizeof(Rename) },
        { FileDispositionInformation, &Disposition, sizeof(Disposition) },
        { FileLinkInformation, &Rename, sizeof(Rename) },
        { FileValidDataLengthInformation, &ValidLength, sizeof(ValidLength) },
    };
    WCHAR Path[MAX_PATH], NewPath[MAX_PATH];
    HANDLE Handle;
    NTSTATUS Status;
    ULONG i, Pass;

    ZeroMemory(&Basic, sizeof(Basic));      /* nothing to change */
    Disposition.DeleteFile = FALSE;
    Allocation.AllocationSize.QuadPart = 8192;
    EndOfFile.EndOfFile.QuadPart = 4096;
    ValidLength.ValidDataLength.QuadPart = 4096;
    Position.CurrentByteOffset.QuadPart = 512;
    ZeroMemory(&Rename, sizeof(Rename));
    Rename.Info.FileNameLength = sizeof(Name) - sizeof(WCHAR);
    CopyMemory(Rename.Info.FileName, Name, Rename.Info.FileNameLength);

    /* A file: everything up to the disposition */
    wsprintfW(Path, L"%srequests.set", Drive);
    wsprintfW(NewPath, L"%s%s", Drive, Name);
    DeleteFileW(NewPath);
    Handle = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    for (i = 0; i < 5; i++)
    {
        Status = SetInformation(Handle, Cases[i].Class, Cases[i].Data, Cases[i].Length);
        ok(Status == STATUS_SUCCESS, "class %d: 0x%lx\n", Cases[i].Class, Status);
    }
    Status = SetInformation(Handle, FilePositionInformation, &Position, sizeof(Position));
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    CloseHandle(Handle);
    ok(GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES, "the old name is there\n");
    ok(DeleteFileW(NewPath), "error %lu\n", GetLastError());

    /* The volume: with a synchronous handle, then with an asynchronous one */
    wsprintfW(Path, L"\\\\.\\%c:", Drive[0]);
    for (Pass = 0; Pass < 2; Pass++)
    {
        Handle = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, Pass ? FILE_FLAG_OVERLAPPED : 0, NULL);
        ok(Handle != INVALID_HANDLE_VALUE, "pass %lu: error %lu\n", Pass, GetLastError());
        if (Handle == INVALID_HANDLE_VALUE)
            continue;
        for (i = 0; i < _countof(Cases); i++)
        {
            Status = SetInformation(Handle, Cases[i].Class, Cases[i].Data, Cases[i].Length);
            ok(Status == STATUS_INVALID_PARAMETER, "pass %lu, class %d: 0x%lx\n", Pass, Cases[i].Class, Status);
        }

        /* The position of a synchronous handle is kept by the I/O manager */
        Status = SetInformation(Handle, FilePositionInformation, &Position, sizeof(Position));
        ok(Status == (Pass ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS), "pass %lu: 0x%lx\n", Pass, Status);
        CloseHandle(Handle);
    }
    ok(GetFileAttributesW(NewPath) == INVALID_FILE_ATTRIBUTES, "a file was made\n");
}

static
VOID
TestFindSubvolume(VOID)
{
    static const WCHAR Name[] = L"requests.sub";
    WCHAR Root[MAX_PATH], Path[MAX_PATH], Found[MAX_PATH];
    UCHAR Buffer[0x80];
    btrfs_create_subvol *Create = (btrfs_create_subvol *)Buffer;
    btrfs_received_subvol Received;
    btrfs_find_subvol Find;
    HANDLE Directory;
    ULONG_PTR Information;
    NTSTATUS Status;
    LARGE_INTEGER Now;

    wsprintfW(Root, L"%s", Drive);
    wsprintfW(Path, L"%s%s", Drive, Name);
    RemoveDirectoryW(Path);

    Directory = CreateFileW(Root, FILE_ADD_SUBDIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(Directory != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    ZeroMemory(Buffer, sizeof(Buffer));
    Create->namelen = sizeof(Name) - sizeof(WCHAR);
    CopyMemory(Create->name, Name, Create->namelen);
    Status = Control(Directory, FSCTL_BTRFS_CREATE_SUBVOL, Buffer, sizeof(Buffer), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    CloseHandle(Directory);

    Directory = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(Directory != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    QueryPerformanceCounter(&Now);
    FillMemory(&Received, sizeof(Received), 0x42);
    CopyMemory(Received.uuid, &Now, sizeof(Now));
    Received.generation = 7;
    Status = Control(Directory, FSCTL_BTRFS_RECEIVED_SUBVOL, &Received, sizeof(Received), NULL, 0, &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    CloseHandle(Directory);
    ok(FlushFileBuffers(Volume), "error %lu\n", GetLastError());

    ZeroMemory(&Find, sizeof(Find));
    CopyMemory(Find.uuid, Received.uuid, sizeof(Find.uuid));
    FillMemory(Found, sizeof(Found), 0xA5);
    Status = Control(Volume, FSCTL_BTRFS_FIND_SUBVOL, &Find, sizeof(Find), Found, sizeof(Found), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    if (Status == STATUS_SUCCESS)
    {
        ok(Information == sizeof(Name) + sizeof(WCHAR), "%Iu\n", Information);
        ok(Found[0] == L'\\' && !memcmp(Found + 1, Name, sizeof(Name)), "%.20ls\n", Found);
        ok(Found[_countof(Name) + 1] == 0xA5A5, "written behind the result\n");
    }
    Status = Control(Volume, FSCTL_BTRFS_FIND_SUBVOL, &Find, sizeof(Find), Found, 6 * sizeof(WCHAR), &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);
    Find.uuid[8]++;
    Status = Control(Volume, FSCTL_BTRFS_FIND_SUBVOL, &Find, sizeof(Find), Found, sizeof(Found), &Information);
    ok(Status == STATUS_NOT_FOUND, "0x%lx\n", Status);

    ok(RemoveDirectoryW(Path), "error %lu\n", GetLastError());
}

/* Lists which are built in the buffer of the caller */
static
VOID
TestLists(
    _In_ HANDLE ControlDevice)
{
    static UCHAR Buffer[0x2000];
    btrfs_device *Device = (btrfs_device *)Buffer;
    btrfs_usage *Usage = (btrfs_usage *)Buffer;
    btrfs_filesystem *Filesystem = (btrfs_filesystem *)Buffer;
    btrfs_query_scrub *Scrub = (btrfs_query_scrub *)Buffer;
    ULONG_PTR Information;
    ULONG Offset, Count;
    NTSTATUS Status;
    UCHAR Uuid[16];

    FillMemory(Buffer, sizeof(Buffer), 0xA5);
    Status = Control(Volume, FSCTL_BTRFS_GET_DEVICES, NULL, 0, Buffer, sizeof(Buffer), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Device->next_entry == 0, "%u\n", Device->next_entry);
    ok(Device->dev_id == 1, "%I64u\n", Device->dev_id);
    ok(Device->size != 0 && Device->size <= Device->max_size, "%I64u %I64u\n", Device->size, Device->max_size);
    ok(!Device->missing && !Device->readonly, "%d %d\n", Device->missing, Device->readonly);
    ok(Device->namelen > 8 * sizeof(WCHAR) && !memcmp(Device->name, L"\\Device\\", 8 * sizeof(WCHAR)), "%u\n", Device->namelen);
    ok(Buffer[sizeof(Buffer) - 1] == 0xA5, "the end was written\n");
    Status = Control(Volume, FSCTL_BTRFS_GET_DEVICES, NULL, 0, Buffer, 8, &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);
    Status = Control(Volume, FSCTL_BTRFS_GET_DEVICES, NULL, 0, NULL, 0, &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);

    FillMemory(Buffer, sizeof(Buffer), 0xA5);
    Status = Control(Volume, FSCTL_BTRFS_GET_USAGE, NULL, 0, Buffer, sizeof(Buffer), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    for (Offset = Count = 0; Status == STATUS_SUCCESS && Count < 16; Count++)
    {
        Usage = (btrfs_usage *)(Buffer + Offset);
        ok(Usage->type != 0 && Usage->used <= Usage->size, "%lu: %I64x %I64u %I64u\n", Count, Usage->type, Usage->used, Usage->size);
        ok(Usage->num_devices == 1 && Usage->devices[0].dev_id == 1, "%lu: %I64u\n", Count, Usage->num_devices);
        if (Usage->next_entry == 0 || Offset + Usage->next_entry + sizeof(*Usage) > sizeof(Buffer))
            break;
        Offset += Usage->next_entry;
    }
    ok(Count >= 1 && Count < 16, "%lu\n", Count);
    Status = Control(Volume, FSCTL_BTRFS_GET_USAGE, NULL, 0, NULL, 0, &Information);
    ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);

    FillMemory(Buffer, sizeof(Buffer), 0xA5);
    Status = Control(Volume, FSCTL_BTRFS_QUERY_SCRUB, NULL, 0, Buffer, sizeof(Buffer), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    ok(Scrub->status == BTRFS_SCRUB_STOPPED && Scrub->num_errors == 0, "%u %u\n", Scrub->status, Scrub->num_errors);
    Status = Control(Volume, FSCTL_BTRFS_QUERY_SCRUB, NULL, 0, NULL, 0, &Information);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "0x%lx\n", Status);

    Status = Control(Volume, FSCTL_BTRFS_GET_UUID, NULL, 0, Uuid, sizeof(Uuid), &Information);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    if (ControlDevice)
    {
        IO_STATUS_BLOCK IoStatus;

        FillMemory(Buffer, sizeof(Buffer), 0xA5);
        Status = NtDeviceIoControlFile(ControlDevice, NULL, NULL, NULL, &IoStatus, IOCTL_BTRFS_QUERY_FILESYSTEMS, NULL, 0, Buffer, sizeof(Buffer));
        ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
        ok(!memcmp(Filesystem->uuid, Uuid, sizeof(Uuid)) || Filesystem->next_entry != 0, "volume not listed\n");
        ok(Filesystem->num_devices == 1 && !Filesystem->device.missing, "%u\n", Filesystem->num_devices);
        ok(Filesystem->device.name_length > 0 && !memcmp(Filesystem->device.name, L"\\Device\\", 8 * sizeof(WCHAR)), "%u\n", Filesystem->device.name_length);
        Status = NtDeviceIoControlFile(ControlDevice, NULL, NULL, NULL, &IoStatus, IOCTL_BTRFS_QUERY_FILESYSTEMS, NULL, 0, NULL, 0);
        ok(Status == STATUS_BUFFER_OVERFLOW, "0x%lx\n", Status);
    }
}

/* The control device is no volume */
static
HANDLE
TestControlDevice(VOID)
{
    static const ULONG Codes[] =
    {
        FSCTL_BTRFS_GET_UUID, FSCTL_BTRFS_GET_DEVICES, FSCTL_BTRFS_GET_USAGE, FSCTL_BTRFS_QUERY_BALANCE, FSCTL_BTRFS_QUERY_SCRUB,
        FSCTL_BTRFS_GET_FILE_IDS, FSCTL_IS_VOLUME_MOUNTED, FSCTL_IS_VOLUME_DIRTY, FSCTL_FILESYSTEM_GET_STATISTICS,
        FSCTL_GET_OBJECT_ID, FSCTL_LOCK_VOLUME, FSCTL_UNLOCK_VOLUME, FSCTL_GET_RETRIEVAL_POINTERS, FSCTL_QUERY_ALLOCATED_RANGES
    };
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Btrfs");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    ULONG_PTR Information;
    HANDLE Handle;
    NTSTATUS Status;
    UCHAR Buffer[0x400];
    ULONG i;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    ok(Status == STATUS_SUCCESS, "0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return NULL;

    for (i = 0; i < _countof(Codes); i++)
    {
        ZeroMemory(Buffer, sizeof(Buffer));
        Status = Control(Handle, Codes[i], Buffer, 16, Buffer, sizeof(Buffer), &Information);
        ok(Status == STATUS_INVALID_DEVICE_REQUEST, "code 0x%lx: 0x%lx\n", Codes[i], Status);
    }

    /* The one request for this device: refused for its input here */
    Status = Control(Handle, FSCTL_INVALIDATE_VOLUMES, Buffer, 1, NULL, 0, &Information);
    ok(Status == STATUS_PRIVILEGE_NOT_HELD || Status == STATUS_INVALID_PARAMETER, "0x%lx\n", Status);
    return Handle;
}

START_TEST(BtrfsRequests)
{
    WCHAR Path[MAX_PATH];
    PUCHAR Pages, Data;
    HANDLE ControlDevice;
    BOOLEAN Enabled;
    ULONG Written, Old;

    if (!FindVolumeOfType())
    {
        skip("No btrfs volume\n");
        return;
    }
    RtlAdjustPrivilege(MANAGE_VOLUME_PRIVILEGE, TRUE, FALSE, &Enabled);

    Pages = VirtualAlloc(NULL, 0x3000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    NoAccess = Pages + 0x1000;
    ReadOnly = Pages + 0x2000;
    VirtualProtect(NoAccess, 0x1000, PAGE_NOACCESS, &Old);
    VirtualProtect(ReadOnly, 0x1000, PAGE_READONLY, &Old);

    wsprintfW(Path, L"\\\\.\\%c:", Drive[0]);
    Volume = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Volume != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    wsprintfW(Path, L"%srequests.bin", Drive);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE && Volume != INVALID_HANDLE_VALUE)
    {
        Data = VirtualAlloc(NULL, CLUSTERS * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        FillMemory(Data, CLUSTERS * 4096, 0x42);
        ok(WriteFile(File, Data, CLUSTERS * 4096, &Written, NULL), "error %lu\n", GetLastError());
        ok(FlushFileBuffers(File), "error %lu\n", GetLastError());

        ControlDevice = TestControlDevice();
        TestRanges(CLUSTERS * 4096);
        TestBuffered();
        TestVolumeHandle();
        TestSetInformation();
        TestLists(ControlDevice);
        TestFindSubvolume();
        if (ControlDevice)
            NtClose(ControlDevice);
        VirtualFree(Data, 0, MEM_RELEASE);
    }
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    if (Volume != INVALID_HANDLE_VALUE)
        CloseHandle(Volume);
    VirtualFree(Pages, 0, MEM_RELEASE);
}

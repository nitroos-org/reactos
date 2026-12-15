/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The read-only ReFS driver on a Windows-made test volume attached after boot
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The tests look for a mounted ReFS volume that carries the test tree \t of the image script (files b<N>.bin with the
 * byte pattern (i * 7 + 3) % 251, dir5000, lvl01..lvl12, a junction, a file symbolic link, a sparse file, a named
 * stream, attribute files) and skip when there is none, so the module runs anywhere.  The disk is attached read-only on
 * the host side; nothing here writes, and every request that would is expected to be refused.
 */

#include <apitest.h>
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <winioctl.h>
#include <ndk/ntndk.h>
#include <stdio.h>
#include <lm.h>

static WCHAR VolumeRoot[4];

/* FileAllInformation as the I/O manager returns it (the user-mode NDK has no FILE_ALL_INFORMATION) */
typedef struct _NT_ALL_INFORMATION
{
    FILE_BASIC_INFORMATION BasicInformation;
    FILE_STANDARD_INFORMATION StandardInformation;
    FILE_INTERNAL_INFORMATION InternalInformation;
    FILE_EA_INFORMATION EaInformation;
    FILE_ACCESS_INFORMATION AccessInformation;
    FILE_POSITION_INFORMATION PositionInformation;
    FILE_MODE_INFORMATION ModeInformation;
    struct { ULONG AlignmentRequirement; } AlignmentInformation;
    FILE_NAME_INFORMATION NameInformation;
} NT_ALL_INFORMATION;

static BOOL FindVolume(void)
{
    WCHAR Letter, Name[MAX_PATH + 1], Fs[MAX_PATH + 1], Probe[32];
    DWORD Serial, Max, Flags;

    if (VolumeRoot[0])
        return TRUE;
    for (Letter = L'D'; Letter <= L'Z'; Letter++)
    {
        _snwprintf(Probe, ARRAYSIZE(Probe), L"%c:\\", Letter);
        if (!GetVolumeInformationW(Probe, Name, ARRAYSIZE(Name), &Serial, &Max, &Flags, Fs, ARRAYSIZE(Fs)) ||
            wcscmp(Fs, L"ReFS"))
            continue;
        _snwprintf(Probe, ARRAYSIZE(Probe), L"%c:\\t\\b4096.bin", Letter);
        if (GetFileAttributesW(Probe) == INVALID_FILE_ATTRIBUTES)
            continue;
        _snwprintf(VolumeRoot, ARRAYSIZE(VolumeRoot), L"%c:\\", Letter);
        return TRUE;
    }
    return FALSE;
}

#define NEED_VOLUME() do { if (!FindVolume()) { skip("no ReFS volume with the test tree is mounted\n"); return; } } while (0)

static PCWSTR Path(PCWSTR Relative)
{
    static WCHAR Buffer[4][MAX_PATH];
    static int Next;
    PWSTR Out = Buffer[Next++ % 4];
    _snwprintf(Out, MAX_PATH, L"%s%s", VolumeRoot, Relative);
    return Out;
}

static BYTE Pattern(SIZE_T Index)
{
    return (BYTE)((Index * 7 + 3) % 251);
}

static HANDLE OpenRead(PCWSTR Relative, DWORD Flags)
{
    return CreateFileW(Path(Relative), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, Flags, NULL);
}

/* Bytes of a file at an offset, compared with the pattern from PatternBase (or with zeros when PatternBase is -1) */
static void CheckBytes(PCWSTR Relative, LONGLONG Offset, DWORD Length, LONGLONG PatternBase)
{
    static BYTE Data[65536];
    HANDLE File = OpenRead(Relative, 0);
    LARGE_INTEGER Position;
    DWORD Done = 0, Bad = 0, i;

    ok(File != INVALID_HANDLE_VALUE, "%ls: open failed, %lu\n", Relative, GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    Position.QuadPart = Offset;
    ok(SetFilePointerEx(File, Position, NULL, FILE_BEGIN), "%ls: seek failed, %lu\n", Relative, GetLastError());
    ok(ReadFile(File, Data, Length, &Done, NULL), "%ls: read failed, %lu\n", Relative, GetLastError());
    ok(Done == Length, "%ls: read %lu bytes at %I64d, expected %lu\n", Relative, Done, Offset, Length);
    for (i = 0; i < Done; i++)
        if (Data[i] != (PatternBase < 0 ? 0 : Pattern((SIZE_T)(PatternBase + i))))
            Bad++;
    ok(Bad == 0, "%ls: %lu bytes differ at %I64d\n", Relative, Bad, Offset);
    CloseHandle(File);
}

static ULONG CountTree(PWSTR Full, SIZE_T Used, ULONG *Directories)
{
    WIN32_FIND_DATAW Found;
    HANDLE Find;
    ULONG Count = 0;

    wcscpy(Full + Used, L"\\*");
    Find = FindFirstFileW(Full, &Found);
    Full[Used] = 0;
    if (Find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
            continue;
        Count++;
        if ((Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            Used + 2 + wcslen(Found.cFileName) < 32000)
        {
            (*Directories)++;
            Full[Used] = L'\\';
            wcscpy(Full + Used + 1, Found.cFileName);
            Count += CountTree(Full, Used + 1 + wcslen(Found.cFileName), Directories);
            Full[Used] = 0;
        }
    } while (FindNextFileW(Find, &Found));
    FindClose(Find);
    return Count;
}

START_TEST(ReFsWalk)
{
    static WCHAR Full[32768];
    WIN32_FIND_DATAW Found;
    ULONG Directories = 0, Count;
    HANDLE Find;

    NEED_VOLUME();
    wcscpy(Full, Path(L"t"));
    /* the manifest of every test image has 5,239 rows below \t; the junction is listed, not followed */
    Count = CountTree(Full, wcslen(Full), &Directories);
    ok(Count == 5239, "%lu entries below \\t, expected 5239\n", Count);
    Directories = 0;
    wcscpy(Full, Path(L"t\\dir5000"));
    Count = CountTree(Full, wcslen(Full), &Directories);
    ok(Count == 5000 && Directories == 0, "dir5000: %lu entries, %lu directories\n", Count, Directories);

    Find = FindFirstFileW(Path(L"t\\junction_to_lvl01"), &Found);
    ok(Find != INVALID_HANDLE_VALUE, "junction not found, %lu\n", GetLastError());
    if (Find != INVALID_HANDLE_VALUE)
    {
        ok((Found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ==
           (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT), "junction attributes %08lx\n", Found.dwFileAttributes);
        ok(Found.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT, "junction tag %08lx\n", Found.dwReserved0);
        FindClose(Find);
    }
    Find = FindFirstFileW(Path(L"t\\symlink_to_b4096.bin"), &Found);
    ok(Find != INVALID_HANDLE_VALUE, "symbolic link not found, %lu\n", GetLastError());
    if (Find != INVALID_HANDLE_VALUE)
    {
        ok((Found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_REPARSE_POINT,
           "symbolic link attributes %08lx\n", Found.dwFileAttributes);
        ok(Found.dwReserved0 == IO_REPARSE_TAG_SYMLINK, "symbolic link tag %08lx\n", Found.dwReserved0);
        FindClose(Find);
    }
    ok(GetFileAttributesW(Path(L"t\\lvl01\\lvl02\\lvl03\\lvl04\\lvl05\\lvl06\\lvl07\\lvl08\\lvl09\\lvl10\\lvl11\\lvl12\\deepest.txt")) !=
       INVALID_FILE_ATTRIBUTES, "deepest.txt not found, %lu\n", GetLastError());
    /* the names are matched as stored: the case-sensitive directory holds Abc.txt */
    ok(GetFileAttributesW(Path(L"t\\casepair\\Abc.txt")) != INVALID_FILE_ATTRIBUTES, "Abc.txt not found, %lu\n", GetLastError());
}

START_TEST(ReFsRead)
{
    static const DWORD Sizes[] = {1, 4095, 4096, 4097, 65535, 65536, 65537};
    WCHAR Name[32];
    HANDLE File;
    LARGE_INTEGER Size;
    DWORD i;

    NEED_VOLUME();
    for (i = 0; i < ARRAYSIZE(Sizes); i++)
    {
        _snwprintf(Name, ARRAYSIZE(Name), L"t\\b%lu.bin", Sizes[i]);
        CheckBytes(Name, 0, min(Sizes[i], 65536), 0);
    }
    CheckBytes(L"t\\b65537.bin", 65536, 1, 65536);
    for (i = 0; i < 200; i += 37)
    {
        _snwprintf(Name, ARRAYSIZE(Name), L"t\\misc\\m%03lu.dat", i);
        if (i)
            CheckBytes(Name, 0, i * 15, 0);
    }
    /* the sparse file: three written ranges of 64 KiB at 1 MiB, 100 MiB and 199 MiB, zeros between them */
    CheckBytes(L"t\\sparse200m.bin", 1 << 20, 65536, 0);
    CheckBytes(L"t\\sparse200m.bin", 100LL << 20, 65536, 0);
    CheckBytes(L"t\\sparse200m.bin", 199LL << 20, 65536, 0);
    CheckBytes(L"t\\sparse200m.bin", 50LL << 20, 65536, -1);
    CheckBytes(L"t\\sparse200m.bin", 0, 65536, -1);
    CheckBytes(L"t\\casepair\\Abc.txt", 0, 13, 0);

    File = OpenRead(L"t\\random5m.bin", 0);
    ok(File != INVALID_HANDLE_VALUE, "random5m.bin: open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        BYTE Byte;
        DWORD Done = 1;
        ok(GetFileSizeEx(File, &Size) && Size.QuadPart == 5242880, "random5m.bin: size %I64d\n", Size.QuadPart);
        Size.QuadPart = 5242880;
        SetFilePointerEx(File, Size, NULL, FILE_BEGIN);
        ok(ReadFile(File, &Byte, 1, &Done, NULL) && Done == 0, "a read at the end gave %lu bytes, %lu\n", Done, GetLastError());
        CloseHandle(File);
    }
}

START_TEST(ReFsMap)
{
    static BYTE Data[65536];
    HANDLE File, Map;
    PBYTE View;
    DWORD Done = 0, Bad = 0, i;

    NEED_VOLUME();
    File = OpenRead(L"t\\b65536.bin", 0);
    ok(File != INVALID_HANDLE_VALUE, "open failed, %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    Map = CreateFileMappingW(File, NULL, PAGE_READONLY, 0, 0, NULL);
    ok(Map != NULL, "mapping failed, %lu\n", GetLastError());
    View = Map ? MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0) : NULL;
    ok(View != NULL, "view failed, %lu\n", GetLastError());
    if (View)
    {
        for (i = 0; i < 65536; i++)
            if (View[i] != Pattern(i))
                Bad++;
        ok(Bad == 0, "%lu mapped bytes differ from the pattern\n", Bad);
        ok(ReadFile(File, Data, sizeof(Data), &Done, NULL) && Done == sizeof(Data), "read beside the view: %lu\n", GetLastError());
        ok(!memcmp(Data, View, sizeof(Data)), "the read and the view differ\n");
        UnmapViewOfFile(View);
    }
    if (Map)
        CloseHandle(Map);
    /* a writable mapping needs a writable handle, which a read-only volume does not give */
    Map = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(Map == NULL, "a writable mapping of a read-only handle was created\n");
    if (Map)
        CloseHandle(Map);
    CloseHandle(File);
}

START_TEST(ReFsInformation)
{
    WCHAR Name[MAX_PATH + 1], Fs[MAX_PATH + 1];
    DWORD Serial = 0, Max = 0, Flags = 0;
    ULARGE_INTEGER Available, Total, Free;
    ULONGLONG Buffer[128];
    NT_ALL_INFORMATION *All = (NT_ALL_INFORMATION *)Buffer;
    FILE_ATTRIBUTE_TAG_INFORMATION Tag;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    HANDLE File;

    NEED_VOLUME();
    ok(GetVolumeInformationW(VolumeRoot, Name, ARRAYSIZE(Name), &Serial, &Max, &Flags, Fs, ARRAYSIZE(Fs)), "%lu\n", GetLastError());
    ok(Flags & FILE_READ_ONLY_VOLUME, "flags %08lx: not read-only\n", Flags);
    ok(!(Flags & FILE_SUPPORTS_HARD_LINKS), "flags %08lx: hard links claimed\n", Flags);
    ok(Flags & FILE_SUPPORTS_REPARSE_POINTS, "flags %08lx: no reparse points\n", Flags);
    ok(Max == 255, "maximum component length %lu\n", Max);
    ok(GetDiskFreeSpaceExW(VolumeRoot, &Available, &Total, &Free), "%lu\n", GetLastError());
    ok(Available.QuadPart == 0 && Free.QuadPart == 0 && Total.QuadPart > 0, "available %I64u free %I64u total %I64u\n",
       Available.QuadPart, Free.QuadPart, Total.QuadPart);

    File = OpenRead(L"t\\b4096.bin", 0);
    ok(File != INVALID_HANDLE_VALUE, "open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        memset(Buffer, 0xCC, sizeof(Buffer));
        Status = NtQueryInformationFile(File, &Io, All, sizeof(Buffer), FileAllInformation);
        ok(Status == STATUS_SUCCESS, "FileAllInformation: %08lx\n", Status);
        if (Status == STATUS_SUCCESS)
        {
            ok(All->StandardInformation.EndOfFile.QuadPart == 4096, "end of file %I64d\n", All->StandardInformation.EndOfFile.QuadPart);
            ok(All->StandardInformation.NumberOfLinks == 1, "links %lu\n", All->StandardInformation.NumberOfLinks);
            ok(!All->StandardInformation.Directory && !All->StandardInformation.DeletePending, "directory or delete pending\n");
            ok(All->EaInformation.EaSize == 0, "EA size %lu\n", All->EaInformation.EaSize);
            ok(All->AccessInformation.AccessFlags != 0xCCCCCCCC, "access flags not filled\n");
            ok(All->ModeInformation.Mode != 0xCCCCCCCC, "mode not filled\n");
            ok(All->AlignmentInformation.AlignmentRequirement != 0xCCCCCCCC, "alignment not filled\n");
            ok(All->NameInformation.FileNameLength == sizeof(L"\\t\\b4096.bin") - sizeof(WCHAR) &&
               !memcmp(All->NameInformation.FileName, L"\\t\\b4096.bin", All->NameInformation.FileNameLength),
               "name %.*ls\n", (int)(All->NameInformation.FileNameLength / 2), All->NameInformation.FileName);
        }
        CloseHandle(File);
    }

    File = OpenRead(L"t\\symlink_to_b4096.bin", FILE_FLAG_OPEN_REPARSE_POINT);
    ok(File != INVALID_HANDLE_VALUE, "symbolic link open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        Status = NtQueryInformationFile(File, &Io, &Tag, sizeof(Tag), FileAttributeTagInformation);
        ok(Status == STATUS_SUCCESS && Tag.ReparseTag == IO_REPARSE_TAG_SYMLINK, "%08lx, tag %08lx\n", Status, Tag.ReparseTag);
        CloseHandle(File);
    }
    File = OpenRead(L"t\\junction_to_lvl01", FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS);
    ok(File != INVALID_HANDLE_VALUE, "junction open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        Status = NtQueryInformationFile(File, &Io, &Tag, sizeof(Tag), FileAttributeTagInformation);
        ok(Status == STATUS_SUCCESS && Tag.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT, "%08lx, tag %08lx\n", Status, Tag.ReparseTag);
        CloseHandle(File);
    }
    ok((GetFileAttributesW(Path(L"t\\attr_rhs.txt")) & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ==
       (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM), "attr_rhs.txt attributes\n");

    /* the named stream is listed with its length */
    File = OpenRead(L"t\\ads.txt", 0);
    ok(File != INVALID_HANDLE_VALUE, "ads.txt open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        PFILE_STREAM_INFORMATION Stream = (PFILE_STREAM_INFORMATION)Buffer;
        BOOL Seen = FALSE;
        Status = NtQueryInformationFile(File, &Io, Buffer, sizeof(Buffer), FileStreamInformation);
        ok(Status == STATUS_SUCCESS, "FileStreamInformation: %08lx\n", Status);
        while (Status == STATUS_SUCCESS)
        {
            if (Stream->StreamNameLength == sizeof(L":extra:$DATA") - sizeof(WCHAR) &&
                !memcmp(Stream->StreamName, L":extra:$DATA", Stream->StreamNameLength))
                Seen = Stream->StreamSize.QuadPart == 13;
            if (!Stream->NextEntryOffset)
                break;
            Stream = (PFILE_STREAM_INFORMATION)((PBYTE)Stream + Stream->NextEntryOffset);
        }
        ok(Seen, "the stream extra of 13 bytes is not listed\n");
        CloseHandle(File);
    }
}

START_TEST(ReFsRefusals)
{
    WCHAR Volume[8];
    BYTE Data[128];
    HANDLE File;
    DWORD Done;
    GET_LENGTH_INFORMATION Length;

    NEED_VOLUME();
    SetLastError(0xdeadbeef);
    File = CreateFileW(Path(L"t\\b1.bin"), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(File == INVALID_HANDLE_VALUE && GetLastError() == ERROR_WRITE_PROTECT, "write open: %p, %lu\n", File, GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    SetLastError(0xdeadbeef);
    File = CreateFileW(Path(L"t\\new.bin"), GENERIC_READ, 0, NULL, CREATE_NEW, 0, NULL);
    ok(File == INVALID_HANDLE_VALUE && GetLastError() == ERROR_WRITE_PROTECT, "create: %p, %lu\n", File, GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    SetLastError(0xdeadbeef);
    ok(!CreateDirectoryW(Path(L"t\\newdir"), NULL) && GetLastError() == ERROR_WRITE_PROTECT, "directory: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!DeleteFileW(Path(L"t\\b1.bin")) && GetLastError() == ERROR_WRITE_PROTECT, "delete: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!SetFileAttributesW(Path(L"t\\b1.bin"), FILE_ATTRIBUTE_HIDDEN) && GetLastError() == ERROR_WRITE_PROTECT,
       "attributes: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!MoveFileW(Path(L"t\\b1.bin"), Path(L"t\\b1-moved.bin")) && GetLastError() == ERROR_WRITE_PROTECT, "move: %lu\n", GetLastError());

    File = OpenRead(L"t\\b4096.bin", 0);
    ok(File != INVALID_HANDLE_VALUE, "open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(File, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &Done, NULL) && GetLastError() == ERROR_WRITE_PROTECT,
           "FSCTL_SET_SPARSE: %lu\n", GetLastError());
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(File, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length), &Done, NULL) &&
           GetLastError() == ERROR_INVALID_PARAMETER, "a device control on a file: %lu\n", GetLastError());
        CloseHandle(File);
    }

    _snwprintf(Volume, ARRAYSIZE(Volume), L"\\\\.\\%c:", VolumeRoot[0]);
    File = CreateFileW(Volume, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "volume open failed, %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        /* read-only queries go down to the disk, an unknown control is refused */
        ok(DeviceIoControl(File, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length), &Done, NULL) &&
           Length.Length.QuadPart > 0, "IOCTL_DISK_GET_LENGTH_INFO: %lu\n", GetLastError());
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(File, FSCTL_GET_NTFS_VOLUME_DATA, NULL, 0, Data, sizeof(Data), &Done, NULL) &&
           GetLastError() == ERROR_INVALID_FUNCTION, "FSCTL_GET_NTFS_VOLUME_DATA: %lu\n", GetLastError());
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(File, FSCTL_MARK_VOLUME_DIRTY, NULL, 0, NULL, 0, &Done, NULL) && GetLastError() == ERROR_WRITE_PROTECT,
           "FSCTL_MARK_VOLUME_DIRTY: %lu\n", GetLastError());
        CloseHandle(File);
    }
}

/* The error of opening the control device (or a name below it) as the user of the token; 0 for success */
static NTSTATUS OpenControl(HANDLE Token, PCWSTR Name)
{
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Status;
    HANDLE File = NULL;
    NTSTATUS Result;

    RtlInitUnicodeString(&Path, Name);
    InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (Token && !ImpersonateLoggedOnUser(Token))
        return 0xdeadbeef;
    Result = NtOpenFile(&File, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Status,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (Token)
        RevertToSelf();
    if (NT_SUCCESS(Result))
        NtClose(File);
    return Result;
}

/* Makes sure the driver is loaded: it loads when the first ReFS volume is seen, and a started service loads it too */
static BOOL DriverLoaded(void)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS State;
    BOOL Loaded = FALSE;

    if (NT_SUCCESS(OpenControl(NULL, L"\\ReFS")))
        return TRUE;
    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return FALSE;
    Service = OpenServiceW(Manager, L"ReFS", SERVICE_START | SERVICE_QUERY_STATUS);
    if (Service)
    {
        if (StartServiceW(Service, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
            Loaded = NT_SUCCESS(OpenControl(NULL, L"\\ReFS"));
        else if (QueryServiceStatus(Service, &State))
            trace("ReFS service start failed, %lu\n", GetLastError());
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Loaded;
}

/* Needs no ReFS disk, only the installed driver: only SYSTEM and the administrators may open the control device */
START_TEST(ReFsControlDevice)
{
    static const WCHAR UserName[] = L"refsapitest1";
    static const WCHAR Password[] = L"Refs-Api-Test-1!";
    USER_INFO_1 Info;
    DWORD Parameter = 0;
    HANDLE Token = NULL;
    NTSTATUS Status;

    if (!DriverLoaded())
    {
        skip("the ReFS driver is not installed\n");
        return;
    }
    Status = OpenControl(NULL, L"\\ReFS");
    ok(NT_SUCCESS(Status), "the control device as administrator: 0x%08lx\n", Status);
    Status = OpenControl(NULL, L"\\ReFS\\x");
    ok(Status != STATUS_ACCESS_DENIED, "a name below the control device as administrator: 0x%08lx\n", Status);

    NetUserDel(NULL, UserName);
    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (PWSTR)UserName;
    Info.usri1_password = (PWSTR)Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    if (NetUserAdd(NULL, 1, (PBYTE)&Info, &Parameter) != NERR_Success)
    {
        skip("cannot add a standard user\n");
        return;
    }
    if (!LogonUserW((PWSTR)UserName, (PWSTR)L".", (PWSTR)Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
        skip("cannot log on the standard user, %lu\n", GetLastError());
    else
    {
        Status = OpenControl(Token, L"\\ReFS");
        ok(Status == STATUS_ACCESS_DENIED, "the control device as a standard user: 0x%08lx\n", Status);
        Status = OpenControl(Token, L"\\ReFS\\x");
        ok(Status == STATUS_ACCESS_DENIED, "a name below the control device as a standard user: 0x%08lx\n", Status);
        CloseHandle(Token);
    }
    NetUserDel(NULL, UserName);
}

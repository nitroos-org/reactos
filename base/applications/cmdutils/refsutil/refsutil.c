/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include "port.h"
#include "core/refs_stream.h"
#include "core/refs_sha256.h"
#include "core/refs_reparse.h"

void *refs_alloc(size_t Size) { return malloc(Size); }
void *refs_zalloc(size_t Size) { return calloc(1, Size); }
void refs_free(void *Pointer) { free(Pointer); }

void refs_log(enum refs_log_level Level, const char *Format, ...)
{
    va_list Args;
    if (Level > REFS_LOG_WARN)
        return;
    va_start(Args, Format);
    vfprintf(stderr, Format, Args);
    va_end(Args);
    fputc('\n', stderr);
}

void refs_log_ratelimited(enum refs_log_level Level, const char *Format, ...) {}

typedef struct
{
    HANDLE File;
    DWORD Sector;
    BYTE *Bounce;
} REFS_INPUT;

static int ReadDevice(struct refs_dev *Device, u64 Offset, void *Buffer, size_t Length)
{
    REFS_INPUT *Input = Device->priv;
    while (Length)
    {
        DWORD Skip = Offset % Input->Sector;
        DWORD Take = min(Length, 65536 - Skip), Done;
        DWORD Bytes = (Skip + Take + Input->Sector - 1) / Input->Sector * Input->Sector;
        LARGE_INTEGER Position;
        Position.QuadPart = Offset - Skip;
        if (!SetFilePointerEx(Input->File, Position, NULL, FILE_BEGIN) ||
            !ReadFile(Input->File, Input->Bounce, Bytes, &Done, NULL) || Done != Bytes)
            return -EIO;
        memcpy(Buffer, Input->Bounce + Skip, Take);
        Buffer = (BYTE *)Buffer + Take;
        Length -= Take;
        Offset += Take;
    }
    return 0;
}

typedef struct
{
    struct refs_ns *Namespace;
    WCHAR Path[32768];
    unsigned int Used, Depth, Count;
    const WCHAR *Destination;
    BYTE Data[65536];
    char Utf8[131072];
} WALK;

static int Extract(WALK *Walk, const struct refs_entry *Entry)
{
    struct refs_stream *Stream;
    struct refs_sha256 Hash;
    BYTE Digest[32];
    char Hex[65];
    WCHAR Name[MAX_PATH];
    HANDLE File;
    u64 Offset = 0;
    int Error = refs_stream_open(Walk->Namespace, Entry, REFS_S_DATA, NULL, 0, &Stream);
    if (Error)
        return Error;
    swprintf(Name, ARRAY_SIZE(Name), L"%ls\\%08u.bin", Walk->Destination, Walk->Count);
    File = CreateFileW(Name, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        refs_stream_close(Stream);
        return -EIO;
    }
    refs_sha256_init(&Hash);
    while (Offset < Entry->rec.size)
    {
        u32 Done, Take = min(Entry->rec.size - Offset, sizeof(Walk->Data));
        DWORD Written;
        Error = refs_stream_read(Stream, Offset, Walk->Data, Take, &Done);
        if (Error || Done != Take || !WriteFile(File, Walk->Data, Done, &Written, NULL) || Written != Done)
        {
            Error = -EIO;
            break;
        }
        refs_sha256_update(&Hash, Walk->Data, Done);
        Offset += Done;
    }
    refs_stream_close(Stream);
    if (!CloseHandle(File))
        Error = -EIO;
    if (Error)
        DeleteFileW(Name);
    else
    {
        refs_sha256_final(&Hash, Digest);
        refs_sha256_hex(Digest, Hex);
        printf("SHA256 %08u %s %s\n", Walk->Count, Hex, Walk->Utf8);
    }
    return Error;
}

static int Visit(void *Context, const struct refs_entry *Entry)
{
    WALK *Walk = Context;
    unsigned int Saved = Walk->Used;
    int Error = Entry->rec_err;
    if (Error)
        return Error;
    if (Walk->Depth >= 64 || Walk->Used + Entry->name_len + 2 > ARRAY_SIZE(Walk->Path) ||
        ++Walk->Count > 10000000)
        return -ELOOP;
    if (Saved)
        Walk->Path[Walk->Used++] = '/';
    memcpy(Walk->Path + Walk->Used, Entry->name, Entry->name_len * 2);
    Walk->Used += Entry->name_len;
    Walk->Path[Walk->Used] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, Walk->Path, -1, Walk->Utf8, sizeof(Walk->Utf8), NULL, NULL))
        return -EINVAL;
    printf("%c %I64u %s\n", Entry->is_dir ? 'D' : 'F', (ULONGLONG)Entry->rec.size, Walk->Utf8);
    if (Entry->is_dir)
    {
        Walk->Depth++;
        Error = refs_ns_list(Walk->Namespace, Entry->dir_id, REFS_NS_INFO, Visit, Walk);
        Walk->Depth--;
    }
    else if (Walk->Destination)
        Error = Extract(Walk, Entry);
    Walk->Used = Saved;
    return Error;
}

/*
 * manifest: one CSV row per file and directory below a starting directory, in the columns of a manifest that
 * PowerShell writes on Windows (Get-ChildItem -Force, Export-Csv): path relative to the start, type, size, attributes,
 * creation/write/access times (100 ns), reparse tag, SHA-256 of the data (files that are no reparse point) and the
 * named streams as name=length;...  A reparse point is listed and not followed.  Two sources give the same rows:
 * an image or device read through the core (the on-disk truth), or a directory of a mounted volume read through the
 * Win32 API (what the file system driver answers), so either can be compared with the Windows manifest.
 */
static void CsvField(const char *Text, BOOL Last)
{
    putchar('"');
    for (; *Text; Text++)
    {
        if (*Text == '"')
            putchar('"');
        putchar(*Text);
    }
    putchar('"');
    putchar(Last ? '\n' : ',');
}

static void CsvRow(const WCHAR *Path, BOOL Directory, ULONGLONG Size, DWORD Attributes, ULONGLONG Created,
                   ULONGLONG Written, ULONGLONG Accessed, DWORD Tag, const char *Hash, const char *Streams)
{
    static char Utf8[131072];
    char Number[32];
    WideCharToMultiByte(CP_UTF8, 0, Path, -1, Utf8, sizeof(Utf8), NULL, NULL);
    CsvField(Utf8, FALSE);
    CsvField(Directory ? "dir" : "file", FALSE);
    sprintf(Number, "%I64u", Directory ? 0 : Size);
    CsvField(Number, FALSE);
    sprintf(Number, "%lu", Attributes);
    CsvField(Number, FALSE);
    sprintf(Number, "%I64u", Created);
    CsvField(Number, FALSE);
    sprintf(Number, "%I64u", Written);
    CsvField(Number, FALSE);
    sprintf(Number, "%I64u", Accessed);
    CsvField(Number, FALSE);
    if (Tag)
        sprintf(Number, "0x%08lx", Tag);
    else
        Number[0] = 0;
    CsvField(Number, FALSE);
    CsvField(Hash, FALSE);
    CsvField(Streams, TRUE);
}

static void HashHex(struct refs_sha256 *Hash, char *Hex)
{
    BYTE Digest[32];
    char *Out;
    refs_sha256_final(Hash, Digest);
    refs_sha256_hex(Digest, Hex);
    for (Out = Hex; *Out; Out++)
        if (*Out >= 'a' && *Out <= 'f')
            *Out -= 'a' - 'A';
}

typedef struct
{
    char *Text;
    size_t Size;
    struct refs_ns *Namespace;
    const struct refs_entry *Entry;
} STREAM_TEXT;

static void StreamAppend(STREAM_TEXT *Text, const WCHAR *Name, ULONG Units, ULONGLONG Length)
{
    char Utf8[1024];
    size_t Used = strlen(Text->Text);
    int Bytes = WideCharToMultiByte(CP_UTF8, 0, Name, Units, Utf8, sizeof(Utf8) - 1, NULL, NULL);
    Utf8[Bytes > 0 ? Bytes : 0] = 0;
    _snprintf(Text->Text + Used, Text->Size - Used, "%s%s=%I64u", Used ? ";" : "", Utf8, Length);
    Text->Text[Text->Size - 1] = 0;
}

static int CoreStream(void *Context, const struct refs_stream_ent *Stream)
{
    if (!Stream->snapshot && Stream->name_len)
        StreamAppend(Context, (const WCHAR *)Stream->name, Stream->name_len, Stream->size);
    return 0;
}

typedef struct
{
    struct refs_ns *Namespace;
    WCHAR Path[32768];
    unsigned int Used, Depth, Count;
    BYTE Data[65536];
} MANIFEST;

static int CoreHash(MANIFEST *Walk, const struct refs_entry *Entry, char *Hex)
{
    struct refs_stream *Stream;
    struct refs_sha256 Hash;
    u64 Offset = 0;
    int Error = refs_stream_open(Walk->Namespace, Entry, REFS_S_DATA, NULL, 0, &Stream);
    if (Error)
        return Error;
    refs_sha256_init(&Hash);
    while (!Error && Offset < Entry->rec.size)
    {
        u32 Done, Take = min(Entry->rec.size - Offset, sizeof(Walk->Data));
        Error = refs_stream_read(Stream, Offset, Walk->Data, Take, &Done);
        if (!Error && Done != Take)
            Error = -EIO;
        if (!Error)
            refs_sha256_update(&Hash, Walk->Data, Done);
        Offset += Take;
    }
    refs_stream_close(Stream);
    if (!Error)
        HashHex(&Hash, Hex);
    return Error;
}

static int CoreRow(void *Context, const struct refs_entry *Entry)
{
    MANIFEST *Walk = Context;
    unsigned int Saved = Walk->Used;
    BOOL Reparse = (Entry->rec.attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    char Hex[65] = "", Streams[4096] = "";
    STREAM_TEXT Text = {Streams, sizeof(Streams)};
    int Error = Entry->rec_err;
    if (Error)
        return Error;
    if (Walk->Depth >= 64 || Walk->Used + Entry->name_len + 2 > ARRAY_SIZE(Walk->Path) || ++Walk->Count > 10000000)
        return -ELOOP;
    if (Saved)
        Walk->Path[Walk->Used++] = '\\';
    memcpy(Walk->Path + Walk->Used, Entry->name, Entry->name_len * 2);
    Walk->Used += Entry->name_len;
    Walk->Path[Walk->Used] = 0;
    if (!Entry->is_dir && !Reparse)
    {
        Error = CoreHash(Walk, Entry, Hex);
        if (!Error)
            Error = refs_stream_list(Walk->Namespace, Entry, CoreStream, &Text);
    }
    if (!Error)
        CsvRow(Walk->Path, Entry->is_dir, Entry->rec.size, Entry->rec.attributes, Entry->rec.t.creation,
               Entry->rec.t.write, Entry->rec.t.access, Reparse ? refs_entry_tag(Entry) : 0, Hex, Streams);
    if (!Error && Entry->is_dir && !Reparse)
    {
        Walk->Depth++;
        Error = refs_ns_list(Walk->Namespace, Entry->dir_id, REFS_NS_INFO, CoreRow, Walk);
        Walk->Depth--;
    }
    Walk->Used = Saved;
    return Error;
}

/* The start directory of a core walk: each component of Start looked up from the root */
typedef struct
{
    const WCHAR *Name;
    size_t Units;
    u64 Found;
} FIND_DIR;

static int CoreFind(void *Context, const struct refs_entry *Entry)
{
    FIND_DIR *Find = Context;
    if (Entry->is_dir && Entry->name_len == Find->Units && !memcmp(Entry->name, Find->Name, Find->Units * 2))
    {
        Find->Found = Entry->dir_id;
        return REFS_ITER_STOP;
    }
    return 0;
}

static int CoreManifest(struct refs_ns *Namespace, const WCHAR *Start)
{
    static MANIFEST Walk;
    u64 Directory = REFS_NS_ROOT;
    int Error;
    while (*Start)
    {
        FIND_DIR Find = {Start, wcscspn(Start, L"\\"), 0};
        if (!Find.Units)
        {
            Start++;
            continue;
        }
        Error = refs_ns_list(Namespace, Directory, REFS_NS_INFO, CoreFind, &Find);
        if (Error < 0)
            return Error;
        if (!Find.Found)
            return -ENOENT;
        Directory = Find.Found;
        Start += Find.Units;
    }
    Walk.Namespace = Namespace;
    return refs_ns_list(Namespace, Directory, REFS_NS_INFO, CoreRow, &Walk);
}

static const char ManifestHeader[] =
    "\"Path\",\"Type\",\"Size\",\"Attributes\",\"Created\",\"Written\",\"Accessed\",\"ReparseTag\",\"SHA256\",\"Streams\"\n";

typedef LONG (NTAPI *QUERY_FILE)(HANDLE, PVOID, PVOID, ULONG, ULONG);

static BOOL MountedFile(const WCHAR *Full, char *Hex, STREAM_TEXT *Text, BYTE *Data)
{
    static BYTE Info[65536];
    static QUERY_FILE Query;
    struct refs_sha256 Hash;
    ULONG_PTR Status[2];
    DWORD Done, Failure = 0;
    ULONG Offset = 0;
    LONG Queried;
    HANDLE File = CreateFileW(Full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        sprintf(Hex, "ERROR-%lu", GetLastError());
        return FALSE;
    }
    refs_sha256_init(&Hash);
    /* a failed read is an error of the file, never its end: the row says so instead of hashing what came before */
    for (;;)
    {
        if (!ReadFile(File, Data, 65536, &Done, NULL))
        {
            Failure = GetLastError();
            break;
        }
        if (!Done)
            break;
        refs_sha256_update(&Hash, Data, Done);
    }
    if (Failure)
        sprintf(Hex, "ERROR-%lu", Failure);
    else
        HashHex(&Hash, Hex);
    if (!Query)
        Query = (QUERY_FILE)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile");
    /* FileStreamInformation (22): the named data streams, ":name:$DATA"; a failed query is reported, not an empty list */
    Queried = Query ? Query(File, Status, Info, sizeof(Info), 22) : 0;
    if (Queried < 0)
    {
        _snprintf(Text->Text, Text->Size, "ERROR-0x%08lX", (unsigned long)Queried);
        Text->Text[Text->Size - 1] = 0;
        if (!Failure)
            Failure = ERROR_FILE_CORRUPT;
    }
    else if (Query)
    {
        for (;;)
        {
            ULONG Next = *(ULONG *)(Info + Offset), Bytes = *(ULONG *)(Info + Offset + 4);
            const WCHAR *Name = (const WCHAR *)(Info + Offset + 24);
            ULONG Units = Bytes / 2;
            if (Units > 7 && !wcsncmp(Name + Units - 6, L":$DATA", 6))
                StreamAppend(Text, Name + 1, Units - 7, *(ULONGLONG *)(Info + Offset + 8));
            if (!Next)
                break;
            Offset += Next;
        }
    }
    CloseHandle(File);
    if (Failure)
    {
        SetLastError(Failure);
        return FALSE;
    }
    return TRUE;
}

/* Directories below the root that could not be listed because of Win32 error 5 (System Volume Information on a volume made
 * by Windows is one). The class is the error code only: a volume that another handle holds locked fails every listing with
 * error 5 too, which is why the root directory given on the command line is never counted, it is a failure. */
static ULONG DeniedDirectories;

static BOOL MountedManifest(WCHAR *Full, size_t Root, BYTE *Data)
{
    WIN32_FIND_DATAW Found;
    size_t Used = wcslen(Full);
    HANDLE Find;
    DWORD Error;
    BOOL Ok = TRUE;
    if (Used + 3 > 32768)
        return FALSE;
    wcscpy(Full + Used, L"\\*");
    Find = FindFirstFileW(Full, &Found);
    Error = GetLastError();
    Full[Used] = 0;
    if (Find == INVALID_HANDLE_VALUE)
    {
        if (Error == ERROR_FILE_NOT_FOUND)
            return TRUE;
        fprintf(stderr, "refsutil: cannot list %ls (%lu)\n", Full, Error);
        if (Error == ERROR_ACCESS_DENIED && Used != Root)
        {
            /* counted, and said once at the end: it is not a failed read */
            DeniedDirectories++;
            return TRUE;
        }
        return FALSE;
    }
    do
    {
        BOOL Directory = (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        BOOL Reparse = (Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        char Hex[65] = "", Streams[4096] = "";
        STREAM_TEXT Text = {Streams, sizeof(Streams)};
        if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
            continue;
        if (Used + 2 + wcslen(Found.cFileName) >= 32768)
        {
            FindClose(Find);
            return FALSE;
        }
        Full[Used] = '\\';
        wcscpy(Full + Used + 1, Found.cFileName);
        if (!Directory && !Reparse && !MountedFile(Full, Hex, &Text, Data))
        {
            fprintf(stderr, "refsutil: cannot read %ls (%lu)\n", Full, GetLastError());
            Ok = FALSE;
        }
        CsvRow(Full + Root + 1, Directory, ((ULONGLONG)Found.nFileSizeHigh << 32) | Found.nFileSizeLow, Found.dwFileAttributes,
               *(ULONGLONG *)&Found.ftCreationTime, *(ULONGLONG *)&Found.ftLastWriteTime,
               *(ULONGLONG *)&Found.ftLastAccessTime, Reparse ? Found.dwReserved0 : 0, Hex, Streams);
        if (Directory && !Reparse && !MountedManifest(Full, Root, Data))
            Ok = FALSE;
        Full[Used] = 0;
    } while (FindNextFileW(Find, &Found));
    /* a listing that stops on an error is reported: only ERROR_NO_MORE_FILES is its end */
    if (GetLastError() != ERROR_NO_MORE_FILES)
    {
        fprintf(stderr, "refsutil: cannot list all of %ls (%lu)\n", Full, GetLastError());
        Ok = FALSE;
    }
    FindClose(Find);
    return Ok;
}

int wmain(int Argc, WCHAR **Argv)
{
    static const struct refs_dev_ops Ops = {ReadDevice, NULL};
    static WALK Walk;
    REFS_INPUT Input = {INVALID_HANDLE_VALUE, 1, NULL};
    struct refs_dev Device = {&Ops, &Input, 0};
    struct refs_volume *Volume = NULL;
    LARGE_INTEGER Size;
    DISK_GEOMETRY Geometry;
    DWORD Done;
    int Error = -EIO;
    BOOL Manifest = (Argc == 3 || Argc == 4) && !wcscmp(Argv[1], L"manifest");
    DWORD Kind;

    if (!((Argc == 3 && (!wcscmp(Argv[1], L"info") || !wcscmp(Argv[1], L"list"))) || Manifest ||
          (Argc == 4 && !wcscmp(Argv[1], L"extract") && wcslen(Argv[3]) < MAX_PATH - 20)))
    {
        fprintf(stderr, "refsutil info|list IMAGE, refsutil extract IMAGE NEW-DIRECTORY,\n"
                        "or refsutil manifest IMAGE [DIRECTORY-IN-IMAGE] | refsutil manifest MOUNTED-DIRECTORY\n");
        return 2;
    }
    Kind = GetFileAttributesW(Argv[2]);
    if (Manifest && Kind != INVALID_FILE_ATTRIBUTES && (Kind & FILE_ATTRIBUTE_DIRECTORY) && wcsncmp(Argv[2], L"\\\\.\\", 4))
    {
        static WCHAR Full[32768];
        static BYTE Data[65536];
        if (Argc != 3 || wcslen(Argv[2]) >= 32000)
            return 2;
        wcscpy(Full, Argv[2]);
        while (wcslen(Full) > 3 && Full[wcslen(Full) - 1] == '\\')
            Full[wcslen(Full) - 1] = 0;
        fputs(ManifestHeader, stdout);
        Kind = !MountedManifest(Full, wcslen(Full), Data);
        if (DeniedDirectories)
            fprintf(stderr, "refsutil: %lu directories not listed: access denied\n", DeniedDirectories);
        return Kind;
    }
#ifdef REFS_FIXTURE
    refs_vbr_any_container_size = true;
#endif
    Input.File = CreateFileW(Argv[2], GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Input.File == INVALID_HANDLE_VALUE)
        goto Exit;
    if (DeviceIoControl(Input.File, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry), &Done, NULL))
    {
        Input.Sector = Geometry.BytesPerSector;
        if ((Input.Sector != 512 && Input.Sector != 4096) ||
            !DeviceIoControl(Input.File, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Size, sizeof(Size), &Done, NULL))
            goto Exit;
    }
    else if (!GetFileSizeEx(Input.File, &Size))
        goto Exit;
    Device.size = Size.QuadPart;
    Input.Bounce = VirtualAlloc(NULL, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Input.Bounce)
        goto Exit;
    Error = refs_volume_open(&Device, NULL, &Volume);
    if (Error)
        goto Exit;
    fprintf(Manifest ? stderr : stdout, "ReFS %u.%u cluster=%u checkpoint=%I64u (read-only, no log replay)\n",
           Volume->vbr.major, Volume->vbr.minor, Volume->vbr.cluster_size, (ULONGLONG)Volume->ck.clock);
    if (!wcscmp(Argv[1], L"info"))
        goto Exit;
    Error = refs_ns_open(Volume, &Walk.Namespace);
    if (!Error && Manifest)
    {
        fputs(ManifestHeader, stdout);
        Error = CoreManifest(Walk.Namespace, Argc == 4 ? Argv[3] : L"");
        goto Exit;
    }
    if (!Error && Argc == 4)
    {
        Walk.Destination = Argv[3];
        if (!CreateDirectoryW(Argv[3], NULL))
            Error = -EIO;
    }
    if (!Error)
        Error = refs_ns_list(Walk.Namespace, REFS_NS_ROOT, REFS_NS_INFO, Visit, &Walk);
Exit:
    if (Error)
        fprintf(stderr, "refsutil: error %d (last Win32 error %lu)\n", Error, GetLastError());
    refs_ns_close(Walk.Namespace);
    refs_volume_close(Volume);
    if (Input.Bounce)
        VirtualFree(Input.Bounce, 0, MEM_RELEASE);
    if (Input.File != INVALID_HANDLE_VALUE)
        CloseHandle(Input.File);
    return Error != 0;
}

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

    if (!((Argc == 3 && (!wcscmp(Argv[1], L"info") || !wcscmp(Argv[1], L"list"))) ||
          (Argc == 4 && !wcscmp(Argv[1], L"extract") && wcslen(Argv[3]) < MAX_PATH - 20)))
    {
        fprintf(stderr, "refsutil info|list IMAGE, or refsutil extract IMAGE NEW-DIRECTORY\n");
        return 2;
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
    printf("ReFS %u.%u cluster=%u checkpoint=%I64u (read-only, no log replay)\n",
           Volume->vbr.major, Volume->vbr.minor, Volume->vbr.cluster_size, (ULONGLONG)Volume->ck.clock);
    if (!wcscmp(Argv[1], L"info"))
        goto Exit;
    Error = refs_ns_open(Volume, &Walk.Namespace);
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

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mounting an ISO image as a virtual CD drive through the virtual disk API
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The images are built here (ISO 9660 level 1 with one file), so the test needs no files. The
 * API rows follow the public documentation of OpenVirtualDisk, AttachVirtualDisk and
 * DetachVirtualDisk; what the documentation leaves open is not tested.
 */

#include <apitest.h>
#include <winbase.h>
#include <winioctl.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <initguid.h>
#include <virtdisk.h>
#include <sddl.h>
#include <aclapi.h>
#include <shlobj.h>
#include <vcdioctl.h>
#include <dbt.h>

#define SECTOR 2048
#define LBA_PT_L 18
#define LBA_PT_M 19
#define LBA_ROOT 20
#define LBA_FILE 21
#define FILE_SIZE 300000
#define TEST_NAME "HELLO.TXT"

static void Put733(BYTE *p, DWORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24);
    p[4] = (BYTE)(v >> 24); p[5] = (BYTE)(v >> 16); p[6] = (BYTE)(v >> 8); p[7] = (BYTE)v;
}

static void Put723(BYTE *p, WORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v;
}

/* One directory record, returns its length */
static DWORD PutRecord(BYTE *p, DWORD Lba, DWORD Size, BYTE Flags, const char *Name, DWORD NameLen)
{
    DWORD Len = 33 + NameLen;

    if (Len & 1)
        Len++;
    memset(p, 0, Len);
    p[0] = (BYTE)Len;
    Put733(p + 2, Lba);
    Put733(p + 10, Size);
    p[18] = 126; p[19] = 1; p[20] = 1;
    p[25] = Flags;
    Put723(p + 28, 1);
    p[32] = (BYTE)NameLen;
    memcpy(p + 33, Name, NameLen);
    return Len;
}

static BYTE PatternAt(DWORD Offset)
{
    return (BYTE)(Offset * 7 + 13);
}

/* A valid image: a PVD, a root directory and TEST_NAME with a known pattern */
static BYTE *BuildIso(DWORD *pSize)
{
    DWORD Sectors = LBA_FILE + (FILE_SIZE + SECTOR - 1) / SECTOR + 2;
    BYTE *Iso = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Sectors * SECTOR);
    BYTE *Pvd, *Dir, *Pt;
    DWORD i, Off;

    if (Iso == NULL)
        return NULL;

    Pvd = Iso + 16 * SECTOR;
    Pvd[0] = 1; memcpy(Pvd + 1, "CD001", 5); Pvd[6] = 1;
    memset(Pvd + 8, ' ', 64);
    memcpy(Pvd + 40, "NITROTEST", 9);
    Put733(Pvd + 80, Sectors);
    Put723(Pvd + 120, 1);
    Put723(Pvd + 124, 1);
    Put723(Pvd + 128, SECTOR);
    Put733(Pvd + 132, 10);
    *(DWORD *)(Pvd + 140) = LBA_PT_L;
    Pvd[148] = 0; Pvd[149] = 0; Pvd[150] = 0; Pvd[151] = LBA_PT_M;
    PutRecord(Pvd + 156, LBA_ROOT, SECTOR, 2, "\0", 1);
    Pvd[156] = 34;
    memset(Pvd + 190, ' ', 813 - 190);
    for (i = 0; i < 4; i++)
    {
        memset(Pvd + 813 + i * 17, '0', 16);
    }
    memcpy(Pvd + 813, "2026010100000000", 16);
    memcpy(Pvd + 830, "2026010100000000", 16);
    Pvd[881] = 1;

    Iso[17 * SECTOR] = 255; memcpy(Iso + 17 * SECTOR + 1, "CD001", 5); Iso[17 * SECTOR + 6] = 1;

    /* Path tables: the root only */
    Pt = Iso + LBA_PT_L * SECTOR;
    Pt[0] = 1; *(DWORD *)(Pt + 2) = LBA_ROOT; Pt[6] = 1; Pt[7] = 0;
    Pt = Iso + LBA_PT_M * SECTOR;
    Pt[0] = 1; Pt[2] = 0; Pt[3] = 0; Pt[4] = 0; Pt[5] = LBA_ROOT; Pt[6] = 0; Pt[7] = 1;

    Dir = Iso + LBA_ROOT * SECTOR;
    Off = PutRecord(Dir, LBA_ROOT, SECTOR, 2, "\0", 1);
    Off += PutRecord(Dir + Off, LBA_ROOT, SECTOR, 2, "\1", 1);
    PutRecord(Dir + Off, LBA_FILE, FILE_SIZE, 0, TEST_NAME ";1", sizeof(TEST_NAME ";1") - 1);

    for (i = 0; i < FILE_SIZE; i++)
        Iso[LBA_FILE * SECTOR + i] = PatternAt(i);

    *pSize = Sectors * SECTOR;
    return Iso;
}

static BOOL WriteImage(const BYTE *Data, DWORD Size, WCHAR *Path)
{
    WCHAR Dir[MAX_PATH];
    HANDLE File;
    DWORD Written;

    GetTempPathW(MAX_PATH, Dir);
    if (!GetTempFileNameW(Dir, L"vdk", 0, Path))
        return FALSE;
    /* The name has to end in .iso only for the automatic type, the tests give the type */
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!WriteFile(File, Data, Size, &Written, NULL) || Written != Size)
    {
        CloseHandle(File);
        return FALSE;
    }
    CloseHandle(File);
    return TRUE;
}

static DWORD OpenIso(PCWSTR Path, PHANDLE Disk)
{
    VIRTUAL_STORAGE_TYPE Type;

    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
    return OpenVirtualDisk(&Type, Path, VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO |
                           VIRTUAL_DISK_ACCESS_DETACH, OPEN_VIRTUAL_DISK_FLAG_NONE, NULL, Disk);
}

static DWORD AttachPermanent(HANDLE Disk)
{
    return AttachVirtualDisk(Disk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY |
                             ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME, 0, NULL, NULL);
}

static WCHAR DriveOf(HANDLE Disk)
{
    WCHAR Path[16];
    ULONG Size = sizeof(Path);

    if (GetVirtualDiskPhysicalPath(Disk, &Size, Path) != ERROR_SUCCESS)
        return 0;
    return Path[4];
}

static BOOL DriveExists(WCHAR Letter)
{
    WCHAR Root[4] = { Letter, L':', L'\\', 0 };

    return GetDriveTypeW(Root) == DRIVE_CDROM;
}

/* Reads TEST_NAME from the drive and compares it to the pattern; returns the number of bytes that matched or -1 */
static LONG ReadAndCheck(WCHAR Letter)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;
    BYTE Buffer[8192];
    DWORD Read, Total = 0, i;

    wsprintfW(Path, L"%c:\\" L"HELLO.TXT", Letter);
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        trace("open of %S failed, error %lu\n", Path, GetLastError());
        return -1;
    }
    while (ReadFile(File, Buffer, sizeof(Buffer), &Read, NULL) && Read != 0)
    {
        for (i = 0; i < Read; i++)
        {
            if (Buffer[i] != PatternAt(Total + i))
            {
                CloseHandle(File);
                return -2;
            }
        }
        Total += Read;
    }
    CloseHandle(File);
    return (LONG)Total;
}

START_TEST(OpenValidation)
{
    VIRTUAL_STORAGE_TYPE Type;
    HANDLE Disk = INVALID_HANDLE_VALUE;
    WCHAR Path[MAX_PATH];
    BYTE *Iso;
    DWORD Size, Error;
    OPEN_VIRTUAL_DISK_PARAMETERS Params;

    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;

    /* CreateVirtualDisk is exported and says "not supported" (no virtual disk provider of a hypervisor platform here); NULL pointers are invalid */
    {
        CREATE_VIRTUAL_DISK_PARAMETERS Create;
        HANDLE Made = NULL;
        VIRTUAL_STORAGE_TYPE Vhdx = { VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT };

        ZeroMemory(&Create, sizeof(Create));
        Create.Version = CREATE_VIRTUAL_DISK_VERSION_1;
        Create.Version1.MaximumSize = 64 * 1024 * 1024;
        Error = CreateVirtualDisk(&Vhdx, L"x.vhdx", 0, NULL, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &Create, NULL, &Made);
        ok_dec(Error, ERROR_NOT_SUPPORTED);
        ok(Made == INVALID_HANDLE_VALUE, "the handle is %p\n", Made);
        Error = CreateVirtualDisk(NULL, L"x.vhdx", 0, NULL, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &Create, NULL, &Made);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
        Error = CreateVirtualDisk(&Vhdx, L"x.vhdx", 0, NULL, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &Create, NULL, NULL);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
    }

    /* NULL pointers and bad masks, flags and versions: ERROR_INVALID_PARAMETER (documented) */
    Error = OpenVirtualDisk(NULL, L"x.iso", VIRTUAL_DISK_ACCESS_ATTACH_RO, 0, NULL, &Disk);
    ok_dec(Error, ERROR_INVALID_PARAMETER);
    Error = OpenVirtualDisk(&Type, NULL, VIRTUAL_DISK_ACCESS_ATTACH_RO, 0, NULL, &Disk);
    ok_dec(Error, ERROR_INVALID_PARAMETER);
    Error = OpenVirtualDisk(&Type, L"x.iso", 0x80000000, 0, NULL, &Disk);
    ok_dec(Error, ERROR_INVALID_PARAMETER);
    Error = OpenVirtualDisk(&Type, L"x.iso", VIRTUAL_DISK_ACCESS_ATTACH_RO, 0x100, NULL, &Disk);
    ok_dec(Error, ERROR_INVALID_PARAMETER);
    ZeroMemory(&Params, sizeof(Params));
    Params.Version = (OPEN_VIRTUAL_DISK_VERSION)7;
    Error = OpenVirtualDisk(&Type, L"x.iso", VIRTUAL_DISK_ACCESS_ATTACH_RO, 0, &Params, &Disk);
    ok_dec(Error, ERROR_INVALID_PARAMETER);

    /* A file that is not there */
    Error = OpenVirtualDisk(&Type, L"C:\\no\\such\\file.iso", VIRTUAL_DISK_ACCESS_ATTACH_RO, 0, NULL, &Disk);
    ok(Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND, "missing file: %lu\n", Error);

    /* Another type has no provider */
    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_VHDX;
    Error = OpenVirtualDisk(&Type, L"x.vhdx", VIRTUAL_DISK_ACCESS_ATTACH_RO, 0, NULL, &Disk);
    ok_hex(Error, 0xC03A0014);
    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    /* A valid image opens and the handle closes */
    Disk = NULL;
    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    ok(Disk != NULL && Disk != INVALID_HANDLE_VALUE, "handle %p\n", Disk);
    if (Error == ERROR_SUCCESS)
    {
        HANDLE Second = NULL;
        HANDLE Writer;

        /* The file cannot be changed while it is open as a virtual disk */
        Writer = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(Writer == INVALID_HANDLE_VALUE, "the image was opened for writing\n");
        if (Writer != INVALID_HANDLE_VALUE)
            CloseHandle(Writer);

        /* ... but a second reader (another open of the same image) is fine */
        Error = OpenIso(Path, &Second);
        ok_dec(Error, ERROR_SUCCESS);
        if (Error == ERROR_SUCCESS)
            CloseHandle(Second);
        CloseHandle(Disk);
    }

    /* Not attached: no physical path */
    Error = OpenIso(Path, &Disk);
    if (Error == ERROR_SUCCESS)
    {
        WCHAR Phys[16];
        ULONG PhysSize = sizeof(Phys);

        Error = GetVirtualDiskPhysicalPath(Disk, &PhysSize, Phys);
        ok(Error != ERROR_SUCCESS, "a disk that is not attached has a path\n");
        /* Attach flags: an ISO needs READ_ONLY, and reserved and unknown flags are refused */
        Error = AttachVirtualDisk(Disk, NULL, ATTACH_VIRTUAL_DISK_FLAG_NONE, 0, NULL, NULL);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
        Error = AttachVirtualDisk(Disk, NULL, 0x40 | ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
        Error = AttachVirtualDisk(Disk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST,
                                  0, NULL, NULL);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
        Error = AttachVirtualDisk(INVALID_HANDLE_VALUE, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
        ok_dec(Error, ERROR_INVALID_PARAMETER);
        /* Nothing was attached by the failed calls */
        ok(DriveOf(Disk) == 0, "a failed attach left a drive\n");
        CloseHandle(Disk);
    }

    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

typedef struct _DAMAGE
{
    const char *Name;
    DWORD Kind;
} DAMAGE;

enum
{
    DM_TRUNC_ODD, DM_TOO_SMALL, DM_NO_VSD, DM_ROOT_PAST_END, DM_ROOT_GARBAGE, DM_FILE_PAST_END,
    DM_ROOT_HUGE, DM_DIR_LOOP, DM_PVD_ZERO_BLOCK, DM_PVD_HUGE_SIZE, DM_PT_PAST_END, DM_RECORD_ZERO_LEN,
    DM_NAME_LEN_PAST, DM_RANDOM_PVD, DM_COUNT
};

static const char *DamageNames[DM_COUNT] =
{
    "size not a multiple of 2048", "smaller than 34 KB", "no volume descriptor", "root extent past the end",
    "root directory is garbage", "file extent past the end and size 4 GB", "root size 4 GB",
    "directory that contains itself", "block size 0", "volume size 4G sectors", "path table past the end",
    "record of length 0", "name length past the record", "random PVD"
};

START_TEST(DamagedIso)
{
    BYTE *Valid, *Iso;
    DWORD Size, d, Error, ImageSize;
    WCHAR Path[MAX_PATH];
    HANDLE Disk;
    DWORD Attached = 0, Refused = 0;

    Valid = BuildIso(&Size);
    if (Valid == NULL)
    {
        skip("no memory\n");
        return;
    }
    Iso = HeapAlloc(GetProcessHeap(), 0, Size);

    for (d = 0; d < DM_COUNT; d++)
    {
        BYTE *Dir, *Pvd;
        DWORD Rec;
        DWORD Expect = ERROR_SUCCESS;

        memcpy(Iso, Valid, Size);
        ImageSize = Size;
        Dir = Iso + LBA_ROOT * SECTOR;
        Pvd = Iso + 16 * SECTOR;

        switch (d)
        {
            case DM_TRUNC_ODD: ImageSize = Size - 100; Expect = ERROR_FILE_CORRUPT; break;
            case DM_TOO_SMALL: ImageSize = 16 * SECTOR; Expect = ERROR_FILE_CORRUPT; break;
            case DM_NO_VSD: ZeroMemory(Iso + 16 * SECTOR, 2 * SECTOR); Expect = ERROR_FILE_CORRUPT; break;
            case DM_ROOT_PAST_END: Put733(Pvd + 156 + 2, 0x00FFFFFF); break;
            case DM_ROOT_GARBAGE:
                for (Rec = 0; Rec < SECTOR; Rec++)
                    Dir[Rec] = (BYTE)(Rec * 131 + 7);
                break;
            case DM_FILE_PAST_END:
                Put733(Dir + 68 + 2, 0x7FFFFFF0);
                Put733(Dir + 68 + 10, 0xFFFFFFFF);
                break;
            case DM_ROOT_HUGE: Put733(Pvd + 156 + 10, 0xFFFFFFFF); break;
            case DM_DIR_LOOP:
                /* the file record becomes a directory whose extent is the root */
                Dir[68 + 25] = 2;
                Put733(Dir + 68 + 2, LBA_ROOT);
                Put733(Dir + 68 + 10, SECTOR);
                break;
            case DM_PVD_ZERO_BLOCK: Put723(Pvd + 128, 0); break;
            case DM_PVD_HUGE_SIZE: Put733(Pvd + 80, 0xFFFFFFFF); break;
            case DM_PT_PAST_END: Put733(Pvd + 132, 0xFFFFF000); *(DWORD *)(Pvd + 140) = 0x0FFFFFFF; break;
            case DM_RECORD_ZERO_LEN: Dir[68] = 0; Dir[0] = 0; break;
            case DM_NAME_LEN_PAST: Dir[68 + 32] = 250; break;
            case DM_RANDOM_PVD:
                for (Rec = 8; Rec < 2048; Rec++)
                    Pvd[Rec] = (BYTE)(Rec * 2654435761u >> 11);
                break;
        }

        if (!WriteImage(Iso, ImageSize, Path))
        {
            skip("cannot write the image\n");
            continue;
        }

        Disk = NULL;
        Error = OpenIso(Path, &Disk);
        if (Expect != ERROR_SUCCESS)
        {
            ok(Error == Expect, "%s: open returned %lu, expected %lu\n", DamageNames[d], Error, Expect);
            if (Error == ERROR_SUCCESS)
                CloseHandle(Disk);
            else
                Refused++;
        }
        else
        {
            ok(Error == ERROR_SUCCESS, "%s: open returned %lu\n", DamageNames[d], Error);
            if (Error == ERROR_SUCCESS)
            {
                Error = AttachPermanent(Disk);
                ok_dec(Error, ERROR_SUCCESS);
                if (Error == ERROR_SUCCESS)
                {
                    WCHAR Letter = DriveOf(Disk);
                    WCHAR Pattern[MAX_PATH];
                    WIN32_FIND_DATAW Find;
                    HANDLE Search;
                    DWORD Depth;
                    LONG Got;

                    Attached++;
                    ok(Letter != 0, "%s: no drive\n", DamageNames[d]);
                    /* Whatever the file system makes of it, it answers and nothing hangs or crashes */
                    wsprintfW(Pattern, L"%c:\\*", Letter);
                    Search = FindFirstFileW(Pattern, &Find);
                    if (Search != INVALID_HANDLE_VALUE)
                    {
                        while (FindNextFileW(Search, &Find))
                            ;
                        FindClose(Search);
                    }
                    Got = ReadAndCheck(Letter);
                    trace("%s: list %s, read %ld\n", DamageNames[d], Search != INVALID_HANDLE_VALUE ? "ok" : "failed", Got);
                    if (d == DM_DIR_LOOP)
                    {
                        WCHAR Deep[MAX_PATH];
                        DWORD Attr;

                        lstrcpyW(Deep, Pattern);
                        Deep[3] = 0;
                        for (Depth = 0; Depth < 40; Depth++)
                            lstrcatW(Deep, L"HELLO.TXT\\");
                        Attr = GetFileAttributesW(Deep);
                        trace("loop path attributes %lx error %lu\n", Attr, GetLastError());
                    }
                    /* Open handles from the walk are closed: the detach works */
                    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
                    ok(Error == ERROR_SUCCESS, "%s: detach returned %lu\n", DamageNames[d], Error);
                    ok(!DriveExists(Letter), "%s: the drive is still there\n", DamageNames[d]);
                }
                CloseHandle(Disk);
            }
        }
        DeleteFileW(Path);
    }

    trace("damaged images: %lu refused by OpenVirtualDisk, %lu attached and walked\n", Refused, Attached);
    HeapFree(GetProcessHeap(), 0, Iso);
    HeapFree(GetProcessHeap(), 0, Valid);
}

START_TEST(AttachDetach)
{
    BYTE *Iso;
    DWORD Size, Error;
    WCHAR Path[MAX_PATH], Phys[16];
    HANDLE Disk = NULL, Second = NULL, Open;
    WCHAR Letter;
    ULONG PhysSize;
    WCHAR Probe[MAX_PATH];
    LONG Got;
    WCHAR All[256];
    ULONG AllSize;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    Error = AttachPermanent(Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
    {
        CloseHandle(Disk);
        goto Cleanup;
    }

    /* The path of the physical device: too small a buffer reports the size */
    PhysSize = 4;
    Error = GetVirtualDiskPhysicalPath(Disk, &PhysSize, Phys);
    ok_dec(Error, ERROR_INSUFFICIENT_BUFFER);
    ok_dec(PhysSize, 14);
    PhysSize = sizeof(Phys);
    Error = GetVirtualDiskPhysicalPath(Disk, &PhysSize, Phys);
    ok_dec(Error, ERROR_SUCCESS);
    Letter = Phys[4];
    ok(Phys[0] == L'\\' && Phys[1] == L'\\' && Phys[2] == L'.' && Phys[3] == L'\\' && Phys[5] == L':',
       "path %S\n", Phys);

    /* A CD-ROM drive with the image in it */
    ok(DriveExists(Letter), "drive %c: is not a CD-ROM\n", Letter);
    {
        WCHAR Root[4] = { Letter, L':', L'\\', 0 };
        WCHAR Label[MAX_PATH], Fs[MAX_PATH];
        DWORD Flags;

        BOOL InfoOk = GetVolumeInformationW(Root, Label, MAX_PATH, NULL, NULL, &Flags, Fs, MAX_PATH);
        DWORD InfoError = GetLastError();

        ok(InfoOk, "volume info %lu\n", InfoError);
        ok(!lstrcmpW(Label, L"NITROTEST"), "label %S\n", Label);
        ok(Flags & FILE_READ_ONLY_VOLUME, "flags %lx\n", Flags);
    }

    /* The data reads back exactly */
    Got = ReadAndCheck(Letter);
    ok(Got == FILE_SIZE, "read %ld bytes, expected %d\n", Got, FILE_SIZE);

    /* Read-only */
    wsprintfW(Probe, L"%c:\\new.txt", Letter);
    Open = CreateFileW(Probe, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    ok(Open == INVALID_HANDLE_VALUE, "a file was created on the disc\n");
    if (Open != INVALID_HANDLE_VALUE)
        CloseHandle(Open);
    wsprintfW(Probe, L"%c:\\HELLO.TXT", Letter);
    Open = CreateFileW(Probe, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(Open == INVALID_HANDLE_VALUE, "the disc file opened for writing\n");
    if (Open != INVALID_HANDLE_VALUE)
        CloseHandle(Open);

    /* The same image is one drive */
    Error = OpenIso(Path, &Second);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
    {
        Error = AttachPermanent(Second);
        ok_dec(Error, ERROR_SHARING_VIOLATION);
        /* The same drive is found through the second open */
        ok(DriveOf(Second) == Letter, "second open finds drive %c\n", DriveOf(Second));
        CloseHandle(Second);
    }

    /* It is in the list of the attached disks */
    AllSize = sizeof(All);
    Error = GetAllAttachedVirtualDiskPhysicalPaths(&AllSize, All);
    ok_dec(Error, ERROR_SUCCESS);
    {
        PWSTR p;
        BOOL Found = FALSE;

        for (p = All; *p; p += lstrlenW(p) + 1)
            if (p[4] == Letter)
                Found = TRUE;
        ok(Found, "drive %c: is not in the list\n", Letter);
    }

    /* A file open on the disc keeps the drive: the detach fails cleanly and the drive stays */
    Open = CreateFileW(Probe, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(Open != INVALID_HANDLE_VALUE, "open on the disc: %lu\n", GetLastError());
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    ok(Error != ERROR_SUCCESS, "detach with an open file succeeded\n");
    trace("detach with an open file: %lu\n", Error);
    ok(DriveExists(Letter), "the drive went away with a file open\n");
    {
        BYTE Buffer[16];
        DWORD Read;

        ok(ReadFile(Open, Buffer, sizeof(Buffer), &Read, NULL) && Read == sizeof(Buffer),
           "read after the failed detach: %lu\n", GetLastError());
    }
    CloseHandle(Open);

    /* Closed: now it goes */
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    ok_dec(Error, ERROR_SUCCESS);
    ok(!DriveExists(Letter), "the drive is still there\n");
    PhysSize = sizeof(Phys);
    Error = GetVirtualDiskPhysicalPath(Disk, &PhysSize, Phys);
    ok(Error != ERROR_SUCCESS, "path of a detached disk\n");
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    ok(Error != ERROR_SUCCESS, "second detach succeeded\n");
    CloseHandle(Disk);

    /* The image can be deleted now */
    ok(DeleteFileW(Path), "the image is still in use: %lu\n", GetLastError());

Cleanup:
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

#define WARMUP_CYCLES 3
#define THREAD_WAIT_MS 10000

static DWORD OwnThreadCount(void)
{
    THREADENTRY32 Entry;
    HANDLE Snapshot;
    DWORD Count = 0;
    BOOL More;

    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return 0;
    Entry.dwSize = sizeof(Entry);
    for (More = Thread32First(Snapshot, &Entry); More; More = Thread32Next(Snapshot, &Entry))
    {
        if (Entry.th32OwnerProcessID == GetCurrentProcessId())
            Count++;
    }
    CloseHandle(Snapshot);
    return Count;
}

/*
 * AttachVirtualDisk and DetachVirtualDisk tell the windows about the drive from a thread that may still send, or be
 * about to end, when the call returns. Until it is gone it holds two handles: an event of the call and the event of its
 * message queue. So the handles are counted when no more than Threads threads are left. A window that is slow to take
 * the messages makes this longer.
 */
static void WaitForThreads(DWORD Threads)
{
    DWORD Start = GetTickCount(), Count;

    while ((Count = OwnThreadCount()) > Threads)
    {
        if (GetTickCount() - Start >= THREAD_WAIT_MS)
        {
            trace("%lu threads after %d ms, %lu at the start\n", Count, THREAD_WAIT_MS, Threads);
            break;
        }
        Sleep(10);
    }
}

START_TEST(MountCycles)
{
    BYTE *Iso;
    DWORD Size, Error, i, Failures = 0;
    WCHAR Path[MAX_PATH];
    PERFORMANCE_INFORMATION Before, After;
    DWORD HandlesBefore, HandlesAfter, Threads;

    Threads = OwnThreadCount();
    ok(Threads != 0, "the threads cannot be listed\n");
    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    for (i = 0; i < WARMUP_CYCLES + 50; i++)
    {
        HANDLE Disk = NULL;
        WCHAR Letter;
        LONG Got;

        /* The first cycles load the shell and the registry keys once: measure after them */
        if (i == WARMUP_CYCLES)
        {
            WaitForThreads(Threads);
            GetPerformanceInfo(&Before, sizeof(Before));
            GetProcessHandleCount(GetCurrentProcess(), &HandlesBefore);
        }

        Error = OpenIso(Path, &Disk);
        if (Error != ERROR_SUCCESS)
        {
            Failures++;
            continue;
        }
        Error = AttachPermanent(Disk);
        if (Error != ERROR_SUCCESS)
        {
            trace("cycle %lu: attach %lu\n", i, Error);
            Failures++;
            CloseHandle(Disk);
            continue;
        }
        Letter = DriveOf(Disk);
        Got = (Letter != 0) ? ReadAndCheck(Letter) : -1;
        if (Got != FILE_SIZE)
        {
            trace("cycle %lu: read %ld\n", i, Got);
            Failures++;
        }
        Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        if (Error != ERROR_SUCCESS || (Letter != 0 && DriveExists(Letter)))
        {
            trace("cycle %lu: detach %lu\n", i, Error);
            Failures++;
        }
        CloseHandle(Disk);
    }
    ok(Failures == 0, "%lu failures in %d cycles\n", Failures, WARMUP_CYCLES + 50);

    WaitForThreads(Threads);
    GetPerformanceInfo(&After, sizeof(After));
    GetProcessHandleCount(GetCurrentProcess(), &HandlesAfter);
    trace("handles %lu -> %lu, system handles %lu -> %lu, nonpaged pages %lu -> %lu, commit %lu -> %lu\n",
          HandlesBefore, HandlesAfter, Before.HandleCount, After.HandleCount,
          (DWORD)Before.KernelNonpaged, (DWORD)After.KernelNonpaged,
          (DWORD)Before.CommitTotal, (DWORD)After.CommitTotal);
    ok(HandlesAfter <= HandlesBefore + 1, "process handles %lu -> %lu\n", HandlesBefore, HandlesAfter);
    ok(After.HandleCount <= Before.HandleCount + 20, "system handles %lu -> %lu\n", Before.HandleCount, After.HandleCount);
    ok(After.KernelNonpaged <= Before.KernelNonpaged + 64, "nonpaged pages %lu -> %lu\n",
       (DWORD)Before.KernelNonpaged, (DWORD)After.KernelNonpaged);

    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

/* Outstanding allocations of pool tag Tag (as it lies in memory), or -1 when the system does not tell */
static LONG PoolTagOutstanding(const char *Tag)
{
    typedef struct
    {
        union { UCHAR Tag[4]; ULONG TagUlong; };
        ULONG PagedAllocs, PagedFrees;
        SIZE_T PagedUsed;
        ULONG NonPagedAllocs, NonPagedFrees;
        SIZE_T NonPagedUsed;
    } TAG_INFO;
    typedef LONG (NTAPI *PFN_QUERY)(ULONG, PVOID, ULONG, PULONG);
    PFN_QUERY Query = (PFN_QUERY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    ULONG Size = 1 << 20, Returned, Count, i;
    BYTE *Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    LONG Result = -1;

    /* SystemPoolTagInformation: a count, then the entries aligned like a pointer */
    if (Buffer != NULL && Query != NULL && Query(22, Buffer, Size, &Returned) >= 0)
    {
        TAG_INFO *Info = (TAG_INFO *)(Buffer + sizeof(SIZE_T));

        Count = *(ULONG *)Buffer;
        Result = 0;
        for (i = 0; i < Count; i++)
        {
            if (memcmp(Info[i].Tag, Tag, 4) == 0)
            {
                Result = (LONG)(Info[i].PagedAllocs - Info[i].PagedFrees + Info[i].NonPagedAllocs - Info[i].NonPagedFrees);
            }
        }
    }
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
    return Result;
}

/*
 * An eject sent straight to a drive while a file of its disc is open (the owner of the drive may send it) is
 * refused: removing the drive then would leave the cdfs volume allocated until restart, as no request would reach
 * it again. cdfs keeps the table of contents of each volume ('Cdtc') until the volume goes, so its count shows what
 * is left. (Not 'Cdvp': the spare VPB cdfs swaps in at a dismount becomes the device's and is not freed with it.)
 * The detach after the file is closed removes the drive and the volume.
 */
START_TEST(DriveRemoval)
{
    BYTE *Iso;
    DWORD Size, Error, Bytes, i;
    WCHAR Path[MAX_PATH], Dev[8], FilePath[MAX_PATH];
    LONG Before, After = -1;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }
    Before = PoolTagOutstanding("Cdtc");
    if (Before < 0)
    {
        skip("no pool tag information\n");
        goto Cleanup;
    }

    for (i = 0; i < 3; i++)
    {
        HANDLE Disk = NULL, Volume, File;
        WCHAR Letter;

        Error = OpenIso(Path, &Disk);
        ok_dec(Error, ERROR_SUCCESS);
        if (Error != ERROR_SUCCESS)
            break;
        Error = AttachPermanent(Disk);
        ok_dec(Error, ERROR_SUCCESS);
        Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
        if (Letter == 0)
        {
            CloseHandle(Disk);
            break;
        }

        wsprintfW(FilePath, L"%c:\\" L"HELLO.TXT", Letter);
        File = CreateFileW(FilePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "open %S: %lu\n", FilePath, GetLastError());
        wsprintfW(Dev, L"\\\\.\\%c:", Letter);
        Volume = CreateFileW(Dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        ok(Volume != INVALID_HANDLE_VALUE, "open %S: %lu\n", Dev, GetLastError());
        if (Volume != INVALID_HANDLE_VALUE)
        {
            SetLastError(0xdeadbeef);
            ok(!DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL),
               "an eject with a file open removed the drive\n");
            ok_dec(GetLastError(), ERROR_BUSY);
            CloseHandle(Volume);
        }
        ok(DriveExists(Letter), "drive %c: is gone\n", Letter);
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);

        Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok_dec(Error, ERROR_SUCCESS);
        ok(!DriveExists(Letter), "drive %c: is still there after the detach\n", Letter);
        CloseHandle(Disk);
    }

    /* The volumes go when their last reference goes: give them a moment */
    for (i = 0; i < 50; i++)
    {
        After = PoolTagOutstanding("Cdtc");
        if (After <= Before)
            break;
        Sleep(100);
    }
    ok(After <= Before, "cdfs volumes left behind: 'Cdtc' outstanding %ld -> %ld\n", Before, After);

Cleanup:
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

/*
 * The sequence the shell runs for "Eject" on a drive: lock, dismount, allow removal, eject. It stops at the
 * first request that fails; the "allow removal" request was refused by the driver, so no eject from Explorer worked.
 * Returns whether the eject went through.
 */
static BOOL ShellEjectSequence(WCHAR Letter, BOOL CheckGeometry, DWORD Size)
{
    WCHAR Dev[8];
    HANDLE Volume;
    DWORD Bytes;
    BOOL Ejected = FALSE;
    PREVENT_MEDIA_REMOVAL Removal;

    wsprintfW(Dev, L"\\\\.\\%c:", Letter);
    Volume = CreateFileW(Dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Volume != INVALID_HANDLE_VALUE, "open %S: %lu\n", Dev, GetLastError());
    if (Volume == INVALID_HANDLE_VALUE)
        return FALSE;
    if (CheckGeometry)
    {
        /* The file systems take the size of the disc from here when the table of contents wraps (a disc over 2.3 GB) */
        DISK_GEOMETRY_EX Geometry;

        ZeroMemory(&Geometry, sizeof(Geometry));
        ok(DeviceIoControl(Volume, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &Geometry, sizeof(Geometry), &Bytes, NULL),
           "geometry ex: %lu\n", GetLastError());
        ok_dec(Geometry.Geometry.BytesPerSector, SECTOR);
        ok(Geometry.DiskSize.QuadPart == (LONGLONG)(Size & ~(SECTOR - 1)), "disk size %I64d, image %lu\n",
           Geometry.DiskSize.QuadPart, Size);
    }
    ok(DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL), "lock: %lu\n", GetLastError());
    ok(DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL), "dismount: %lu\n", GetLastError());
    Removal.PreventMediaRemoval = FALSE;
    ok(DeviceIoControl(Volume, IOCTL_STORAGE_MEDIA_REMOVAL, &Removal, sizeof(Removal), NULL, 0, &Bytes, NULL),
       "allow removal: %lu\n", GetLastError());
    Ejected = DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL);
    ok(Ejected, "eject: %lu\n", GetLastError());
    CloseHandle(Volume);
    return Ejected;
}

/* Whether the file can be renamed (and back) and opened for delete: it is not held by anybody */
static DWORD FileLockState(PCWSTR Path, BOOL *Renamed, BOOL *DeleteOpen)
{
    WCHAR Other[MAX_PATH + 8];
    HANDLE File;
    DWORD Error = ERROR_SUCCESS;

    lstrcpyW(Other, Path);
    lstrcatW(Other, L".moved");
    *Renamed = MoveFileW(Path, Other);
    if (*Renamed)
        MoveFileW(Other, Path);
    else
        Error = GetLastError();
    SetLastError(0);
    File = CreateFileW(Path, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    *DeleteOpen = (File != INVALID_HANDLE_VALUE);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    else if (Error == ERROR_SUCCESS)
        Error = GetLastError();
    return Error;
}

/*
 * Eject of a disc image that nobody owns (the shell's Mount verb: the image is attached for good and the program
 * that attached it holds nothing): Windows 10 detaches it with the eject. The letter is gone
 * within a second, the .iso is not locked, and mounting it again gives the same letter.
 */
START_TEST(ShellEject)
{
    BYTE *Iso;
    DWORD Size, Error, Tries, Start, Elapsed;
    WCHAR Path[MAX_PATH];
    HANDLE Disk = NULL;
    WCHAR Letter, Again;
    BOOL Renamed, DeleteOpen;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;
    Error = AttachPermanent(Disk);
    ok_dec(Error, ERROR_SUCCESS);
    Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
    /* Nobody holds the attach: the handle of the file goes, as the shell's Mount verb lets go of it */
    CloseHandle(Disk);
    Disk = NULL;
    if (Letter == 0)
        goto Cleanup;

    ok_dec(ReadAndCheck(Letter), FILE_SIZE);
    if (!ShellEjectSequence(Letter, TRUE, Size))
        goto Cleanup;

    /* The letter is gone with the eject (a moment later when the lock of the eject goes: Windows 10 1 s at most) */
    Start = GetTickCount();
    for (Tries = 0; Tries < 100 && DriveExists(Letter); Tries++)
        Sleep(10);
    Elapsed = GetTickCount() - Start;
    ok(!DriveExists(Letter), "drive %c: is still there %lu ms after the eject\n", Letter, Elapsed);
    trace("the drive went %lu ms after the eject\n", Elapsed);

    /* The file is not locked: rename and delete access work */
    Error = FileLockState(Path, &Renamed, &DeleteOpen);
    ok(Renamed, "rename of the ejected image: %lu\n", Error);
    ok(DeleteOpen, "open for delete of the ejected image: %lu\n", Error);

    /* The image mounts again, on the same letter */
    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
    {
        Error = AttachPermanent(Disk);
        ok_dec(Error, ERROR_SUCCESS);
        Again = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
        ok(Again == Letter, "mounted again on %c:, first time on %c:\n", Again ? Again : L'?', Letter);
        ok_dec(ReadAndCheck(Again), FILE_SIZE);
        Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok_dec(Error, ERROR_SUCCESS);
        for (Tries = 0; Tries < 30 && DriveExists(Letter); Tries++)
            Sleep(100);
        ok(!DriveExists(Letter), "drive %c: is still there after the detach\n", Letter);
        CloseHandle(Disk);
    }

Cleanup:
    ok(DeleteFileW(Path), "the image cannot be deleted: %lu\n", GetLastError());
    HeapFree(GetProcessHeap(), 0, Iso);
}

/*
 * Eject of a disc image whose owner still holds the attach (AttachVirtualDisk without the permanent lifetime, the
 * handle kept): Windows 10 takes the media out and keeps the drive, an empty CD-ROM drive. The file
 * stays locked, a second eject succeeds again, and a second attach of the image gets another letter while the first
 * stays. The detach removes the drive.
 */
START_TEST(ShellEjectOwner)
{
    BYTE *Iso;
    DWORD Size, Error, Bytes, Tries;
    WCHAR Path[MAX_PATH], Dev[MAX_PATH];
    HANDLE Disk = NULL, Disk2 = NULL, Volume;
    WCHAR Letter = 0, Second = 0;
    BOOL Renamed, DeleteOpen;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;
    Error = AttachVirtualDisk(Disk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
        Letter = DriveOf(Disk);
    if (Letter == 0)
    {
        CloseHandle(Disk);
        goto Cleanup;
    }

    ok_dec(ReadAndCheck(Letter), FILE_SIZE);
    if (!ShellEjectSequence(Letter, FALSE, Size))
        goto Detach;

    /* The media goes, the drive stays: nothing is read any more, GetDriveType still says CD-ROM */
    Sleep(600);
    ok(DriveExists(Letter), "drive %c: is gone after the eject\n", Letter);
    wsprintfW(Dev, L"%c:\\", Letter);
    ok_dec(GetDriveTypeW(Dev), DRIVE_CDROM);
    SetLastError(0xdeadbeef);
    ok(!GetVolumeInformationW(Dev, NULL, 0, NULL, NULL, NULL, NULL, 0), "the ejected drive %c: has a volume\n", Letter);
    ok(GetLastError() == ERROR_NOT_READY || GetLastError() == ERROR_NO_MEDIA_IN_DRIVE, "volume information: %lu\n",
       GetLastError());
    ok_dec(ReadAndCheck(Letter), -1);

    /* The file stays locked: rename, delete access and delete give a sharing violation */
    Error = FileLockState(Path, &Renamed, &DeleteOpen);
    ok(!Renamed, "the held image was renamed\n");
    ok(!DeleteOpen, "the held image was opened for delete\n");
    ok_dec(Error, ERROR_SHARING_VIOLATION);
    SetLastError(0);
    ok(!DeleteFileW(Path), "the held image was deleted\n");
    ok_dec(GetLastError(), ERROR_SHARING_VIOLATION);

    /* A second eject of the empty drive is done: it succeeds and changes nothing */
    wsprintfW(Dev, L"\\\\.\\%c:", Letter);
    Volume = CreateFileW(Dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Volume != INVALID_HANDLE_VALUE)
    {
        DISK_GEOMETRY Geometry;

        ok(DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL), "second eject: %lu\n",
           GetLastError());
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(Volume, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry), &Bytes, NULL),
           "the empty drive has a geometry\n");
        ok(GetLastError() == ERROR_NOT_READY || GetLastError() == ERROR_NO_MEDIA_IN_DRIVE, "geometry: %lu\n", GetLastError());
        CloseHandle(Volume);
    }
    else
    {
        ok(0, "open of the empty drive: %lu\n", GetLastError());
    }
    ok(DriveExists(Letter), "drive %c: is gone after the second eject\n", Letter);
    ok_dec(DriveOf(Disk), Letter);

    /* A second attach of the image gets another letter, the emptied drive stays */
    Error = OpenIso(Path, &Disk2);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
    {
        Error = AttachVirtualDisk(Disk2, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
        ok_dec(Error, ERROR_SUCCESS);
        Second = (Error == ERROR_SUCCESS) ? DriveOf(Disk2) : 0;
        ok(Second != 0 && Second != Letter, "second attach: %c:, first %c:\n", Second ? Second : L'?', Letter);
        if (Second != 0 && Second != Letter)
        {
            ok_dec(ReadAndCheck(Second), FILE_SIZE);
            ok(DriveExists(Letter), "drive %c: is gone after the second attach\n", Letter);
            Error = DetachVirtualDisk(Disk2, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
            ok_dec(Error, ERROR_SUCCESS);
            ok(!DriveExists(Second), "drive %c: is still there after its detach\n", Second);
            ok(DriveExists(Letter), "drive %c: went with the detach of %c:\n", Letter, Second);
        }
        CloseHandle(Disk2);
    }

Detach:
    /* The detach removes the emptied drive, and lets go of the file */
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    ok_dec(Error, ERROR_SUCCESS);
    for (Tries = 0; Tries < 30 && DriveExists(Letter); Tries++)
        Sleep(100);
    ok(!DriveExists(Letter), "drive %c: is still there after the detach\n", Letter);
    CloseHandle(Disk);
    Error = FileLockState(Path, &Renamed, &DeleteOpen);
    ok(Renamed && DeleteOpen, "the image is still locked after the detach: %lu\n", Error);

Cleanup:
    ok(DeleteFileW(Path), "the image cannot be deleted: %lu\n", GetLastError());
    HeapFree(GetProcessHeap(), 0, Iso);
}

/*
 * The detach of the first attach of an image when the image was attached a second time (the first attach was ejected by
 * its owner's eject and keeps its empty drive): every call that takes the handle of the first attach acts on the first
 * drive, not on the drive of the second attach. DetachVirtualDisk and GetVirtualDiskPhysicalPath of the handle A
 * must leave the drive of the handle B alone, and B's own detach must succeed afterwards.
 */
START_TEST(ShellEjectOwnerSecond)
{
    BYTE *Iso;
    DWORD Size, Error, Tries;
    WCHAR Path[MAX_PATH];
    HANDLE DiskA = NULL, DiskB = NULL;
    WCHAR LetterA = 0, LetterB = 0;
    BOOL Renamed, DeleteOpen;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }

    Error = OpenIso(Path, &DiskA);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;
    Error = AttachVirtualDisk(DiskA, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
        LetterA = DriveOf(DiskA);
    if (LetterA == 0)
    {
        CloseHandle(DiskA);
        goto Cleanup;
    }
    if (!ShellEjectSequence(LetterA, FALSE, Size))
    {
        DetachVirtualDisk(DiskA, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        CloseHandle(DiskA);
        goto Cleanup;
    }

    /* B: the same image through a second open, attached while A's drive is empty */
    Error = OpenIso(Path, &DiskB);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
    {
        Error = AttachVirtualDisk(DiskB, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
        ok_dec(Error, ERROR_SUCCESS);
        LetterB = (Error == ERROR_SUCCESS) ? DriveOf(DiskB) : 0;
    }
    ok(LetterB != 0 && LetterB != LetterA, "second attach: %c:, first %c:\n", LetterB ? LetterB : L'?', LetterA);
    if (LetterB != 0 && LetterB != LetterA)
    {
        /* each handle finds its own drive */
        ok_dec(DriveOf(DiskA), LetterA);
        ok_dec(DriveOf(DiskB), LetterB);

        /* the detach of A removes A's drive and leaves B's drive alone */
        Error = DetachVirtualDisk(DiskA, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok_dec(Error, ERROR_SUCCESS);
        for (Tries = 0; Tries < 30 && DriveExists(LetterA); Tries++)
            Sleep(100);
        ok(!DriveExists(LetterA), "drive %c: is still there after its detach\n", LetterA);
        ok(DriveExists(LetterB), "drive %c: went with the detach of %c:\n", LetterB, LetterA);
        ok_dec(ReadAndCheck(LetterB), FILE_SIZE);
        ok_dec(DriveOf(DiskB), LetterB);

        /* and B's own detach still works */
        Error = DetachVirtualDisk(DiskB, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok_dec(Error, ERROR_SUCCESS);
        for (Tries = 0; Tries < 30 && DriveExists(LetterB); Tries++)
            Sleep(100);
        ok(!DriveExists(LetterB), "drive %c: is still there after its detach\n", LetterB);
    }
    else
    {
        DetachVirtualDisk(DiskA, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        if (DiskB != NULL)
            DetachVirtualDisk(DiskB, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    }
    CloseHandle(DiskA);
    if (DiskB != NULL)
        CloseHandle(DiskB);
    Error = FileLockState(Path, &Renamed, &DeleteOpen);
    ok(Renamed && DeleteOpen, "the image is still locked after both detaches: %lu\n", Error);

Cleanup:
    ok(DeleteFileW(Path), "the image cannot be deleted: %lu\n", GetLastError());
    HeapFree(GetProcessHeap(), 0, Iso);
}

/*
 * A mounted disc image is a drive that appears and goes: WM_DEVICECHANGE with DBT_DEVICEARRIVAL and
 * DBT_DEVICEREMOVECOMPLETE of a DBT_DEVTYP_VOLUME, the unit mask of the letter. The driver makes the drive letter
 * itself, so the virtual disk API sends the message (DefineDosDevice does it for the letters it defines).
 * Measured on Windows 10:
 *  - AttachVirtualDisk: DBT_DEVICEARRIVAL, DBT_DEVTYP_VOLUME, the unit mask of the letter, dbcv_flags 0 (no DBTF_MEDIA);
 *    the shell gets SHCNE_DRIVEADD.
 *  - DetachVirtualDisk: DBT_DEVICEREMOVECOMPLETE, DBT_DEVTYP_VOLUME, dbcv_flags 0; the shell gets SHCNE_MEDIAREMOVED and
 *    SHCNE_DRIVEREMOVED; the letter is gone 15-47 ms after the call.
 * The Eject verb: an image with an owner keeps its letter, an empty drive, until it is detached, an
 * image with no owner is detached by the eject: ShellEject and ShellEjectOwner test that. The events of
 * the Eject verb are sent by the shell (CDrivesFolder), not by the virtual disk API: shell32_apitest tests those.
 * Not done by this implementation, and so not tested (differs from Windows): the end of the owner process,
 * windows of another session, DBT_DEVNODES_CHANGED, the extended shell event 0x04000000.
 */
/*
 * No time is asserted for the calls themselves: DetachVirtualDisk on Windows 10 takes 38-42 ms (mean) and 109 ms at most,
 * ours takes about as long as the lock of the volume (a few tens of milliseconds; it was a second or more while
 * the lock waited for the next scan of the lazy writer, see CcWaitForCurrentLazyWriterActivity), and the broadcast of
 * the call waits for the windows for BROADCAST_WAIT_MS (150 ms, virtdisk.dll) at most. That wait is a design limit
 * of ours, not a Windows number, and a test of the call that has this thread's own window to wait for (it does not
 * take messages while it is in the call) would measure that limit. The time is only traced (WINETEST_DEBUG=2).
 * What is asserted below is the reason for the limit: a window that does not take messages does not hold the call for
 * the time SendMessageTimeout of the broadcast would wait for it, SEND_TIMEOUT_MS (500 ms, virtdisk.dll).
 */
#define SEND_TIMEOUT_MS 500
static DWORD s_ArrivalMask, s_RemovalMask, s_OtherCount, s_Seq, s_ArrivalSeq, s_RemovalSeq;
static DWORD s_ArrivalFlags, s_RemovalFlags;
static LONG s_ShellEvents;
#define WM_SHELLEVENT (WM_APP + 7)

static LRESULT CALLBACK DeviceChangeProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_DEVICECHANGE && (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) && lParam)
    {
        DEV_BROADCAST_HDR *Hdr = (DEV_BROADCAST_HDR *)lParam;

        if (Hdr->dbch_devicetype == DBT_DEVTYP_VOLUME)
        {
            DWORD Mask = ((DEV_BROADCAST_VOLUME *)lParam)->dbcv_unitmask;
            WORD Flags = ((DEV_BROADCAST_VOLUME *)lParam)->dbcv_flags;

            if (wParam == DBT_DEVICEARRIVAL)
            {
                if (!s_ArrivalMask)
                    s_ArrivalSeq = ++s_Seq;
                s_ArrivalMask |= Mask;
                s_ArrivalFlags |= Flags;
            }
            else
            {
                if (!s_RemovalMask)
                    s_RemovalSeq = ++s_Seq;
                s_RemovalMask |= Mask;
                s_RemovalFlags |= Flags;
            }
        }
        else
        {
            s_OtherCount++;
        }
        return TRUE;
    }
    if (Msg == WM_SHELLEVENT)
    {
        LONG Event = 0;
        PIDLIST_ABSOLUTE *Pidls;
        HANDLE Lock = SHChangeNotification_Lock((HANDLE)wParam, (DWORD)lParam, &Pidls, &Event);

        if (Lock)
        {
            s_ShellEvents |= Event;
            SHChangeNotification_Unlock(Lock);
        }
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static BOOL PumpUntil(DWORD *pMask, DWORD Bit)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (!(*pMask & Bit) && GetTickCount() - Start < 5000)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(20);
    }
    return (*pMask & Bit) != 0;
}

START_TEST(DeviceChange)
{
    BYTE *Iso;
    DWORD Size, Error, Start, Elapsed;
    WCHAR Path[MAX_PATH];
    HANDLE Disk = NULL;
    WCHAR Letter;
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    ULONG Notify = 0;

    Class.lpfnWndProc = DeviceChangeProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"VirtDiskDeviceChange";
    RegisterClassW(&Class);
    hWnd = CreateWindowW(Class.lpszClassName, L"vdk", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, Class.hInstance, NULL);
    if (hWnd == NULL)
    {
        skip("no window\n");
        return;
    }

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        DestroyWindow(hWnd);
        return;
    }

    /* the events the shell is told: SHCNE_DRIVEADD, then SHCNE_MEDIAREMOVED and SHCNE_DRIVEREMOVED */
    {
        SHChangeNotifyEntry Entry = { NULL, TRUE };

        Notify = SHChangeNotifyRegister(hWnd, SHCNRF_ShellLevel | SHCNRF_NewDelivery,
                                        SHCNE_DRIVEADD | SHCNE_DRIVEREMOVED | SHCNE_MEDIAREMOVED,
                                        WM_SHELLEVENT, 1, &Entry);
    }

    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;
    Error = AttachPermanent(Disk);
    ok_dec(Error, ERROR_SUCCESS);
    Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
    if (Letter == 0)
    {
        CloseHandle(Disk);
        goto Cleanup;
    }

    ok(PumpUntil(&s_ArrivalMask, 1UL << (Letter - L'A')), "no DBT_DEVICEARRIVAL for %c: (mask %08lx)\n", Letter, s_ArrivalMask);
    /* dbcv_flags 0, no DBTF_MEDIA */
    ok(s_ArrivalFlags == 0, "DBT_DEVICEARRIVAL carries the flags 0x%lx, Windows 10 gives 0\n", s_ArrivalFlags);

    /* at once after the attach, no wait: the detach has to succeed, and as fast as without the broadcast */
    Start = GetTickCount();
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    Elapsed = GetTickCount() - Start;
    ok_dec(Error, ERROR_SUCCESS);
    trace("DetachVirtualDisk right after the attach took %lu ms\n", Elapsed);
    ok(PumpUntil(&s_RemovalMask, 1UL << (Letter - L'A')), "no DBT_DEVICEREMOVECOMPLETE for %c: (mask %08lx)\n", Letter, s_RemovalMask);
    ok(s_ArrivalSeq && s_RemovalSeq && s_ArrivalSeq < s_RemovalSeq, "the removal came before the arrival: %lu %lu\n", s_ArrivalSeq, s_RemovalSeq);
    /* the removal at DetachVirtualDisk carries the flags 0, no DBTF_MEDIA */
    ok(s_RemovalFlags == 0, "DBT_DEVICEREMOVECOMPLETE carries the flags 0x%lx, Windows 10 gives 0\n", s_RemovalFlags);
    if (Notify)
    {
        DWORD Start2 = GetTickCount();
        MSG Msg;

        /* the shell events come a moment later than the window messages */
        while (GetTickCount() - Start2 < 3000 && (s_ShellEvents & (SHCNE_MEDIAREMOVED | SHCNE_DRIVEREMOVED)) !=
                                                  (SHCNE_MEDIAREMOVED | SHCNE_DRIVEREMOVED))
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&Msg);
                DispatchMessageW(&Msg);
            }
            Sleep(20);
        }
        if (s_ShellEvents & SHCNE_DRIVEADD)
        {
            ok(s_ShellEvents & SHCNE_MEDIAREMOVED, "no SHCNE_MEDIAREMOVED at the detach (events 0x%lx)\n", s_ShellEvents);
            ok(s_ShellEvents & SHCNE_DRIVEREMOVED, "no SHCNE_DRIVEREMOVED at the detach (events 0x%lx)\n", s_ShellEvents);
        }
        else
        {
            skip("the shell sent no change notification at all (events 0x%lx)\n", s_ShellEvents);
        }
        SHChangeNotifyDeregister(Notify);
    }
    CloseHandle(Disk);

Cleanup:
    DestroyWindow(hWnd);
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

/*
 * The broadcast must not make AttachVirtualDisk / DetachVirtualDisk wait for windows: one top-level window whose
 * thread does not pump messages for two seconds (a thread that waits for the very caller of the API, in a real
 * application) is a window that only times out after the whole send timeout. The calls have to return well before
 * that, and a second window that does pump still gets the arrival and the removal.
 */
static HANDLE s_StuckReady;

static DWORD WINAPI StuckWindowThread(PVOID Param)
{
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    MSG Msg;
    DWORD End;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"VirtDiskStuckWindow";
    RegisterClassW(&Class);
    hWnd = CreateWindowW(Class.lpszClassName, L"stuck", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, Class.hInstance, NULL);
    SetEvent(s_StuckReady);
    /* no message is taken for a while */
    Sleep(PtrToUlong(Param));
    End = GetTickCount() + 1000;
    while (GetTickCount() < End)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    }
    DestroyWindow(hWnd);
    return 0;
}

START_TEST(DeviceChangeStuckWindow)
{
    BYTE *Iso;
    DWORD Size, Error, Start, AttachMs, DetachMs;
    WCHAR Path[MAX_PATH];
    HANDLE Disk = NULL, Thread;
    WCHAR Letter;
    WNDCLASSW Class = { 0 };
    HWND hWnd;

    s_ArrivalMask = s_RemovalMask = 0;
    Class.lpfnWndProc = DeviceChangeProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"VirtDiskDeviceChange2";
    RegisterClassW(&Class);
    hWnd = CreateWindowW(Class.lpszClassName, L"vdk", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, Class.hInstance, NULL);
    s_StuckReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    Iso = BuildIso(&Size);
    if (hWnd == NULL || s_StuckReady == NULL || Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot set the test up\n");
        return;
    }

    /* stuck for 2.5 s: the attach and the detach each find it, one after the other */
    Thread = CreateThread(NULL, 0, StuckWindowThread, UlongToPtr(2500), 0, NULL);
    WaitForSingleObject(s_StuckReady, 5000);

    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;
    Start = GetTickCount();
    Error = AttachPermanent(Disk);
    AttachMs = GetTickCount() - Start;
    ok_dec(Error, ERROR_SUCCESS);
    Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
    if (Letter == 0)
    {
        CloseHandle(Disk);
        goto Cleanup;
    }
    trace("AttachVirtualDisk took %lu ms with one window that does not take messages\n", AttachMs);
    ok(AttachMs < SEND_TIMEOUT_MS, "AttachVirtualDisk took %lu ms with one window that does not take messages\n", AttachMs);
    ok(PumpUntil(&s_ArrivalMask, 1UL << (Letter - L'A')), "no DBT_DEVICEARRIVAL for %c: (mask %08lx)\n", Letter, s_ArrivalMask);

    /* Whoever reads the new drive on the arrival (Explorer does) keeps the volume in use for a few seconds, and the
       detach waits for the lock: let that pass, and give the detach its own window that does not take messages */
    WaitForSingleObject(Thread, 6000);
    CloseHandle(Thread);
    Sleep(5000);
    Thread = CreateThread(NULL, 0, StuckWindowThread, UlongToPtr(2500), 0, NULL);
    WaitForSingleObject(s_StuckReady, 5000);

    Start = GetTickCount();
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    DetachMs = GetTickCount() - Start;
    ok_dec(Error, ERROR_SUCCESS);
    trace("DetachVirtualDisk took %lu ms with one window that does not take messages\n", DetachMs);
    ok(DetachMs < SEND_TIMEOUT_MS, "DetachVirtualDisk took %lu ms with one window that does not take messages\n", DetachMs);
    ok(PumpUntil(&s_RemovalMask, 1UL << (Letter - L'A')), "no DBT_DEVICEREMOVECOMPLETE for %c: (mask %08lx)\n", Letter, s_RemovalMask);
    CloseHandle(Disk);

Cleanup:
    WaitForSingleObject(Thread, 6000);
    CloseHandle(Thread);
    CloseHandle(s_StuckReady);
    DestroyWindow(hWnd);
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

static BOOL IsAdmin(void);

/*
 * A token for the same session that stands for somebody else: the caller's user SID (and, unless KeepAdmins, the
 * Administrators group) only deny. Returned as an impersonation token for SetThreadToken, NULL on failure.
 */
static HANDLE OtherToken(BOOL KeepAdmins)
{
    HANDLE Process = NULL, Restricted = NULL, Impersonation = NULL;
    BYTE UserBuffer[256];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    SID_AND_ATTRIBUTES Disable[2];
    PSID Admins = NULL;
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    DWORD Length;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Process))
        return NULL;
    if (GetTokenInformation(Process, TokenUser, UserBuffer, sizeof(UserBuffer), &Length) &&
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins))
    {
        Disable[0].Sid = User->User.Sid;
        Disable[0].Attributes = 0;
        Disable[1].Sid = Admins;
        Disable[1].Attributes = 0;
        /* Only SIDs the token has: Administrators for an administrator */
        if (CreateRestrictedToken(Process, 0, (KeepAdmins || !IsAdmin()) ? 1 : 2, Disable, 0, NULL, 0, NULL, &Restricted))
        {
            DuplicateTokenEx(Restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Impersonation);
            CloseHandle(Restricted);
        }
    }
    if (Admins != NULL)
        FreeSid(Admins);
    CloseHandle(Process);
    return Impersonation;
}

/* What Token (NULL: the caller itself) may do on drive Letter: open TEST_NAME, list the root, open the drive */
static void TryDrive(HANDLE Token, WCHAR Letter, BOOL *Open, BOOL *List, BOOL *Raw, DWORD *OpenError)
{
    WCHAR Path[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Handle;

    *Open = *List = *Raw = FALSE;
    *OpenError = ERROR_INVALID_HANDLE;
    if (Token != NULL && !SetThreadToken(NULL, Token))
        return;
    wsprintfW(Path, L"%c:\\" L"HELLO.TXT", Letter);
    Handle = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    *OpenError = (Handle == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    if ((*Open = (Handle != INVALID_HANDLE_VALUE)))
        CloseHandle(Handle);
    wsprintfW(Path, L"%c:\\*", Letter);
    Handle = FindFirstFileW(Path, &Find);
    if ((*List = (Handle != INVALID_HANDLE_VALUE)))
        FindClose(Handle);
    wsprintfW(Path, L"\\\\.\\%c:", Letter);
    Handle = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if ((*Raw = (Handle != INVALID_HANDLE_VALUE)))
        CloseHandle(Handle);
    if (Token != NULL)
        RevertToSelf();
}

/* Does the DACL of drive Letter grant anything to Everyone, Users or Authenticated Users, and to the caller? */
static BOOL DriveDacl(WCHAR Letter, BOOL *Public, BOOL *Caller)
{
    WCHAR Path[8];
    HANDLE Handle, Process;
    PACL Dacl = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL;
    BYTE UserBuffer[256], Sid[SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    DWORD Length, i, Size;
    static const WELL_KNOWN_SID_TYPE PublicSids[] = { WinWorldSid, WinBuiltinUsersSid, WinAuthenticatedUserSid };

    *Public = *Caller = FALSE;
    wsprintfW(Path, L"\\\\.\\%c:", Letter);
    Handle = CreateFileW(Path, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    if (GetSecurityInfo(Handle, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &Dacl, NULL, &Sd) != ERROR_SUCCESS)
    {
        CloseHandle(Handle);
        return FALSE;
    }
    CloseHandle(Handle);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Process))
    {
        LocalFree(Sd);
        return FALSE;
    }
    GetTokenInformation(Process, TokenUser, UserBuffer, sizeof(UserBuffer), &Length);
    CloseHandle(Process);
    for (i = 0; Dacl != NULL && i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;
        DWORD k;

        if (!GetAce(Dacl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        if (EqualSid((PSID)&Ace->SidStart, User->User.Sid))
            *Caller = TRUE;
        for (k = 0; k < ARRAYSIZE(PublicSids); k++)
        {
            Size = sizeof(Sid);
            if (CreateWellKnownSid(PublicSids[k], NULL, Sid, &Size) && EqualSid((PSID)&Ace->SidStart, Sid))
                *Public = TRUE;
        }
    }
    if (Dacl == NULL)
        *Public = TRUE;     /* a NULL DACL grants everything to everybody */
    LocalFree(Sd);
    return TRUE;
}

static BOOL IsAdmin(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID Admins;
    BOOL Member = FALSE;

    if (AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins))
    {
        CheckTokenMembership(NULL, Admins, &Member);
        FreeSid(Admins);
    }
    return Member;
}

/*
 * A mounted disc is the business of the user who mounted it. Without a descriptor for AttachVirtualDisk the drive is
 * for that user, the administrators and the system: somebody else can neither open a file of the disc, nor list it,
 * nor read the drive. A descriptor given to AttachVirtualDisk is the one the drive gets. The letter itself is global
 * (visible to every session and user), as the letters of disks are.
 */
START_TEST(DriveSecurity)
{
    BYTE *Iso;
    DWORD Size, Error, OpenError, Bytes;
    WCHAR Path[MAX_PATH], Letter;
    HANDLE Disk = NULL, Other, AdminNotOwner, Control;
    BOOL Open, List, Raw, Public, Caller;
    PSECURITY_DESCRIPTOR Sd;
    struct
    {
        ATTACH_PARAMETERS Params;
        BYTE Garbage[64];
    } Bad;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, Path))
    {
        skip("cannot write the image\n");
        return;
    }
    Other = OtherToken(FALSE);
    ok(Other != NULL, "no token for another user: %lu\n", GetLastError());
    AdminNotOwner = IsAdmin() ? OtherToken(TRUE) : NULL;

    /* No descriptor: the caller, the administrators, the system */
    Error = OpenIso(Path, &Disk);
    ok_dec(Error, ERROR_SUCCESS);
    Error = (Error == ERROR_SUCCESS) ? AttachPermanent(Disk) : Error;
    ok_dec(Error, ERROR_SUCCESS);
    Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
    if (Letter != 0)
    {
        ok(DriveDacl(Letter, &Public, &Caller), "cannot read the descriptor of %c:\n", Letter);
        ok(!Public, "the drive grants access to everybody\n");
        ok(Caller, "the drive grants nothing to the user who mounted it\n");

        TryDrive(NULL, Letter, &Open, &List, &Raw, &OpenError);
        ok(Open && List && Raw, "the user who mounted it: open %d (%lu) list %d drive %d\n", Open, OpenError, List, Raw);
        if (Other != NULL)
        {
            TryDrive(Other, Letter, &Open, &List, &Raw, &OpenError);
            ok(!Open && !List && !Raw, "another user: open %d list %d drive %d\n", Open, List, Raw);
            ok_dec(OpenError, ERROR_ACCESS_DENIED);
            /* The letter is global */
            if (SetThreadToken(NULL, Other))
            {
                ok(DriveExists(Letter), "another user does not see %c:\n", Letter);
                RevertToSelf();
            }
        }
        if (AdminNotOwner != NULL)
        {
            TryDrive(AdminNotOwner, Letter, &Open, &List, &Raw, &OpenError);
            ok(Open && List && Raw, "an administrator: open %d (%lu) list %d drive %d\n", Open, OpenError, List, Raw);
        }
        else
        {
            skip("not an administrator\n");
        }
        ok_dec(DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0), ERROR_SUCCESS);
    }
    if (Disk != NULL)
        CloseHandle(Disk);

    /* The caller's descriptor: here one that lets everybody read */
    Disk = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &Sd, NULL))
    {
        Error = OpenIso(Path, &Disk);
        ok_dec(Error, ERROR_SUCCESS);
        Error = (Error == ERROR_SUCCESS) ? AttachVirtualDisk(Disk, Sd, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY |
                                                             ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME, 0, NULL, NULL)
                                         : Error;
        ok_dec(Error, ERROR_SUCCESS);
        Letter = (Error == ERROR_SUCCESS) ? DriveOf(Disk) : 0;
        if (Letter != 0)
        {
            ok(DriveDacl(Letter, &Public, &Caller) && Public, "the descriptor given was not applied\n");
            if (Other != NULL)
            {
                TryDrive(Other, Letter, &Open, &List, &Raw, &OpenError);
                ok(Open && List, "another user with access granted: open %d (%lu) list %d\n", Open, OpenError, List);
            }
            ok_dec(DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0), ERROR_SUCCESS);
        }
        if (Disk != NULL)
            CloseHandle(Disk);
        LocalFree(Sd);
    }

    /* The driver checks what follows the parameters: garbage is no descriptor */
    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control != INVALID_HANDLE_VALUE)
    {
        HANDLE File = CreateFileW(Path, FILE_READ_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        WCHAR Got = 0;

        memset(&Bad, 0x5A, sizeof(Bad));
        ZeroMemory(&Bad.Params, sizeof(Bad.Params));
        Bad.Params.Mount.FileHandle = (ULONG64)(LONG_PTR)File;
        SetLastError(0xdeadbeef);
        ok(!DeviceIoControl(Control, IOCTL_VCDROM_ATTACH_IMAGE, &Bad, sizeof(Bad), &Got, sizeof(Got), &Bytes, NULL),
           "a garbage descriptor was taken (drive %c:)\n", Got ? Got : L'-');
        ok_dec(GetLastError(), ERROR_INVALID_SECURITY_DESCR);
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
        CloseHandle(Control);
    }

    if (Other != NULL)
        CloseHandle(Other);
    if (AdminNotOwner != NULL)
        CloseHandle(AdminNotOwner);
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Iso);
}

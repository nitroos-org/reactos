/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FAT volumes whose boot sector has sizes that do not fit each other or the driver are not mounted
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The images are small FAT volumes with 2048-byte sectors and one file, built here and attached as a virtual disc.
 */

#include <apitest.h>
#include <winbase.h>
#include <winuser.h>
#include <winioctl.h>
#include <vcdioctl.h>

#define SECTOR 2048
#define IMAGE_SECTORS 200
#define FILE_CLUSTERS 3
#define FILE_BYTES (FILE_CLUSTERS * SECTOR - 100)

typedef enum { Mounts, Refused, Either } RESULT;

static const struct
{
    const char *Name;
    BYTE Bits;              /* of a FAT entry */
    BYTE Fats;
    WORD Reserved;          /* sectors */
    DWORD SectorsPerFat;
    DWORD Total;            /* sectors */
    RESULT Result;
    BYTE ClusterSectors;    /* 0: 1 */
} Tests[] =
{
    { "FAT32",                                    32, 2,  4, 1,          IMAGE_SECTORS, Mounts },
    { "FAT32, one FAT, more reserved sectors",    32, 1, 40, 5,          IMAGE_SECTORS, Mounts },
    { "FAT12",                                    12, 2,  1, 1,          IMAGE_SECTORS, Mounts },
    { "FAT32, FAT too small for the clusters",    32, 2,  4, 1,          0x00FFFFFF,    Mounts },
    { "FAT32, FAT of 16 GB",                      32, 1,  4, 0x00800000, 0xFFFFFFFF,    Refused },
    { "FAT32, FAT of 16 GB, few sectors",         32, 1,  4, 0x00800000, IMAGE_SECTORS, Refused },
    { "FAT32, sizes of the FATs wrap to 0",       32, 2,  4, 0x80000000, 0xFFFFFFFF,    Refused },
    { "FAT32, FAT of 4 GB",                       32, 1,  4, 0x00200000, 0xFFFFFFFF,    Refused },
    { "FAT32, two FATs of 2 GB",                  32, 2,  4, 0x00100000, 0xFFFFFFFF,    Refused },
    { "FAT32, largest FAT size",                  32, 2,  4, 0xFFFFFFFF, 0xFFFFFFFF,    Refused },
    { "FAT32, 4 GB less one sector",              32, 1,  4, 0x001FFFFB, 0xFFFFFFFF,    Refused },
    { "FAT32, only as many sectors as used",      32, 2,  4, 1,          10,            Mounts },
    { "FAT12, only as many sectors as used",      12, 2,  1, 1,          7,             Mounts },
    { "FAT32, fewer sectors than the FATs need",  32, 2,  4, 1,          5,             Refused },
    { "FAT32, no sector after the FATs",          32, 2,  4, 1,          6,             Refused },
    { "FAT12, fewer sectors than the FATs need",  12, 2,  1, 1,          2,             Refused },
    { "FAT12, no room for the root directory",    12, 2,  1, 1,          3,             Refused },
    { "FAT32, one sector",                        32, 2,  4, 1,          1,             Refused },
    { "FAT32, more than 28 bit cluster numbers",  32, 1,  4, 0x00080000, 0xFFFFFFFF,    Refused },
    /* No cluster: the system must stay up with these, mounted or not */
    { "FAT12, no sector after the root directory", 12, 2, 1, 1,          4,             Either },
    { "FAT12, less than one cluster",             12, 2,  1, 1,          7,             Either, 4 },
    { "FAT32",                                    32, 2,  4, 1,          IMAGE_SECTORS, Mounts },
};

static void Put16(BYTE *p, WORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
static void Put32(BYTE *p, DWORD v) { Put16(p, (WORD)v); Put16(p + 2, (WORD)(v >> 16)); }

static BYTE FileByte(DWORD Offset)
{
    return (BYTE)(Offset * 5 + Offset / SECTOR);
}

static void PutEntry(BYTE *Fat, BYTE Bits, DWORD Index, DWORD Value)
{
    BYTE *p;

    if (Bits == 32)
    {
        Put32(Fat + Index * 4, Value & 0x0FFFFFFF);
        return;
    }
    p = Fat + Index * 3 / 2;
    if (Index & 1)
    {
        p[0] = (BYTE)((p[0] & 0x0F) | (Value << 4));
        p[1] = (BYTE)(Value >> 4);
    }
    else
    {
        p[0] = (BYTE)Value;
        p[1] = (BYTE)((p[1] & 0xF0) | ((Value >> 8) & 0x0F));
    }
}

/* The structures lie where the boot sector says as long as they fit the image; a test that is refused needs none */
static BOOL WriteImage(DWORD Test, WCHAR *Path)
{
    BOOL Fat32 = Tests[Test].Bits == 32;
    DWORD Meta, Data, Root, FirstCluster, Written = 0, i, k;
    WCHAR Dir[MAX_PATH];
    BYTE *Img, *Fat, *Entry;
    HANDLE File;
    BOOL Ok;

    if (!GetTempPathW(MAX_PATH, Dir) || !GetTempFileNameW(Dir, L"fat", 0, Path))
        return FALSE;
    Img = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, IMAGE_SECTORS * SECTOR);
    if (Img == NULL)
        return FALSE;

    Img[0] = 0xEB; Img[1] = 0x58; Img[2] = 0x90;
    memcpy(Img + 3, "MSDOS5.0", 8);
    Put16(Img + 11, SECTOR);
    Img[13] = Tests[Test].ClusterSectors ? Tests[Test].ClusterSectors : 1;
    Put16(Img + 14, Tests[Test].Reserved);
    Img[16] = Tests[Test].Fats;
    Img[21] = 0xF8;
    Put16(Img + 24, 63);
    Put16(Img + 26, 255);
    if (Fat32)
    {
        Put32(Img + 32, Tests[Test].Total);
        Put32(Img + 36, Tests[Test].SectorsPerFat);
        Put32(Img + 44, 2);
        Img[66] = 0x29;
        Put32(Img + 67, 0x12345678 + Test);
        memcpy(Img + 71, "NO NAME    FAT32   ", 19);
    }
    else
    {
        Put16(Img + 17, SECTOR / 32);
        Put16(Img + 19, (WORD)Tests[Test].Total);
        Put16(Img + 22, (WORD)Tests[Test].SectorsPerFat);
        Img[38] = 0x29;
        Put32(Img + 39, 0x12345678 + Test);
        memcpy(Img + 43, "NO NAME    FAT12   ", 19);
    }
    Img[510] = 0x55;
    Img[511] = 0xAA;

    if (Tests[Test].SectorsPerFat < 16)
    {
        /* The root directory: cluster 2, or the sector in front of it */
        Meta = Tests[Test].Reserved + Tests[Test].Fats * Tests[Test].SectorsPerFat;
        Root = Meta;
        FirstCluster = Fat32 ? 3 : 2;
        Data = Meta + 1;

        for (i = 0; i < Tests[Test].Fats; i++)
        {
            Fat = Img + (Tests[Test].Reserved + i * Tests[Test].SectorsPerFat) * SECTOR;
            PutEntry(Fat, Tests[Test].Bits, 0, 0x0FFFFFF8);
            PutEntry(Fat, Tests[Test].Bits, 1, 0x0FFFFFFF);
            if (Fat32)
                PutEntry(Fat, Tests[Test].Bits, 2, 0x0FFFFFFF);
            for (k = 0; k < FILE_CLUSTERS; k++)
            {
                PutEntry(Fat, Tests[Test].Bits, FirstCluster + k,
                         k + 1 < FILE_CLUSTERS ? FirstCluster + k + 1 : 0x0FFFFFFF);
            }
        }

        Entry = Img + Root * SECTOR;
        memcpy(Entry, "FATVOLUME  ", 11);
        Entry[11] = 0x08; /* a volume label */
        Entry += 32;
        memcpy(Entry, "HELLO   TXT", 11);
        Entry[11] = FILE_ATTRIBUTE_ARCHIVE;
        Put16(Entry + 24, (46 << 9) | (12 << 5) | 1);
        Put16(Entry + 26, (WORD)FirstCluster);
        Put32(Entry + 28, FILE_BYTES);

        for (i = 0; i < FILE_BYTES; i++)
            Img[Data * SECTOR + i] = FileByte(i);
    }

    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    Ok = File != INVALID_HANDLE_VALUE &&
         WriteFile(File, Img, IMAGE_SECTORS * SECTOR, &Written, NULL) && Written == IMAGE_SECTORS * SECTOR;
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    HeapFree(GetProcessHeap(), 0, Img);
    return Ok;
}

static DWORD Attach(HANDLE Control, PCWSTR Path, WCHAR *Letter)
{
    ATTACH_PARAMETERS Params;
    DWORD Bytes, Error = ERROR_SUCCESS;
    HANDLE File = CreateFileW(Path, FILE_READ_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    *Letter = 0;
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    ZeroMemory(&Params, sizeof(Params));
    Params.Mount.FileHandle = (ULONG64)(LONG_PTR)File;
    if (!DeviceIoControl(Control, IOCTL_VCDROM_ATTACH_IMAGE, &Params, sizeof(Params), Letter, sizeof(*Letter), &Bytes, NULL))
        Error = GetLastError();
    CloseHandle(File);
    return Error;
}

/* Ejects the disc, which takes the drive away; retried while the file system still holds closed files */
static BOOL RemoveDrive(WCHAR Letter)
{
    WCHAR Root[4] = { Letter, L':', L'\\', 0 }, Device[8];
    HANDLE Volume;
    DWORD Bytes, t;

    wsprintfW(Device, L"\\\\.\\%c:", Letter);
    for (t = 0; t < 12 && GetDriveTypeW(Root) == DRIVE_CDROM; t++)
    {
        if (t != 0)
            Sleep(250);
        Volume = CreateFileW(Device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Volume == INVALID_HANDLE_VALUE)
            Volume = CreateFileW(Device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Volume == INVALID_HANDLE_VALUE)
            break;
        if (DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL))
            DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL);
        CloseHandle(Volume);
    }
    return GetDriveTypeW(Root) != DRIVE_CDROM;
}

static BOOL ReadHello(WCHAR Letter)
{
    static BYTE Buffer[FILE_BYTES + 1];
    WCHAR Path[16];
    HANDLE File;
    DWORD Read = 0, i;
    BOOL Ok;

    wsprintfW(Path, L"%c:\\HELLO.TXT", Letter);
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = ReadFile(File, Buffer, sizeof(Buffer), &Read, NULL) && Read == FILE_BYTES;
    for (i = 0; Ok && i < FILE_BYTES; i++)
        Ok = (Buffer[i] == FileByte(i));
    CloseHandle(File);
    return Ok;
}

START_TEST(FatBootSector)
{
    WCHAR Path[MAX_PATH], Letter, Root[4] = { 0, L':', L'\\', 0 }, FsName[16], Label[MAX_PATH + 1], Pattern[8];
    WIN32_FIND_DATAW Found;
    HANDLE Control, Search;
    DWORD Error, i, SectorsPerCluster, BytesPerSector, FreeClusters, Clusters;
    BOOL Ok;

    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver (%lu)\n", GetLastError());
        return;
    }

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        if (!WriteImage(i, Path))
        {
            skip("cannot write the image\n");
            break;
        }
        Error = Attach(Control, Path, &Letter);
        ok(Error == ERROR_SUCCESS && Letter != 0, "%s: attach %lu\n", Tests[i].Name, Error);
        if (Error == ERROR_SUCCESS && Letter != 0)
        {
            Root[0] = Letter;
            FsName[0] = Label[0] = 0;
            SetLastError(0xDEADBEEF);
            Ok = GetVolumeInformationW(Root, Label, ARRAYSIZE(Label), NULL, NULL, NULL, FsName, ARRAYSIZE(FsName));
            Error = GetLastError();
            if (Tests[i].Result == Either)
            {
                trace("%s: %s, error %lu\n", Tests[i].Name, Ok ? "mounted" : "not mounted", Error);
                if (Ok)
                {
                    Ok = GetDiskFreeSpaceW(Root, &SectorsPerCluster, &BytesPerSector, &FreeClusters, &Clusters);
                    ok(!Ok || (Clusters == 0 && FreeClusters == 0), "%s: %lu clusters, %lu free\n",
                       Tests[i].Name, Clusters, FreeClusters);
                    ok(!ReadHello(Letter), "%s: HELLO.TXT has no cluster and reads back\n", Tests[i].Name);
                }
            }
            else if (Tests[i].Result == Refused)
            {
                ok(!Ok, "%s: mounted by %S\n", Tests[i].Name, FsName);
                ok(Error == ERROR_UNRECOGNIZED_VOLUME, "%s: error %lu\n", Tests[i].Name, Error);
            }
            else
            {
                ok(Ok, "%s: volume information %lu\n", Tests[i].Name, Error);
                ok(!wcscmp(FsName, Tests[i].Bits == 32 ? L"FAT32" : L"FAT"), "%s: mounted by %S\n", Tests[i].Name, FsName);
                ok(!wcscmp(Label, L"FATVOLUME"), "%s: label %S\n", Tests[i].Name, Label);
                ok(ReadHello(Letter), "%s: HELLO.TXT does not read back\n", Tests[i].Name);
                wsprintfW(Pattern, L"%c:\\*", Letter);
                Search = FindFirstFileW(Pattern, &Found);
                ok(Search != INVALID_HANDLE_VALUE && !wcscmp(Found.cFileName, L"HELLO.TXT"),
                   "%s: search %lu\n", Tests[i].Name, GetLastError());
                if (Search != INVALID_HANDLE_VALUE)
                    FindClose(Search);
            }
            ok(RemoveDrive(Letter), "%s: drive %c: is still there\n", Tests[i].Name, Letter);
        }
        DeleteFileW(Path);
    }
    CloseHandle(Control);
}

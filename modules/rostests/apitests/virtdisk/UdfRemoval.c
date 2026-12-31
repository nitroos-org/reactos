/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A UDF volume goes with its drive, whichever way the drive is removed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The image is a minimal UDF 1.02 volume (ECMA-167 descriptors, one file) built here, so that udfs mounts it.
 * The drive is removed while the volume is mounted: the shell's way (lock, dismount, eject), by closing the control
 * handle that attached it while a file of the disc is open (the media goes under the live volume, as when a real
 * disc is pulled), and after a create that a lock refused. Each way used to leave something allocated until restart:
 * the udfs volume ('WCbf' cache blocks, 'WCfr' frames, 'DWNz' buffer), the drive's device object ('Devi') or its VPB.
 */

#include <apitest.h>
#include <winbase.h>
#include <winuser.h>
#include <winioctl.h>
#include <vcdioctl.h>

#define SECTOR 2048
#define PART_START 257                      /* the partition follows the anchor at 256 */
#define FILE_BLOCKS 32
#define PART_BLOCKS (5 + FILE_BLOCKS)       /* FSD, TD, root FE, root directory, file FE, file data */
#define IMAGE_SECTORS (PART_START + PART_BLOCKS + 1) /* + a second anchor in the last sector */
#define FILE_BYTES (FILE_BLOCKS * SECTOR)
#define CYCLES 18

static BYTE FileByte(DWORD Offset)
{
    return (BYTE)(Offset * 7 + Offset / SECTOR);
}

static void Put16(BYTE *p, WORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
static void Put32(BYTE *p, DWORD v) { Put16(p, (WORD)v); Put16(p + 2, (WORD)(v >> 16)); }
static void Put64(BYTE *p, ULONGLONG v) { Put32(p, (DWORD)v); Put32(p + 4, (DWORD)(v >> 32)); }

/* CRC of ECMA-167 7.2.6: CRC-ITU-T, polynomial 0x1021, initial value 0 */
static WORD Crc(const BYTE *p, DWORD n)
{
    WORD c = 0;
    DWORD i;
    int b;
    for (i = 0; i < n; i++)
    {
        c ^= (WORD)(p[i] << 8);
        for (b = 0; b < 8; b++)
            c = (c & 0x8000) ? (WORD)((c << 1) ^ 0x1021) : (WORD)(c << 1);
    }
    return c;
}

/* Descriptor tag (ECMA-167 3/7.2): Size is the size of the whole descriptor */
static void Tag(BYTE *p, WORD Id, DWORD Location, DWORD Size)
{
    BYTE Sum = 0;
    int i;
    Put16(p, Id);
    Put16(p + 2, 2);
    Put16(p + 6, 1);
    Put16(p + 8, Crc(p + 16, Size - 16));
    Put16(p + 10, (WORD)(Size - 16));
    Put32(p + 12, Location);
    for (i = 0; i < 16; i++)
        if (i != 4)
            Sum += p[i];
    p[4] = Sum;
}

static void CharSpec(BYTE *p)
{
    memcpy(p + 1, "OSTA Compressed Unicode", 23);
}

static void DString(BYTE *p, DWORD Field, const char *s)
{
    DWORD n = (DWORD)strlen(s);
    p[0] = 8;
    memcpy(p + 1, s, n);
    p[Field - 1] = (BYTE)(n + 1);
}

static void RegId(BYTE *p, const char *Id, BOOL UdfSuffix)
{
    memcpy(p + 1, Id, strlen(Id));
    if (UdfSuffix)
        Put16(p + 24, 0x0102);
}

static void Time(BYTE *p)
{
    Put16(p, 0x1000);
    Put16(p + 2, 2026);
    p[4] = 1;
    p[5] = 1;
}

static void LongAd(BYTE *p, DWORD Length, DWORD Block)
{
    Put32(p, Length);
    Put32(p + 4, Block);
}

static void FileEntry(BYTE *p, DWORD Block, BYTE Type, DWORD Length, DWORD Blocks, DWORD DataBlock, ULONGLONG UniqueId)
{
    Put16(p + 16 + 4, 4);                   /* ICB tag: strategy 4, one entry, short allocation descriptors */
    Put16(p + 16 + 8, 1);
    p[16 + 11] = Type;
    Put32(p + 44, 0x14A5);                  /* read and execute for everybody */
    Put16(p + 48, 1);
    Put64(p + 56, Length);
    Put64(p + 64, Blocks);
    Time(p + 72);
    Time(p + 84);
    Time(p + 96);
    Put32(p + 108, 1);
    RegId(p + 128, "*ReactOS test", FALSE);
    Put64(p + 160, UniqueId);
    Put32(p + 172, 8);
    Put32(p + 176, Length);
    Put32(p + 180, DataBlock);
    Tag(p, 261, Block, 184);
}

static DWORD Fid(BYTE *p, DWORD DirBlock, BYTE Characteristics, const char *Name, DWORD Icb)
{
    DWORD NameLen = Name ? (DWORD)strlen(Name) + 1 : 0, Size = (38 + NameLen + 3) & ~3;
    Put16(p + 16, 1);
    p[18] = Characteristics;
    p[19] = (BYTE)NameLen;
    LongAd(p + 20, SECTOR, Icb);
    if (Name)
    {
        p[38] = 8;
        memcpy(p + 39, Name, NameLen - 1);
    }
    Tag(p, 257, DirBlock, Size);
    return Size;
}

static BYTE *BuildUdf(DWORD *pSize)
{
    BYTE *Img = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, IMAGE_SECTORS * SECTOR), *p;
    DWORD i, Seq, DirSize;
    static const char *Vrs[3] = { "BEA01", "NSR02", "TEA01" };

    if (Img == NULL)
        return NULL;
    for (i = 0; i < 3; i++)
    {
        p = Img + (16 + i) * SECTOR;
        memcpy(p + 1, Vrs[i], 5);
        p[6] = 1;
    }

    /* Main volume descriptor sequence at 32, reserve copy at 48 */
    for (Seq = 32; Seq <= 48; Seq += 16)
    {
        p = Img + Seq * SECTOR;                         /* primary volume descriptor */
        DString(p + 24, 32, "UDFTEST");
        Put16(p + 56, 1);
        Put16(p + 58, 1);
        Put16(p + 60, 2);
        Put16(p + 62, 2);
        Put32(p + 64, 1);
        Put32(p + 68, 1);
        DString(p + 72, 128, "UDFTEST");
        CharSpec(p + 200);
        CharSpec(p + 264);
        RegId(p + 388, "*ReactOS test", FALSE);
        Time(p + 376);
        Tag(p, 1, Seq, 512);

        p = Img + (Seq + 1) * SECTOR;                   /* implementation use volume descriptor */
        Put32(p + 16, 1);
        RegId(p + 20, "*UDF LV Info", TRUE);
        CharSpec(p + 52);
        DString(p + 116, 128, "UDFTEST");
        Tag(p, 4, Seq + 1, 512);

        p = Img + (Seq + 2) * SECTOR;                   /* partition descriptor */
        Put32(p + 16, 2);
        Put16(p + 20, 1);
        RegId(p + 24, "+NSR02", FALSE);
        Put32(p + 184, 1);
        Put32(p + 188, PART_START);
        Put32(p + 192, PART_BLOCKS);
        Tag(p, 5, Seq + 2, 512);

        p = Img + (Seq + 3) * SECTOR;                   /* logical volume descriptor */
        Put32(p + 16, 3);
        CharSpec(p + 20);
        DString(p + 84, 128, "UDFTEST");
        Put32(p + 212, SECTOR);
        RegId(p + 216, "*OSTA UDF Compliant", TRUE);
        LongAd(p + 248, SECTOR, 0);
        Put32(p + 264, 6);
        Put32(p + 268, 1);
        RegId(p + 272, "*ReactOS test", FALSE);
        Put32(p + 432, 2 * SECTOR);
        Put32(p + 436, 64);
        p[440] = 1;
        p[441] = 6;
        Put16(p + 442, 1);
        Tag(p, 6, Seq + 3, 446);

        p = Img + (Seq + 4) * SECTOR;                   /* unallocated space descriptor */
        Put32(p + 16, 4);
        Tag(p, 7, Seq + 4, 24);

        Tag(Img + (Seq + 5) * SECTOR, 8, Seq + 5, 512); /* terminating descriptor */
    }

    p = Img + 64 * SECTOR;                              /* logical volume integrity descriptor, closed */
    Time(p + 16);
    Put32(p + 28, 1);
    Put64(p + 40, 17);
    Put32(p + 72, 1);
    Put32(p + 76, 46);
    Put32(p + 84, PART_BLOCKS);
    RegId(p + 88, "*ReactOS test", FALSE);
    Put32(p + 120, 1);
    Put32(p + 124, 1);
    Put16(p + 128, 0x0102);
    Put16(p + 130, 0x0102);
    Put16(p + 132, 0x0102);
    Tag(p, 9, 64, 134);
    Tag(Img + 65 * SECTOR, 8, 65, 512);

    for (i = 256; i < IMAGE_SECTORS; i += IMAGE_SECTORS - 1 - 256)   /* anchors at 256 and in the last sector */
    {
        p = Img + i * SECTOR;
        Put32(p + 16, 6 * SECTOR);
        Put32(p + 20, 32);
        Put32(p + 24, 6 * SECTOR);
        Put32(p + 28, 48);
        Tag(p, 2, i, 512);
    }

    /* The partition: block numbers below are relative to its start */
    p = Img + PART_START * SECTOR;                      /* file set descriptor */
    Time(p + 16);
    Put16(p + 28, 3);
    Put16(p + 30, 3);
    Put32(p + 32, 1);
    Put32(p + 36, 1);
    CharSpec(p + 48);
    DString(p + 112, 128, "UDFTEST");
    CharSpec(p + 240);
    DString(p + 304, 32, "UDFTEST");
    LongAd(p + 400, SECTOR, 2);
    RegId(p + 416, "*OSTA UDF Compliant", TRUE);
    Tag(p, 256, 0, 512);
    Tag(Img + (PART_START + 1) * SECTOR, 8, 1, 512);

    p = Img + (PART_START + 3) * SECTOR;                /* root directory: parent entry, HELLO.TXT */
    DirSize = Fid(p, 3, 0x0A, NULL, 2);
    DirSize += Fid(p + DirSize, 3, 0, "HELLO.TXT", 4);
    FileEntry(Img + (PART_START + 2) * SECTOR, 2, 4, DirSize, 1, 3, 0);
    FileEntry(Img + (PART_START + 4) * SECTOR, 4, 5, FILE_BYTES, FILE_BLOCKS, 5, 16);
    for (i = 0; i < FILE_BYTES; i++)
        Img[(PART_START + 5) * SECTOR + i] = FileByte(i);

    *pSize = IMAGE_SECTORS * SECTOR;
    return Img;
}

/* Writes the image to a new file and frees it */
static BOOL WriteImage(BYTE *Img, DWORD Size, WCHAR *Path)
{
    WCHAR Dir[MAX_PATH];
    DWORD Written = 0;
    HANDLE File;
    BOOL Ok;

    if (Img == NULL || !GetTempPathW(MAX_PATH, Dir) || !GetTempFileNameW(Dir, L"udf", 0, Path))
        return FALSE;
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    Ok = (File != INVALID_HANDLE_VALUE && WriteFile(File, Img, Size, &Written, NULL) && Written == Size);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    HeapFree(GetProcessHeap(), 0, Img);
    return Ok;
}

static BOOL WriteUdf(WCHAR *Path)
{
    DWORD Size;
    BYTE *Img = BuildUdf(&Size);

    return WriteImage(Img, Size, Path);
}

static HANDLE OpenDrive(WCHAR Letter)
{
    WCHAR Dev[8];
    wsprintfW(Dev, L"\\\\.\\%c:", Letter);
    return CreateFileW(Dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static BOOL DriveExists(WCHAR Letter)
{
    WCHAR Root[4] = { Letter, L':', L'\\', 0 };
    return GetDriveTypeW(Root) == DRIVE_CDROM;
}

/* The shell's way: lock, dismount, eject, retried while the file system still holds closed files; an empty drive
 * (the open fails) gets a plain eject. Returns whether the drive is gone. */
static BOOL RemoveDrive(WCHAR Letter)
{
    DWORD Bytes, t;
    for (t = 0; t < 12 && DriveExists(Letter); t++)
    {
        HANDLE Volume = OpenDrive(Letter);
        if (Volume == INVALID_HANDLE_VALUE)
        {
            WCHAR Dev[8];
            wsprintfW(Dev, L"\\\\.\\%c:", Letter);
            Volume = CreateFileW(Dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (Volume == INVALID_HANDLE_VALUE)
                break;
        }
        else if (DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL))
        {
            DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        }
        DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL);
        CloseHandle(Volume);
        if (DriveExists(Letter))
            Sleep(250);
    }
    return !DriveExists(Letter);
}

static DWORD Attach(HANDLE Control, PCWSTR Path, ULONG Flags, WCHAR *Letter)
{
    ATTACH_PARAMETERS Params;
    DWORD Bytes, Error = ERROR_SUCCESS;
    HANDLE File = CreateFileW(Path, FILE_READ_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    *Letter = 0;
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    ZeroMemory(&Params, sizeof(Params));
    Params.Mount.FileHandle = (ULONG64)(LONG_PTR)File;
    Params.AttachFlags = Flags;
    if (!DeviceIoControl(Control, IOCTL_VCDROM_ATTACH_IMAGE, &Params, sizeof(Params), Letter, sizeof(*Letter), &Bytes, NULL))
        Error = GetLastError();
    CloseHandle(File);
    return Error;
}

static HANDLE OpenHello(WCHAR Letter)
{
    WCHAR Path[MAX_PATH];
    wsprintfW(Path, L"%c:\\HELLO.TXT", Letter);
    return CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
}

/* Reads HELLO.TXT through the cache: whether it is the file the image holds */
static BOOL ReadHello(WCHAR Letter)
{
    static BYTE Buf[FILE_BYTES];
    HANDLE File = OpenHello(Letter);
    DWORD Read = 0, i;
    BOOL Ok;

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = ReadFile(File, Buf, sizeof(Buf), &Read, NULL) && Read == FILE_BYTES;
    for (i = 0; Ok && i < FILE_BYTES; i++)
        Ok = (Buf[i] == FileByte(i));
    CloseHandle(File);
    return Ok;
}

/* Outstanding allocations of pool tag Tag (as it lies in memory), or all allocations since the system started
 * (Total), or -1 when the system does not tell */
static LONG PoolTagCount(const char *Tag, BOOL Total)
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
            if (memcmp(Info[i].Tag, Tag, 4) == 0)
            {
                if (Total)
                    Result = (LONG)(Info[i].PagedAllocs + Info[i].NonPagedAllocs);
                else
                    Result = (LONG)(Info[i].PagedAllocs - Info[i].PagedFrees + Info[i].NonPagedAllocs - Info[i].NonPagedFrees);
            }
    }
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
    return Result;
}

static LONG Outstanding(const char *Tag)
{
    return PoolTagCount(Tag, FALSE);
}

static const char *Tags[] = { "WCbf", "WCfr", "DWNz", "Devi", "VPB " };
#define TAG_COUNT (sizeof(Tags) / sizeof(Tags[0]))

/* Volumes and devices go when their last reference goes: give them a moment */
static BOOL Settled(const LONG *Before, LONG *After)
{
    DWORD i, k;
    BOOL Ok = FALSE;
    for (i = 0; i < 50 && !Ok; i++)
    {
        if (i)
            Sleep(100);
        Ok = TRUE;
        for (k = 0; k < TAG_COUNT; k++)
        {
            After[k] = Outstanding(Tags[k]);
            /* Some slack for the rest of the system, far below one per cycle */
            if (After[k] > Before[k] + 2)
                Ok = FALSE;
        }
    }
    return Ok;
}

START_TEST(UdfRemoval)
{
    WCHAR Path[MAX_PATH], Letter, Root[4] = { 0, L':', L'\\', 0 }, FsName[16];
    LONG Before[TAG_COUNT], After[TAG_COUNT];
    DWORD Error, Bytes, i, k, Removed = 0;
    HANDLE Control, Volume, File;

    if (!WriteUdf(Path))
    {
        skip("cannot write the image\n");
        return;
    }
    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver (%lu)\n", GetLastError());
        goto Cleanup;
    }

    /* The first mount loads udfs and its devices: measure after it */
    Error = Attach(Control, Path, 0, &Letter);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS || Letter == 0)
        goto Close;
    Root[0] = Letter;
    ok(ReadHello(Letter), "HELLO.TXT on %c: does not read back\n", Letter);
    /* udfs names the medium too ("UDF-CDROM") */
    FsName[0] = 0;
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)) || wcsncmp(FsName, L"UDF", 3))
    {
        skip("the image was not mounted by udfs (%S)\n", FsName);
        RemoveDrive(Letter);
        goto Close;
    }
    ok(RemoveDrive(Letter), "drive %c: is still there\n", Letter);
    Sleep(500);
    for (k = 0; k < TAG_COUNT; k++)
        Before[k] = Outstanding(Tags[k]);
    if (Before[0] < 0)
    {
        skip("no pool tag information\n");
        goto Close;
    }

    for (i = 0; i < CYCLES; i++)
    {
        HANDLE Second = INVALID_HANDLE_VALUE;

        switch (i % 6)
        {
            case 5: /* an eject through the handle that holds the volume locked, with no dismount before: the volume
                     * stays mounted, and the drive stays until the lock is gone so that the volume can be dismounted */
                Error = Attach(Control, Path, 0, &Letter);
                if (Error == ERROR_SUCCESS)
                {
                    ok(ReadHello(Letter), "cycle %lu: HELLO.TXT does not read back\n", i);
                    Volume = OpenDrive(Letter);
                    ok(Volume != INVALID_HANDLE_VALUE, "cycle %lu: open volume %lu\n", i, GetLastError());
                    if (Volume != INVALID_HANDLE_VALUE)
                    {
                        BOOL Locked = FALSE;

                        for (k = 0; k < 50 && !Locked; k++)
                        {
                            Locked = DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
                            if (!Locked)
                                Sleep(100);
                        }
                        if (!Locked)
                            skip("cycle %lu: the volume is not locked (another program holds it open)\n", i);
                        if (Locked)
                            ok(DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL),
                               "cycle %lu: eject %lu\n", i, GetLastError());
                        CloseHandle(Volume);
                        if (Locked)
                        {
                            for (k = 0; k < 100 && DriveExists(Letter); k++)
                                Sleep(100);
                            ok(!DriveExists(Letter), "cycle %lu: drive %c: stayed after the eject and the lock went\n",
                               i, Letter);
                        }
                    }
                }
                break;

            case 4: /* the media goes while somebody holds the volume locked: the drive stays until the lock is gone */
                Second = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, 0, NULL);
                Error = (Second == INVALID_HANDLE_VALUE) ? GetLastError() :
                        Attach(Second, Path, ATTACH_FLAG_DETACH_ON_CLOSE, &Letter);
                if (Error == ERROR_SUCCESS)
                {
                    ok(ReadHello(Letter), "cycle %lu: HELLO.TXT does not read back\n", i);
                    Volume = OpenDrive(Letter);
                    ok(Volume != INVALID_HANDLE_VALUE, "cycle %lu: open volume %lu\n", i, GetLastError());
                    if (Volume != INVALID_HANDLE_VALUE)
                    {
                        /* The lock is refused while another program has the new volume open (the shell looks at
                         * a drive that appears): tried for a while, as a program that locks a volume does. Without
                         * the lock the case cannot be set up: the drive then goes as in the other cases. */
                        BOOL Locked = FALSE;

                        for (k = 0; k < 50 && !Locked; k++)
                        {
                            Locked = DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
                            if (!Locked)
                                Sleep(100);
                        }
                        if (!Locked)
                            skip("cycle %lu: the volume is not locked (another program holds it open)\n", i);
                        CloseHandle(Second);
                        Second = INVALID_HANDLE_VALUE;
                        Sleep(1500);
                        DeviceIoControl(Volume, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
                        CloseHandle(Volume);
                        for (k = 0; k < 100 && DriveExists(Letter); k++)
                            Sleep(100);
                        ok(!DriveExists(Letter), "cycle %lu: drive %c: stayed after the lock went\n", i, Letter);
                    }
                }
                break;

            case 0: /* the shell's way while the volume is mounted */
                Error = Attach(Control, Path, 0, &Letter);
                if (Error == ERROR_SUCCESS)
                    ReadHello(Letter);
                break;

            case 1: /* the media goes under the live volume with a file open: the attaching handle is closed */
                Second = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, 0, NULL);
                Error = (Second == INVALID_HANDLE_VALUE) ? GetLastError() :
                        Attach(Second, Path, ATTACH_FLAG_DETACH_ON_CLOSE, &Letter);
                if (Error == ERROR_SUCCESS)
                {
                    /* Nothing of the file is read before the media goes: the read below goes through the cache, and
                     * the paging read under it fails. The error comes back to the caller as it is. */
                    File = OpenHello(Letter);
                    ok(File != INVALID_HANDLE_VALUE, "cycle %lu: open %lu\n", i, GetLastError());
                    CloseHandle(Second);
                    Second = INVALID_HANDLE_VALUE;
                    if (File != INVALID_HANDLE_VALUE)
                    {
                        BYTE Data[512];

                        SetLastError(0xdeadbeef);
                        ok(!ReadFile(File, Data, sizeof(Data), &Bytes, NULL),
                           "cycle %lu: the file reads after the media went\n", i);
                        ok(GetLastError() == ERROR_NOT_READY, "cycle %lu: read after the media went: %lu\n", i,
                           GetLastError());
                        CloseHandle(File);
                    }
                }
                break;

            case 3: /* the order of an exiting process: the attaching handle closes first, then a file read through
                     * the cache and a directory search; nobody ejects: the drive and its volume go by themselves */
                Second = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, 0, NULL);
                Error = (Second == INVALID_HANDLE_VALUE) ? GetLastError() :
                        Attach(Second, Path, ATTACH_FLAG_DETACH_ON_CLOSE, &Letter);
                if (Error == ERROR_SUCCESS)
                {
                    WCHAR Pattern[8];
                    WIN32_FIND_DATAW Found;
                    HANDLE Search;

                    ok(ReadHello(Letter), "cycle %lu: HELLO.TXT does not read back\n", i);
                    File = OpenHello(Letter);
                    ok(File != INVALID_HANDLE_VALUE, "cycle %lu: open %lu\n", i, GetLastError());
                    wsprintfW(Pattern, L"%c:\\*", Letter);
                    Search = FindFirstFileW(Pattern, &Found);
                    ok(Search != INVALID_HANDLE_VALUE, "cycle %lu: search %lu\n", i, GetLastError());
                    CloseHandle(Second);
                    Second = INVALID_HANDLE_VALUE;
                    if (Search != INVALID_HANDLE_VALUE)
                        FindClose(Search);
                    if (File != INVALID_HANDLE_VALUE)
                        CloseHandle(File);
                    for (k = 0; k < 100 && DriveExists(Letter); k++)
                        Sleep(100);
                    ok(!DriveExists(Letter), "cycle %lu: drive %c: stayed after its handles went\n", i, Letter);
                }
                break;

            default: /* a create while the volume is locked fails, then the drive goes */
                Error = Attach(Control, Path, 0, &Letter);
                if (Error == ERROR_SUCCESS)
                {
                    ReadHello(Letter);
                    Volume = OpenDrive(Letter);
                    ok(Volume != INVALID_HANDLE_VALUE, "cycle %lu: open volume %lu\n", i, GetLastError());
                    if (Volume != INVALID_HANDLE_VALUE)
                    {
                        if (DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL))
                        {
                            File = OpenHello(Letter);
                            ok(File == INVALID_HANDLE_VALUE, "cycle %lu: a create on a locked volume succeeded\n", i);
                            if (File != INVALID_HANDLE_VALUE)
                                CloseHandle(File);
                            DeviceIoControl(Volume, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
                        }
                        CloseHandle(Volume);
                    }
                }
                break;
        }
        if (Second != INVALID_HANDLE_VALUE)
            CloseHandle(Second);
        ok(Error == ERROR_SUCCESS && Letter != 0, "cycle %lu: attach %lu\n", i, Error);
        if (Error != ERROR_SUCCESS || Letter == 0)
            continue;
        if (RemoveDrive(Letter))
            Removed++;
    }
    ok(Removed == CYCLES, "%lu of %d drives removed\n", Removed, CYCLES);

    ok(Settled(Before, After), "UDF volumes or drives left behind\n");
    for (k = 0; k < TAG_COUNT; k++)
        trace("'%s' outstanding %ld -> %ld\n", Tags[k], Before[k], After[k]);

Close:
    CloseHandle(Control);
Cleanup:
    DeleteFileW(Path);
}

#define REMOUNTS 100

static const char *RemountTags[] = { "DWNf", "DWNz", "WCbf", "WCfr", "Devi", "VPB " };
#define REMOUNT_TAG_COUNT (sizeof(RemountTags) / sizeof(RemountTags[0]))

/* A volume that stays in its drive but is dismounted is mounted again by the next access: every round makes a
 * new udfs volume and the old one goes with its last handle. Nothing of a round stays allocated. */
START_TEST(UdfRemount)
{
    WCHAR Path[MAX_PATH], Letter, Root[4] = { 0, L':', L'\\', 0 }, FsName[16];
    LONG Before[REMOUNT_TAG_COUNT], After[REMOUNT_TAG_COUNT], MountsBefore = -1;
    DWORD Error, Bytes, i, k, Done = 0;
    HANDLE Control, Volume;
    BOOL Ok;

    if (!WriteUdf(Path))
    {
        skip("cannot write the image\n");
        return;
    }
    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver (%lu)\n", GetLastError());
        goto Cleanup;
    }

    Error = Attach(Control, Path, 0, &Letter);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS || Letter == 0)
        goto Close;
    Root[0] = Letter;
    FsName[0] = 0;
    if (!ReadHello(Letter) || !GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)) ||
        wcsncmp(FsName, L"UDF", 3))
    {
        skip("the image was not mounted by udfs (%S)\n", FsName);
        RemoveDrive(Letter);
        goto Close;
    }

    /* The first rounds set up what the file system keeps for good (its caches, the worker threads) */
    for (i = 0; i < 4 + REMOUNTS; i++)
    {
        if (i == 4)
        {
            Sleep(500);
            for (k = 0; k < REMOUNT_TAG_COUNT; k++)
                Before[k] = Outstanding(RemountTags[k]);
            if (Before[0] < 0)
            {
                skip("no pool tag information\n");
                goto Remove;
            }
            /* udfs allocates one 'DWNz' buffer for every volume it mounts */
            MountsBefore = PoolTagCount("DWNz", TRUE);
        }
        Volume = OpenDrive(Letter);
        if (Volume == INVALID_HANDLE_VALUE)
        {
            ok(0, "round %lu: open volume %lu\n", i, GetLastError());
            continue;
        }
        /* The file system holds the files of the last round for a moment after their handles are closed */
        for (k = 0; k < 50; k++)
        {
            Ok = DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
            if (Ok)
                break;
            Sleep(100);
        }
        ok(Ok, "round %lu: lock %lu\n", i, GetLastError());
        if (Ok)
        {
            Ok = DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
            ok(Ok, "round %lu: dismount %lu\n", i, GetLastError());
            DeviceIoControl(Volume, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        }
        CloseHandle(Volume);
        ok(ReadHello(Letter), "round %lu: HELLO.TXT does not read back after the remount\n", i);
        if (i >= 4)
            Done++;
    }
    ok(Done == REMOUNTS, "%lu of %d rounds\n", Done, REMOUNTS);

    if (MountsBefore >= 0)
    {
        LONG Mounts = PoolTagCount("DWNz", TRUE) - MountsBefore;

        trace("%ld volumes mounted in %d rounds\n", Mounts, REMOUNTS);
        ok(Mounts >= REMOUNTS, "only %ld volumes mounted in %d rounds\n", Mounts, REMOUNTS);
    }

    if (Before[0] >= 0)
    {
        /* The old volumes go when their last reference goes: give them a moment */
        for (i = 0; i < 50; i++)
        {
            Ok = TRUE;
            for (k = 0; k < REMOUNT_TAG_COUNT; k++)
            {
                After[k] = Outstanding(RemountTags[k]);
                /* Some slack for the rest of the system, far below one per round */
                if (After[k] > Before[k] + 4)
                    Ok = FALSE;
            }
            if (Ok)
                break;
            Sleep(100);
        }
        for (k = 0; k < REMOUNT_TAG_COUNT; k++)
            trace("'%s' outstanding %ld -> %ld\n", RemountTags[k], Before[k], After[k]);
        ok(Ok, "allocations left behind by %d remounts\n", REMOUNTS);
    }

Remove:
    RemoveDrive(Letter);
Close:
    CloseHandle(Control);
Cleanup:
    DeleteFileW(Path);
}

/* The label of a volume is the logical volume identifier of its file set descriptor, a field of 128 bytes: the
 * compression ID (8 or 16 bits for a character), the characters, and in the last byte the number of bytes used.
 * That is up to 126 characters; a volume label has 32 at most, the rest is cut. */
START_TEST(UdfVolumeLabel)
{
    static const struct
    {
        BYTE CompId, Used;      /* the first and the last byte of the field */
        DWORD Label;            /* characters of the label */
    } Tests[] =
    {
        { 8, 8, 7 }, { 8, 32, 31 }, { 8, 33, 32 }, { 8, 34, 32 }, { 8, 127, 32 }, { 8, 255, 32 },
        { 16, 63, 31 }, { 16, 65, 32 }, { 16, 67, 32 }, { 16, 127, 32 }, { 16, 126, 32 }, { 16, 255, 32 },
        { 8, 0, 0 }, { 8, 1, 0 }, { 16, 1, 0 }, { 16, 2, 0 }, { 99, 127, 0 },
    };
    WCHAR Path[MAX_PATH], Letter, Root[4] = { 0, L':', L'\\', 0 }, FsName[16], Label[MAX_PATH + 1], Expected[33];
    WIN32_FIND_DATAW Found;
    WCHAR Pattern[8];
    HANDLE Control, Search;
    DWORD Error, Size, i, k;
    BYTE *Img, *Field;
    BOOL Ok;

    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver (%lu)\n", GetLastError());
        return;
    }

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        Img = BuildUdf(&Size);
        if (Img == NULL)
        {
            skip("no memory\n");
            break;
        }
        Field = Img + PART_START * SECTOR + 112;
        ZeroMemory(Field, 128);
        Field[0] = Tests[i].CompId;
        for (k = 0; k < 126; k++)
        {
            /* 16 bits: big endian, U+0141 and up */
            if (Tests[i].CompId == 16)
                Field[1 + k] = (k & 1) ? (BYTE)(0x41 + k / 2 % 26) : 1;
            else
                Field[1 + k] = (BYTE)('A' + k % 26);
        }
        Field[127] = Tests[i].Used;
        Tag(Img + PART_START * SECTOR, 256, 0, 512);
        for (k = 0; k < Tests[i].Label; k++)
            Expected[k] = (WCHAR)((Tests[i].CompId == 16 ? 0x141 : 'A') + k % 26);
        Expected[k] = 0;

        if (!WriteImage(Img, Size, Path))
        {
            skip("cannot write the image\n");
            break;
        }
        Error = Attach(Control, Path, 0, &Letter);
        ok(Error == ERROR_SUCCESS && Letter != 0, "test %lu: attach %lu\n", i, Error);
        if (Error == ERROR_SUCCESS && Letter != 0)
        {
            Root[0] = Letter;
            FsName[0] = Label[0] = 0;
            Ok = GetVolumeInformationW(Root, Label, ARRAYSIZE(Label), NULL, NULL, NULL, FsName, ARRAYSIZE(FsName));
            ok(Ok, "test %lu: volume information %lu\n", i, GetLastError());
            ok(!wcsncmp(FsName, L"UDF", 3), "test %lu: mounted by %S\n", i, FsName);
            ok(!wcscmp(Label, Expected), "test %lu: label of %d characters, expected %lu\n",
               i, lstrlenW(Label), Tests[i].Label);
            ok(ReadHello(Letter), "test %lu: HELLO.TXT does not read back\n", i);
            wsprintfW(Pattern, L"%c:\\*", Letter);
            Search = FindFirstFileW(Pattern, &Found);
            ok(Search != INVALID_HANDLE_VALUE, "test %lu: search %lu\n", i, GetLastError());
            if (Search != INVALID_HANDLE_VALUE)
                FindClose(Search);
            ok(RemoveDrive(Letter), "test %lu: drive %c: is still there\n", i, Letter);
        }
        DeleteFileW(Path);
    }
    CloseHandle(Control);
}

/* Damaged descriptors that the volume can do without: it is mounted, and its file reads back. The test stops
 * a system whose udfs trusts the counts. */
START_TEST(UdfDescriptors)
{
    static const DWORD Counts[] = { 1, 253, 254, 4096, 0x1FFFFFFF, 0xFFFFFFFF };
    WCHAR Path[MAX_PATH], Letter;
    DWORD Error, Size, i;
    HANDLE Control;
    BYTE *Img, *p;

    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver (%lu)\n", GetLastError());
        return;
    }
    for (i = 0; i <= ARRAYSIZE(Counts); i++)
    {
        Img = BuildUdf(&Size);
        if (Img == NULL)
        {
            skip("no memory\n");
            break;
        }
        if (i < ARRAYSIZE(Counts))
        {
            /* The unallocated space descriptor of the reserve sequence: more extents than the sector holds (253) */
            p = Img + 52 * SECTOR;
            FillMemory(p + 24, SECTOR - 24, 0x11);
            Put32(p + 20, Counts[i]);
            Tag(p, 7, 52, 24);
        }
        else
        {
            /* The integrity sequence starts with the terminating descriptor */
            p = Img + 64 * SECTOR;
            ZeroMemory(p, SECTOR);
            Tag(p, 8, 64, 512);
        }
        if (!WriteImage(Img, Size, Path))
        {
            skip("cannot write the image\n");
            break;
        }
        Error = Attach(Control, Path, 0, &Letter);
        ok(Error == ERROR_SUCCESS && Letter != 0, "test %lu: attach %lu\n", i, Error);
        if (Error == ERROR_SUCCESS && Letter != 0)
        {
            ok(ReadHello(Letter), "test %lu: HELLO.TXT does not read back\n", i);
            ok(RemoveDrive(Letter), "test %lu: drive %c: is still there\n", i, Letter);
        }
        DeleteFileW(Path);
    }
    CloseHandle(Control);
}

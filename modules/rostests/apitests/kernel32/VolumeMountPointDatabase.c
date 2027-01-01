/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The mount manager makes its database on a volume when it has a mount point to record, not when it looks
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The system volume is mounted in a folder of its own. Nothing is done when its database has entries of others.
 * What Windows does with the file was not measured.
 */

#include "precomp.h"
#include <winioctl.h>

#define NO_FILE ((DWORD)-1)
#define NOT_READ ((DWORD)-2)

static WCHAR g_Database[MAX_PATH];

static void EnablePrivilege(PCWSTR Name)
{
    TOKEN_PRIVILEGES Privileges = { 1 };
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(Token);
}

/* The mount manager shares the file with nobody while it works on it */
static HANDLE OpenDatabase(DWORD Access, DWORD Flags)
{
    HANDLE File;
    int i;

    for (i = 0; i < 100; i++)
    {
        File = CreateFileW(g_Database, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | Flags, NULL);
        if (File != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION)
            break;
        Sleep(50);
    }
    return File;
}

/* The size of the database, and whether it names the volume */
static DWORD ReadDatabase(PCWSTR Volume, BOOL *Found)
{
    static BYTE Buffer[16384];
    HANDLE File = OpenDatabase(GENERIC_READ, 0);
    DWORD Length = wcslen(Volume) * sizeof(WCHAR), Size = 0, i;

    *Found = FALSE;
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? NO_FILE : NOT_READ;
    if (!ReadFile(File, Buffer, sizeof(Buffer), &Size, NULL))
        Size = NOT_READ;
    CloseHandle(File);
    for (i = 0; Size != NOT_READ && !*Found && i + Length <= Size; i++)
        *Found = !memcmp(Buffer + i, Volume, Length);
    return Size;
}

static BOOL RemoveDatabase(void)
{
    HANDLE File = OpenDatabase(DELETE, FILE_FLAG_DELETE_ON_CLOSE);

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    return CloseHandle(File);
}

/* A link to a folder has the tag of a mount point, too, but there is nothing to record for it */
static BOOL MakeFolderLink(PCWSTR Link, PCWSTR Target)
{
    BYTE Data[1024] = { 0 };
    PREPARSE_DATA_BUFFER Reparse = (PREPARSE_DATA_BUFFER)Data;
    WCHAR Name[MAX_PATH];
    WORD Length;
    HANDLE Folder;
    DWORD Bytes;
    BOOL Ret;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\??\\%ls", Target);
    Length = (WORD)(wcslen(Name) * sizeof(WCHAR));
    if (!CreateDirectoryW(Link, NULL))
        return FALSE;
    Folder = CreateFileW(Link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (Folder == INVALID_HANDLE_VALUE)
        return FALSE;
    Reparse->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    Reparse->ReparseDataLength = 8 + Length + 2 * sizeof(WCHAR);
    Reparse->MountPointReparseBuffer.SubstituteNameLength = Length;
    Reparse->MountPointReparseBuffer.PrintNameOffset = Length + sizeof(WCHAR);
    memcpy(Reparse->MountPointReparseBuffer.PathBuffer, Name, Length);
    Ret = DeviceIoControl(Folder, FSCTL_SET_REPARSE_POINT, Data, 8 + Reparse->ReparseDataLength, NULL, 0, &Bytes, NULL);
    CloseHandle(Folder);
    return Ret;
}

START_TEST(VolumeMountPointDatabase)
{
    WCHAR Temp[MAX_PATH], Root[MAX_PATH], Folder[MAX_PATH], Link[MAX_PATH], Volume[MAX_PATH], Name[MAX_PATH];
    DWORD Before, Size, i;
    BOOL Found, Mounted = FALSE;

    if (!is_reactos())
    {
        skip("not measured on Windows\n");
        return;
    }
    EnablePrivilege(L"SeBackupPrivilege");
    EnablePrivilege(L"SeRestorePrivilege");

    if (!GetTempPathW(ARRAYSIZE(Temp), Temp) || !GetVolumePathNameW(Temp, Root, ARRAYSIZE(Root)) ||
        !GetVolumeNameForVolumeMountPointW(Root, Volume, ARRAYSIZE(Volume)))
    {
        skip("no volume of the temporary folder: %lu\n", GetLastError());
        return;
    }
    StringCchPrintfW(g_Database, ARRAYSIZE(g_Database), L"%lsSystem Volume Information\\MountPointManagerRemoteDatabase", Root);
    /* The name as the database has it: \??\Volume{GUID} */
    StringCchCopyW(Name, ARRAYSIZE(Name), Volume);
    Name[1] = L'?';
    Name[wcslen(Name) - 1] = 0;

    Before = ReadDatabase(Name, &Found);
    if (Before != NO_FILE && Before != 0)
    {
        skip("the database of %ls has entries or cannot be read: %ld, error %lu\n", Root, Before, GetLastError());
        return;
    }

    StringCchPrintfW(Folder, ARRAYSIZE(Folder), L"%lsmpdb-%lu\\", Temp, GetCurrentProcessId());
    StringCchPrintfW(Link, ARRAYSIZE(Link), L"%lsmpdl-%lu", Temp, GetCurrentProcessId());
    if (!CreateDirectoryW(Folder, NULL))
    {
        skip("no folder %ls: %lu\n", Folder, GetLastError());
        return;
    }
    if (!SetVolumeMountPointW(Folder, Volume))
    {
        ok(GetLastError() == ERROR_INVALID_FUNCTION, "SetVolumeMountPointW: %lu\n", GetLastError());
        skip("the file system of %ls keeps no mount points\n", Root);
        goto Cleanup;
    }
    Mounted = TRUE;
    ok(MakeFolderLink(Link, Temp), "no link %ls: %lu\n", Link, GetLastError());
    Size = ReadDatabase(Name, &Found);
    ok(Found, "the mount point is not in the database: size %ld\n", Size);

    /* The mount manager still works on what was just mounted, and may have it to record once more */
    for (i = 0; i < 10; i++)
    {
        Sleep(500);
        Size = ReadDatabase(Name, &Found);
        if (Size == NO_FILE)
            break;
        ok(RemoveDatabase(), "cannot delete the database: %lu\n", GetLastError());
    }
    ok(Size == NO_FILE, "the database is still there: size %ld\n", Size);

    /* Nothing is left to record: the mount manager looks for the entry, and at the volume, and makes no file */
    Mounted = !DeleteVolumeMountPointW(Folder);
    ok(!Mounted, "DeleteVolumeMountPointW: %lu\n", GetLastError());
    for (i = 0; i < 20; i++)
    {
        Size = ReadDatabase(Name, &Found);
        if (Size != NO_FILE)
            break;
        Sleep(100);
    }
    ok(Size == NO_FILE, "a database was made without an entry: size %ld\n", Size);

    /* A new mount point is recorded, also when the file was lost */
    Mounted = SetVolumeMountPointW(Folder, Volume);
    ok(Mounted, "SetVolumeMountPointW again: %lu\n", GetLastError());
    Size = ReadDatabase(Name, &Found);
    ok(Found, "the mount point is not in the new database: size %ld\n", Size);

    /* And its entry goes with it */
    Mounted = !DeleteVolumeMountPointW(Folder);
    ok(!Mounted, "DeleteVolumeMountPointW again: %lu\n", GetLastError());
    for (i = 0; i < 50; i++)
    {
        Size = ReadDatabase(Name, &Found);
        if (Size == 0)
            break;
        Sleep(100);
    }
    ok(Size == 0, "the database keeps the entry: size %ld\n", Size);

Cleanup:
    if (Mounted)
        DeleteVolumeMountPointW(Folder);
    RemoveDirectoryW(Link);
    RemoveDirectoryW(Folder);
    if (Before == NO_FILE && ReadDatabase(Name, &Found) == 0)
        RemoveDatabase();
}

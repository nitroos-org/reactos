/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who may do what with the private interface of the virtual CD-ROM driver
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The images here are plain files of a known pattern: the driver serves sectors and the rows read them back
 * through the drive, no file system of the disc is needed.
 */

#include <apitest.h>
#include <winbase.h>
#include <winuser.h>
#include <winioctl.h>
#include <sddl.h>
#include <vcdioctl.h>

#define IMAGE_SIZE (64 * 1024)

/* Deletes Path; a file whose DACL keeps the caller out gets a new DACL first (its owner may always set one) */
static BOOL ForceDelete(PCWSTR Path)
{
    PSECURITY_DESCRIPTOR Sd;

    if (DeleteFileW(Path) || GetLastError() == ERROR_FILE_NOT_FOUND)
        return TRUE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &Sd, NULL))
    {
        SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Sd);
        LocalFree(Sd);
    }
    return DeleteFileW(Path);
}

static BOOL MakeImage(PCWSTR Name, BYTE Fill, PCWSTR Sddl, WCHAR *Path)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    PSECURITY_DESCRIPTOR Sd = NULL;
    WCHAR Dir[MAX_PATH];
    HANDLE File;
    BYTE Data[IMAGE_SIZE];
    DWORD Written;
    BOOL Ok;

    GetTempPathW(MAX_PATH, Dir);
    wsprintfW(Path, L"%s%s", Dir, Name);
    ForceDelete(Path);
    if (Sddl != NULL)
    {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
            return FALSE;
        Sa.lpSecurityDescriptor = Sd;
    }
    /* The creator gets the access it asks for, whatever the DACL of the new file says */
    File = CreateFileW(Path, GENERIC_WRITE, 0, &Sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Sd != NULL)
        LocalFree(Sd);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    memset(Data, Fill, sizeof(Data));
    Ok = WriteFile(File, Data, sizeof(Data), &Written, NULL) && Written == sizeof(Data);
    CloseHandle(File);
    return Ok;
}

static HANDLE OpenControl(void)
{
    return CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static HANDLE OpenDrive(WCHAR Letter)
{
    WCHAR Dev[8] = { L'\\', L'\\', L'.', L'\\', Letter, L':', 0 };

    return CreateFileW(Dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* Sends a control code with no buffers to drive Letter; returns the error (ERROR_SUCCESS on success) */
static DWORD DriveIoctl(WCHAR Letter, DWORD Code)
{
    HANDLE Drive;
    DWORD Bytes, Error = ERROR_SUCCESS;

    Drive = OpenDrive(Letter);
    if (Drive == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!DeviceIoControl(Drive, Code, NULL, 0, NULL, 0, &Bytes, NULL))
        Error = GetLastError();
    CloseHandle(Drive);
    return Error;
}

/* The first byte of the disc in drive Letter, or -1 when it cannot be read */
static int FirstByte(WCHAR Letter)
{
    HANDLE Drive;
    BYTE Sector[2048];
    DWORD Read;
    int Result = -1;

    Drive = OpenDrive(Letter);
    if (Drive == INVALID_HANDLE_VALUE)
        return -1;
    if (ReadFile(Drive, Sector, sizeof(Sector), &Read, NULL) && Read == sizeof(Sector))
        Result = Sector[0];
    CloseHandle(Drive);
    return Result;
}

/* Mounts the file Handle on drive Letter with the display path DisplayPath (a full DOS path, given as an NT path) */
static DWORD MountOn(WCHAR Letter, HANDLE File, PCWSTR DisplayPath)
{
    MOUNT_PARAMETERS Params;
    WCHAR NtPath[MAX_PATH + 8];
    HANDLE Drive;
    DWORD Bytes, Error = ERROR_SUCCESS;

    ZeroMemory(&Params, sizeof(Params));
    Params.FileHandle = (ULONG64)(LONG_PTR)File;
    wsprintfW(NtPath, L"\\??\\%s", DisplayPath);
    Params.Length = (USHORT)min(lstrlenW(NtPath) * sizeof(WCHAR), sizeof(Params.Path));
    memcpy(Params.Path, NtPath, Params.Length);

    Drive = OpenDrive(Letter);
    if (Drive == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!DeviceIoControl(Drive, IOCTL_VCDROM_MOUNT_IMAGE, &Params, sizeof(Params), NULL, 0, &Bytes, NULL))
        Error = GetLastError();
    CloseHandle(Drive);
    return Error;
}

static DWORD AttachOn(HANDLE Control, HANDLE File, WCHAR Wanted, WCHAR *Letter)
{
    ATTACH_PARAMETERS Attach;
    DWORD Bytes;

    ZeroMemory(&Attach, sizeof(Attach));
    Attach.Mount.FileHandle = (ULONG64)(LONG_PTR)File;
    Attach.Letter = Wanted;
    *Letter = 0;
    if (!DeviceIoControl(Control, IOCTL_VCDROM_ATTACH_IMAGE, &Attach, sizeof(Attach), Letter, sizeof(*Letter), &Bytes, NULL))
        return GetLastError();
    return ERROR_SUCCESS;
}

static DWORD CreateDrive(HANDLE Control, WCHAR *Letter)
{
    DWORD Bytes;

    *Letter = 0;
    if (!DeviceIoControl(Control, IOCTL_VCDROM_CREATE_DRIVE, NULL, 0, Letter, sizeof(*Letter), &Bytes, NULL))
        return GetLastError();
    return ERROR_SUCCESS;
}

/* A token of this process for impersonation at Level, with the Administrators group made deny-only if Filter */
static HANDLE MakeThreadToken(SECURITY_IMPERSONATION_LEVEL Level, BOOL Filter)
{
    HANDLE Process, Restricted = NULL, Result = NULL;
    SID_AND_ATTRIBUTES Disable;
    BYTE AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(AdminSid);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Process))
        return NULL;
    if (Filter)
    {
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &Size))
        {
            CloseHandle(Process);
            return NULL;
        }
        Disable.Sid = AdminSid;
        Disable.Attributes = 0;
        if (!CreateRestrictedToken(Process, 0, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
        {
            CloseHandle(Process);
            return NULL;
        }
    }
    if (!DuplicateTokenEx(Restricted ? Restricted : Process, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, Level,
                          TokenImpersonation, &Result))
        Result = NULL;
    if (Restricted)
        CloseHandle(Restricted);
    CloseHandle(Process);
    return Result;
}

static BOOL IsAdmin(void)
{
    BYTE AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(AdminSid);
    BOOL Member = FALSE;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &Size))
        return FALSE;
    return CheckTokenMembership(NULL, AdminSid, &Member) && Member;
}

START_TEST(DriverAccess)
{
    WCHAR PathA[MAX_PATH], PathB[MAX_PATH], Letter = 0, Other = 0;
    HANDLE Control, FileA, Probe, Token;
    DWORD Error;

    Control = OpenControl();
    if (Control == INVALID_HANDLE_VALUE)
    {
        skip("no virtual CD-ROM driver: %lu\n", GetLastError());
        return;
    }
    if (!IsAdmin())
    {
        skip("the rows need an administrator\n");
        CloseHandle(Control);
        return;
    }

    /* A: an image of the caller; B: a file only the system may read */
    if (!MakeImage(L"vcdaccA.img", 'A', NULL, PathA) ||
        !MakeImage(L"vcdaccB.img", 'B', L"D:P(A;;FA;;;SY)", PathB))
    {
        skip("cannot write the images: %lu\n", GetLastError());
        CloseHandle(Control);
        return;
    }
    Probe = CreateFileW(PathB, FILE_READ_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(Probe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "the caller can read B: %lu\n", GetLastError());
    if (Probe != INVALID_HANDLE_VALUE)
        CloseHandle(Probe);

    FileA = CreateFileW(PathA, FILE_READ_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(FileA != INVALID_HANDLE_VALUE, "open A: %lu\n", GetLastError());

    /* 1. A reload opens the stored path with the access of the caller, never with the access of the system */
    Error = CreateDrive(Control, &Letter);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS && FileA != INVALID_HANDLE_VALUE)
    {
        Error = MountOn(Letter, FileA, PathB);
        ok_dec(Error, ERROR_SUCCESS);
        ok_int(FirstByte(Letter), 'A');
        ok_dec(DriveIoctl(Letter, IOCTL_STORAGE_EJECT_MEDIA), ERROR_SUCCESS);
        Error = DriveIoctl(Letter, IOCTL_STORAGE_LOAD_MEDIA);
        ok_dec(Error, ERROR_ACCESS_DENIED);
        ok(FirstByte(Letter) != 'B', "the file the caller cannot read is readable through the drive\n");

        /* The reload of an image the caller can open still works */
        Error = MountOn(Letter, FileA, PathA);
        ok_dec(Error, ERROR_SUCCESS);
        ok_dec(DriveIoctl(Letter, IOCTL_STORAGE_EJECT_MEDIA), ERROR_SUCCESS);
        ok_int(FirstByte(Letter), -1);
        ok_dec(DriveIoctl(Letter, IOCTL_STORAGE_LOAD_MEDIA), ERROR_SUCCESS);
        ok_int(FirstByte(Letter), 'A');

        ok_dec(DriveIoctl(Letter, IOCTL_VCDROM_DELETE_DRIVE), ERROR_SUCCESS);
    }

    /* 2. Without the Administrators group: no empty drive, no letter of one's choice, but an attach works */
    Token = MakeThreadToken(SecurityImpersonation, TRUE);
    ok(Token != NULL, "restricted token: %lu\n", GetLastError());
    if (Token != NULL && FileA != INVALID_HANDLE_VALUE)
    {
        ok(SetThreadToken(NULL, Token), "SetThreadToken: %lu\n", GetLastError());
        Error = CreateDrive(Control, &Other);
        ok_dec(Error, ERROR_ACCESS_DENIED);
        Error = AttachOn(Control, FileA, L'Q', &Other);
        ok_dec(Error, ERROR_ACCESS_DENIED);
        Error = AttachOn(Control, FileA, 0, &Letter);
        ok_dec(Error, ERROR_SUCCESS);
        RevertToSelf();
        CloseHandle(Token);
        if (Other != 0)
            DriveIoctl(Other, IOCTL_VCDROM_DELETE_DRIVE);

        if (Error == ERROR_SUCCESS)
        {
            HANDLE Drive;
            DWORD Bytes;

            ok_int(FirstByte(Letter), 'A');

            /* 3. A token that only identifies its user cannot act as that user (owner or administrator) */
            Drive = OpenDrive(Letter);
            ok(Drive != INVALID_HANDLE_VALUE, "open the drive: %lu\n", GetLastError());
            Token = MakeThreadToken(SecurityIdentification, FALSE);
            ok(Token != NULL, "identification token: %lu\n", GetLastError());
            if (Drive != INVALID_HANDLE_VALUE && Token != NULL)
            {
                ok(SetThreadToken(NULL, Token), "SetThreadToken: %lu\n", GetLastError());
                SetLastError(0xdeadbeef);
                ok(!DeviceIoControl(Drive, IOCTL_VCDROM_DELETE_DRIVE, NULL, 0, NULL, 0, &Bytes, NULL),
                   "an identification token removed the drive\n");
                ok_dec(GetLastError(), ERROR_ACCESS_DENIED);
                RevertToSelf();
            }
            if (Token != NULL)
                CloseHandle(Token);
            if (Drive != INVALID_HANDLE_VALUE)
                CloseHandle(Drive);

            /* The owner itself can */
            ok_dec(DriveIoctl(Letter, IOCTL_STORAGE_EJECT_MEDIA), ERROR_SUCCESS);
            ok_int(FirstByte(Letter), -1);
        }
    }

    /* 4. A drive attached with ATTACH_FLAG_DETACH_ON_CLOSE goes with the control handle that attached it */
    if (FileA != INVALID_HANDLE_VALUE)
    {
        HANDLE Second = OpenControl();
        ATTACH_PARAMETERS Attach;
        DWORD Bytes;

        ok(Second != INVALID_HANDLE_VALUE, "second control handle: %lu\n", GetLastError());
        ZeroMemory(&Attach, sizeof(Attach));
        Attach.Mount.FileHandle = (ULONG64)(LONG_PTR)FileA;
        Attach.AttachFlags = ATTACH_FLAG_DETACH_ON_CLOSE;
        Letter = 0;
        ok(DeviceIoControl(Second, IOCTL_VCDROM_ATTACH_IMAGE, &Attach, sizeof(Attach), &Letter, sizeof(Letter), &Bytes, NULL),
           "attach: %lu\n", GetLastError());
        if (Letter != 0)
        {
            ok_int(FirstByte(Letter), 'A');
            CloseHandle(Second);
            Second = INVALID_HANDLE_VALUE;
            ok_int(FirstByte(Letter), -1);
            ok(DriveIoctl(Letter, IOCTL_STORAGE_EJECT_MEDIA) != ERROR_SUCCESS, "the drive is still there after the close\n");
        }
        if (Second != INVALID_HANDLE_VALUE)
            CloseHandle(Second);
    }

    if (FileA != INVALID_HANDLE_VALUE)
        CloseHandle(FileA);
    CloseHandle(Control);
    ok(ForceDelete(PathA), "delete A: %lu\n", GetLastError());
    ok(ForceDelete(PathB), "delete B: %lu\n", GetLastError());
}

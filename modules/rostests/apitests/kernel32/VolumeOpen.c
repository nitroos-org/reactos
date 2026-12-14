/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a standard user gets when it opens the system volume and the system disk
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Only what is the same on Windows 10 (measured) is pinned: access 0 and FILE_READ_ATTRIBUTES open, GENERIC_READ and
 * GENERIC_WRITE are refused with ERROR_ACCESS_DENIED, on the system volume and on the physical drive it lives on; the
 * volume FSCTLs lock, unlock and dismount through a handle that has no data access are refused with
 * ERROR_INVALID_FUNCTION on a fixed volume that is not the system volume (when there is one). Not pinned: a standard
 * user's access to a NON-system volume with GENERIC_READ/WRITE (Windows 10 allows it, this system does not).
 */

#include "precomp.h"

#include <lm.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <wincrypt.h>

static BOOL
MakePassword(WCHAR *Password, DWORD Count)
{
    static const char Set[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    HCRYPTPROV Prov;
    BYTE Random[32];
    DWORD i;

    if (!CryptAcquireContextA(&Prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        return FALSE;
    if (!CryptGenRandom(Prov, sizeof(Random), Random))
    {
        CryptReleaseContext(Prov, 0);
        return FALSE;
    }
    CryptReleaseContext(Prov, 0);
    for (i = 0; i < Count - 4; i++)
        Password[i] = Set[Random[i] % (sizeof(Set) - 1)];
    Password[i++] = L'#';
    Password[i++] = L'Q';
    Password[i++] = L'7';
    Password[i] = UNICODE_NULL;
    return TRUE;
}

static DWORD
OpenAs(PCWSTR Path, DWORD Access)
{
    HANDLE Handle = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Error = Handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;

    if (Handle != INVALID_HANDLE_VALUE)
        CloseHandle(Handle);
    return Error;
}

static VOID
TestDevice(PCSTR Who, PCWSTR Path)
{
    DWORD Error;

    Error = OpenAs(Path, 0);
    ok(Error == ERROR_SUCCESS, "%s: %ls with access 0: error %lu\n", Who, Path, Error);
    Error = OpenAs(Path, FILE_READ_ATTRIBUTES);
    ok(Error == ERROR_SUCCESS, "%s: %ls with FILE_READ_ATTRIBUTES: error %lu\n", Who, Path, Error);
    Error = OpenAs(Path, GENERIC_READ);
    ok(Error == ERROR_ACCESS_DENIED, "%s: %ls with GENERIC_READ: error %lu, expected 5\n", Who, Path, Error);
    Error = OpenAs(Path, GENERIC_WRITE);
    ok(Error == ERROR_ACCESS_DENIED, "%s: %ls with GENERIC_WRITE: error %lu, expected 5\n", Who, Path, Error);
}

/* the volume FSCTLs through a handle without data access, on a fixed volume that is not the system volume */
static VOID
TestControlWithoutAccess(PCWSTR Path, DWORD Access)
{
    HANDLE Handle = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Bytes, Error;
    BOOL Ret;

    if (Handle == INVALID_HANDLE_VALUE)
    {
        ok(0, "%ls with access 0x%lx did not open: %lu\n", Path, Access, GetLastError());
        return;
    }
    SetLastError(0xDEADBEEF);
    Ret = DeviceIoControl(Handle, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_INVALID_FUNCTION, "%ls (access 0x%lx): FSCTL_LOCK_VOLUME returned %d, error %lu, expected 1\n", Path, Access, Ret, Error);
    if (Ret)
    {
        /* it should not have worked: put the volume back and do not try the dismount */
        DeviceIoControl(Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        CloseHandle(Handle);
        return;
    }
    SetLastError(0xDEADBEEF);
    Ret = DeviceIoControl(Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_INVALID_FUNCTION, "%ls (access 0x%lx): FSCTL_UNLOCK_VOLUME returned %d, error %lu, expected 1\n", Path, Access, Ret, Error);
    SetLastError(0xDEADBEEF);
    Ret = DeviceIoControl(Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_INVALID_FUNCTION, "%ls (access 0x%lx): FSCTL_DISMOUNT_VOLUME returned %d, error %lu, expected 1\n", Path, Access, Ret, Error);
    CloseHandle(Handle);
}

/* a fixed volume with a file system that is not the system volume: "\\.\X:" in Out, or FALSE */
static BOOL
FindDataVolume(WCHAR SystemLetter, WCHAR *Out)
{
    DWORD Mask = GetLogicalDrives();
    WCHAR Root[4] = L"A:\\";
    WCHAR Fs[32];
    int i;

    for (i = 0; i < 26; i++)
    {
        if (!(Mask & (1 << i)))
            continue;
        Root[0] = (WCHAR)(L'A' + i);
        if (Root[0] == SystemLetter || GetDriveTypeW(Root) != DRIVE_FIXED)
            continue;
        if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, Fs, _countof(Fs)))
            continue;
        _snwprintf(Out, 16, L"\\\\.\\%c:", Root[0]);
        return TRUE;
    }
    return FALSE;
}

START_TEST(VolumeOpen)
{
    WCHAR SystemDrive[MAX_PATH], SystemVolume[16], Disk[48], DataVolume[16], UserName[20], Password[24];
    STORAGE_DEVICE_NUMBER Number;
    USER_INFO_1 UserInfo;
    LOCALGROUP_MEMBERS_INFO_3 Member;
    BYTE UsersSid[SECURITY_MAX_SID_SIZE];
    WCHAR UsersName[256], Domain[256];
    DWORD SidSize = sizeof(UsersSid), NameSize = _countof(UsersName), DomainSize = _countof(Domain), Bytes, ParmError, Error;
    SID_NAME_USE Use;
    HANDLE Handle, Logon = NULL, Impersonation = NULL;
    BOOL HaveDisk = FALSE, HaveData;
    NET_API_STATUS NetStatus;

    if (!GetEnvironmentVariableW(L"SystemDrive", SystemDrive, _countof(SystemDrive)) || SystemDrive[1] != L':')
    {
        skip("no SystemDrive\n");
        return;
    }
    _snwprintf(SystemVolume, _countof(SystemVolume), L"\\\\.\\%c:", SystemDrive[0]);
    HaveData = FindDataVolume(SystemDrive[0], DataVolume);

    /* which physical drive the system volume lives on (asked with the weakest handle) */
    Handle = CreateFileW(SystemVolume, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Handle != INVALID_HANDLE_VALUE)
    {
        if (DeviceIoControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number), &Bytes, NULL))
        {
            _snwprintf(Disk, _countof(Disk), L"\\\\.\\PhysicalDrive%lu", Number.DeviceNumber);
            HaveDisk = TRUE;
        }
        CloseHandle(Handle);
    }

    /* the control: the caller itself (an administrator) can read the system volume, so the refusals below mean something */
    Error = OpenAs(SystemVolume, GENERIC_READ);
    if (Error != ERROR_SUCCESS)
    {
        skip("the caller cannot read %ls itself (error %lu): not an administrator\n", SystemVolume, Error);
        return;
    }

    /* a standard user of our own; an existing account is never touched, the password is random and kept here only */
    if (!MakePassword(Password, _countof(Password)))
    {
        skip("no random password\n");
        return;
    }
    StringCbPrintfW(UserName, sizeof(UserName), L"vop%08lx", GetTickCount() ^ GetCurrentProcessId());
    RtlZeroMemory(&UserInfo, sizeof(UserInfo));
    UserInfo.usri1_name = UserName;
    UserInfo.usri1_password = Password;
    UserInfo.usri1_priv = USER_PRIV_USER;
    UserInfo.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetStatus = NetUserAdd(NULL, 1, (LPBYTE)&UserInfo, &ParmError);
    if (NetStatus != NERR_Success)
    {
        skip("NetUserAdd failed with %lu\n", NetStatus);
        return;
    }
    if (CreateWellKnownSid(WinBuiltinUsersSid, NULL, UsersSid, &SidSize) &&
        LookupAccountSidW(NULL, UsersSid, UsersName, &NameSize, Domain, &DomainSize, &Use))
    {
        Member.lgrmi3_domainandname = UserName;
        NetLocalGroupAddMembers(NULL, UsersName, 3, (LPBYTE)&Member, 1);
    }
    if (!LogonUserW(UserName, L".", Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Logon))
    {
        skip("LogonUser failed with %lu\n", GetLastError());
        goto done;
    }
    if (!DuplicateTokenEx(Logon, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Impersonation) ||
        !SetThreadToken(NULL, Impersonation))
    {
        skip("Impersonation failed with %lu\n", GetLastError());
        goto done;
    }

    TestDevice("standard user", SystemVolume);
    if (HaveDisk)
        TestDevice("standard user", Disk);
    else
        skip("no physical drive number for %ls\n", SystemVolume);
    if (HaveData)
    {
        TestControlWithoutAccess(DataVolume, 0);
        TestControlWithoutAccess(DataVolume, FILE_READ_ATTRIBUTES);
    }
    else
        skip("no fixed volume besides the system volume\n");
    RevertToSelf();

done:
    SecureZeroMemory(Password, sizeof(Password));
    if (Impersonation)
        CloseHandle(Impersonation);
    if (Logon)
        CloseHandle(Logon);
    ok(NetUserDel(NULL, UserName) == NERR_Success, "NetUserDel failed\n");
}

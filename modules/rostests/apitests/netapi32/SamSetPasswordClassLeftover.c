/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An obsolete per-user value "Password" is removed from the keys of the users at the start of the
 *              account database
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two boots of one disk. With ROSTESTS_SSPC=plant the test puts such a value into the key of the Administrator with a
 * server that still takes the class (a build of the base), and says whether it is there; with ROSTESTS_SSPC=check
 * (after a boot with the changed server) it requires that the value of the Administrator and of the Guest is gone.
 * Without the variable the test does nothing.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#define WIN32_NO_STATUS
#include <ndk/rtlfuncs.h>
#include <ntsam.h>

#include "SamSetPasswordClassRpc.h"

typedef NTSTATUS (NTAPI *PFN_SAMCONNECT)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PFN_SAMOPENDOMAIN)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMOPENUSER)(HANDLE, ACCESS_MASK, ULONG, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMCLOSE)(HANDLE);

static const WCHAR *Keys[] =
{
    L"SAM\\SAM\\Domains\\Account\\Users\\000001F4",
    L"SAM\\SAM\\Domains\\Account\\Users\\000001F5",
};

/* ERROR_SUCCESS when the key has a value named Password, ERROR_FILE_NOT_FOUND when not */
static LONG HasValue(const WCHAR *KeyPath)
{
    HKEY hKey;
    HANDLE hToken;
    TOKEN_PRIVILEGES Tp;
    DWORD Disposition;
    LONG Err;

    /* the keys of the account database are opened with the backup privilege */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
    {
        Tp.PrivilegeCount = 1;
        Tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Tp.Privileges[0].Luid);
        AdjustTokenPrivileges(hToken, FALSE, &Tp, 0, NULL, NULL);
        CloseHandle(hToken);
    }
    Err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, NULL, REG_OPTION_BACKUP_RESTORE, KEY_QUERY_VALUE, NULL,
                          &hKey, &Disposition);
    if (Err != ERROR_SUCCESS)
        return Err;
    Err = RegQueryValueExW(hKey, L"Password", NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return Err;
}

START_TEST(SamSetPasswordClassLeftover)
{
    const char *Mode = getenv("ROSTESTS_SSPC");
    int i;

    if (!Mode)
        return;

    if (!strcmp(Mode, "plant"))
    {
        HMODULE Samlib = LoadLibraryW(L"samlib.dll");
        PFN_SAMCONNECT pSamConnect;
        PFN_SAMOPENDOMAIN pSamOpenDomain;
        PFN_SAMOPENUSER pSamOpenUser;
        PFN_SAMCLOSE pSamCloseHandle;
        BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
        PSID Sid = (PSID)SidBuffer;
        DWORD cbSid = sizeof(SidBuffer), cchDomain = 256;
        WCHAR RefDomain[256];
        SID_NAME_USE Use;
        OBJECT_ATTRIBUTES Oa;
        HANDLE hServer = NULL, hDomain = NULL, hUser = NULL;
        NTSTATUS Status;
        LONG Raw;

        if (!Samlib)
            return;
        pSamConnect = (PVOID)GetProcAddress(Samlib, "SamConnect");
        pSamOpenDomain = (PVOID)GetProcAddress(Samlib, "SamOpenDomain");
        pSamOpenUser = (PVOID)GetProcAddress(Samlib, "SamOpenUser");
        pSamCloseHandle = (PVOID)GetProcAddress(Samlib, "SamCloseHandle");
        if (!pSamConnect || !pSamOpenDomain || !pSamOpenUser || !pSamCloseHandle)
            return;
        if (!LookupAccountNameW(NULL, L"Administrator", Sid, &cbSid, RefDomain, &cchDomain, &Use))
            return;
        (*GetSidSubAuthorityCount(Sid))--;
        InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
        Status = pSamConnect(NULL, &hServer, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, &Oa);
        if (Status == STATUS_SUCCESS)
            Status = pSamOpenDomain(hServer, DOMAIN_LOOKUP, Sid, &hDomain);
        if (Status == STATUS_SUCCESS)
            Status = pSamOpenUser(hDomain, USER_FORCE_PASSWORD_CHANGE | USER_READ_GENERAL, DOMAIN_USER_RID_ADMIN, &hUser);
        ok(Status == STATUS_SUCCESS, "could not open the Administrator: 0x%08lx\n", Status);
        if (Status == STATUS_SUCCESS)
        {
            Raw = SspcRawSetPasswordClass(hUser, L"left-over", FALSE);
            trace("planted with the raw request: 0x%08lx\n", Raw);
            pSamCloseHandle(hUser);
        }
        if (hDomain)
            pSamCloseHandle(hDomain);
        if (hServer)
            pSamCloseHandle(hServer);
        for (i = 0; i < 2; i++)
            trace("value of %ls: %ld (0 = present)\n", Keys[i], HasValue(Keys[i]));

        /* the hive goes to disk before the guest is shut down */
        {
            HKEY hKey;

            DWORD Disposition;

            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Keys[0], 0, NULL, REG_OPTION_BACKUP_RESTORE, KEY_QUERY_VALUE, NULL,
                                &hKey, &Disposition) == ERROR_SUCCESS)
            {
                trace("flush: %ld\n", RegFlushKey(hKey));
                RegCloseKey(hKey);
            }
        }
    }
    else if (!strcmp(Mode, "check"))
    {
        for (i = 0; i < 2; i++)
        {
            LONG Err = HasValue(Keys[i]);
            ok(Err == ERROR_FILE_NOT_FOUND, "%ls: the value is still there or the key could not be read: %ld\n", Keys[i], Err);
        }
    }
}

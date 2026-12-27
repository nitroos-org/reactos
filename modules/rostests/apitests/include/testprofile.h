/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Deleting the profile of a temporary account
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <sddl.h>
#include <strsafe.h>

/*
 * Deletes the profile of a local account that the test made, if it got one. To be called before NetUserDel, when the
 * programs of the account have ended. Their hive is unloaded a moment later, and its files can stay open a little
 * longer than its key in HKEY_USERS: both are waited for, 10 seconds at most.
 * FALSE: the hive is still loaded, or the profile is still there. (userenv is not linked by every test program.)
 */
static __inline BOOL
DeleteTestProfile(PCWSTR Account)
{
    typedef BOOL (WINAPI *PFN_DELETEPROFILEW)(LPCWSTR, LPCWSTR, LPCWSTR);
    HMODULE Userenv = LoadLibraryW(L"userenv.dll");
    PFN_DELETEPROFILEW pDeleteProfileW = Userenv ? (PFN_DELETEPROFILEW)GetProcAddress(Userenv, "DeleteProfileW") : NULL;
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[256], Path[256];
    DWORD SidLength = sizeof(Sid), DomainLength = ARRAYSIZE(Domain), Error, i;
    SID_NAME_USE Use;
    PWSTR SidString = NULL;
    BOOL Left = TRUE;
    HKEY Key;

    if (pDeleteProfileW != NULL &&
        LookupAccountNameW(NULL, Account, Sid, &SidLength, Domain, &DomainLength, &Use) &&
        ConvertSidToStringSidW(Sid, &SidString))
    {
        StringCchPrintfW(Path, ARRAYSIZE(Path),
                         L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%ls", SidString);
        for (i = 0; i < 100 && Left; i++)
        {
            if (i != 0)
                Sleep(100);
            if (RegOpenKeyExW(HKEY_USERS, SidString, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
            {
                RegCloseKey(Key);
                continue;
            }
            Error = pDeleteProfileW(SidString, NULL, NULL) ? ERROR_SUCCESS : GetLastError();
            Left = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) == ERROR_SUCCESS;
            if (Left)
            {
                RegCloseKey(Key);
                trace("DeleteProfile failed, error %lu, try %lu\n", Error, i);
            }
        }
        LocalFree(SidString);
    }
    if (Userenv)
        FreeLibrary(Userenv);
    return !Left;
}

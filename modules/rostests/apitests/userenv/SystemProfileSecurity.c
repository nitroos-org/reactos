/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The profile folder of LocalSystem is for SYSTEM and the Administrators only
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The profile folder of LocalSystem (%SystemRoot%\system32\config\systemprofile) is protected and has an entry for
 * SYSTEM and one for the Administrators, both full control and inherited, and no other: what the copy of the Default
 * profile inherited from system32\config (an entry for the Administrators on the folder itself, one for the creator
 * owner) is not there. Checked on the folder and on what is directly below it.
 */

#include <apitest.h>
#include <windows.h>
#include <strsafe.h>

static void CheckDacl(PCWSTR Path, BOOL Folder)
{
    BYTE Buffer[8192];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    SECURITY_DESCRIPTOR_CONTROL Control;
    BYTE System[SECURITY_MAX_SID_SIZE], Admins[SECURITY_MAX_SID_SIZE];
    DWORD Needed = 0, Revision, Size, i;
    BOOL Present, Defaulted, SawSystem = FALSE, SawAdmins = FALSE;
    PACL Dacl = NULL;

    if (!GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Sd, sizeof(Buffer), &Needed) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) ||
        !GetSecurityDescriptorControl(Sd, &Control, &Revision))
    {
        ok(0, "%ls: DACL not read (%lu)\n", Path, GetLastError());
        return;
    }

    Size = sizeof(System);
    CreateWellKnownSid(WinLocalSystemSid, NULL, System, &Size);
    Size = sizeof(Admins);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);

    ok(Present && Dacl != NULL, "%ls: no DACL\n", Path);
    if (!Present || !Dacl)
        return;

    if (Folder)
        ok(Control & SE_DACL_PROTECTED, "%ls: the DACL is not protected\n", Path);

    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;

        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            continue;
        ok(Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE, "%ls: entry %lu has type %u\n",
           Path, i, Ace->Header.AceType);
        if (EqualSid((PSID)&Ace->SidStart, System))
            SawSystem = TRUE;
        else if (EqualSid((PSID)&Ace->SidStart, Admins))
            SawAdmins = TRUE;
        else
            ok(0, "%ls: entry %lu (flags 0x%x, mask 0x%lx) is for neither SYSTEM nor the Administrators\n",
               Path, i, Ace->Header.AceFlags, Ace->Mask);
    }
    ok(SawSystem, "%ls: no entry for SYSTEM\n", Path);
    ok(SawAdmins, "%ls: no entry for the Administrators\n", Path);
}

START_TEST(SystemProfileSecurity)
{
    WCHAR Folder[MAX_PATH], Pattern[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    UINT Below = 0;

    if (!GetWindowsDirectoryW(Folder, ARRAYSIZE(Folder)) ||
        FAILED(StringCchCatW(Folder, ARRAYSIZE(Folder), L"\\system32\\config\\systemprofile")))
    {
        skip("The Windows directory is not known\n");
        return;
    }
    if (GetFileAttributesW(Folder) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls does not exist\n", Folder);
        return;
    }

    CheckDacl(Folder, TRUE);

    StringCchPrintfW(Pattern, ARRAYSIZE(Pattern), L"%s\\*", Folder);
    Find = FindFirstFileW(Pattern, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
            continue;
        /* A junction is a link to a folder that has its own DACL */
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Folder, Data.cFileName);
        CheckDacl(Path, FALSE);
        Below++;
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);

    ok(Below != 0, "nothing below %ls\n", Folder);
}

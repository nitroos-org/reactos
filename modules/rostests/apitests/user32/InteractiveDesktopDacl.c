/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who the DACLs of the interactive window station and of its desktop let in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (19045): the programs of the session get in by its logon SID. There is no entry for
 * INTERACTIVE, which the programs of every account have, and none for NETWORK SERVICE.
 */

#include "precomp.h"

#define ALL_RIGHTS      (DELETE | READ_CONTROL | WRITE_DAC | WRITE_OWNER)
#define DESKTOP_ALL     (DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU | DESKTOP_HOOKCONTROL | \
                         DESKTOP_JOURNALRECORD | DESKTOP_JOURNALPLAYBACK | DESKTOP_ENUMERATE | DESKTOP_WRITEOBJECTS | \
                         DESKTOP_SWITCHDESKTOP | ALL_RIGHTS)

/* The rights that the DACL gives to Sid on the object itself, 0: it has no entry */
static ACCESS_MASK RightsOf(PACL Dacl, PSID Sid)
{
    PACCESS_ALLOWED_ACE Ace;
    ACCESS_MASK Rights = 0;
    DWORD i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid((PSID)&Ace->SidStart, Sid))
        {
            /* An entry only for what is created in the window station counts, too */
            Rights |= (Ace->Header.AceFlags & INHERIT_ONLY_ACE) ? GENERIC_ALL : Ace->Mask;
        }
    }
    return Rights;
}

/* The logon SID of this program, in Buffer */
static PSID GetLogonSid(PVOID Buffer, DWORD Size)
{
    PTOKEN_GROUPS Groups = Buffer;
    PSID Sid = NULL;
    HANDLE hToken;
    DWORD i;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return NULL;
    if (GetTokenInformation(hToken, TokenGroups, Buffer, Size, &Size))
    {
        for (i = 0; i < Groups->GroupCount && !Sid; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                Sid = Groups->Groups[i].Sid;
        }
    }
    CloseHandle(hToken);
    return Sid;
}

static VOID CheckDacl(PCSTR Name, HANDLE Object, ACCESS_MASK Full)
{
    static const struct { WELL_KNOWN_SID_TYPE Type; PCSTR Name; } NoEntry[] =
    {
        { WinInteractiveSid, "INTERACTIVE" }, { WinNetworkServiceSid, "NETWORK SERVICE" },
    };
    SECURITY_INFORMATION Information = DACL_SECURITY_INFORMATION;
    ULONGLONG Descriptor[512], Groups[512];
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    BOOL Ok, Present = FALSE, Defaulted;
    ACCESS_MASK Rights;
    PACL Dacl = NULL;
    PSID LogonSid;
    DWORD Length, i;

    Ok = GetUserObjectSecurity(Object, &Information, Descriptor, sizeof(Descriptor), &Length) &&
         GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted);
    ok(Ok && Present && Dacl, "%s: no DACL, error %lu\n", Name, GetLastError());
    if (!Ok || !Present || !Dacl)
        return;

    LogonSid = GetLogonSid(Groups, sizeof(Groups));
    ok(LogonSid != NULL, "This program has no logon SID\n");
    if (LogonSid)
    {
        Rights = RightsOf(Dacl, LogonSid);
        ok((Rights & Full) == Full, "%s: the logon SID has 0x%lx\n", Name, Rights);
    }
    for (i = 0; i < RTL_NUMBER_OF(NoEntry); i++)
    {
        Length = sizeof(Sid);
        ok(CreateWellKnownSid(NoEntry[i].Type, NULL, Sid, &Length), "CreateWellKnownSid failed: %lu\n", GetLastError());
        Rights = RightsOf(Dacl, Sid);
        ok(Rights == 0, "%s: %s has 0x%lx\n", Name, NoEntry[i].Name, Rights);
    }
}

START_TEST(InteractiveDesktopDacl)
{
    USEROBJECTFLAGS Flags;
    DWORD Length;

    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &Flags, sizeof(Flags), &Length) ||
        !(Flags.dwFlags & WSF_VISIBLE))
    {
        skip("Not on the interactive window station\n");
        return;
    }
    CheckDacl("window station", GetProcessWindowStation(), WINSTA_ALL_ACCESS | ALL_RIGHTS);
    CheckDacl("desktop", GetThreadDesktop(GetCurrentThreadId()), DESKTOP_ALL);
}

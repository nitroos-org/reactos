/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DACL that CreateProcessAsUser gives to the process and its thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * It is made from the default DACL of the token. Measured on Windows 10 (19045), two runs, a service as the caller:
 * the entries of the default DACL a token has after a logon, of a filtered and of a restricted token, and of one that
 * was set by hand; an empty DACL for an empty one. The logon session of the token, which has read and execute access
 * in the default DACL, gets 0x121411 to the process and 0x121848 to the thread.
 */

#include "precomp.h"
#include <sddl.h>

#define NO_DACL     0x80000000

static const GENERIC_MAPPING ProcessMapping =
{
    PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | STANDARD_RIGHTS_READ,
    PROCESS_CREATE_PROCESS | PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_DUP_HANDLE |
        PROCESS_TERMINATE | PROCESS_SET_QUOTA | PROCESS_SET_INFORMATION | STANDARD_RIGHTS_WRITE,
    SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | STANDARD_RIGHTS_EXECUTE,
    PROCESS_ALL_ACCESS
};

/* What the DACL of a process or a thread allows a SID, 0 if it does not name it */
static DWORD
AllowedRights(HANDLE Object, PSID Sid)
{
    UCHAR Buffer[1024];
    PACCESS_ALLOWED_ACE Ace;
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    DWORD Length, Rights = 0, i;

    if (!GetKernelObjectSecurity(Object, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Buffer, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        return NO_DACL;
    }
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid(&Ace->SidStart, Sid))
            Rights |= Ace->Mask;
    }
    return Rights;
}

static DWORD
EntryCount(HANDLE Object)
{
    UCHAR Buffer[1024];
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    DWORD Length;

    if (!GetKernelObjectSecurity(Object, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Buffer, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        return NO_DACL;
    }
    return Dacl->AceCount;
}

static BOOL
Start(HANDLE Token, PCSTR Name, PPROCESS_INFORMATION Process)
{
    STARTUPINFOW Startup = { sizeof(Startup) };
    WCHAR CommandLine[] = L"cmd.exe /c exit";
    BOOL Ok;

    Ok = CreateProcessAsUserW(Token, NULL, CommandLine, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL,
                              &Startup, Process);
    ok(Ok, "%s: CreateProcessAsUserW failed: %lu\n", Name, GetLastError());
    return Ok;
}

static VOID
Finish(PPROCESS_INFORMATION Process)
{
    TerminateProcess(Process->hProcess, 0);
    WaitForSingleObject(Process->hProcess, 10000);
    CloseHandle(Process->hThread);
    CloseHandle(Process->hProcess);
}

/* The default DACL that the token has: each entry is in the DACL of the process */
static VOID
TestOwnList(HANDLE Token)
{
    UCHAR Buffer[1024];
    PTOKEN_DEFAULT_DACL Default = (PTOKEN_DEFAULT_DACL)Buffer;
    PROCESS_INFORMATION Process;
    PACCESS_ALLOWED_ACE Ace;
    DWORD Length, Mask, Rights, i;
    BOOL Ok;

    Ok = GetTokenInformation(Token, TokenDefaultDacl, Buffer, sizeof(Buffer), &Length);
    ok(Ok && Default->DefaultDacl, "The token has no default DACL: %lu\n", GetLastError());
    if (!Ok || !Default->DefaultDacl || !Start(Token, "own default DACL", &Process))
        return;
    ok(EntryCount(Process.hProcess) == Default->DefaultDacl->AceCount, "own default DACL: %lu entries of %u\n",
       EntryCount(Process.hProcess), Default->DefaultDacl->AceCount);
    ok(EntryCount(Process.hThread) == Default->DefaultDacl->AceCount, "own default DACL: thread, %lu entries of %u\n",
       EntryCount(Process.hThread), Default->DefaultDacl->AceCount);
    for (i = 0; i < Default->DefaultDacl->AceCount; i++)
    {
        if (!GetAce(Default->DefaultDacl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        Mask = Ace->Mask;
        MapGenericMask(&Mask, (PGENERIC_MAPPING)&ProcessMapping);
        Rights = AllowedRights(Process.hProcess, &Ace->SidStart);
        ok((Rights & Mask) == Mask, "own default DACL: entry %lu gives 0x%lx, not 0x%lx\n", i, Rights, Mask);
    }
    Finish(&Process);
}

/* The logon SID of the token */
static BOOL
GetLogonSid(HANDLE Token, PWSTR *Text)
{
    UCHAR Buffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)Buffer;
    DWORD Length, i;

    if (!GetTokenInformation(Token, TokenGroups, Buffer, sizeof(Buffer), &Length))
        return FALSE;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            return ConvertSidToStringSidW(Groups->Groups[i].Sid, Text);
    }
    return FALSE;
}

static VOID
TestSetList(HANDLE Token)
{
    enum { ByHand, Logon, Empty, None, Count };
    static const PCSTR Names[Count] = { "set by hand", "with the logon session", "empty", "none" };
    PCWSTR Lists[Count] = { L"D:(A;;GA;;;SY)(A;;GR;;;BU)", NULL, L"D:", NULL };
    UCHAR Owner[128];
    WCHAR LogonList[160];
    PSID System = NULL, Users = NULL, LogonSid = NULL;
    PWSTR LogonText = NULL;
    TOKEN_DEFAULT_DACL Default;
    PROCESS_INFORMATION Process;
    PSECURITY_DESCRIPTOR Descriptor;
    BOOL Present, Defaulted, Ok;
    DWORD Length, i, j;

    ConvertStringSidToSidW(L"S-1-5-18", &System);
    ConvertStringSidToSidW(L"S-1-5-32-545", &Users);
    ok(GetTokenInformation(Token, TokenOwner, Owner, sizeof(Owner), &Length), "no owner: %lu\n", GetLastError());
    if (GetLogonSid(Token, &LogonText) && ConvertStringSidToSidW(LogonText, &LogonSid))
    {
        StringCchPrintfW(LogonList, _countof(LogonList), L"D:(A;;GA;;;SY)(A;;GXGR;;;%s)", LogonText);
        Lists[Logon] = LogonList;
    }

    for (i = 0; i < Count; i++)
    {
        if (i == Logon && !Lists[i])
        {
            skip("The token has no logon SID\n");
            continue;
        }
        Descriptor = NULL;
        Default.DefaultDacl = NULL;
        Ok = !Lists[i] ||
             (ConvertStringSecurityDescriptorToSecurityDescriptorW(Lists[i], SDDL_REVISION_1, &Descriptor, NULL) &&
              GetSecurityDescriptorDacl(Descriptor, &Present, &Default.DefaultDacl, &Defaulted));
        Ok = Ok && SetTokenInformation(Token, TokenDefaultDacl, &Default, sizeof(Default));
        ok(Ok, "default DACL %s: not set: %lu\n", Names[i], GetLastError());
        LocalFree(Descriptor);
        if (!Ok || !Start(Token, Names[i], &Process))
            continue;

        for (j = 0; j < 2; j++)
        {
            HANDLE Object = j ? Process.hThread : Process.hProcess;
            PCSTR What = j ? "thread" : "process";
            DWORD ForSystem = AllowedRights(Object, System);
            DWORD ForUsers = AllowedRights(Object, Users);
            DWORD ForOwner = AllowedRights(Object, ((PTOKEN_OWNER)Owner)->Owner);
            DWORD ForLogon = LogonSid ? AllowedRights(Object, LogonSid) : 0;

            switch (i)
            {
                case ByHand:
                    ok(ForSystem == 0x1fffff, "%s: %s, SYSTEM 0x%lx\n", Names[i], What, ForSystem);
                    ok(ForUsers == (j ? 0x20048 : 0x20410), "%s: %s, Users 0x%lx\n", Names[i], What, ForUsers);
                    ok(ForOwner == 0 && ForLogon == 0, "%s: %s, owner 0x%lx, logon 0x%lx\n", Names[i], What, ForOwner, ForLogon);
                    break;

                case Logon:
                    ok(ForSystem == 0x1fffff, "%s: %s, SYSTEM 0x%lx\n", Names[i], What, ForSystem);
                    ok(ForLogon == (j ? 0x121848 : 0x121411), "%s: %s, logon session 0x%lx\n", Names[i], What, ForLogon);
                    ok(ForOwner == 0 && ForUsers == 0, "%s: %s, owner 0x%lx, Users 0x%lx\n", Names[i], What, ForOwner, ForUsers);
                    break;

                case Empty:
                    ok(EntryCount(Object) == 0, "%s: %s, %lu entries\n", Names[i], What, EntryCount(Object));
                    break;

                case None:
                    /* Windows gives both no DACL, which lets everybody in. ReactOS stays with the owner and SYSTEM */
                    if (is_reactos())
                    {
                        ok(ForSystem == 0x1fffff && ForOwner == 0x1fffff && ForUsers == 0 && ForLogon == 0,
                           "%s: %s, SYSTEM 0x%lx, owner 0x%lx, Users 0x%lx, logon 0x%lx\n", Names[i], What, ForSystem,
                           ForOwner, ForUsers, ForLogon);
                    }
                    else
                    {
                        ok(ForSystem == NO_DACL, "%s: %s has a DACL\n", Names[i], What);
                    }
                    break;
            }
        }
        Finish(&Process);
    }

    LocalFree(System);
    LocalFree(Users);
    LocalFree(LogonSid);
    LocalFree(LogonText);
}

START_TEST(CreateProcessAsUserDefaultDacl)
{
    HANDLE Own, Token;
    BOOL Ok;

    /* Nobody needs a privilege to start a program with a restricted version of the own token */
    Ok = OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Own);
    ok(Ok, "OpenProcessToken failed: %lu\n", GetLastError());
    if (!Ok)
        return;
    Ok = CreateRestrictedToken(Own, 0, 0, NULL, 0, NULL, 0, NULL, &Token);
    ok(Ok, "CreateRestrictedToken failed: %lu\n", GetLastError());
    CloseHandle(Own);
    if (!Ok)
        return;

    TestOwnList(Token);
    TestSetList(Token);
    CloseHandle(Token);
}

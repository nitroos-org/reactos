/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A process created while the thread impersonates: the process object takes the owner, primary group
 *              and default DACL of the creator's own primary token, the token object of the child those of the
 *              impersonation token
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), x64 and x86, an elevated administrator whose thread impersonates a copy
 * of its own token with owner = its user and another default DACL, child read with GetKernelObjectSecurity:
 *   copy's default DACL (SY GA)(BA GA)(BU GR) -> process O:BA, D: the creator's default DACL (no BU entry);
 *                                                child token O:user, D: from the copy (BU entry)
 *   copy's default DACL (SY GA)               -> process as above; child token O:user, D: from the copy
 */

#include "precomp.h"

#include <sddl.h>

static const GENERIC_MAPPING ProcessMapping =
{
    STANDARD_RIGHTS_READ | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ,
    STANDARD_RIGHTS_WRITE | PROCESS_CREATE_PROCESS | PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION |
        PROCESS_VM_WRITE | PROCESS_DUP_HANDLE | PROCESS_SET_QUOTA | PROCESS_SET_INFORMATION | PROCESS_SUSPEND_RESUME,
    STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
    STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 0xFFFF /* PROCESS_ALL_ACCESS of NT 6.0 and later */
};

static PVOID QueryToken(HANDLE Token, TOKEN_INFORMATION_CLASS Class)
{
    DWORD Needed = 0;
    PVOID Info;

    GetTokenInformation(Token, Class, NULL, 0, &Needed);
    if (Needed == 0)
        return NULL;
    Info = HeapAlloc(GetProcessHeap(), 0, Needed);
    if (Info && !GetTokenInformation(Token, Class, Info, Needed, &Needed))
    {
        HeapFree(GetProcessHeap(), 0, Info);
        return NULL;
    }
    return Info;
}

static PSECURITY_DESCRIPTOR QueryObject(HANDLE Object)
{
    SECURITY_INFORMATION Info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    DWORD Needed = 0;
    PSECURITY_DESCRIPTOR Sd;

    GetKernelObjectSecurity(Object, Info, NULL, 0, &Needed);
    if (Needed == 0)
        return NULL;
    Sd = HeapAlloc(GetProcessHeap(), 0, Needed);
    if (Sd && !GetKernelObjectSecurity(Object, Info, Sd, Needed, &Needed))
    {
        HeapFree(GetProcessHeap(), 0, Sd);
        return NULL;
    }
    return Sd;
}

/* Does the DACL hold the same allow entries as the default DACL, with generic rights mapped for a process? */
static BOOL SameEntries(PACL Dacl, PACL Default)
{
    ULONG i;

    if (!Dacl || !Default || Dacl->AceCount != Default->AceCount)
        return FALSE;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Got = NULL, Want = NULL;
        ACCESS_MASK GotMask, WantMask;

        if (!GetAce(Dacl, i, (PVOID *)&Got) || !GetAce(Default, i, (PVOID *)&Want))
            return FALSE;
        if (Got->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || Want->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            return FALSE;
        if (!EqualSid((PSID)&Got->SidStart, (PSID)&Want->SidStart))
            return FALSE;
        GotMask = Got->Mask;
        WantMask = Want->Mask;
        MapGenericMask(&GotMask, (PGENERIC_MAPPING)&ProcessMapping);
        MapGenericMask(&WantMask, (PGENERIC_MAPPING)&ProcessMapping);
        if (GotMask != WantMask)
            return FALSE;
    }
    return TRUE;
}

static BOOL HasEntryFor(PACL Dacl, PSID Sid)
{
    ULONG i;

    for (i = 0; Dacl && i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace = NULL;

        if (GetAce(Dacl, i, (PVOID *)&Ace) && EqualSid((PSID)&Ace->SidStart, Sid))
            return TRUE;
    }
    return FALSE;
}

static HANDLE MakeImpersonationCopy(HANDLE Own, PSID Owner, PCSTR DefaultDacl)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    TOKEN_DEFAULT_DACL Info;
    TOKEN_OWNER NewOwner;
    BOOL Present, Defaulted;
    HANDLE Copy;

    if (!DuplicateTokenEx(Own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Copy))
        return NULL;
    NewOwner.Owner = Owner;
    if (!SetTokenInformation(Copy, TokenOwner, &NewOwner, sizeof(NewOwner)) ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorA(DefaultDacl, SDDL_REVISION_1, &Sd, NULL))
    {
        CloseHandle(Copy);
        return NULL;
    }
    Info.DefaultDacl = NULL;
    GetSecurityDescriptorDacl(Sd, &Present, &Info.DefaultDacl, &Defaulted);
    if (!SetTokenInformation(Copy, TokenDefaultDacl, &Info, sizeof(Info)))
    {
        LocalFree(Sd);
        CloseHandle(Copy);
        return NULL;
    }
    LocalFree(Sd);
    return Copy;
}

static void TestOne(HANDLE Own, PCSTR DefaultDacl, PSID Marker, BOOL TokenHasMarker)
{
    TOKEN_OWNER *PrimaryOwner = QueryToken(Own, TokenOwner);
    TOKEN_PRIMARY_GROUP *PrimaryGroup = QueryToken(Own, TokenPrimaryGroup);
    TOKEN_DEFAULT_DACL *PrimaryDacl = QueryToken(Own, TokenDefaultDacl);
    TOKEN_USER *User = QueryToken(Own, TokenUser);
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    WCHAR Path[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd;
    HANDLE Copy, ChildToken;
    PSID Sid;
    PACL Dacl;
    BOOL Present, Defaulted, Ret, OwnerDiffers;

    if (!PrimaryOwner || !PrimaryGroup || !PrimaryDacl || !PrimaryDacl->DefaultDacl || !User)
    {
        skip("%s: the own token is not readable (%lu)\n", DefaultDacl, GetLastError());
        goto Out;
    }
    if (HasEntryFor(PrimaryDacl->DefaultDacl, Marker))
    {
        skip("%s: the own default DACL already has the entry the copy marks\n", DefaultDacl);
        goto Out;
    }
    /* The copy's owner is the user; the owner checks tell something only when the own token's owner is another */
    OwnerDiffers = !EqualSid(PrimaryOwner->Owner, User->User.Sid);
    Copy = MakeImpersonationCopy(Own, User->User.Sid, DefaultDacl);
    if (!Copy)
    {
        skip("%s: no impersonation copy (%lu)\n", DefaultDacl, GetLastError());
        goto Out;
    }

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    Ret = SetThreadToken(NULL, Copy);
    ok(Ret, "%s: SetThreadToken failed with %lu\n", DefaultDacl, GetLastError());
    Ret = Ret && CreateProcessW(Path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &Si, &Pi);
    RevertToSelf();
    CloseHandle(Copy);
    ok(Ret, "%s: CreateProcess failed with %lu\n", DefaultDacl, GetLastError());
    if (!Ret)
        goto Out;

    /* The process object: owner, group and DACL from the creator's own primary token */
    Sd = QueryObject(Pi.hProcess);
    ok(Sd != NULL, "%s: the process descriptor is not readable (%lu)\n", DefaultDacl, GetLastError());
    if (Sd)
    {
        Sid = NULL;
        GetSecurityDescriptorOwner(Sd, &Sid, &Defaulted);
        ok(Sid && EqualSid(Sid, PrimaryOwner->Owner), "%s: the process owner is not the creator's token owner\n",
           DefaultDacl);
        if (!OwnerDiffers)
            trace("%s: the own token's owner is the user\n", DefaultDacl);
        Sid = NULL;
        GetSecurityDescriptorGroup(Sd, &Sid, &Defaulted);
        ok(Sid && EqualSid(Sid, PrimaryGroup->PrimaryGroup), "%s: the process group is not the creator's\n",
           DefaultDacl);
        Dacl = NULL;
        Present = FALSE;
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);
        ok(Present && SameEntries(Dacl, PrimaryDacl->DefaultDacl),
           "%s: the process DACL is not the creator's default DACL\n", DefaultDacl);
        ok(!HasEntryFor(Dacl, Marker), "%s: the process DACL has the impersonated default DACL's entry\n",
           DefaultDacl);
        HeapFree(GetProcessHeap(), 0, Sd);
    }

    /* The token object of the child: owner and DACL from the impersonation token */
    if (OpenProcessToken(Pi.hProcess, READ_CONTROL, &ChildToken))
    {
        Sd = QueryObject(ChildToken);
        ok(Sd != NULL, "%s: the token descriptor is not readable (%lu)\n", DefaultDacl, GetLastError());
        if (Sd)
        {
            Sid = NULL;
            GetSecurityDescriptorOwner(Sd, &Sid, &Defaulted);
            ok(Sid && EqualSid(Sid, User->User.Sid), "%s: the token owner is not the impersonated owner\n",
               DefaultDacl);
            Dacl = NULL;
            GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);
            ok(HasEntryFor(Dacl, Marker) == TokenHasMarker, "%s: the token DACL %s the entry\n", DefaultDacl,
               TokenHasMarker ? "lacks" : "has");
            ok(!SameEntries(Dacl, PrimaryDacl->DefaultDacl), "%s: the token DACL is the creator's default DACL\n",
               DefaultDacl);
            HeapFree(GetProcessHeap(), 0, Sd);
        }
        CloseHandle(ChildToken);
    }
    else
    {
        skip("%s: the child token is not opened for READ_CONTROL (%lu)\n", DefaultDacl, GetLastError());
    }

    TerminateProcess(Pi.hProcess, 0);
    WaitForSingleObject(Pi.hProcess, 10000);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

Out:
    if (PrimaryOwner) HeapFree(GetProcessHeap(), 0, PrimaryOwner);
    if (PrimaryGroup) HeapFree(GetProcessHeap(), 0, PrimaryGroup);
    if (PrimaryDacl) HeapFree(GetProcessHeap(), 0, PrimaryDacl);
    if (User) HeapFree(GetProcessHeap(), 0, User);
}

START_TEST(ProcessSecurityImpersonating)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID Users = NULL;
    HANDLE Own;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Own))
    {
        skip("no access to the own token (%lu)\n", GetLastError());
        return;
    }
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &Users);

    /* A default DACL with an entry for Users, which the creator's own default DACL does not have */
    TestOne(Own, "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;BU)", Users, TRUE);
    /* A default DACL for SYSTEM only: the token object follows it, the process object does not */
    TestOne(Own, "D:(A;;GA;;;SY)", Users, FALSE);

    FreeSid(Users);
    CloseHandle(Own);
}

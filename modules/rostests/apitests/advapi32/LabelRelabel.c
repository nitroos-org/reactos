/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A subject below an object's integrity level cannot change the object's label
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/obfuncs.h>
#include <sddl.h>
#include <aclapi.h>

/*
 * Changing the mandatory label of an object takes a handle with WRITE_OWNER, and a subject may not set a label above
 * its own level. A thread that impersonates a copy of the process token lowered to Low:
 * - cannot open events labelled Medium (explicitly or by having no label) and High for WRITE_OWNER (nor for
 *   WRITE_OWNER together with read rights, nor through MAXIMUM_ALLOWED), so it cannot relabel them; it can still
 *   open them for READ_CONTROL;
 * - cannot raise the label of an event it created itself (which carries its Low level) to Medium, and the label
 *   stays Low.
 * The process token is not changed: the checks run on the impersonating thread only.
 */

static DWORD GetLabelLevel(HANDLE Handle)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Sacl = NULL;
    PSYSTEM_MANDATORY_LABEL_ACE Ace;
    DWORD Level = MAXDWORD, Error, i;

    Error = GetSecurityInfo(Handle, SE_KERNEL_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, &Sacl, &Sd);
    ok(Error == ERROR_SUCCESS, "GetSecurityInfo(LABEL): %lu\n", Error);
    if (Error != ERROR_SUCCESS)
        return MAXDWORD - 1;
    for (i = 0; Sacl && i < Sacl->AceCount; i++)
    {
        if (!GetAce(Sacl, i, (PVOID *)&Ace) || Ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE ||
            (Ace->Header.AceFlags & INHERIT_ONLY_ACE))
            continue;
        Level = *GetSidSubAuthority((PSID)&Ace->SidStart, *GetSidSubAuthorityCount((PSID)&Ace->SidStart) - 1);
        break;
    }
    LocalFree(Sd);
    return Level;
}

static DWORD GetTokenLevel(HANDLE Token)
{
    BYTE Buffer[64];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD Length;

    if (!GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        return 0;
    return *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
}

static HANDLE CreateEventSddl(PCWSTR Name, PCWSTR Sddl)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    HANDLE Event;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL))
    {
        ok(FALSE, "SDDL %ls: %lu\n", Sddl, GetLastError());
        return NULL;
    }
    Event = CreateEventW(&Sa, TRUE, FALSE, Name);
    ok(Event != NULL, "CreateEvent %ls: %lu\n", Name, GetLastError());
    LocalFree(Sa.lpSecurityDescriptor);
    return Event;
}

START_TEST(LabelRelabel)
{
    static const struct
    {
        PCWSTR Name;
        PCWSTR Sddl;
        DWORD MinCreatorLevel;
    } Objects[] =
    {
        { L"LabelRelabelNoLabel", L"D:(A;;GA;;;WD)", 0 },
        { L"LabelRelabelMedium",  L"D:(A;;GA;;;WD)S:(ML;;NW;;;ME)", SECURITY_MANDATORY_MEDIUM_RID },
        { L"LabelRelabelHigh",    L"D:(A;;GA;;;WD)S:(ML;;NW;;;HI)", SECURITY_MANDATORY_HIGH_RID },
    };
    static const ACCESS_MASK Requests[] = { WRITE_OWNER, WRITE_OWNER | READ_CONTROL, WRITE_OWNER | SYNCHRONIZE };
    HANDLE Events[_countof(Objects)] = { NULL };
    HANDLE Process, Low = NULL, Handle, Own;
    BYTE LabelBuffer[64];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)LabelBuffer;
    SID_IDENTIFIER_AUTHORITY Mandatory = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    PSID LowSid = NULL;
    DWORD ProcessLevel, i, j, Error;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Process))
    {
        skip("OpenProcessToken: %lu\n", GetLastError());
        return;
    }
    ProcessLevel = GetTokenLevel(Process);
    if (ProcessLevel < SECURITY_MANDATORY_MEDIUM_RID)
    {
        skip("The test runs below Medium (level %lx)\n", ProcessLevel);
        CloseHandle(Process);
        return;
    }

    /* The objects, made by the process at its own level */
    for (i = 0; i < _countof(Objects); i++)
    {
        if (ProcessLevel >= Objects[i].MinCreatorLevel)
            Events[i] = CreateEventSddl(Objects[i].Name, Objects[i].Sddl);
    }

    /* A Low copy of the process token for impersonation */
    ok(DuplicateTokenEx(Process, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Low),
       "DuplicateTokenEx: %lu\n", GetLastError());
    ok(AllocateAndInitializeSid(&Mandatory, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid),
       "AllocateAndInitializeSid: %lu\n", GetLastError());
    if (!Low || !LowSid)
        goto Cleanup;
    Label->Label.Sid = LowSid;
    Label->Label.Attributes = SE_GROUP_INTEGRITY;
    ok(SetTokenInformation(Low, TokenIntegrityLevel, Label, sizeof(*Label) + GetLengthSid(LowSid)),
       "SetTokenInformation(TokenIntegrityLevel): %lu\n", GetLastError());
    ok(GetTokenLevel(Low) == SECURITY_MANDATORY_LOW_RID, "Low token at %lx\n", GetTokenLevel(Low));

    if (!SetThreadToken(NULL, Low))
    {
        skip("SetThreadToken: %lu\n", GetLastError());
        goto Cleanup;
    }

    for (i = 0; i < _countof(Objects); i++)
    {
        if (!Events[i])
            continue;

        /* Visible and readable from Low (no NO_READ_UP) */
        Handle = OpenEventW(READ_CONTROL, FALSE, Objects[i].Name);
        ok(Handle != NULL, "%ls: READ_CONTROL from Low: %lu\n", Objects[i].Name, GetLastError());
        if (Handle)
            CloseHandle(Handle);

        /* No handle that could change the label (or the owner) */
        for (j = 0; j < _countof(Requests); j++)
        {
            SetLastError(0xdeadbeef);
            Handle = OpenEventW(Requests[j], FALSE, Objects[i].Name);
            Error = GetLastError();
            ok(Handle == NULL && Error == ERROR_ACCESS_DENIED, "%ls: access %lx from Low: %p, %lu\n",
               Objects[i].Name, Requests[j], Handle, Error);
            if (Handle)
                CloseHandle(Handle);
        }

        /* MAXIMUM_ALLOWED from Low: no WRITE_OWNER (nor WRITE_DAC) in what is granted */
        Handle = OpenEventW(MAXIMUM_ALLOWED, FALSE, Objects[i].Name);
        ok(Handle != NULL, "%ls: MAXIMUM_ALLOWED from Low: %lu\n", Objects[i].Name, GetLastError());
        if (Handle)
        {
            OBJECT_BASIC_INFORMATION Info;
            NTSTATUS Status = NtQueryObject(Handle, ObjectBasicInformation, &Info, sizeof(Info), NULL);
            ok(Status == STATUS_SUCCESS, "NtQueryObject: 0x%lx\n", Status);
            if (NT_SUCCESS(Status))
                ok(!(Info.GrantedAccess & (WRITE_OWNER | WRITE_DAC)), "%ls: MAXIMUM_ALLOWED from Low granted %lx\n",
                   Objects[i].Name, Info.GrantedAccess);
            CloseHandle(Handle);
        }
    }

    /* An event created at Low carries Low; it cannot be raised to Medium, and stays Low */
    Own = CreateEventSddl(L"LabelRelabelOwn", L"D:(A;;GA;;;WD)");
    if (Own)
    {
        PSECURITY_DESCRIPTOR Sd = NULL;
        PACL Sacl = NULL;
        BOOL Present, Defaulted;

        DWORD Level = GetLabelLevel(Own);

        ok(Level == SECURITY_MANDATORY_LOW_RID, "Own event created at Low has label %lx\n", Level);
        ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;;NW;;;ME)", SDDL_REVISION_1, &Sd, NULL),
           "SDDL: %lu\n", GetLastError());
        if (Sd && GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted) && Present)
        {
            Error = SetSecurityInfo(Own, SE_KERNEL_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, Sacl);
            ok(Error != ERROR_SUCCESS, "Raising the own event to Medium from Low succeeded\n");
            Level = GetLabelLevel(Own);
            ok(Level == SECURITY_MANDATORY_LOW_RID, "Own event label after the attempt: %lx\n", Level);
        }
        LocalFree(Sd);
        CloseHandle(Own);
    }

    ok(RevertToSelf(), "RevertToSelf: %lu\n", GetLastError());

    /* The objects kept their labels */
    for (i = 0; i < _countof(Objects); i++)
    {
        DWORD Level;

        if (!Events[i])
            continue;
        Level = GetLabelLevel(Events[i]);
        ok(Level == (i == 0 ? MAXDWORD : Objects[i].MinCreatorLevel), "%ls: label now %lx\n", Objects[i].Name, Level);
    }

Cleanup:
    for (i = 0; i < _countof(Objects); i++)
    {
        if (Events[i])
            CloseHandle(Events[i]);
    }
    if (LowSid)
        FreeSid(LowSid);
    if (Low)
        CloseHandle(Low);
    CloseHandle(Process);
}

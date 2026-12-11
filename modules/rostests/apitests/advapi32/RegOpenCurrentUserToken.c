/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RegOpenCurrentUser for a thread that impersonates a token its own user key refuses
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), an administrator, 64-bit and 32-bit: a thread impersonating a copy of
 * its token made with CreateRestrictedToken, the user and every group deny-only except Everyone and Users
 * (D0), the same plus restricting SIDs Everyone, Users, RESTRICTED (D3): RegOpenCurrentUser(KEY_READ) fails with
 * ERROR_ACCESS_DENIED; it does not open HKEY_USERS\.DEFAULT instead. A plain copy (C) opens the user's key.
 */

#include "precomp.h"

static PSID Everyone, Users, Restricted;

static HANDLE
MakeImpersonationToken(HANDLE Self, const char *Shape)
{
    BYTE GroupBuffer[8192], UserBuffer[256];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    SID_AND_ATTRIBUTES Deny[64], Restrict[3];
    DWORD Length, DenyCount = 0, i;
    HANDLE Primary = NULL, Token = NULL;

    if (!strcmp(Shape, "C"))
    {
        if (!DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Token))
            return NULL;
        return Token;
    }
    if (!GetTokenInformation(Self, TokenGroups, GroupBuffer, sizeof(GroupBuffer), &Length) ||
        !GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Length))
        return NULL;
    Deny[DenyCount].Sid = User->User.Sid;
    Deny[DenyCount++].Attributes = 0;
    for (i = 0; i < Groups->GroupCount && DenyCount < ARRAYSIZE(Deny); i++)
    {
        if (Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY)
            continue;
        if (EqualSid(Groups->Groups[i].Sid, Everyone) || EqualSid(Groups->Groups[i].Sid, Users))
            continue;
        Deny[DenyCount].Sid = Groups->Groups[i].Sid;
        Deny[DenyCount++].Attributes = 0;
    }
    Restrict[0].Sid = Everyone;
    Restrict[1].Sid = Users;
    Restrict[2].Sid = Restricted;
    Restrict[0].Attributes = Restrict[1].Attributes = Restrict[2].Attributes = 0;
    if (!CreateRestrictedToken(Self, 0, DenyCount, Deny, 0, NULL,
                               strcmp(Shape, "D3") ? 0 : 3, strcmp(Shape, "D3") ? NULL : Restrict, &Primary))
        return NULL;
    if (!DuplicateTokenEx(Primary, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Token))
        Token = NULL;
    CloseHandle(Primary);
    return Token;
}

static void
TestShape(HANDLE Self, const char *Shape, LONG Expected)
{
    HANDLE Token;
    HKEY Key = NULL;
    LONG Error;

    Token = MakeImpersonationToken(Self, Shape);
    ok(Token != NULL, "%s: no token (%lu)\n", Shape, GetLastError());
    if (!Token)
        return;
    ok(SetThreadToken(NULL, Token), "%s: SetThreadToken failed: %lu\n", Shape, GetLastError());
    Error = RegOpenCurrentUser(KEY_READ, &Key);
    RevertToSelf();
    ok(Error == Expected, "%s: RegOpenCurrentUser returned %ld, expected %ld\n", Shape, Error, Expected);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    CloseHandle(Token);
}

START_TEST(RegOpenCurrentUserToken)
{
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    HANDLE Self;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Self))
    {
        skip("OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }
    AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone);
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &Users);
    AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted);

    TestShape(Self, "C", ERROR_SUCCESS);
    TestShape(Self, "D0", ERROR_ACCESS_DENIED);
    TestShape(Self, "D3", ERROR_ACCESS_DENIED);

    FreeSid(Everyone);
    FreeSid(Users);
    FreeSid(Restricted);
    CloseHandle(Self);
}

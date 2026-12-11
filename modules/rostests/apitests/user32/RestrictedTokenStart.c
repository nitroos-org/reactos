/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Starting processes on restricted tokens: the connection to USER, user32, crypt32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), an administrator, from the interactive session and from
 * session 0, 64-bit and 32-bit, error mode SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX. Tokens made
 * with CreateRestrictedToken from the caller's token, integrity set to Medium or Low:
 *   D0 = the user and every group deny-only except Everyone and Users
 *   D2 = D0 + restricting SIDs Everyone, Users
 *   D3 = D0 + restricting SIDs Everyone, Users, RESTRICTED
 *   L3 = as D0 but the logon SID stays enabled + restricting SIDs Everyone, Users, RESTRICTED, logon SID
 * D0, D2, D3: a program that imports user32 ends with STATUS_DLL_INIT_FAILED (the window station refuses
 * the token), LoadLibrary user32 fails with ERROR_DLL_INIT_FAILED, LoadLibrary crypt32 succeeds, and
 * CryptAcquireContext(CRYPT_VERIFYCONTEXT) fails with ERROR_ACCESS_DENIED (the key of the user).
 * A plain duplicate: everything succeeds. L3: everything succeeds when the caller runs in WinSta0 (its DACL
 * has an entry for the logon SID); in the window station of a non-interactive logon (an ssh session in
 * session 0: entries for the user and Administrators only) the user32 program and LoadLibrary user32 fail
 * as for D0, so the L3 rows run in WinSta0 only.
 */

#include "precomp.h"

#define RTK_OK 0
#define DLL_INIT_FAILED_STATUS 0xC0000142   /* STATUS_DLL_INIT_FAILED */

typedef struct _RTK_ROW
{
    const char *Shape;
    char Integrity;
    char Step;          /* 'U' the user32 program, else the step of the kernel32-only one */
    DWORD Expected;
} RTK_ROW;

static const RTK_ROW Rows[] =
{
    { "C",  'M', 'U', RTK_OK }, { "C",  'M', 'u', RTK_OK }, { "C",  'M', 'c', RTK_OK }, { "C",  'M', 'a', RTK_OK },
    { "C",  'L', 'U', RTK_OK }, { "C",  'L', 'u', RTK_OK }, { "C",  'L', 'c', RTK_OK }, { "C",  'L', 'a', RTK_OK },
    { "D0", 'M', 'U', DLL_INIT_FAILED_STATUS }, { "D0", 'M', 'u', ERROR_DLL_INIT_FAILED },
    { "D0", 'M', 'c', RTK_OK }, { "D0", 'M', 'a', ERROR_ACCESS_DENIED },
    { "D0", 'L', 'U', DLL_INIT_FAILED_STATUS }, { "D0", 'L', 'u', ERROR_DLL_INIT_FAILED },
    { "D0", 'L', 'c', RTK_OK }, { "D0", 'L', 'a', ERROR_ACCESS_DENIED },
    { "D2", 'L', 'U', DLL_INIT_FAILED_STATUS }, { "D2", 'L', 'u', ERROR_DLL_INIT_FAILED },
    { "D2", 'L', 'c', RTK_OK }, { "D2", 'L', 'a', ERROR_ACCESS_DENIED },
    { "D3", 'M', 'U', DLL_INIT_FAILED_STATUS }, { "D3", 'M', 'u', ERROR_DLL_INIT_FAILED },
    { "D3", 'M', 'c', RTK_OK }, { "D3", 'M', 'a', ERROR_ACCESS_DENIED },
    { "D3", 'L', 'U', DLL_INIT_FAILED_STATUS }, { "D3", 'L', 'u', ERROR_DLL_INIT_FAILED },
    { "D3", 'L', 'c', RTK_OK }, { "D3", 'L', 'a', ERROR_ACCESS_DENIED },
    { "L3", 'M', 'U', RTK_OK }, { "L3", 'M', 'u', RTK_OK }, { "L3", 'M', 'c', RTK_OK }, { "L3", 'M', 'a', RTK_OK },
    { "L3", 'L', 'U', RTK_OK }, { "L3", 'L', 'u', RTK_OK }, { "L3", 'L', 'c', RTK_OK }, { "L3", 'L', 'a', RTK_OK },
};

static PSID Everyone, Users, Restricted, LowLabel, MediumLabel;

static HANDLE
MakeToken(HANDLE Self, const char *Shape, char Integrity)
{
    BYTE GroupBuffer[8192], UserBuffer[256];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    SID_AND_ATTRIBUTES Deny[64], Restrict[4];
    TOKEN_MANDATORY_LABEL Label;
    PSID Logon = NULL;
    DWORD Length, DenyCount = 0, RestrictCount = 0, i;
    BOOL KeepLogon = !strcmp(Shape, "L3");
    HANDLE Token = NULL;

    if (!strcmp(Shape, "C"))
    {
        if (!DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Token))
            return NULL;
    }
    else
    {
        if (!GetTokenInformation(Self, TokenGroups, GroupBuffer, sizeof(GroupBuffer), &Length) ||
            !GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Length))
            return NULL;
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                Logon = Groups->Groups[i].Sid;
        }
        if (KeepLogon && !Logon)
            return NULL;
        Deny[DenyCount].Sid = User->User.Sid;
        Deny[DenyCount++].Attributes = 0;
        for (i = 0; i < Groups->GroupCount && DenyCount < ARRAYSIZE(Deny); i++)
        {
            if (Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY)
                continue;
            if (EqualSid(Groups->Groups[i].Sid, Everyone) || EqualSid(Groups->Groups[i].Sid, Users))
                continue;
            if (KeepLogon && EqualSid(Groups->Groups[i].Sid, Logon))
                continue;
            Deny[DenyCount].Sid = Groups->Groups[i].Sid;
            Deny[DenyCount++].Attributes = 0;
        }
        Restrict[0].Sid = Everyone;
        Restrict[1].Sid = Users;
        Restrict[2].Sid = Restricted;
        Restrict[3].Sid = Logon;
        Restrict[0].Attributes = Restrict[1].Attributes = Restrict[2].Attributes = Restrict[3].Attributes = 0;
        if (!strcmp(Shape, "D2"))
            RestrictCount = 2;
        else if (!strcmp(Shape, "D3"))
            RestrictCount = 3;
        else if (KeepLogon)
            RestrictCount = 4;
        if (!CreateRestrictedToken(Self, 0, DenyCount, Deny, 0, NULL,
                                   RestrictCount, RestrictCount ? Restrict : NULL, &Token))
            return NULL;
    }
    Label.Label.Sid = (Integrity == 'L') ? LowLabel : MediumLabel;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label)))
    {
        CloseHandle(Token);
        return NULL;
    }
    return Token;
}

/* Runs one row; FALSE when the process could not be created at all (the caller cannot do this test) */
static BOOL
RunRow(HANDLE Self, const WCHAR *Directory, const RTK_ROW *Row)
{
    WCHAR Cmd[MAX_PATH + 64];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    HANDLE Token;
    DWORD Exit = 0xFFFFFFFF, Wait;

    if (Row->Step == 'U')
        _snwprintf(Cmd, ARRAYSIZE(Cmd) - 1, L"\"%s\\user32_apitest_rtku.exe\"", Directory);
    else
        _snwprintf(Cmd, ARRAYSIZE(Cmd) - 1, L"\"%s\\user32_apitest_rtkk.exe\" %c", Directory, Row->Step);
    Cmd[ARRAYSIZE(Cmd) - 1] = UNICODE_NULL;

    Token = MakeToken(Self, Row->Shape, Row->Integrity);
    ok(Token != NULL, "%s %c %c: no token (%lu)\n", Row->Shape, Row->Integrity, Row->Step, GetLastError());
    if (!Token)
        return TRUE;
    if (!CreateProcessAsUserW(Token, NULL, Cmd, NULL, NULL, FALSE, 0, NULL, Directory, &Startup, &Info))
    {
        DWORD Error = GetLastError();
        CloseHandle(Token);
        if (Error == ERROR_PRIVILEGE_NOT_HELD)
            return FALSE;
        ok(0, "%s %c %c: CreateProcessAsUser failed: %lu\n", Row->Shape, Row->Integrity, Row->Step, Error);
        return TRUE;
    }
    Wait = WaitForSingleObject(Info.hProcess, 30000);
    ok(Wait == WAIT_OBJECT_0, "%s %c %c: the process did not end in 30 s\n", Row->Shape, Row->Integrity, Row->Step);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(Info.hProcess, 0xDEAD);
        WaitForSingleObject(Info.hProcess, 5000);
    }
    GetExitCodeProcess(Info.hProcess, &Exit);
    ok(Exit == Row->Expected, "%s %c %c: exit 0x%lx, expected 0x%lx\n",
       Row->Shape, Row->Integrity, Row->Step, Exit, Row->Expected);
    CloseHandle(Info.hProcess);
    CloseHandle(Info.hThread);
    CloseHandle(Token);
    return TRUE;
}

START_TEST(RestrictedTokenStart)
{
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY Mandatory = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    WCHAR Directory[MAX_PATH], *Slash;
    WCHAR Station[64];
    DWORD Length;
    BOOL InWinSta0;
    HANDLE Self;
    UINT OldMode;
    ULONG i;

    if (!GetModuleFileNameW(NULL, Directory, ARRAYSIZE(Directory)) || !(Slash = wcsrchr(Directory, L'\\')))
    {
        skip("no module path\n");
        return;
    }
    *Slash = UNICODE_NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self))
    {
        skip("OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }
    AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone);
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &Users);
    AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted);
    AllocateAndInitializeSid(&Mandatory, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowLabel);
    AllocateAndInitializeSid(&Mandatory, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0, &MediumLabel);

    InWinSta0 = GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, Station, sizeof(Station), &Length) &&
                !_wcsicmp(Station, L"WinSta0");
    if (!InWinSta0)
        skip("not in WinSta0: the L3 rows are not run\n");

    /* As measured: a failed start reports itself through the exit status, not through a message box */
    OldMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        if (!InWinSta0 && !strcmp(Rows[i].Shape, "L3"))
            continue;
        if (!RunRow(Self, Directory, &Rows[i]))
        {
            skip("CreateProcessAsUser needs a privilege this caller does not have\n");
            break;
        }
    }
    SetErrorMode(OldMode);

    FreeSid(Everyone);
    FreeSid(Users);
    FreeSid(Restricted);
    FreeSid(LowLabel);
    FreeSid(MediumLabel);
    CloseHandle(Self);
}

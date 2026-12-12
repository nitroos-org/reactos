/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which impersonation level a thread gets when the token it impersonates and its process token differ in
 *              being restricted or in what they grant: a process on a filtered token that is not restricted impersonates
 *              a restricted token of the same user at the impersonation level (the way a sandbox sets the initial token
 *              of a suspended child), also one that enables groups or privileges its own token lacks, while a restricted
 *              process gets only an identification-level copy of a token that is not restricted
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The children are this test program on the tokens below, made from the caller's own token (no assignment privilege
 * needed). Process tokens have their privileges removed, so that no impersonation privilege decides instead. A child
 * reports the level of its thread token as its exit code: 100 + the level, 99 without a thread token.
 */

#include "precomp.h"
#include <stdlib.h>

#define EXIT_BASE 100

/* restricting SIDs of MakeToken */
#define RESTRICT_NONE   0
#define RESTRICT_ALL    1 /* the user and every group except the integrity label: the same access as before */
#define RESTRICT_ADMINS 2 /* Administrators and Everyone */

static void Child(int argc, char **argv)
{
    HANDLE Thread = NULL, Given;
    SECURITY_IMPERSONATION_LEVEL Level = 0;
    DWORD Size = 0;

    /* "self <handle>": the child impersonates a token handle that the parent put into it */
    if (argc >= 5 && !strcmp(argv[3], "self"))
    {
        Given = (HANDLE)(ULONG_PTR)strtoul(argv[4], NULL, 16);
        if (!ImpersonateLoggedOnUser(Given))
            ExitProcess(98);
    }
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Thread))
        ExitProcess(99);
    if (!GetTokenInformation(Thread, TokenImpersonationLevel, &Level, sizeof(Level), &Size))
        ExitProcess(97);
    ExitProcess(EXIT_BASE + Level);
}

static PSID WellKnown(WELL_KNOWN_SID_TYPE Type, BYTE *Buffer)
{
    DWORD Size = SECURITY_MAX_SID_SIZE;

    return CreateWellKnownSid(Type, NULL, Buffer, &Size) ? (PSID)Buffer : NULL;
}

/* a primary token from the caller's, with the restricting SIDs of Restrict, Administrators deny-only or not, and either
 * every privilege of the caller (KeepAll) or only SeChangeNotifyPrivilege plus Keep (enabled) if not NULL. NULL if
 * Keep is not in the caller's token. */
static HANDLE MakeToken(HANDLE Self, int Restrict, BOOL DenyAdmins, BOOL KeepAll, PCWSTR Keep)
{
    TOKEN_GROUPS *Groups = NULL;
    TOKEN_PRIVILEGES *Privileges = NULL, Enable;
    BYTE UserBuffer[256], Admins[SECURITY_MAX_SID_SIZE], Everyone[SECURITY_MAX_SID_SIZE];
    TOKEN_USER *User = (TOKEN_USER *)UserBuffer;
    SID_AND_ATTRIBUTES *Sids = NULL, Deny;
    LUID_AND_ATTRIBUTES *Delete = NULL;
    DWORD Size = 0, Count = 0, Deleted = 0, i;
    WCHAR Name[64];
    DWORD NameLength;
    BOOL HaveKeep = FALSE;
    HANDLE Token = NULL, Full;

    GetTokenInformation(Self, TokenGroups, NULL, 0, &Size);
    Groups = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Groups || !GetTokenInformation(Self, TokenGroups, Groups, Size, &Size) ||
        !GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Size))
        goto Done;
    Size = 0;
    GetTokenInformation(Self, TokenPrivileges, NULL, 0, &Size);
    Privileges = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Privileges || !GetTokenInformation(Self, TokenPrivileges, Privileges, Size, &Size))
        goto Done;
    Sids = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Groups->GroupCount + 2) * sizeof(*Sids));
    Delete = HeapAlloc(GetProcessHeap(), 0, (Privileges->PrivilegeCount + 1) * sizeof(*Delete));
    if (!Sids || !Delete || !WellKnown(WinBuiltinAdministratorsSid, Admins) || !WellKnown(WinWorldSid, Everyone))
        goto Done;

    if (Restrict == RESTRICT_ALL)
    {
        Sids[Count++].Sid = User->User.Sid;
        for (i = 0; i < Groups->GroupCount; i++)
            if (!(Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY))
                Sids[Count++].Sid = Groups->Groups[i].Sid;
    }
    else if (Restrict == RESTRICT_ADMINS)
    {
        Sids[Count++].Sid = Admins;
        Sids[Count++].Sid = Everyone;
    }
    Deny.Sid = Admins;
    Deny.Attributes = 0;

    for (i = 0; !KeepAll && i < Privileges->PrivilegeCount; i++)
    {
        NameLength = _countof(Name);
        if (!LookupPrivilegeNameW(NULL, &Privileges->Privileges[i].Luid, Name, &NameLength))
            Name[0] = 0;
        if (!wcscmp(Name, L"SeChangeNotifyPrivilege"))
            continue;
        if (Keep && !wcscmp(Name, Keep))
        {
            Enable.PrivilegeCount = 1;
            Enable.Privileges[0].Luid = Privileges->Privileges[i].Luid;
            Enable.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            HaveKeep = TRUE;
            continue;
        }
        Delete[Deleted++] = Privileges->Privileges[i];
    }
    if (Keep && !HaveKeep)
        goto Done;

    if (!CreateRestrictedToken(Self, 0, DenyAdmins ? 1 : 0, DenyAdmins ? &Deny : NULL, Deleted, Deleted ? Delete : NULL,
                               Count, Count ? Sids : NULL, &Token))
    {
        ok(0, "CreateRestrictedToken (restrict %d, deny %d, keep %S) failed: %lu\n", Restrict, DenyAdmins,
           Keep ? Keep : L"-", GetLastError());
        Token = NULL;
        goto Done;
    }
    if (HaveKeep)
    {
        /* the handle CreateRestrictedToken returns cannot adjust privileges on Windows: a full-access copy can */
        if (!DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Full))
        {
            ok(0, "DuplicateTokenEx (primary) failed: %lu\n", GetLastError());
            CloseHandle(Token);
            Token = NULL;
            goto Done;
        }
        CloseHandle(Token);
        Token = Full;
        ok(AdjustTokenPrivileges(Token, FALSE, &Enable, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS,
           "enabling %S failed: %lu\n", Keep, GetLastError());
    }
Done:
    if (Delete)
        HeapFree(GetProcessHeap(), 0, Delete);
    if (Sids)
        HeapFree(GetProcessHeap(), 0, Sids);
    if (Privileges)
        HeapFree(GetProcessHeap(), 0, Privileges);
    if (Groups)
        HeapFree(GetProcessHeap(), 0, Groups);
    return Token;
}

static HANDLE MakeImpersonation(HANDLE Primary)
{
    HANDLE Token = NULL;

    if (!Primary)
        return NULL;
    if (!DuplicateTokenEx(Primary, TOKEN_IMPERSONATE | TOKEN_QUERY | TOKEN_DUPLICATE, NULL, SecurityImpersonation,
                          TokenImpersonation, &Token))
    {
        ok(0, "DuplicateTokenEx failed: %lu\n", GetLastError());
        Token = NULL;
    }
    return Token;
}

/* runs a child on Primary; with Initial its suspended thread gets that token (SetThreadToken), with ByChild the child
 * impersonates that token itself. No console: a child on a token with Administrators deny-only cannot attach one. */
static void Run(PCSTR What, HANDLE Primary, HANDLE Initial, HANDLE ByChild, DWORD Expected)
{
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    WCHAR Command[MAX_PATH + 96], Path[MAX_PATH];
    HANDLE Inherited = NULL, Thread;
    DWORD Exit = 0;
    BOOL Created;

    if (!Primary)
        return;
    GetModuleFileNameW(NULL, Path, _countof(Path));
    ZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    if (ByChild)
    {
        /* an inheritable copy: the child gets the same handle value, given on its command line */
        if (!DuplicateHandle(GetCurrentProcess(), ByChild, GetCurrentProcess(), &Inherited, 0, TRUE, DUPLICATE_SAME_ACCESS))
        {
            ok(0, "%s: DuplicateHandle failed: %lu\n", What, GetLastError());
            return;
        }
        StringCchPrintfW(Command, _countof(Command), L"\"%s\" ImpersonateRestrictedToken child self %lx", Path,
                         (ULONG)(ULONG_PTR)Inherited);
    }
    else
        StringCchPrintfW(Command, _countof(Command), L"\"%s\" ImpersonateRestrictedToken child", Path);
    Created = CreateProcessAsUserW(Primary, NULL, Command, NULL, NULL, Inherited != NULL, CREATE_SUSPENDED | DETACHED_PROCESS,
                                   NULL, NULL, &Si, &Pi);
    if (Inherited)
        CloseHandle(Inherited);
    if (!Created)
    {
        ok(0, "%s: CreateProcessAsUser failed: %lu\n", What, GetLastError());
        return;
    }
    if (Initial)
    {
        Thread = Pi.hThread;
        ok(SetThreadToken(&Thread, Initial), "%s: SetThreadToken failed: %lu\n", What, GetLastError());
    }
    ResumeThread(Pi.hThread);
    ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "%s: the child did not exit\n", What);
    GetExitCodeProcess(Pi.hProcess, &Exit);
    ok(Exit == Expected, "%s: exit code %lu (0x%lx), expected %lu\n", What, Exit, Exit, Expected);
    if (Exit == STILL_ACTIVE)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
}

/* both ways a filtered process can come to impersonate Token: as its initial thread token and by itself */
static void RunBoth(PCSTR What, HANDLE Primary, HANDLE Token, DWORD Expected)
{
    char Text[200];

    if (!Token)
    {
        skip("%s: token not made (privilege not in the caller's token?)\n", What);
        return;
    }
    StringCchPrintfA(Text, _countof(Text), "%s, initial thread token", What);
    Run(Text, Primary, Token, NULL, Expected);
    StringCchPrintfA(Text, _countof(Text), "%s, impersonated by the child", What);
    Run(Text, Primary, NULL, Token, Expected);
}

/*
 * The process token has Administrators deny-only and no privileges; the token to impersonate is of the same user but
 * grants more. Measured on Windows 10 22H2 (elevated administrator): every one of them is impersonated at the
 * impersonation level, restricted or not; what the thread may do then is what the impersonated token grants. Holding a
 * handle to the token with TOKEN_IMPERSONATE is what allows it.
 */
static void TestMoreAccess(HANDLE Self)
{
    BYTE AdminsBuffer[SECURITY_MAX_SID_SIZE];
    HANDLE Check = NULL, Process, Primary, Token;
    BOOL Admin = FALSE;
    unsigned i;
    static const struct { PCSTR What; int Restrict; BOOL DenyAdmins; BOOL KeepAll; PCWSTR Keep; } Rows[] =
    {
        { "restricted copy of the process token", RESTRICT_ALL, TRUE, FALSE, NULL },
        { "restricted to Administrators and Everyone, Administrators enabled, every privilege", RESTRICT_ADMINS, FALSE, TRUE, NULL },
        { "restricted, SeBackupPrivilege enabled", RESTRICT_ALL, TRUE, FALSE, L"SeBackupPrivilege" },
        { "restricted, SeTimeZonePrivilege enabled", RESTRICT_ALL, TRUE, FALSE, L"SeTimeZonePrivilege" },
        { "not restricted, SeBackupPrivilege enabled", RESTRICT_NONE, TRUE, FALSE, L"SeBackupPrivilege" },
        { "not restricted, SeTimeZonePrivilege enabled", RESTRICT_NONE, TRUE, FALSE, L"SeTimeZonePrivilege" },
    };

    if (!WellKnown(WinBuiltinAdministratorsSid, AdminsBuffer) ||
        !DuplicateTokenEx(Self, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &Check) ||
        !CheckTokenMembership(Check, AdminsBuffer, &Admin) || !Admin)
    {
        if (Check)
            CloseHandle(Check);
        skip("the caller's token does not have Administrators enabled\n");
        return;
    }
    CloseHandle(Check);

    Process = MakeToken(Self, RESTRICT_NONE, TRUE, FALSE, NULL);
    ok(Process && !IsTokenRestricted(Process), "the filtered process token is restricted\n");
    if (!Process)
        return;
    for (i = 0; i < _countof(Rows); i++)
    {
        Primary = MakeToken(Self, Rows[i].Restrict, Rows[i].DenyAdmins, Rows[i].KeepAll, Rows[i].Keep);
        Token = MakeImpersonation(Primary);
        RunBoth(Rows[i].What, Process, Token, EXIT_BASE + SecurityImpersonation);
        if (Token)
            CloseHandle(Token);
        if (Primary)
            CloseHandle(Primary);
    }
    /* the caller's own token, not restricted, Administrators enabled and every privilege */
    Token = MakeImpersonation(Self);
    RunBoth("not restricted, the caller's own token", Process, Token, EXIT_BASE + SecurityImpersonation);
    if (Token)
        CloseHandle(Token);
    CloseHandle(Process);
}

START_TEST(ImpersonateRestrictedToken)
{
    HANDLE Self = NULL, Plain, Restricted, PlainImp, RestrictedImp;
    char **argv;
    int argc;
    UINT OldMode;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        Child(argc, argv);
        return;
    }

    /* a child that dies in its loader ends with its status instead of a hard-error box that waits */
    OldMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Self))
    {
        ok(0, "OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }
    Plain = MakeToken(Self, RESTRICT_NONE, FALSE, FALSE, NULL);
    Restricted = MakeToken(Self, RESTRICT_ALL, FALSE, FALSE, NULL);
    PlainImp = MakeImpersonation(Plain);
    RestrictedImp = MakeImpersonation(Restricted);
    ok(Plain && !IsTokenRestricted(Plain), "the filtered token is restricted\n");
    ok(Restricted && IsTokenRestricted(Restricted), "the restricted token is not restricted\n");

    Run("filtered process, no thread token", Plain, NULL, NULL, EXIT_BASE - 1);
    Run("filtered process, filtered thread token", Plain, PlainImp, NULL, EXIT_BASE + SecurityImpersonation);
    Run("filtered process, restricted thread token", Plain, RestrictedImp, NULL, EXIT_BASE + SecurityImpersonation);
    Run("restricted process, restricted thread token", Restricted, RestrictedImp, NULL, EXIT_BASE + SecurityImpersonation);
    Run("restricted process impersonates a filtered token", Restricted, NULL, PlainImp, EXIT_BASE + SecurityIdentification);
    Run("filtered process impersonates a restricted token", Plain, NULL, RestrictedImp, EXIT_BASE + SecurityImpersonation);

    TestMoreAccess(Self);

    if (RestrictedImp) CloseHandle(RestrictedImp);
    if (PlainImp) CloseHandle(PlainImp);
    if (Restricted) CloseHandle(Restricted);
    if (Plain) CloseHandle(Plain);
    CloseHandle(Self);
    SetErrorMode(OldMode);
}

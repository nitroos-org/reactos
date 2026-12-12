/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Only the system creates names in \NLS; every kind of process still loads the code pages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winsvc.h>
#include <ndk/mmfuncs.h>

/*
 * The Base Server makes \NLS and the code page sections in it. The descriptor of \NLS gives SYSTEM and Administrators
 * all access and Everyone traverse only (ours; the descriptor Windows gives it is VERIFY ON ORACLE, so the descriptor
 * row is skipped when the directory does not exist). The code pages are checked in children that run before this
 * process loads any of them: a token restricted to RESTRICTED (64-bit only: a 32-bit program with that token does
 * not start on Windows 10 either), a standard user's token (Administrators deny-only, no privileges) and a service
 * running as LocalSystem. Each must load as many of the installed code pages as this process does afterwards.
 */

#define CHILD_NAME L"nls_codepage_child.exe"
#define SERVICE_NAME L"NlsCodePageChild"

static WCHAR CodePageList[4096];
static ULONG CodePageListCount;

static BOOL CALLBACK EnumCodePage(LPWSTR CodePage)
{
    if (FAILED(StringCbCatW(CodePageList, sizeof(CodePageList), L" ")) ||
        FAILED(StringCbCatW(CodePageList, sizeof(CodePageList), CodePage)))
        return FALSE;
    CodePageListCount++;
    return TRUE;
}

/* GetCPInfo over the list, in this process */
static ULONG CountFailures(VOID)
{
    PCWSTR Line = CodePageList;
    CPINFO Info;
    ULONG Failures = 0;
    UINT Value;

    while (*Line)
    {
        while (*Line == L' ') Line++;
        if (!*Line) break;
        for (Value = 0; *Line >= L'0' && *Line <= L'9'; Line++)
            Value = Value * 10 + (*Line - L'0');
        if (!GetCPInfo(Value, &Info))
            Failures++;
    }
    return Failures;
}

static BOOL IsSystem(VOID)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE Token;
    DWORD Length;
    BOOL Result = FALSE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length))
            Result = IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, WinLocalSystemSid);
        CloseHandle(Token);
    }
    return Result;
}

/* Restricted to RESTRICTED (S-1-5-12) at Medium integrity, or a standard user's (Administrators deny-only) */
static HANDLE MakeToken(BOOL RestrictedOnly)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY }, LabelAuthority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    SID_AND_ATTRIBUTES Sid;
    TOKEN_MANDATORY_LABEL Label;
    PSID TheSid = NULL, Integrity = NULL;
    HANDLE Self = NULL, Token = NULL;
    BOOL Done = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self))
        return NULL;
    if (RestrictedOnly)
        Done = AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &TheSid);
    else
        Done = AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &TheSid);
    if (Done && AllocateAndInitializeSid(&LabelAuthority, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0, &Integrity))
    {
        Sid.Sid = TheSid;
        Sid.Attributes = 0;
        if (RestrictedOnly)
            Done = CreateRestrictedToken(Self, 0, 0, NULL, 0, NULL, 1, &Sid, &Token);
        else
            Done = CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 1, &Sid, 0, NULL, 0, NULL, &Token);
        if (Done)
        {
            Label.Label.Sid = Integrity;
            Label.Label.Attributes = SE_GROUP_INTEGRITY;
            if (!SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label)))
            {
                CloseHandle(Token);
                Token = NULL;
            }
        }
    }
    if (Integrity) FreeSid(Integrity);
    if (TheSid) FreeSid(TheSid);
    CloseHandle(Self);
    return Token;
}

static BOOL ChildPath(PWSTR Path, SIZE_T Size)
{
    PWSTR Slash;

    GetModuleFileNameW(NULL, Path, (DWORD)(Size / sizeof(WCHAR)));
    Slash = wcsrchr(Path, L'\\');
    return Slash && SUCCEEDED(StringCbCopyW(Slash + 1, Size - (Slash + 1 - Path) * sizeof(WCHAR), CHILD_NAME)) &&
           GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL RunChild(HANDLE Token, DWORD *ExitCode)
{
    static WCHAR CommandLine[MAX_PATH + 4200];
    WCHAR FileName[MAX_PATH];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;

    *ExitCode = 0xdeadbeef;
    if (!ChildPath(FileName, sizeof(FileName)))
        return FALSE;
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%s\"%s", FileName, CodePageList);
    if (!CreateProcessAsUserW(Token, FileName, CommandLine, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &StartupInfo, &ProcessInfo))
        return FALSE;
    if (WaitForSingleObject(ProcessInfo.hProcess, 60000) != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 0xdead);
        WaitForSingleObject(ProcessInfo.hProcess, 5000);
    }
    GetExitCodeProcess(ProcessInfo.hProcess, ExitCode);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return TRUE;
}

static BOOL RunServiceChild(DWORD *ExitCode)
{
    static WCHAR BinaryPath[MAX_PATH + 4200];
    WCHAR FileName[MAX_PATH];
    SC_HANDLE Manager, Service;
    SERVICE_STATUS Status = { 0 };
    ULONG i;

    *ExitCode = 0xdeadbeef;
    if (!ChildPath(FileName, sizeof(FileName)))
        return FALSE;
    StringCbPrintfW(BinaryPath, sizeof(BinaryPath), L"\"%s\" svc%s", FileName, CodePageList);
    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    if (!Manager)
        return FALSE;

    /* A leftover of an interrupted run */
    Service = OpenServiceW(Manager, SERVICE_NAME, DELETE);
    if (Service)
    {
        DeleteService(Service);
        CloseServiceHandle(Service);
    }

    Service = CreateServiceW(Manager, SERVICE_NAME, SERVICE_NAME, SERVICE_START | SERVICE_QUERY_STATUS | DELETE,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, BinaryPath,
                             NULL, NULL, NULL, NULL, NULL);
    CloseServiceHandle(Manager);
    if (!Service)
        return FALSE;
    if (StartServiceW(Service, 0, NULL))
    {
        for (i = 0; i < 600; i++)
        {
            if (!QueryServiceStatus(Service, &Status) || Status.dwCurrentState == SERVICE_STOPPED)
                break;
            Sleep(100);
        }
        if (Status.dwCurrentState == SERVICE_STOPPED && Status.dwWin32ExitCode == ERROR_SERVICE_SPECIFIC_ERROR)
            *ExitCode = Status.dwServiceSpecificExitCode;
    }
    else
    {
        trace("StartServiceW failed with %lu\n", GetLastError());
    }
    DeleteService(Service);
    CloseServiceHandle(Service);
    return TRUE;
}

static VOID TestDirectoryDescriptor(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\NLS");
    OBJECT_ATTRIBUTES ObjectAttributes;
    BYTE Buffer[1024];
    PSECURITY_DESCRIPTOR Descriptor = (PSECURITY_DESCRIPTOR)Buffer;
    ACCESS_ALLOWED_ACE *Ace;
    BOOL Present, Defaulted, System = FALSE, Admins = FALSE, World = FALSE;
    HANDLE Directory;
    NTSTATUS Status;
    DWORD Length;
    PACL Dacl;
    ULONG i;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Directory, READ_CONTROL, &ObjectAttributes);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        skip("No \\NLS directory\n");
        return;
    }
    ok(Status == STATUS_SUCCESS, "NtOpenDirectoryObject(\\NLS) returned 0x%08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    if (!GetKernelObjectSecurity(Directory, DACL_SECURITY_INFORMATION, Descriptor, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        ok(FALSE, "No DACL on \\NLS (error %lu)\n", GetLastError());
        CloseHandle(Directory);
        return;
    }

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        if (IsWellKnownSid(&Ace->SidStart, WinLocalSystemSid))
        {
            ok(Ace->Mask == DIRECTORY_ALL_ACCESS, "SYSTEM is granted 0x%lx\n", Ace->Mask);
            System = TRUE;
        }
        else if (IsWellKnownSid(&Ace->SidStart, WinBuiltinAdministratorsSid))
        {
            ok(Ace->Mask == DIRECTORY_ALL_ACCESS, "Administrators are granted 0x%lx\n", Ace->Mask);
            Admins = TRUE;
        }
        else
        {
            /* Nobody else may create a name in the directory */
            ok(!(Ace->Mask & (DIRECTORY_CREATE_OBJECT | DIRECTORY_CREATE_SUBDIRECTORY | WRITE_DAC | WRITE_OWNER)),
               "ACE %lu grants 0x%lx\n", i, Ace->Mask);
            if (IsWellKnownSid(&Ace->SidStart, WinWorldSid))
            {
                ok(Ace->Mask & DIRECTORY_TRAVERSE, "Everyone is granted 0x%lx, no traverse\n", Ace->Mask);
                World = TRUE;
            }
        }
    }
    ok(System, "No entry for SYSTEM\n");
    ok(Admins, "No entry for Administrators\n");
    ok(World, "No entry for Everyone\n");
    CloseHandle(Directory);
}

/* One create of a name of the test's own, as a standard user: it must be refused */
static VOID TestStandardUserCannotCreate(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\NLS\\Kernel32ApitestNlsDirectory");
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER Size;
    HANDLE Token, Section = NULL;
    NTSTATUS Status;

    if (IsSystem())
    {
        skip("Running as SYSTEM\n");
        return;
    }
    Token = MakeToken(FALSE);
    if (!Token)
    {
        skip("No standard user's token (error %lu)\n", GetLastError());
        return;
    }
    if (!ImpersonateLoggedOnUser(Token))
    {
        skip("ImpersonateLoggedOnUser failed with %lu\n", GetLastError());
        CloseHandle(Token);
        return;
    }

    Size.QuadPart = 4096;
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateSection(&Section, SECTION_MAP_READ, &ObjectAttributes, &Size, PAGE_READONLY, SEC_COMMIT, NULL);
    RevertToSelf();
    CloseHandle(Token);

    ok(Status == STATUS_ACCESS_DENIED, "NtCreateSection in \\NLS returned 0x%08lx\n", Status);
    if (NT_SUCCESS(Status))
        CloseHandle(Section);
}

START_TEST(NlsDirectory)
{
    BOOL Wow64 = FALSE, RestrictedRan = FALSE, UserRan = FALSE, ServiceRan;
    ULONG Failures;
    DWORD Restricted, User, Service;
    HANDLE Token;

    TestDirectoryDescriptor();
    TestStandardUserCannotCreate();

    if (!EnumSystemCodePagesW(EnumCodePage, CP_INSTALLED) || CodePageListCount == 0)
    {
        skip("No installed code pages (error %lu)\n", GetLastError());
        return;
    }
    trace("%lu installed code pages\n", CodePageListCount);

    /* The children run before this process loads any of the code pages */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (!Wow64)
    {
        Token = MakeToken(TRUE);
        RestrictedRan = Token && RunChild(Token, &Restricted);
        if (!RestrictedRan)
            skip("The child with a RESTRICTED token could not be started (error %lu)\n", GetLastError());
        if (Token) CloseHandle(Token);
    }
    Token = MakeToken(FALSE);
    UserRan = Token && RunChild(Token, &User);
    if (!UserRan)
        skip("The child with a standard user's token could not be started (error %lu)\n", GetLastError());
    if (Token) CloseHandle(Token);
    ServiceRan = RunServiceChild(&Service);
    if (!ServiceRan)
        skip("The service could not be created (error %lu)\n", GetLastError());

    /* A code page listed in the registry whose table file is not installed fails everywhere alike */
    Failures = CountFailures();
    trace("%lu of the installed code pages do not load in this process\n", Failures);
    ok(Failures < CodePageListCount, "No code page loads in this process\n");
    if (RestrictedRan)
        ok(Restricted == (0x40000000 | Failures), "RESTRICTED token: exit code 0x%lx\n", Restricted);
    if (UserRan)
        ok(User == (0x40000000 | Failures), "Standard user: exit code 0x%lx\n", User);
    if (ServiceRan)
        ok(Service == (0x40000000 | Failures), "Service: exit code 0x%lx\n", Service);
}

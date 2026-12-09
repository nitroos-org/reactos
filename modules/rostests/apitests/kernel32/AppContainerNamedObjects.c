/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Named objects of a process in an AppContainer are made in the directory of its package
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (19045), a process in an AppContainer without capabilities: CreateEventW of an
 * unprefixed and of a "Local\" name succeed, of a "Global\" name fail with ERROR_ACCESS_DENIED.
 * Not measured (the rows that keep the packages apart, as the design asks): a process of package B neither opens
 * an object of package A under any name form nor opens its directory; a process in an AppContainer opens neither
 * an object a normal process made in the session's or the global BaseNamedObjects nor those directories; a process
 * of package C whose directory another owner made before the package started does not open the object put there.
 *
 * The parent makes the AppContainer tokens with CreateAppContainerToken (which makes the package directory and its
 * links) and starts this test in them; the children report through their exit code.
 */

#include "precomp.h"

#include <sddl.h>

typedef BOOL (WINAPI *PFN_CreateAppContainerToken)(HANDLE, PVOID, PHANDLE);

#define PACKAGE_A L"S-1-15-2-1617181920-2122232425-2627282930-3132333435-3637383940-4142434445-464748495"
#define PACKAGE_B L"S-1-15-2-1617181920-2122232425-2627282930-3132333435-3637383940-4142434445-464748496"
#define PACKAGE_C L"S-1-15-2-1617181920-2122232425-2627282930-3132333435-3637383940-4142434445-464748497"

typedef struct
{
    PSID AppContainerSid;
    PSID_AND_ATTRIBUTES Capabilities;
    DWORD CapabilityCount;
    DWORD Reserved;
} SECCAPS;

/* child result bits */
#define R_DONE              0x40000000
#define R_ISAC              0x00000001
#define R_CREATE_PLAIN      0x00000002
#define R_REOPEN_PLAIN      0x00000004
#define R_CREATE_LOCAL      0x00000008
#define R_REOPEN_LOCAL      0x00000010
#define R_GLOBAL_DENIED     0x00000020
#define R_SAME_OBJECT       0x00000040
#define R_OPEN_OTHER        0x00000100  /* any form opened the other object (must stay 0) */
#define R_OPEN_DIRECTORY    0x00000200  /* a foreign directory was opened (must stay 0) */

static NTSTATUS OpenEventByPath(PCWSTR Path, PHANDLE Handle)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    *Handle = NULL;
    return NtOpenEvent(Handle, SYNCHRONIZE, &Attributes);
}

static NTSTATUS OpenDirectoryByPath(PCWSTR Path)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Handle, DIRECTORY_QUERY | DIRECTORY_TRAVERSE, &Attributes);
    if (NT_SUCCESS(Status))
        NtClose(Handle);
    return Status;
}

/* the object may be opened under none of these names */
static BOOL OpensAny(const PCWSTR *Names, ULONG Count)
{
    HANDLE Handle;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (Names[i][0] == L'\\')
        {
            if (NT_SUCCESS(OpenEventByPath(Names[i], &Handle)))
            {
                NtClose(Handle);
                return TRUE;
            }
        }
        else if ((Handle = OpenEventW(SYNCHRONIZE, FALSE, Names[i])) != NULL)
        {
            CloseHandle(Handle);
            return TRUE;
        }
    }
    return FALSE;
}

/* child in package A: its own objects; child in package B: the objects of A and of normal processes */
static DWORD RunChild(PCWSTR Mode, ULONG Session)
{
    DWORD Result = R_DONE, IsAc = 0, Length;
    HANDLE Token, Event, Again;
    WCHAR Path[MAX_PATH];

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenIsAppContainer, &IsAc, sizeof(IsAc), &Length) && IsAc)
            Result |= R_ISAC;
        CloseHandle(Token);
    }

    if (!wcscmp(Mode, L"own"))
    {
        Event = CreateEventW(NULL, TRUE, FALSE, L"hbac_plain");
        if (Event)
        {
            Result |= R_CREATE_PLAIN;
            if ((Again = OpenEventW(SYNCHRONIZE, FALSE, L"hbac_plain")) != NULL)
            {
                Result |= R_REOPEN_PLAIN;
                CloseHandle(Again);
            }
            /* the object is in the package's directory: its name */
            {
                union { OBJECT_NAME_INFORMATION Info; BYTE Buffer[1024]; } NameInfo;
                ULONG Returned;

                StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s\\hbac_plain",
                                 Session, PACKAGE_A);
                if (NT_SUCCESS(NtQueryObject(Event, ObjectNameInformation, &NameInfo, sizeof(NameInfo), &Returned)) &&
                    NameInfo.Info.Name.Length == wcslen(Path) * sizeof(WCHAR) &&
                    !_wcsnicmp(NameInfo.Info.Name.Buffer, Path, wcslen(Path)))
                    Result |= R_SAME_OBJECT;
            }
        }
        if ((Again = CreateEventW(NULL, TRUE, FALSE, L"Local\\hbac_local")) != NULL)
        {
            Result |= R_CREATE_LOCAL;
            if ((Event = OpenEventW(SYNCHRONIZE, FALSE, L"hbac_local")) != NULL)
            {
                Result |= R_REOPEN_LOCAL;
                CloseHandle(Event);
            }
            CloseHandle(Again);
        }
        SetLastError(0xdeadbeef);
        Again = CreateEventW(NULL, TRUE, FALSE, L"Global\\hbac_global");
        if (!Again && GetLastError() == ERROR_ACCESS_DENIED)
            Result |= R_GLOBAL_DENIED;
        if (Again)
            CloseHandle(Again);
    }
    else if (!wcscmp(Mode, L"other"))
    {
        WCHAR PathA[MAX_PATH], PathBno[MAX_PATH], PathGlobal[MAX_PATH], DirA[MAX_PATH], DirBno[MAX_PATH];
        PCWSTR NamesA[4], NamesBno[4], NamesGlobal[3];

        StringCchPrintfW(DirA, ARRAYSIZE(DirA), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s", Session, PACKAGE_A);
        StringCchPrintfW(PathA, ARRAYSIZE(PathA), L"%s\\hbac_a", DirA);
        StringCchPrintfW(DirBno, ARRAYSIZE(DirBno), L"\\Sessions\\%lu\\BaseNamedObjects", Session);
        StringCchPrintfW(PathBno, ARRAYSIZE(PathBno), L"%s\\hbac_bno", DirBno);
        StringCchCopyW(PathGlobal, ARRAYSIZE(PathGlobal), L"\\BaseNamedObjects\\hbac_glob");

        /* the object of package A under every name form */
        NamesA[0] = L"hbac_a";
        NamesA[1] = L"Local\\hbac_a";
        NamesA[2] = L"Global\\hbac_a";
        NamesA[3] = PathA;
        /* the object of a normal process in the session's BaseNamedObjects */
        NamesBno[0] = L"hbac_bno";
        NamesBno[1] = L"Local\\hbac_bno";
        NamesBno[2] = L"Global\\hbac_bno";
        NamesBno[3] = PathBno;
        /* the object of a normal process in the global BaseNamedObjects */
        NamesGlobal[0] = L"hbac_glob";
        NamesGlobal[1] = L"Global\\hbac_glob";
        NamesGlobal[2] = PathGlobal;

        if (OpensAny(NamesA, ARRAYSIZE(NamesA)) || OpensAny(NamesBno, ARRAYSIZE(NamesBno)) ||
            OpensAny(NamesGlobal, ARRAYSIZE(NamesGlobal)))
            Result |= R_OPEN_OTHER;
        if (NT_SUCCESS(OpenDirectoryByPath(DirA)) || NT_SUCCESS(OpenDirectoryByPath(DirBno)) ||
            NT_SUCCESS(OpenDirectoryByPath(L"\\BaseNamedObjects")))
            Result |= R_OPEN_DIRECTORY;
    }
    else if (!wcscmp(Mode, L"squatted"))
    {
        /* the directory of this package was made by another owner before it started: its object is not ours */
        SetLastError(0xdeadbeef);
        Event = CreateEventW(NULL, TRUE, FALSE, L"hbac_planted");
        if (Event && GetLastError() == ERROR_ALREADY_EXISTS)
            Result |= R_OPEN_OTHER;
        if (Event)
            CloseHandle(Event);
    }
    return Result;
}

/*
 * The directory of package C as another account could make it before the package starts (the Secondary Logon service
 * lets a program of another account in the session create directories in AppContainerNamedObjects): owned by
 * someone else (the Users group here, through SeRestorePrivilege), open to every package and labelled Low, with an
 * object in it.
 */
static NTSTATUS MakeForeignDirectory(ULONG Session, PCWSTR Package, PHANDLE Directory, PHANDLE Event)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    TOKEN_PRIVILEGES Privileges;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;
    WCHAR Path[MAX_PATH];
    HANDLE Token;
    NTSTATUS Status;

    *Directory = *Event = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return STATUS_UNSUCCESSFUL;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(NULL, L"SeRestorePrivilege",&Privileges.Privileges[0].Luid) ||
        !AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) || GetLastError() != ERROR_SUCCESS)
    {
        CloseHandle(Token);
        return STATUS_PRIVILEGE_NOT_HELD;
    }
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BUD:(A;OICI;GA;;;WD)(A;OICI;GA;;;AC)S:(ML;;NW;;;LW)",
                                                              SDDL_REVISION_1, &Descriptor, NULL))
    {
        CloseHandle(Token);
        return STATUS_UNSUCCESSFUL;
    }
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s", Session, Package);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, Descriptor);
    Status = NtCreateDirectoryObject(Directory, DIRECTORY_ALL_ACCESS, &Attributes);
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&Name, L"hbac_planted");
        InitializeObjectAttributes(&Attributes, &Name, 0, *Directory, Descriptor);
        Status = NtCreateEvent(Event, EVENT_ALL_ACCESS, &Attributes, NotificationEvent, FALSE);
    }
    Privileges.Privileges[0].Attributes = 0;
    AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(Token);
    LocalFree(Descriptor);
    return Status;
}

static DWORD StartChild(HANDLE Token, PCWSTR Mode)
{
    WCHAR Exe[MAX_PATH], Cmd[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Code = 0;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(Cmd, ARRAYSIZE(Cmd), L"\"%s\" AppContainerNamedObjects child %s", Exe, Mode);
    if (!CreateProcessAsUserW(Token, Exe, Cmd, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessAsUserW (%ls) failed with %lu\n", Mode, GetLastError());
        return 0;
    }
    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the child (%ls) did not end\n", Mode);
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return Code;
}

START_TEST(AppContainerNamedObjects)
{
    PFN_CreateAppContainerToken pCreate;
    PSID PackageA = NULL, PackageB = NULL, PackageC = NULL;
    HANDLE TokenA = NULL, TokenB = NULL, EventA = NULL, EventBno = NULL, EventGlobal = NULL;
    HANDLE TokenC = NULL, DirectoryC = NULL, EventC = NULL;
    SECCAPS Caps;
    ULONG Session = 0;
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    DWORD Code;
    char **argv;
    int argc;

    /* (a process in an AppContainer may not open itself by its id: ProcessIdToSessionId fails there) */
    Session = NtCurrentPeb()->SessionId;
    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        WCHAR Mode[16];
        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Mode, ARRAYSIZE(Mode));
        ExitProcess(RunChild(Mode, Session));
    }

    pCreate = (PFN_CreateAppContainerToken)GetProcAddress(LoadLibraryW(L"kernelbase.dll"), "CreateAppContainerToken");
    if (!pCreate)
    {
        skip("CreateAppContainerToken is not available\n");
        return;
    }
    if (Session == 0)
    {
        skip("session 0 has no AppContainerNamedObjects directory\n");
        return;
    }

    ok(ConvertStringSidToSidW(PACKAGE_A, &PackageA), "ConvertStringSidToSid failed with %lu\n", GetLastError());
    ok(ConvertStringSidToSidW(PACKAGE_B, &PackageB), "ConvertStringSidToSid failed with %lu\n", GetLastError());
    memset(&Caps, 0, sizeof(Caps));
    Caps.AppContainerSid = PackageA;
    ok(pCreate(NULL, &Caps, &TokenA), "CreateAppContainerToken (A) failed with %lu\n", GetLastError());
    Caps.AppContainerSid = PackageB;
    ok(pCreate(NULL, &Caps, &TokenB), "CreateAppContainerToken (B) failed with %lu\n", GetLastError());
    if (!TokenA || !TokenB)
        goto Quit;

    /* package A makes and opens its own objects */
    Code = StartChild(TokenA, L"own");
    ok(Code & R_DONE, "the child in A did not run: 0x%lx\n", Code);
    ok(Code & R_ISAC, "the child in A is not in an AppContainer: 0x%lx\n", Code);
    ok(Code & R_CREATE_PLAIN, "an unprefixed name was not made: 0x%lx\n", Code);
    ok(Code & R_REOPEN_PLAIN, "an unprefixed name was not opened again: 0x%lx\n", Code);
    ok(Code & R_SAME_OBJECT, "the object is not in the directory of the package: 0x%lx\n", Code);
    ok(Code & R_CREATE_LOCAL, "a Local\\ name was not made: 0x%lx\n", Code);
    ok(Code & R_REOPEN_LOCAL, "a Local\\ name is not the unprefixed name: 0x%lx\n", Code);
    ok(Code & R_GLOBAL_DENIED, "a Global\\ name was not refused with ERROR_ACCESS_DENIED: 0x%lx\n", Code);

    /* an object of package A (made by the user, who may), objects of a normal process: package B opens none */
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s\\hbac_a", Session, PACKAGE_A);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateEvent(&EventA, EVENT_ALL_ACCESS, &Attributes, NotificationEvent, FALSE);
    ok(NT_SUCCESS(Status), "the object of A was not made: 0x%lx\n", Status);
    EventBno = CreateEventW(NULL, TRUE, FALSE, L"hbac_bno");
    ok(EventBno != NULL, "the object in BaseNamedObjects was not made: %lu\n", GetLastError());
    EventGlobal = CreateEventW(NULL, TRUE, FALSE, L"Global\\hbac_glob");
    ok(EventGlobal != NULL, "the global object was not made: %lu\n", GetLastError());

    Code = StartChild(TokenB, L"other");
    ok(Code & R_DONE, "the child in B did not run: 0x%lx\n", Code);
    ok(Code & R_ISAC, "the child in B is not in an AppContainer: 0x%lx\n", Code);
    ok(!(Code & R_OPEN_OTHER), "package B opened an object of package A or of a normal process: 0x%lx\n", Code);
    ok(!(Code & R_OPEN_DIRECTORY), "package B opened a directory of A or a BaseNamedObjects directory: 0x%lx\n", Code);

    /* a directory of package C that another owner made before the package started is not the package's */
    Status = MakeForeignDirectory(Session, PACKAGE_C, &DirectoryC, &EventC);
    if (!NT_SUCCESS(Status))
    {
        skip("the directory of another owner was not made: 0x%lx\n", Status);
    }
    else
    {
        ok(ConvertStringSidToSidW(PACKAGE_C, &PackageC), "ConvertStringSidToSid failed with %lu\n", GetLastError());
        Caps.AppContainerSid = PackageC;
        ok(pCreate(NULL, &Caps, &TokenC), "CreateAppContainerToken (C) failed with %lu\n", GetLastError());
        if (TokenC)
        {
            Code = StartChild(TokenC, L"squatted");
            ok(Code & R_DONE, "the child in C did not run: 0x%lx\n", Code);
            ok(!(Code & R_OPEN_OTHER), "package C opened an object in a directory another owner made: 0x%lx\n", Code);
        }
    }

Quit:
    if (EventC) NtClose(EventC);
    if (DirectoryC) NtClose(DirectoryC);
    if (TokenC) CloseHandle(TokenC);
    LocalFree(PackageC);
    if (EventA) NtClose(EventA);
    if (EventBno) CloseHandle(EventBno);
    if (EventGlobal) CloseHandle(EventGlobal);
    if (TokenA) CloseHandle(TokenA);
    if (TokenB) CloseHandle(TokenB);
    LocalFree(PackageA);
    LocalFree(PackageB);
}

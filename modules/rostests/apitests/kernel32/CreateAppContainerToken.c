/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CreateAppContainerToken (kernelbase) makes the named object directory of the package and keeps it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program that makes an AppContainer token with CreateAppContainerToken finds the named object directory of
 * the package, \Sessions\<n>\AppContainerNamedObjects\<package SID>, afterwards (Adobe Acrobat opens it after it
 * has made the token and refuses to start without it). The token keeps the directory while it exists; a second
 * token of the package opens the directory that is there. The descriptor has the entries of the directory of a
 * package on Windows Server 2022 (the package SID with all access and inheritable, the low mandatory label) and the
 * user of the token. A session without the AppContainerNamedObjects directory (session 0 here) gets none.
 */

#include "precomp.h"

#include <sddl.h>

typedef BOOL (WINAPI *PFN_CreateAppContainerToken)(HANDLE, PVOID, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_OpenDirectory)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);

#define PACKAGE L"S-1-15-2-3832788584-2518241925-2067964933-4005320318-1370276574-3608861722-327331119"

typedef struct
{
    PSID AppContainerSid;
    PSID_AND_ATTRIBUTES Capabilities;
    DWORD CapabilityCount;
    DWORD Reserved;
} SECCAPS;

static PFN_OpenDirectory pOpenDirectory;

static NTSTATUS OpenPackageDirectory(ULONG Session, ACCESS_MASK Access, PHANDLE Handle)
{
    WCHAR Path[256];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s", Session, PACKAGE);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    *Handle = NULL;
    return pOpenDirectory(Handle, Access, &Attributes);
}

#define OTHER_PACKAGE L"S-1-15-2-3832788584-2518241925-2067964933-4005320318-1370276574-3608861722-327331118"

/* tries to make \Sessions\<n>\AppContainerNamedObjects\<OTHER_PACKAGE> with the thread token as it is now */
static NTSTATUS MakeOtherPackageDirectory(ULONG Session)
{
    WCHAR Path[256];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Directory = NULL;
    NTSTATUS Status;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\Sessions\\%lu\\AppContainerNamedObjects\\%s", Session, OTHER_PACKAGE);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateDirectoryObject(&Directory, DIRECTORY_QUERY | DIRECTORY_TRAVERSE, &Attributes);
    if (NT_SUCCESS(Status))
        NtClose(Directory);
    return Status;
}

/* the thread runs with Token (a primary or impersonation token, duplicated here) for MakeOtherPackageDirectory */
static NTSTATUS MakeOtherPackageDirectoryAs(ULONG Session, HANDLE Token)
{
    HANDLE Impersonation = NULL;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    if (!DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Impersonation))
    {
        trace("DuplicateTokenEx failed with %lu\n", GetLastError());
        return STATUS_UNSUCCESSFUL;
    }
    if (SetThreadToken(NULL, Impersonation))
    {
        Status = MakeOtherPackageDirectory(Session);
        RevertToSelf();
    }
    else
        trace("SetThreadToken failed with %lu\n", GetLastError());
    CloseHandle(Impersonation);
    return Status;
}

/*
 * Who may make a package directory of their own in \Sessions\<n>\AppContainerNamedObjects before the real token of
 * the package is made: the user of the session may (it has the access to the parent that Windows gives it, and it
 * is the one who makes the tokens), a process of a lower integrity level, a restricted token and a token in an
 * AppContainer may not.
 */
static void test_who_may_make_a_package_directory(ULONG Session, PFN_CreateAppContainerToken pCreate, PSID Package)
{
    SECCAPS Caps;
    HANDLE Process = NULL, Low = NULL, Restricted = NULL, AppContainer = NULL;
    SID_AND_ATTRIBUTES Everyone;
    TOKEN_MANDATORY_LABEL Label;
    PSID EveryoneSid = NULL, LowSid = NULL;
    SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY LabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    NTSTATUS Status;

    Status = MakeOtherPackageDirectory(Session);
    ok(Status == STATUS_SUCCESS, "the user of the session cannot make a package directory: 0x%lx\n", Status);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Process))
    {
        skip("OpenProcessToken failed with %lu\n", GetLastError());
        return;
    }

    /* low integrity level */
    if (DuplicateTokenEx(Process, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Low) &&
        AllocateAndInitializeSid(&LabelAuthority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid))
    {
        Label.Label.Sid = LowSid;
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        if (SetTokenInformation(Low, TokenIntegrityLevel, &Label, sizeof(Label)))
        {
            Status = MakeOtherPackageDirectoryAs(Session, Low);
            ok(Status == STATUS_ACCESS_DENIED, "a low integrity level token made a package directory: 0x%lx\n", Status);
        }
        else
            skip("SetTokenInformation failed with %lu\n", GetLastError());
    }
    else
        skip("no low integrity level token: %lu\n", GetLastError());

    /* restricted token: the restricting SID (Everyone) has no right to make anything there */
    if (AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &EveryoneSid))
    {
        Everyone.Sid = EveryoneSid;
        Everyone.Attributes = 0;
        if (CreateRestrictedToken(Process, 0, 0, NULL, 0, NULL, 1, &Everyone, &Restricted))
        {
            Status = MakeOtherPackageDirectoryAs(Session, Restricted);
            ok(Status == STATUS_ACCESS_DENIED, "a restricted token made a package directory: 0x%lx\n", Status);
        }
        else
            skip("CreateRestrictedToken failed with %lu\n", GetLastError());
    }

    /* a token in an AppContainer (of the first package) */
    memset(&Caps, 0, sizeof(Caps));
    Caps.AppContainerSid = Package;
    if (pCreate(NULL, &Caps, &AppContainer))
    {
        Status = MakeOtherPackageDirectoryAs(Session, AppContainer);
        ok(Status == STATUS_ACCESS_DENIED, "an AppContainer token made a package directory: 0x%lx\n", Status);
    }
    else
        skip("CreateAppContainerToken failed with %lu\n", GetLastError());

    if (AppContainer) CloseHandle(AppContainer);
    if (Restricted) CloseHandle(Restricted);
    if (Low) CloseHandle(Low);
    if (EveryoneSid) FreeSid(EveryoneSid);
    if (LowSid) FreeSid(LowSid);
    CloseHandle(Process);
}

START_TEST(CreateAppContainerToken)
{
    PFN_CreateAppContainerToken pCreate;
    SECCAPS Caps;
    PSID Package = NULL;
    HANDLE Token1 = NULL, Token2 = NULL, Directory;
    ULONG Session = 0;
    NTSTATUS Status;
    PSECURITY_DESCRIPTOR Descriptor;
    PWSTR String;
    DWORD Needed;
    BOOL Ret;

    pCreate = (PFN_CreateAppContainerToken)GetProcAddress(LoadLibraryW(L"kernelbase.dll"), "CreateAppContainerToken");
    if (!pCreate)
    {
        ok(!is_reactos(), "CreateAppContainerToken is not exported by kernelbase.dll\n");
        skip("CreateAppContainerToken is not available\n");
        return;
    }
    pOpenDirectory = (PFN_OpenDirectory)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenDirectoryObject");
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);

    ok(ConvertStringSidToSidW(PACKAGE, &Package), "ConvertStringSidToSid failed with %lu\n", GetLastError());
    memset(&Caps, 0, sizeof(Caps));
    Caps.AppContainerSid = Package;

    Status = OpenPackageDirectory(Session, 0xF, &Directory);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND,
       "the directory exists before the first token: 0x%lx\n", Status);

    SetLastError(0xdeadbeef);
    Ret = pCreate(NULL, &Caps, &Token1);
    ok(Ret, "CreateAppContainerToken failed with %lu\n", GetLastError());
    if (!Ret)
        goto Quit;

    if (Session == 0)
    {
        skip("session 0 has no AppContainerNamedObjects directory\n");
        goto Close;
    }

    /* the program that made the token opens the directory for everything the object manager lets it do there */
    Status = OpenPackageDirectory(Session, READ_CONTROL | 0xF, &Directory);
    ok(Status == STATUS_SUCCESS, "the directory is not there after the token is made: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Descriptor = NULL;
        Needed = 0;
        GetKernelObjectSecurity(Directory, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, NULL, 0, &Needed);
        Descriptor = HeapAlloc(GetProcessHeap(), 0, Needed);
        Ret = Descriptor && GetKernelObjectSecurity(Directory, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                                    Descriptor, Needed, &Needed);
        ok(Ret, "GetKernelObjectSecurity failed with %lu\n", GetLastError());
        if (Ret)
        {
            String = NULL;
            ok(ConvertSecurityDescriptorToStringSecurityDescriptorW(Descriptor, SDDL_REVISION_1,
                                                                    DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                                                    &String, NULL),
               "ConvertSecurityDescriptorToStringSecurityDescriptor failed with %lu\n", GetLastError());
            if (String)
            {
                trace("descriptor %ls\n", String);
                ok(wcsstr(String, L"(A;OICIIO;GA;;;" PACKAGE L")") != NULL, "no inheritable entry for the package: %ls\n", String);
                ok(wcsstr(String, L"(A;;") != NULL && wcsstr(String, L";;;" PACKAGE L")") != NULL,
                   "no entry for the package: %ls\n", String);
                ok(wcsstr(String, L"(ML;;NW;;;LW)") != NULL, "no low mandatory label: %ls\n", String);
                /* nothing for Everyone or for the application packages: they are not given the directory */
                ok(wcsstr(String, L";;;WD)") == NULL, "an entry for Everyone: %ls\n", String);
                ok(wcsstr(String, L";;;AC)") == NULL, "an entry for the application packages: %ls\n", String);
                LocalFree(String);
            }
        }
        HeapFree(GetProcessHeap(), 0, Descriptor);
        CloseHandle(Directory);
    }

    /* a second token of the package opens the directory that is there and keeps it as well */
    SetLastError(0xdeadbeef);
    Ret = pCreate(NULL, &Caps, &Token2);
    ok(Ret, "the second CreateAppContainerToken failed with %lu\n", GetLastError());
    CloseHandle(Token1);
    Token1 = NULL;
    Status = OpenPackageDirectory(Session, 0xF, &Directory);
    ok(Status == STATUS_SUCCESS, "the second token does not keep the directory: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CloseHandle(Directory);

    /* with the last token closed no handle is left and the name is gone */
    if (Token2)
        CloseHandle(Token2);
    Token2 = NULL;
    Status = OpenPackageDirectory(Session, 0xF, &Directory);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "the directory stays after the last token is closed: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CloseHandle(Directory);

    test_who_may_make_a_package_directory(Session, pCreate, Package);

Close:
    if (Token1)
        CloseHandle(Token1);
    if (Token2)
        CloseHandle(Token2);
Quit:
    LocalFree(Package);
}

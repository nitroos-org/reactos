/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The control word and the INHERITED_ACE flags of the descriptors of keys, object-manager objects, files and
 *              directories made in parents with a label and an audit ACE, a protected DACL, and both
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/obfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/mmfuncs.h>
#include <sddl.h>

/*
 * Measured on Windows 10 build 19045 (elevated administrator, the parents made through the Win32 APIs from these SDDL
 * strings; a child is made with no descriptor of its own):
 *  P0 D:(A;OICI;GA;;;BA)S:(ML;OICI;NW;;;ME)(AU;OICISA;GW;;;WD)   label and audit ACE
 *  P1 D:P(A;OICI;GA;;;BA)(A;OICI;GR;;;WD)                         protected DACL
 *  P2 D:P(A;OICI;GA;;;BA)(A;OICI;GR;;;WD)S:(AU;OICISA;GW;;;WD)    protected DACL and an audit ACE
 *
 *  Keys, object directories, events, mutants and sections: P0 control 0x8814, DACL ACEs without INHERITED_ACE, the ACEs of
 *  the SACL with it (the SACL is auto-inherited); P1 0x8804 (the SACL is auto-inherited with no SACL at all) and DACL ACEs
 *  without the flag; P2 0x8014, no flag on any ACE and no auto-inherited SACL.
 *  Files and directories on NTFS: P0 0x8814, DACL ACEs without the flag, SACL ACEs with it; P1 0xa004 (the SACL is
 *  protected), DACL ACEs with the flag; P2 0x8014, flag on every ACE.
 *  The parents themselves: P0 0x8814 on all of them; P1 0x9804 for key and object directory, 0x9004 on NTFS; P2 0x9014.
 * Only the control word and the flags are compared, not the order of the ACEs.
 */

#ifndef ACCESS_SYSTEM_SECURITY
#define ACCESS_SYSTEM_SECURITY 0x01000000
#endif
#define RIGHTS_SYSTEM_SECURITY ACCESS_SYSTEM_SECURITY

static const PCWSTR Parents[3] =
{
    L"D:(A;OICI;GA;;;BA)S:(ML;OICI;NW;;;ME)(AU;OICISA;GW;;;WD)",
    L"D:P(A;OICI;GA;;;BA)(A;OICI;GR;;;WD)",
    L"D:P(A;OICI;GA;;;BA)(A;OICI;GR;;;WD)S:(AU;OICISA;GW;;;WD)",
};

/* Keys and objects, files and directories: the control word of a child, and whether its DACL and SACL ACEs carry ID (-1: no ACE) */
static const WORD KeyChild[3] = { 0x8814, 0x8804, 0x8014 };
static const int KeyDaclId[3] = { 0, 0, 0 };
static const int KeySaclId[3] = { 1, -1, 0 };
static const WORD KeyParent[3] = { 0x8814, 0x9804, 0x9014 };
static const WORD FileChild[3] = { 0x8814, 0xa004, 0x8014 };
static const int FileDaclId[3] = { 0, 1, 1 };
static const int FileSaclId[3] = { 1, -1, 1 };
static const WORD FileParent[3] = { 0x8814, 0x9004, 0x9014 };

static BOOLEAN s_HavePrivilege;

/*
 * Two Windows 10 rows of P0 on NTFS are not matched, on purpose (an operator decision): the parent made with a DACL,
 * a label and an audit ACE stays protected here (0x9814: unprotected, a later propagated change of its own parent's
 * DACL would rewrite the DACL its creator gave), and its children keep INHERITED_ACE on their DACL ACEs (unmarked,
 * a grant the parent revokes later stays on a child whose DACL a legacy writer changed).
 */
static BOOLEAN s_TodoControl, s_TodoDaclId;

static VOID EnableSecurityPrivilege(VOID)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Tp;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return;
    Tp.PrivilegeCount = 1;
    Tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &Tp.Privileges[0].Luid))
    {
        AdjustTokenPrivileges(Token, FALSE, &Tp, 0, NULL, NULL);
        s_HavePrivilege = GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(Token);
}

/* The ID flag of every ACE of an ACL: 1 all set, 0 none set, -1 no ACE, -2 mixed */
static int AceIdState(PACL Acl)
{
    ULONG i, Set = 0;

    if (!Acl || Acl->AceCount == 0)
        return -1;
    for (i = 0; i < Acl->AceCount; i++)
    {
        PACE_HEADER Ace;

        if (!GetAce(Acl, i, (PVOID *)&Ace))
            return -2;
        if (Ace->AceFlags & INHERITED_ACE)
            Set++;
    }
    return Set == 0 ? 0 : (Set == Acl->AceCount ? 1 : -2);
}

/* Checks the descriptor behind Handle against the control word and the ACE flags expected */
static VOID Check(PCSTR What, HANDLE Handle, WORD WantControl, int WantDaclId, int WantSaclId)
{
    UCHAR Buffer[4096];
    ULONG Length = 0;
    NTSTATUS Status;
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    SECURITY_DESCRIPTOR_CONTROL Control;
    DWORD Revision;
    BOOL Present, Defaulted;
    PACL Dacl = NULL, Sacl = NULL;
    int DaclId, SaclId;

    Status = NtQuerySecurityObject(Handle,
                                   OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                   DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION |
                                   LABEL_SECURITY_INFORMATION,
                                   Sd, sizeof(Buffer), &Length);
    ok(NT_SUCCESS(Status), "%s: NtQuerySecurityObject: 0x%lx\n", What, Status);
    if (!NT_SUCCESS(Status))
        return;

    GetSecurityDescriptorControl(Sd, &Control, &Revision);
    GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);
    GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted);
    DaclId = AceIdState(Dacl);
    SaclId = AceIdState(Sacl);

    todo_ros_if(s_TodoControl)
    ok(Control == WantControl, "%s: control 0x%04x, expected 0x%04x\n", What, Control, WantControl);
    if (WantDaclId >= 0)
    {
        todo_ros_if(s_TodoDaclId)
        ok(DaclId == WantDaclId, "%s: DACL INHERITED_ACE state %d, expected %d\n", What, DaclId, WantDaclId);
    }
    if (WantSaclId >= 0)
        ok(SaclId == WantSaclId, "%s: SACL INHERITED_ACE state %d, expected %d\n", What, SaclId, WantSaclId);
}

static VOID InitName(UNICODE_STRING *Name, PCWSTR Text)
{
    RtlInitUnicodeString(Name, Text);
}

static VOID TestRegistry(ULONG p, PSECURITY_DESCRIPTOR Sd, HKEY Base)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), Sd, FALSE };
    HKEY Parent, Child;
    DWORD Disposition;
    CHAR What[64];

    if (RegCreateKeyExW(Base, L"p", 0, NULL, 0, KEY_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Sa, &Parent, &Disposition) != ERROR_SUCCESS)
    {
        ok(0, "P%lu: RegCreateKeyEx parent\n", p);
        return;
    }
    StringCchPrintfA(What, sizeof(What), "P%lu key parent", p);
    Check(What, Parent, KeyParent[p], -1, -1);
    if (RegCreateKeyExW(Parent, L"c", 0, NULL, 0, KEY_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, NULL, &Child, &Disposition) == ERROR_SUCCESS)
    {
        StringCchPrintfA(What, sizeof(What), "P%lu key child", p);
        Check(What, Child, KeyChild[p], KeyDaclId[p], KeySaclId[p]);
        RegCloseKey(Child);
    }
    else
        ok(0, "P%lu: RegCreateKeyEx child\n", p);
    RegCloseKey(Parent);
    RegDeleteKeyW(Base, L"p\\c");
    RegDeleteKeyW(Base, L"p");
}

static VOID TestObjects(ULONG p, PSECURITY_DESCRIPTOR Sd, PCWSTR DirName)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING Name;
    HANDLE Parent = NULL, Child = NULL;
    NTSTATUS Status;
    LARGE_INTEGER Size;
    CHAR What[64];
    WCHAR Full[200];

    StringCchPrintfW(Full, RTL_NUMBER_OF(Full), L"%ls%lu", DirName, p);
    InitName(&Name, Full);
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, NULL, Sd);
    Status = NtCreateDirectoryObject(&Parent, DIRECTORY_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Oa);
    ok(NT_SUCCESS(Status), "P%lu: NtCreateDirectoryObject parent: 0x%lx\n", p, Status);
    if (!NT_SUCCESS(Status))
        return;
    StringCchPrintfA(What, sizeof(What), "P%lu object directory parent", p);
    Check(What, Parent, KeyParent[p], -1, -1);

    InitName(&Name, L"d");
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, Parent, NULL);
    Status = NtCreateDirectoryObject(&Child, DIRECTORY_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Oa);
    ok(NT_SUCCESS(Status), "P%lu: NtCreateDirectoryObject child: 0x%lx\n", p, Status);
    if (NT_SUCCESS(Status))
    {
        StringCchPrintfA(What, sizeof(What), "P%lu directory object child", p);
        Check(What, Child, KeyChild[p], KeyDaclId[p], KeySaclId[p]);
        NtClose(Child);
    }

    InitName(&Name, L"e");
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, Parent, NULL);
    Status = NtCreateEvent(&Child, EVENT_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Oa, NotificationEvent, FALSE);
    ok(NT_SUCCESS(Status), "P%lu: NtCreateEvent: 0x%lx\n", p, Status);
    if (NT_SUCCESS(Status))
    {
        StringCchPrintfA(What, sizeof(What), "P%lu event child", p);
        Check(What, Child, KeyChild[p], KeyDaclId[p], KeySaclId[p]);
        NtClose(Child);
    }

    InitName(&Name, L"m");
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, Parent, NULL);
    Status = NtCreateMutant(&Child, MUTANT_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Oa, FALSE);
    ok(NT_SUCCESS(Status), "P%lu: NtCreateMutant: 0x%lx\n", p, Status);
    if (NT_SUCCESS(Status))
    {
        StringCchPrintfA(What, sizeof(What), "P%lu mutant child", p);
        Check(What, Child, KeyChild[p], KeyDaclId[p], KeySaclId[p]);
        NtClose(Child);
    }

    InitName(&Name, L"s");
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, Parent, NULL);
    Size.QuadPart = 4096;
    Status = NtCreateSection(&Child, SECTION_ALL_ACCESS | RIGHTS_SYSTEM_SECURITY, &Oa, &Size, PAGE_READWRITE, SEC_COMMIT, NULL);
    ok(NT_SUCCESS(Status), "P%lu: NtCreateSection: 0x%lx\n", p, Status);
    if (NT_SUCCESS(Status))
    {
        StringCchPrintfA(What, sizeof(What), "P%lu section child", p);
        Check(What, Child, KeyChild[p], KeyDaclId[p], KeySaclId[p]);
        NtClose(Child);
    }
    NtClose(Parent);
}

static VOID TestFiles(ULONG p, PSECURITY_DESCRIPTOR Sd, PCWSTR Base)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), Sd, FALSE };
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    CHAR What[64];
    const ULONG Share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%ls\\p", Base);
    if (!CreateDirectoryW(Path, &Sa))
    {
        ok(0, "P%lu: CreateDirectory parent: %lu\n", p, GetLastError());
        return;
    }
    Handle = CreateFileW(Path, READ_CONTROL | RIGHTS_SYSTEM_SECURITY, Share, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfA(What, sizeof(What), "P%lu directory parent", p);
        s_TodoControl = (p == 0);
        Check(What, Handle, FileParent[p], -1, -1);
        s_TodoControl = FALSE;
        CloseHandle(Handle);
    }

    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%ls\\p\\d", Base);
    if (CreateDirectoryW(Path, NULL))
    {
        Handle = CreateFileW(Path, READ_CONTROL | RIGHTS_SYSTEM_SECURITY, Share, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            StringCchPrintfA(What, sizeof(What), "P%lu directory child", p);
            s_TodoDaclId = (p == 0);
            Check(What, Handle, FileChild[p], FileDaclId[p], FileSaclId[p]);
            s_TodoDaclId = FALSE;
            CloseHandle(Handle);
        }
        RemoveDirectoryW(Path);
    }
    else
        ok(0, "P%lu: CreateDirectory child: %lu\n", p, GetLastError());

    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%ls\\p\\f", Base);
    Handle = CreateFileW(Path, GENERIC_WRITE | READ_CONTROL | RIGHTS_SYSTEM_SECURITY, Share, NULL, CREATE_NEW, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "P%lu: CreateFile child: %lu\n", p, GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfA(What, sizeof(What), "P%lu file child", p);
        s_TodoDaclId = (p == 0);
        Check(What, Handle, FileChild[p], FileDaclId[p], FileSaclId[p]);
        s_TodoDaclId = FALSE;
        CloseHandle(Handle);
        DeleteFileW(Path);
    }
    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%ls\\p", Base);
    RemoveDirectoryW(Path);
}

START_TEST(InheritedAceFlags)
{
    WCHAR Windows[MAX_PATH], FilesBase[MAX_PATH], KeyBase[128], ObjDir[200];
    PSECURITY_DESCRIPTOR Sd;
    DWORD Session = 0, Disposition;
    HKEY Base = NULL;
    ULONG p;

    EnableSecurityPrivilege();
    if (!s_HavePrivilege)
    {
        skip("SeSecurityPrivilege is not available\n");
        return;
    }

    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    GetWindowsDirectoryW(Windows, RTL_NUMBER_OF(Windows));
    StringCchPrintfW(FilesBase, RTL_NUMBER_OF(FilesBase), L"%.2s\\iaf%lu", Windows, GetCurrentProcessId());
    StringCchPrintfW(KeyBase, RTL_NUMBER_OF(KeyBase), L"Software\\IafTest%lu", GetCurrentProcessId());
    if (Session == 0)
        StringCchPrintfW(ObjDir, RTL_NUMBER_OF(ObjDir), L"\\BaseNamedObjects\\iaf%lu_", GetCurrentProcessId());
    else
        StringCchPrintfW(ObjDir, RTL_NUMBER_OF(ObjDir), L"\\Sessions\\%lu\\BaseNamedObjects\\iaf%lu_", Session, GetCurrentProcessId());

    ok(RegCreateKeyExW(HKEY_CURRENT_USER, KeyBase, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Base, &Disposition) == ERROR_SUCCESS,
       "RegCreateKeyEx %ls\n", KeyBase);
    ok(CreateDirectoryW(FilesBase, NULL), "CreateDirectory %ls: %lu\n", FilesBase, GetLastError());

    for (p = 0; p < 3; p++)
    {
        Sd = NULL;
        ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(Parents[p], SDDL_REVISION_1, &Sd, NULL),
           "SDDL %ls: %lu\n", Parents[p], GetLastError());
        if (!Sd)
            continue;
        if (Base)
            TestRegistry(p, Sd, Base);
        TestObjects(p, Sd, ObjDir);
        TestFiles(p, Sd, FilesBase);
        LocalFree(Sd);
    }

    if (Base)
    {
        RegCloseKey(Base);
        RegDeleteKeyW(HKEY_CURRENT_USER, KeyBase);
    }
    RemoveDirectoryW(FilesBase);
}

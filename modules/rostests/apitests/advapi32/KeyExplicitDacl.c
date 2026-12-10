/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A registry key created with a DACL of the creator's own is protected and keeps that DACL as given
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows are those of Windows Server 2022, under HKCU and HKLM alike: a key created by RegCreateKeyEx with the
 * explicit DACL D:(A;;KA;;;BA) reports control 0x9004 (SE_DACL_PROTECTED) and that DACL alone, below a parent
 * created without a descriptor (P1), a parent created with an explicit inheritable DACL (P2) and a parent whose
 * DACL was set with SetSecurityInfo (auto-inherited, P3). A key created without a descriptor (N) is not protected.
 * Creates volatile keys under HKCU\Software and HKLM\SOFTWARE and deletes them again.
 */

#include "precomp.h"
#include <sddl.h>
#include <aclapi.h>

/* the declaration needs a newer header version than these tests are compiled with */
LONG WINAPI RegDeleteTreeW(HKEY, LPCWSTR);

#define EXPLICIT_DACL L"D:(A;;KA;;;BA)"
#define PARENT_DACL L"D:(A;CI;KA;;;WD)(A;CI;KA;;;SY)(A;CI;KA;;;BA)"
#define PROTECTED_CONTROL (SE_SELF_RELATIVE | SE_DACL_PROTECTED | SE_DACL_PRESENT)

static LONG CreateKey(HKEY Parent, PCWSTR Name, PCWSTR Sddl, HKEY *Key)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    LONG Error;

    *Key = NULL;
    if (Sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1,
                                                                      &Sa.lpSecurityDescriptor, NULL))
        return GetLastError();
    Error = RegCreateKeyExW(Parent, Name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, Sddl ? &Sa : NULL, Key,
                            NULL);
    LocalFree(Sa.lpSecurityDescriptor);
    return Error;
}

/* The control word and the DACL as SDDL of a key, through the handle */
static BOOL QueryDacl(HKEY Key, SECURITY_DESCRIPTOR_CONTROL *Control, PWSTR Sddl, DWORD Count)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD Revision;
    PWSTR String = NULL;
    BOOL Ok;

    *Control = 0;
    Sddl[0] = 0;
    if (GetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &Sd) != ERROR_SUCCESS)
        return FALSE;
    Ok = GetSecurityDescriptorControl(Sd, Control, &Revision) &&
         ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &String,
                                                              NULL);
    if (Ok)
        StringCchCopyW(Sddl, Count, String);
    LocalFree(String);
    LocalFree(Sd);
    return Ok;
}

/* A child with the explicit DACL: protected, the DACL as given, through its handle and opened again by name */
static void CheckExplicitChild(PCSTR Row, HKEY Parent)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    WCHAR Sddl[1024];
    HKEY Key, Again;
    LONG Error;

    Error = CreateKey(Parent, L"E", EXPLICIT_DACL, &Key);
    ok(Error == ERROR_SUCCESS, "%s-E: RegCreateKeyExW returned %ld\n", Row, Error);
    if (Error)
        return;
    ok(QueryDacl(Key, &Control, Sddl, ARRAYSIZE(Sddl)), "%s-E: GetSecurityInfo failed\n", Row);
    ok(Control == PROTECTED_CONTROL, "%s-E: control 0x%04x, expected 0x%04x\n", Row, Control, PROTECTED_CONTROL);
    ok(!wcscmp(Sddl, L"D:P(A;;KA;;;BA)"), "%s-E: DACL %S, expected D:P(A;;KA;;;BA)\n", Row, Sddl);
    RegCloseKey(Key);

    Error = RegOpenKeyExW(Parent, L"E", 0, READ_CONTROL, &Again);
    ok(Error == ERROR_SUCCESS, "%s-E: RegOpenKeyExW returned %ld\n", Row, Error);
    if (!Error)
    {
        ok(QueryDacl(Again, &Control, Sddl, ARRAYSIZE(Sddl)), "%s-E: GetSecurityInfo (opened again) failed\n", Row);
        ok(Control == PROTECTED_CONTROL, "%s-E: control 0x%04x when opened again\n", Row, Control);
        ok(!wcscmp(Sddl, L"D:P(A;;KA;;;BA)"), "%s-E: DACL %S when opened again\n", Row, Sddl);
        RegCloseKey(Again);
    }
    Error = RegDeleteKeyW(Parent, L"E");
    ok(Error == ERROR_SUCCESS, "%s-E: RegDeleteKeyW returned %ld\n", Row, Error);
}

/* A child without a descriptor: inherits, not protected; Expected: the measured control, ExpectedDacl if known */
static void CheckPlainChild(PCSTR Row, HKEY Parent, SECURITY_DESCRIPTOR_CONTROL Expected, PCWSTR ExpectedDacl)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    WCHAR Sddl[1024];
    HKEY Key;
    LONG Error;

    Error = CreateKey(Parent, L"N", NULL, &Key);
    ok(Error == ERROR_SUCCESS, "%s-N: RegCreateKeyExW returned %ld\n", Row, Error);
    if (Error)
        return;
    ok(QueryDacl(Key, &Control, Sddl, ARRAYSIZE(Sddl)), "%s-N: GetSecurityInfo failed\n", Row);
    ok(Control == Expected, "%s-N: control 0x%04x, expected 0x%04x\n", Row, Control, Expected);
    if (ExpectedDacl)
        ok(!wcscmp(Sddl, ExpectedDacl), "%s-N: DACL %S, expected %S\n", Row, Sddl, ExpectedDacl);
    RegCloseKey(Key);
    Error = RegDeleteKeyW(Parent, L"N");
    ok(Error == ERROR_SUCCESS, "%s-N: RegDeleteKeyW returned %ld\n", Row, Error);
}

static void TestRoot(HKEY RootKey, PCWSTR Path, PCSTR Root, SECURITY_DESCRIPTOR_CONTROL P1Plain)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    WCHAR Sddl[1024];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    HKEY Base, Parent;
    LONG Error;
    char Row[32];

    RegDeleteTreeW(RootKey, Path);
    Error = CreateKey(RootKey, Path, NULL, &Base);
    if (Error == ERROR_ACCESS_DENIED)
    {
        skip("%s: cannot create the scratch key (not an administrator?)\n", Root);
        return;
    }
    ok(Error == ERROR_SUCCESS, "%s: RegCreateKeyExW returned %ld\n", Root, Error);
    if (Error)
        return;

    /* P1: the parent was created without a descriptor */
    StringCchPrintfA(Row, ARRAYSIZE(Row), "%s P1", Root);
    CheckExplicitChild(Row, Base);
    CheckPlainChild(Row, Base, P1Plain, NULL);

    /* P2: the parent was created with an explicit inheritable DACL, so it is protected itself */
    StringCchPrintfA(Row, ARRAYSIZE(Row), "%s P2", Root);
    Error = CreateKey(Base, L"PlainParent", PARENT_DACL, &Parent);
    ok(Error == ERROR_SUCCESS, "%s: RegCreateKeyExW returned %ld\n", Row, Error);
    if (!Error)
    {
        ok(QueryDacl(Parent, &Control, Sddl, ARRAYSIZE(Sddl)), "%s-parent: GetSecurityInfo failed\n", Row);
        ok(Control == PROTECTED_CONTROL, "%s-parent: control 0x%04x, expected 0x%04x\n", Row, Control,
           PROTECTED_CONTROL);
        ok(!wcscmp(Sddl, L"D:P(A;CI;KA;;;WD)(A;CI;KA;;;SY)(A;CI;KA;;;BA)"), "%s-parent: DACL %S\n", Row, Sddl);
        CheckExplicitChild(Row, Parent);
        CheckPlainChild(Row, Parent, SE_SELF_RELATIVE | SE_DACL_PRESENT,
                        L"D:(A;CIID;KA;;;WD)(A;CIID;KA;;;SY)(A;CIID;KA;;;BA)");
        RegCloseKey(Parent);
        RegDeleteKeyW(Base, L"PlainParent");
    }

    /* P3: the parent's DACL was set with SetSecurityInfo (auto-inherited) */
    StringCchPrintfA(Row, ARRAYSIZE(Row), "%s P3", Root);
    Error = CreateKey(Base, L"AiParent", NULL, &Parent);
    ok(Error == ERROR_SUCCESS, "%s: RegCreateKeyExW returned %ld\n", Row, Error);
    if (!Error)
    {
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(PARENT_DACL, SDDL_REVISION_1, &Sd, NULL) &&
            GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted))
        {
            Error = SetSecurityInfo(Parent, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, Dacl, NULL);
            ok(Error == ERROR_SUCCESS, "%s: SetSecurityInfo returned %ld\n", Row, Error);
        }
        LocalFree(Sd);
        ok(QueryDacl(Parent, &Control, Sddl, ARRAYSIZE(Sddl)), "%s-parent: GetSecurityInfo failed\n", Row);
        ok(Control == (SE_SELF_RELATIVE | SE_DACL_AUTO_INHERITED | SE_DACL_PRESENT),
           "%s-parent: control 0x%04x, expected 0x8404\n", Row, Control);
        CheckExplicitChild(Row, Parent);
        CheckPlainChild(Row, Parent, SE_SELF_RELATIVE | SE_DACL_AUTO_INHERITED | SE_DACL_PRESENT, NULL);
        RegCloseKey(Parent);
        RegDeleteKeyW(Base, L"AiParent");
    }

    RegCloseKey(Base);
    RegDeleteTreeW(RootKey, Path);
}

START_TEST(KeyExplicitDacl)
{
    TestRoot(HKEY_CURRENT_USER, L"Software\\ReactOS-apitest-KeyExplicitDacl", "HKCU",
             SE_SELF_RELATIVE | SE_DACL_PRESENT);
    TestRoot(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS-apitest-KeyExplicitDacl", "HKLM",
             SE_SELF_RELATIVE | SE_DACL_AUTO_INHERITED | SE_DACL_PRESENT);
}

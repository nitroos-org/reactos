/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SE_DACL_PROTECTED in the descriptor of a new registry key: stored word versus GetSecurityInfo
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <sddl.h>
#include <aclapi.h>

/*
 * Measured on Windows 10 build 19045 (elevated administrator, keys made with RegCreateKeyExW and with NtCreateKey, HKCU and
 * HKLM, three repeats): the control word that is STORED for a new key (RegGetKeySecurity, NtQuerySecurityObject) carries
 * SE_DACL_PROTECTED (0x1000) only when the creating descriptor does (D:P...); a key made from a DACL without it reads 0x8004
 * there, whatever the parent passes on. GetSecurityInfo and GetNamedSecurityInfo (DACL only) add SE_DACL_PROTECTED (0x9004)
 * when the parent has entries to pass on and the DACL of the key holds none of them as inherited ACEs; a parent that passes
 * nothing on gives 0x8004.
 */

/* the words below are without SE_SELF_RELATIVE (0x8000): 0x8004 and 0x9004 as measured, 0x0004 and 0x1004 here */
#define CTL_STORED_PLAIN 0x0004
#define CTL_PROTECTED    0x1004

static WORD ControlOf(PSECURITY_DESCRIPTOR Sd)
{
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;

    if (!GetSecurityDescriptorControl(Sd, &Control, &Revision))
        return 0xffff;
    return Control & ~SE_SELF_RELATIVE;
}

static WORD StoredControl(HKEY Key)
{
    UCHAR Buffer[1024];
    DWORD Size = sizeof(Buffer);

    if (RegGetKeySecurity(Key, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)Buffer, &Size) != ERROR_SUCCESS)
        return 0xffff;
    return ControlOf((PSECURITY_DESCRIPTOR)Buffer);
}

static WORD HandleControl(HKEY Key)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    WORD Control;

    if (GetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &Sd) != ERROR_SUCCESS)
        return 0xffff;
    Control = ControlOf(Sd);
    LocalFree(Sd);
    return Control;
}

static WORD NamedControl(PCWSTR Name)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    WCHAR Copy[300];
    WORD Control;

    wcscpy(Copy, Name);
    if (GetNamedSecurityInfoW(Copy, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &Sd) != ERROR_SUCCESS)
        return 0xffff;
    Control = ControlOf(Sd);
    LocalFree(Sd);
    return Control;
}

static HKEY MakeKey(HKEY Parent, PCWSTR Name, PCSTR Sddl)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    PSECURITY_DESCRIPTOR Sd = NULL;
    HKEY Key = NULL;
    DWORD Disposition;
    LONG Ret;

    if (Sddl != NULL)
    {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Sd, NULL))
        {
            ok(0, "descriptor %s\n", Sddl);
            return NULL;
        }
        Sa.lpSecurityDescriptor = Sd;
    }
    Ret = RegCreateKeyExW(Parent, Name, 0, NULL, 0, KEY_ALL_ACCESS, Sddl ? &Sa : NULL, &Key, &Disposition);
    if (Sd)
        LocalFree(Sd);
    ok(Ret == ERROR_SUCCESS, "RegCreateKeyEx %ls: %ld\n", Name, Ret);
    return Ret == ERROR_SUCCESS ? Key : NULL;
}

static const struct
{
    PCSTR Name;
    PCSTR Sddl;
    WORD StoredAnyParent;          /* RegGetKeySecurity */
    WORD UnderPassingParent;       /* GetSecurityInfo and GetNamedSecurityInfo, parent passes entries on */
    WORD UnderPlainParent;         /* the same, parent passes nothing on */
} Rows[] =
{
    { "a: D:(A;;KA;;;BA)",                   "D:(A;;KA;;;BA)",                    CTL_STORED_PLAIN, CTL_PROTECTED,    CTL_STORED_PLAIN },
    { "b: D:(A;OICI;GA;;;BA)",               "D:(A;OICI;GA;;;BA)",                CTL_STORED_PLAIN, CTL_PROTECTED,    CTL_STORED_PLAIN },
    { "c: D:(A;CI;KA;;;BA)(A;;KR;;;WD)",     "D:(A;CI;KA;;;BA)(A;;KR;;;WD)",      CTL_STORED_PLAIN, CTL_PROTECTED,    CTL_STORED_PLAIN },
    { "g: D:P(A;OICI;GA;;;BA)",              "D:P(A;OICI;GA;;;BA)",               CTL_PROTECTED,    CTL_PROTECTED,    CTL_PROTECTED },
};

START_TEST(RegKeyProtectedReport)
{
    WCHAR Base[100], Path[300];
    HKEY Root, Passing, Plain, Key;
    ULONG i, Repeat;
    DWORD Disposition;

    StringCchPrintfW(Base, RTL_NUMBER_OF(Base), L"Software\\RkpTest%lu", GetCurrentProcessId());
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Base, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Root, &Disposition) != ERROR_SUCCESS)
    {
        skip("cannot create the test key\n");
        return;
    }
    Passing = MakeKey(Root, L"Passing", "D:P(A;CI;KA;;;BA)(A;CI;KA;;;SY)");
    Plain = MakeKey(Root, L"Plain", "D:P(A;;KA;;;BA)(A;;KA;;;SY)");
    if (Passing && Plain)
    {
        for (Repeat = 0; Repeat < 3; Repeat++)
        {
            for (i = 0; i < RTL_NUMBER_OF(Rows); i++)
            {
                WORD Control;

                Key = MakeKey(Passing, L"k", Rows[i].Sddl);
                if (Key)
                {
                    Control = StoredControl(Key);
                    ok(Control == Rows[i].StoredAnyParent, "%s, passing parent, stored: 0x%04x, expected 0x%04x\n",
                       Rows[i].Name, Control, Rows[i].StoredAnyParent);
                    Control = HandleControl(Key);
                    ok(Control == Rows[i].UnderPassingParent, "%s, passing parent, GetSecurityInfo: 0x%04x, expected 0x%04x\n",
                       Rows[i].Name, Control, Rows[i].UnderPassingParent);
                    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"CURRENT_USER\\%ls\\Passing\\k", Base);
                    Control = NamedControl(Path);
                    ok(Control == Rows[i].UnderPassingParent, "%s, passing parent, GetNamedSecurityInfo: 0x%04x, expected 0x%04x\n",
                       Rows[i].Name, Control, Rows[i].UnderPassingParent);
                    RegCloseKey(Key);
                    RegDeleteKeyW(Passing, L"k");
                }

                Key = MakeKey(Plain, L"k", Rows[i].Sddl);
                if (Key)
                {
                    Control = StoredControl(Key);
                    ok(Control == Rows[i].StoredAnyParent, "%s, plain parent, stored: 0x%04x, expected 0x%04x\n",
                       Rows[i].Name, Control, Rows[i].StoredAnyParent);
                    Control = HandleControl(Key);
                    ok(Control == Rows[i].UnderPlainParent, "%s, plain parent, GetSecurityInfo: 0x%04x, expected 0x%04x\n",
                       Rows[i].Name, Control, Rows[i].UnderPlainParent);
                    RegCloseKey(Key);
                    RegDeleteKeyW(Plain, L"k");
                }
            }
        }

        /* a child made with no descriptor reads 0x8004 stored (measured); its GetSecurityInfo word was not measured */
        Key = MakeKey(Passing, L"inherits", NULL);
        if (Key)
        {
            WORD Control = StoredControl(Key);


            ok(Control == CTL_STORED_PLAIN, "inheriting child, stored: 0x%04x\n", Control);
            RegCloseKey(Key);
            RegDeleteKeyW(Passing, L"inherits");
        }
    }

    if (Passing)
        RegCloseKey(Passing);
    if (Plain)
        RegCloseKey(Plain);
    RegDeleteKeyW(Root, L"Passing");
    RegDeleteKeyW(Root, L"Plain");
    RegCloseKey(Root);
    RegDeleteKeyW(HKEY_CURRENT_USER, Base);
}

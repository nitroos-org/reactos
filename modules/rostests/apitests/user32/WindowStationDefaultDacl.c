/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DACLs of window stations and desktops created without a security descriptor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 with a window station and a desktop on it, both created without a descriptor:
 *   station D:(A;;0xf037f;;;WD)(A;;0xf037f;;;RC)(A;OIIO;GA;;;WD)(A;OIIO;GA;;;RC)
 *   desktop D:(A;;0xf01ff;;;WD)(A;;0xf01ff;;;RC)
 */

#include "precomp.h"
#include <sddl.h>
#include <aclapi.h>

typedef struct { BYTE Flags; ACCESS_MASK Mask; PCWSTR Sid; } ENTRY;

static const ENTRY StationEntries[] =
{
    { 0, 0xf037f, L"S-1-1-0" },
    { 0, 0xf037f, L"S-1-5-12" },
    { OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, L"S-1-1-0" },
    { OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, L"S-1-5-12" },
};
static const ENTRY DesktopEntries[] =
{
    { 0, 0xf01ff, L"S-1-1-0" },
    { 0, 0xf01ff, L"S-1-5-12" },
};
static const ENTRY OwnEntries[] =
{
    { 0, 0xf037f, L"S-1-5-32-544" },
};
static const ENTRY OwnDesktopEntries[] =
{
    { 0, 0xf01ff, L"S-1-5-32-544" },
};

static void Check(PCSTR What, HANDLE Object, const ENTRY *Entries, ULONG Count)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACCESS_ALLOWED_ACE Ace;
    PACL Dacl = NULL;
    PWSTR Sid;
    DWORD Error;
    ULONG i;

    Error = GetSecurityInfo(Object, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &Dacl, NULL, &Sd);
    ok(Error == ERROR_SUCCESS && Dacl != NULL, "%s: GetSecurityInfo returned %lu, DACL %p\n", What, Error, Dacl);
    if (Error != ERROR_SUCCESS || !Dacl)
        return;
    ok(Dacl->AceCount == Count, "%s: %u entries, expected %lu\n", What, Dacl->AceCount, Count);
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID*)&Ace) || !ConvertSidToStringSidW(&Ace->SidStart, &Sid))
        {
            ok(FALSE, "%s: entry %lu cannot be read, error %lu\n", What, i, GetLastError());
            continue;
        }
        if (i < Count)
        {
            ok(Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && Ace->Header.AceFlags == Entries[i].Flags &&
               Ace->Mask == Entries[i].Mask && !lstrcmpW(Sid, Entries[i].Sid),
               "%s: entry %lu is type %u, flags 0x%x, mask 0x%lx, %s\n", What, i, Ace->Header.AceType,
               Ace->Header.AceFlags, Ace->Mask, wine_dbgstr_w(Sid));
        }
        LocalFree(Sid);
    }
    LocalFree(Sd);
}

static void Create(PCWSTR Sddl, const ENTRY *Station, ULONG StationCount, const ENTRY *Desktop, ULONG DesktopCount)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    HWINSTA OldStation = GetProcessWindowStation(), NewStation;
    HDESK NewDesktop = NULL;
    WCHAR Name[64];

    if (Sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1,
                                                                      &Attributes.lpSecurityDescriptor, NULL))
    {
        skip("No security descriptor, error %lu\n", GetLastError());
        return;
    }
    wsprintfW(Name, L"defdacl%lx", GetCurrentProcessId());
    NewStation = CreateWindowStationW(Name, 0, WINSTA_ALL_ACCESS | READ_CONTROL, Sddl ? &Attributes : NULL);
    ok(NewStation != NULL, "CreateWindowStationW failed with %lu\n", GetLastError());
    if (NewStation)
    {
        Check(Sddl ? "own station" : "station", NewStation, Station, StationCount);
        if (SetProcessWindowStation(NewStation))
        {
            NewDesktop = CreateDesktopW(L"Default", NULL, NULL, 0, DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW |
                                        READ_CONTROL, Sddl ? &Attributes : NULL);
            ok(NewDesktop != NULL, "CreateDesktopW failed with %lu\n", GetLastError());
            SetProcessWindowStation(OldStation);
        }
        else
        {
            ok(FALSE, "SetProcessWindowStation failed with %lu\n", GetLastError());
        }
        if (NewDesktop)
        {
            Check(Sddl ? "own desktop" : "desktop", NewDesktop, Desktop, DesktopCount);
            CloseDesktop(NewDesktop);
        }
        CloseWindowStation(NewStation);
    }
    if (Attributes.lpSecurityDescriptor)
        LocalFree(Attributes.lpSecurityDescriptor);
}

START_TEST(WindowStationDefaultDacl)
{
    /* neither has a descriptor */
    Create(NULL, StationEntries, ARRAYSIZE(StationEntries), DesktopEntries, ARRAYSIZE(DesktopEntries));

    /* the DACL of the creator is the whole DACL */
    Create(L"D:(A;;GA;;;BA)", OwnEntries, ARRAYSIZE(OwnEntries), OwnDesktopEntries, ARRAYSIZE(OwnDesktopEntries));
}

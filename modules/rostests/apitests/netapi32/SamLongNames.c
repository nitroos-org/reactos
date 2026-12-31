/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Groups and local groups with names of up to 256 characters are listed like any other
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an administrator. The scratch groups are created and removed by the test.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#define WIN32_NO_STATUS
#include <ndk/rtlfuncs.h>
#include <ntsam.h>

#define LONGEST 256

typedef NTSTATUS (NTAPI *PFN_SAMCONNECT)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PFN_SAMOPENDOMAIN)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMENUMERATE)(HANDLE, PULONG, PVOID *, ULONG, PULONG);
typedef NTSTATUS (NTAPI *PFN_SAMFREE)(PVOID);
typedef NTSTATUS (NTAPI *PFN_SAMCLOSE)(HANDLE);

static const ULONG Lengths[] = { 20, 63, 64, 65, 127, 128, 200, LONGEST };

#define LENGTHS (sizeof(Lengths) / sizeof(Lengths[0]))

static WCHAR Names[LENGTHS][LONGEST + 2];

/* A name of Length characters that differs from the others from its start */
static void MakeName(PWSTR Name, WCHAR Kind, ULONG Length)
{
    ULONG i;

    _snwprintf(Name, 20, L"Ln%c%lu_%05lu_", Kind, Length, GetCurrentProcessId() % 100000);
    for (i = wcslen(Name); i < Length; i++)
        Name[i] = L'a' + i % 26;
    Name[Length] = 0;
}

static NET_API_STATUS Add(BOOL Local, PWSTR Name)
{
    LOCALGROUP_INFO_0 Alias = { Name };
    GROUP_INFO_0 Group = { Name };

    return Local ? NetLocalGroupAdd(NULL, 0, (LPBYTE)&Alias, NULL) : NetGroupAdd(NULL, 0, (LPBYTE)&Group, NULL);
}

static NET_API_STATUS Delete(BOOL Local, PCWSTR Name)
{
    return Local ? NetLocalGroupDel(NULL, Name) : NetGroupDel(NULL, Name);
}

/* How often each name is in the list that the network API returns */
static void CheckNetList(BOOL Local)
{
    LPBYTE Buffer = NULL;
    DWORD Read = 0, Total = 0, i, j, Found;
    NET_API_STATUS Net;

    if (Local)
        Net = NetLocalGroupEnum(NULL, 0, &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    else
        Net = NetGroupEnum(NULL, 0, &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    ok(Net == NERR_Success, "local %d: listing the groups gave %lu\n", Local, Net);
    if (Net != NERR_Success)
        return;
    ok(Read == Total, "local %d: %lu of %lu groups\n", Local, Read, Total);
    for (i = 0; i < LENGTHS; i++)
    {
        for (j = 0, Found = 0; j < Read; j++)
        {
            PCWSTR Name = Local ? ((LOCALGROUP_INFO_0 *)Buffer)[j].lgrpi0_name : ((GROUP_INFO_0 *)Buffer)[j].grpi0_name;

            if (!wcscmp(Name, Names[i]))
                Found++;
        }
        ok(Found == 1, "local %d: the name of %lu characters is there %lu times\n", Local, Lengths[i], Found);
    }
    NetApiBufferFree(Buffer);
}

/* The enumeration of the account database: the entry of each group has the length of its whole name. With a small
 * preferred size the list comes in several parts, which together have every entry once. */
static void CheckSamList(BOOL Local, HANDLE Domain, PFN_SAMENUMERATE Enumerate, PFN_SAMFREE Free, ULONG Preferred)
{
    ULONG Context = 0, Count, i, j, Calls = 0, Found[LENGTHS] = { 0 };
    PSAM_RID_ENUMERATION Entries;
    ULONG Rids[LENGTHS];
    NTSTATUS Status;

    for (i = 0; i < LENGTHS; i++)
    {
        BYTE Sid[SECURITY_MAX_SID_SIZE];
        WCHAR DomainName[256];
        DWORD SidSize = sizeof(Sid), DomainSize = ARRAYSIZE(DomainName);
        SID_NAME_USE Use;

        Rids[i] = 0;
        if (LookupAccountNameW(NULL, Names[i], Sid, &SidSize, DomainName, &DomainSize, &Use))
            Rids[i] = *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1);
        ok(Rids[i] != 0, "local %d: the name of %lu characters has no SID: %lu\n", Local, Lengths[i], GetLastError());
    }

    do
    {
        Entries = NULL;
        Count = 0;
        Status = Enumerate(Domain, &Context, (PVOID *)&Entries, Preferred, &Count);
        ok(Status == STATUS_SUCCESS || Status == STATUS_MORE_ENTRIES, "local %d, size %lu: status 0x%lx\n",
           Local, Preferred, Status);
        if (Status != STATUS_SUCCESS && Status != STATUS_MORE_ENTRIES)
            break;
        for (i = 0; i < Count; i++)
        {
            for (j = 0; j < LENGTHS; j++)
            {
                if (Entries[i].RelativeId != Rids[j])
                    continue;
                Found[j]++;
                ok(Entries[i].Name.Length == Lengths[j] * sizeof(WCHAR), "local %d: %u bytes for the name of %lu characters\n",
                   Local, Entries[i].Name.Length, Lengths[j]);
            }
        }
        if (Entries)
            Free(Entries);
    } while (Status == STATUS_MORE_ENTRIES && Count != 0 && ++Calls < 1000);

    for (j = 0; j < LENGTHS; j++)
        ok(Found[j] == 1, "local %d, size %lu: the group of %lu characters is there %lu times\n",
           Local, Preferred, Lengths[j], Found[j]);
}

static void TestKind(BOOL Local, HANDLE Domain, PFN_SAMENUMERATE Enumerate, PFN_SAMFREE Free)
{
    WCHAR TooLong[LONGEST + 2];
    NET_API_STATUS Net;
    ULONG i;

    for (i = 0; i < LENGTHS; i++)
    {
        MakeName(Names[i], Local ? L'L' : L'G', Lengths[i]);
        Net = Add(Local, Names[i]);
        if (!Local && i == 0 && Net == ERROR_ACCESS_DENIED)
        {
            /* The account database of a computer that is no domain controller gives nobody this right */
            skip("No right to add global groups\n");
            return;
        }
        ok(Net == NERR_Success, "local %d: adding a name of %lu characters gave %lu\n", Local, Lengths[i], Net);
    }
    MakeName(TooLong, Local ? L'L' : L'G', LONGEST + 1);
    Net = Add(Local, TooLong);
    ok(Net != NERR_Success, "local %d: a name of %u characters was accepted\n", Local, LONGEST + 1);
    if (Net == NERR_Success)
        Delete(Local, TooLong);

    CheckNetList(Local);
    CheckSamList(Local, Domain, Enumerate, Free, 0x10000);
    CheckSamList(Local, Domain, Enumerate, Free, 700);

    for (i = 0; i < LENGTHS; i++)
    {
        Net = Delete(Local, Names[i]);
        ok(Net == NERR_Success, "local %d: removing the name of %lu characters gave %lu\n", Local, Lengths[i], Net);
    }
}

START_TEST(SamLongNames)
{
    HMODULE Samlib = LoadLibraryW(L"samlib.dll");
    PFN_SAMCONNECT pSamConnect;
    PFN_SAMOPENDOMAIN pSamOpenDomain;
    PFN_SAMENUMERATE pSamEnumerateAliasesInDomain, pSamEnumerateGroupsInDomain;
    PFN_SAMFREE pSamFreeMemory;
    PFN_SAMCLOSE pSamCloseHandle;
    USER_MODALS_INFO_2 *Modals = NULL;
    OBJECT_ATTRIBUTES Oa;
    HANDLE Server = NULL, Domain = NULL;
    LOCALGROUP_INFO_0 Probe;
    WCHAR ProbeName[LONGEST + 2];
    NET_API_STATUS Net;
    NTSTATUS Status;

    if (!Samlib)
    {
        skip("samlib.dll is not there\n");
        return;
    }
    pSamConnect = (PVOID)GetProcAddress(Samlib, "SamConnect");
    pSamOpenDomain = (PVOID)GetProcAddress(Samlib, "SamOpenDomain");
    pSamEnumerateAliasesInDomain = (PVOID)GetProcAddress(Samlib, "SamEnumerateAliasesInDomain");
    pSamEnumerateGroupsInDomain = (PVOID)GetProcAddress(Samlib, "SamEnumerateGroupsInDomain");
    pSamFreeMemory = (PVOID)GetProcAddress(Samlib, "SamFreeMemory");
    pSamCloseHandle = (PVOID)GetProcAddress(Samlib, "SamCloseHandle");
    if (!pSamConnect || !pSamOpenDomain || !pSamEnumerateAliasesInDomain || !pSamEnumerateGroupsInDomain ||
        !pSamFreeMemory || !pSamCloseHandle)
    {
        skip("samlib does not export the calls\n");
        FreeLibrary(Samlib);
        return;
    }

    /* Only an administrator can add groups */
    MakeName(ProbeName, L'P', 20);
    Probe.lgrpi0_name = ProbeName;
    Net = NetLocalGroupAdd(NULL, 0, (LPBYTE)&Probe, NULL);
    if (Net != NERR_Success)
    {
        skip("NetLocalGroupAdd failed with %lu (run as an administrator)\n", Net);
        FreeLibrary(Samlib);
        return;
    }
    NetLocalGroupDel(NULL, ProbeName);

    Net = NetUserModalsGet(NULL, 2, (LPBYTE *)&Modals);
    ok(Net == NERR_Success, "NetUserModalsGet gave %lu\n", Net);
    InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
    Status = pSamConnect(NULL, &Server, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, &Oa);
    ok(Status == STATUS_SUCCESS, "SamConnect gave 0x%lx\n", Status);
    if (Net == NERR_Success && Status == STATUS_SUCCESS)
    {
        Status = pSamOpenDomain(Server, DOMAIN_LIST_ACCOUNTS | DOMAIN_LOOKUP, Modals->usrmod2_domain_id, &Domain);
        ok(Status == STATUS_SUCCESS, "SamOpenDomain gave 0x%lx\n", Status);
        if (Status == STATUS_SUCCESS)
        {
            TestKind(TRUE, Domain, pSamEnumerateAliasesInDomain, pSamFreeMemory);
            TestKind(FALSE, Domain, pSamEnumerateGroupsInDomain, pSamFreeMemory);
            pSamCloseHandle(Domain);
        }
    }
    if (Server)
        pSamCloseHandle(Server);
    if (Modals)
        NetApiBufferFree(Modals);
    FreeLibrary(Samlib);
}

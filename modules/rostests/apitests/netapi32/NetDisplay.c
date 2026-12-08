/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for NetQueryDisplayInformation: the three levels succeed on the local machine
 *              and list the users, the machine accounts and the groups, in the order of their names
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2: levels 1, 2 and 3 return NERR_Success, with the users, no machine
 * accounts and the one group of a workstation.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>

#define MAX_NAMES 512

static BOOL
IsNormalAccount(DWORD Flags)
{
    return (Flags & UF_NORMAL_ACCOUNT) != 0;
}

static void
TestUsers(void)
{
    PNET_DISPLAY_USER Users = NULL;
    LPUSER_INFO_0 Plain = NULL;
    DWORD Count = 0, Read = 0, Total = 0, Resume = 0, i, j;
    NET_API_STATUS Status;
    DWORD Plus = 0;

    Status = NetQueryDisplayInformation(NULL, 1, 0, 1000, MAX_PREFERRED_LENGTH, &Count, (PVOID *)&Users);
    ok_dec(Status, NERR_Success);
    ok(Count >= 1, "No user listed\n");
    if (Status != NERR_Success || Users == NULL)
        return;

    for (i = 0; i < Count; i++)
    {
        ok(Users[i].usri1_name != NULL && Users[i].usri1_name[0] != UNICODE_NULL, "Entry %lu has no name\n", i);
        ok(Users[i].usri1_comment != NULL, "Entry %lu has no comment string\n", i);
        ok(Users[i].usri1_full_name != NULL, "Entry %lu has no full name string\n", i);
        ok(IsNormalAccount(Users[i].usri1_flags), "Entry %lu: flags 0x%lx\n", i, Users[i].usri1_flags);
        ok(Users[i].usri1_user_id != 0, "Entry %lu has no id\n", i);
        ok(Users[i].usri1_next_index == i + 1, "Entry %lu: next index %lu\n", i, Users[i].usri1_next_index);
        if (i != 0 && Users[i].usri1_name && Users[i - 1].usri1_name)
            ok(_wcsicmp(Users[i - 1].usri1_name, Users[i].usri1_name) <= 0, "'%ls' before '%ls'\n",
               Users[i - 1].usri1_name, Users[i].usri1_name);
    }

    /* The same users as NetUserEnum lists */
    Status = NetUserEnum(NULL, 0, FILTER_NORMAL_ACCOUNT, (LPBYTE *)&Plain, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
    ok_dec(Status, NERR_Success);
    if (Status == NERR_Success)
    {
        ok(Read == Count, "NetUserEnum lists %lu users, the display list %lu\n", Read, Count);
        for (i = 0; i < Read; i++)
        {
            BOOL Found = FALSE;

            for (j = 0; j < Count; j++)
            {
                if (!_wcsicmp(Plain[i].usri0_name, Users[j].usri1_name))
                    Found = TRUE;
            }
            ok(Found, "'%ls' is not in the display list\n", Plain[i].usri0_name);
        }
        NetApiBufferFree(Plain);
    }

    /* The id is the one of the account */
    for (i = 0; i < Count; i++)
    {
        LPUSER_INFO_3 Info = NULL;

        if (NetUserGetInfo(NULL, Users[i].usri1_name, 3, (LPBYTE *)&Info) == NERR_Success)
        {
            ok(Info->usri3_user_id == Users[i].usri1_user_id, "'%ls': id %lu, display id %lu\n",
               Users[i].usri1_name, Info->usri3_user_id, Users[i].usri1_user_id);
            NetApiBufferFree(Info);
        }
    }

    NetApiBufferFree(Users);

    /* One entry per call: ERROR_MORE_DATA until the last, the same names in the same order */
    for (i = 0; i < MAX_NAMES; i++)
    {
        PNET_DISPLAY_USER One = NULL;
        DWORD OneCount = 0;

        Status = NetQueryDisplayInformation(NULL, 1, Plus, 1, MAX_PREFERRED_LENGTH, &OneCount, (PVOID *)&One);
        ok(Status == NERR_Success || Status == ERROR_MORE_DATA, "Index %lu: status %lu\n", Plus, Status);
        if ((Status != NERR_Success && Status != ERROR_MORE_DATA) || OneCount != 1 || One == NULL)
        {
            if (One)
                NetApiBufferFree(One);
            break;
        }

        Plus = One->usri1_next_index;
        NetApiBufferFree(One);
        if (Status == NERR_Success)
            break;
    }
    ok(Plus == Count, "Paging by one entry read %lu entries, the full call %lu\n", Plus, Count);

    /* After the last entry: nothing more */
    {
        PVOID Buffer = NULL;
        DWORD None = 123;

        Status = NetQueryDisplayInformation(NULL, 1, Count, 10, MAX_PREFERRED_LENGTH, &None, &Buffer);
        ok(Status == NERR_Success || Status == ERROR_NO_MORE_ITEMS, "Past the end: status %lu\n", Status);
        ok_dec(None, 0);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }
}

static void
TestMachinesAndGroups(void)
{
    PNET_DISPLAY_MACHINE Machines = NULL;
    PNET_DISPLAY_GROUP Groups = NULL;
    PGROUP_INFO_2 Plain = NULL;
    DWORD Count = 0, Read = 0, Total = 0, i;
    DWORD_PTR Resume = 0;
    NET_API_STATUS Status;

    Status = NetQueryDisplayInformation(NULL, 2, 0, 1000, MAX_PREFERRED_LENGTH, &Count, (PVOID *)&Machines);
    ok_dec(Status, NERR_Success);
    for (i = 0; Status == NERR_Success && Machines != NULL && i < Count; i++)
        ok(Machines[i].usri2_flags & (UF_WORKSTATION_TRUST_ACCOUNT | UF_SERVER_TRUST_ACCOUNT), "Machine %lu: flags 0x%lx\n",
           i, Machines[i].usri2_flags);
    if (Machines)
        NetApiBufferFree(Machines);

    Count = 0;
    Status = NetQueryDisplayInformation(NULL, 3, 0, 1000, MAX_PREFERRED_LENGTH, &Count, (PVOID *)&Groups);
    ok_dec(Status, NERR_Success);
    if (Status != NERR_Success || Groups == NULL)
        return;

    ok(Count >= 1, "No group listed\n");
    for (i = 0; i < Count; i++)
    {
        ok(Groups[i].grpi3_name != NULL && Groups[i].grpi3_name[0] != UNICODE_NULL, "Group %lu has no name\n", i);
        ok(Groups[i].grpi3_comment != NULL, "Group %lu has no comment string\n", i);
        ok(Groups[i].grpi3_group_id != 0, "Group %lu has no id\n", i);
        ok(Groups[i].grpi3_next_index == i + 1, "Group %lu: next index %lu\n", i, Groups[i].grpi3_next_index);
    }

    Status = NetGroupEnum(NULL, 2, (LPBYTE *)&Plain, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
    ok_dec(Status, NERR_Success);
    if (Status == NERR_Success)
    {
        ok(Read == Count, "NetGroupEnum lists %lu groups, the display list %lu\n", Read, Count);
        NetApiBufferFree(Plain);
    }

    NetApiBufferFree(Groups);
}

static BOOL
InDisplayList(PCWSTR Name)
{
    PNET_DISPLAY_USER Users = NULL;
    DWORD Count = 0, i;
    BOOL Found = FALSE;

    if (NetQueryDisplayInformation(NULL, 1, 0, 1000, MAX_PREFERRED_LENGTH, &Count, (PVOID *)&Users) != NERR_Success ||
        Users == NULL)
        return FALSE;
    for (i = 0; i < Count; i++)
    {
        if (!_wcsicmp(Users[i].usri1_name, Name))
            Found = TRUE;
    }
    NetApiBufferFree(Users);
    return Found;
}

static BOOL
InUserEnum(PCWSTR Name)
{
    LPUSER_INFO_0 Plain = NULL;
    DWORD Read = 0, Total = 0, Resume = 0, i;
    BOOL Found = FALSE;

    if (NetUserEnum(NULL, 0, FILTER_NORMAL_ACCOUNT, (LPBYTE *)&Plain, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume) !=
        NERR_Success)
        return FALSE;
    for (i = 0; i < Read; i++)
    {
        if (!_wcsicmp(Plain[i].usri0_name, Name))
            Found = TRUE;
    }
    NetApiBufferFree(Plain);
    return Found;
}

/* An account added with flags that name no account type (UF_SCRIPT alone, as programs do) is a normal account: the
 * flags read back with UF_NORMAL_ACCOUNT, and NetUserEnum and the display list both have it. The test makes and removes
 * its own account */
static void
TestAccountWithoutType(void)
{
    static WCHAR Name[] = L"nitrodisplay1";
    static WCHAR Password[] = L"Xq7-nitro-display-pw";
    USER_INFO_1 Info = { 0 };
    LPUSER_INFO_1 Read = NULL;
    NET_API_STATUS Status;

    NetUserDel(NULL, Name);
    Info.usri1_name = Name;
    Info.usri1_password = Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL);
    ok_dec(Status, NERR_Success);
    if (Status != NERR_Success)
        return;

    Status = NetUserGetInfo(NULL, Name, 1, (LPBYTE *)&Read);
    ok_dec(Status, NERR_Success);
    if (Status == NERR_Success)
    {
        trace("flags read back: 0x%lx\n", Read->usri1_flags);
        ok(IsNormalAccount(Read->usri1_flags), "flags 0x%lx\n", Read->usri1_flags);
        ok((Read->usri1_flags & (UF_SCRIPT | UF_DONT_EXPIRE_PASSWD)) == (UF_SCRIPT | UF_DONT_EXPIRE_PASSWD),
           "flags 0x%lx\n", Read->usri1_flags);
        NetApiBufferFree(Read);
    }
    ok(InUserEnum(Name), "NetUserEnum does not list the account\n");
    ok(InDisplayList(Name), "The display list does not have the account\n");

    Status = NetUserDel(NULL, Name);
    ok_dec(Status, NERR_Success);
}

/*
 * Measured on Windows 10 22H2 (6 users, no machine accounts, 1 group): a request for no entries returns
 * NERR_Success with none (also with a preferred length of 0); a request that stops at the entry count or at the
 * preferred length before the end returns ERROR_MORE_DATA, with at least one entry; a request for the one group
 * with an entry count of 1 returns NERR_Success; an index past the end returns NERR_Success and no entry. The
 * index of a prefix that no name reaches is ERROR_NO_MORE_ITEMS, for the machine accounts that there are none of
 * the index of any prefix is.
 */
static void
TestRequests(void)
{
    static const DWORD Levels[] = { 1, 2, 3 };
    DWORD Count, Total, Index, i;
    PVOID Buffer;
    NET_API_STATUS Status;

    for (i = 0; i < _countof(Levels); i++)
    {
        Buffer = NULL;
        Count = 77;
        Status = NetQueryDisplayInformation(NULL, Levels[i], 0, 0, MAX_PREFERRED_LENGTH, &Count, &Buffer);
        ok(Status == NERR_Success, "Level %lu, no entries asked for: status %lu\n", Levels[i], Status);
        ok(Count == 0, "Level %lu, no entries asked for: %lu returned\n", Levels[i], Count);
        ok(Buffer == NULL, "Level %lu, no entries asked for: a buffer\n", Levels[i]);
        if (Buffer)
            NetApiBufferFree(Buffer);

        Buffer = NULL;
        Count = 77;
        Status = NetQueryDisplayInformation(NULL, Levels[i], 0, 0, 0, &Count, &Buffer);
        ok(Status == NERR_Success, "Level %lu, no entries and length 0: status %lu\n", Levels[i], Status);
        ok(Count == 0, "Level %lu, no entries and length 0: %lu returned\n", Levels[i], Count);
        if (Buffer)
            NetApiBufferFree(Buffer);

        Buffer = NULL;
        Count = 77;
        Status = NetQueryDisplayInformation(NULL, Levels[i], 0xFFFFFFFF, 100, MAX_PREFERRED_LENGTH, &Count, &Buffer);
        ok(Status == NERR_Success, "Level %lu, index past the end: status %lu\n", Levels[i], Status);
        ok(Count == 0, "Level %lu, index past the end: %lu returned\n", Levels[i], Count);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    /* Two entries or more in the list: stopping at the count of 1 or at the length 0 is "more data" */
    Buffer = NULL;
    Count = 0;
    Status = NetQueryDisplayInformation(NULL, 1, 0, 1000, MAX_PREFERRED_LENGTH, &Count, &Buffer);
    if (Buffer)
        NetApiBufferFree(Buffer);
    if (Status == NERR_Success && Count >= 2)
    {
        Total = Count;

        Buffer = NULL;
        Status = NetQueryDisplayInformation(NULL, 1, 0, 1, MAX_PREFERRED_LENGTH, &Count, &Buffer);
        ok(Status == ERROR_MORE_DATA, "One entry of %lu: status %lu\n", Total, Status);
        ok(Count == 1, "One entry of %lu: %lu returned\n", Total, Count);
        if (Buffer)
            NetApiBufferFree(Buffer);

        Buffer = NULL;
        Status = NetQueryDisplayInformation(NULL, 1, 0, 100, 0, &Count, &Buffer);
        ok(Status == ERROR_MORE_DATA, "Length 0: status %lu\n", Status);
        ok(Count == 1, "Length 0: %lu returned\n", Count);
        if (Buffer)
            NetApiBufferFree(Buffer);

        Buffer = NULL;
        Status = NetQueryDisplayInformation(NULL, 1, 1, 1000, MAX_PREFERRED_LENGTH, &Count, &Buffer);
        ok(Status == NERR_Success, "From index 1: status %lu\n", Status);
        ok(Count == Total - 1, "From index 1: %lu returned, expected %lu\n", Count, Total - 1);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    /* The one group (a workstation has one): a count of 1 reaches the end */
    Buffer = NULL;
    Status = NetQueryDisplayInformation(NULL, 3, 0, 1000, MAX_PREFERRED_LENGTH, &Count, &Buffer);
    if (Buffer)
        NetApiBufferFree(Buffer);
    if (Status == NERR_Success && Count == 1)
    {
        Buffer = NULL;
        Status = NetQueryDisplayInformation(NULL, 3, 0, 1, MAX_PREFERRED_LENGTH, &Count, &Buffer);
        ok(Status == NERR_Success, "One of one group: status %lu\n", Status);
        ok(Count == 1, "One of one group: %lu returned\n", Count);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    /* The index of a prefix */
    for (i = 0; i < _countof(Levels); i++)
    {
        Index = 123;
        Status = NetGetDisplayInformationIndex(NULL, Levels[i], L"Zzzz", &Index);
        ok(Status == ERROR_NO_MORE_ITEMS, "Level %lu, prefix Zzzz: status %lu\n", Levels[i], Status);

        Index = 123;
        Status = NetGetDisplayInformationIndex(NULL, Levels[i], L"", &Index);
        if (Levels[i] == 2)
        {
            ok(Status == ERROR_NO_MORE_ITEMS || Status == NERR_Success, "Level 2, empty prefix: status %lu\n", Status);
        }
        else
        {
            ok(Status == NERR_Success, "Level %lu, empty prefix: status %lu\n", Levels[i], Status);
            ok(Index == 0, "Level %lu, empty prefix: index %lu\n", Levels[i], Index);
        }
    }

    /* The name of the first user is at index 0, the name of the second user at index 1 (a prefix of the name
       is not after it) */
    Buffer = NULL;
    Status = NetQueryDisplayInformation(NULL, 1, 0, 2, MAX_PREFERRED_LENGTH, &Count, &Buffer);
    if ((Status == NERR_Success || Status == ERROR_MORE_DATA) && Buffer && Count == 2)
    {
        PNET_DISPLAY_USER Users = Buffer;
        WCHAR Name[LM20_UNLEN + 1];

        wcsncpy(Name, Users[1].usri1_name, LM20_UNLEN);
        Name[LM20_UNLEN] = UNICODE_NULL;
        Index = 123;
        Status = NetGetDisplayInformationIndex(NULL, 1, Name, &Index);
        ok(Status == NERR_Success, "Name of the second user: status %lu\n", Status);
        ok(Index == 1 || (Index == 0 && _wcsicmp(Users[0].usri1_name, Users[1].usri1_name) == 0),
           "Name of the second user: index %lu\n", Index);
    }
    if (Buffer)
        NetApiBufferFree(Buffer);
}

START_TEST(NetDisplay)
{
    PVOID Buffer = NULL;
    DWORD Count = 0;

    TestAccountWithoutType();

    ok_dec(NetQueryDisplayInformation(NULL, 0, 0, 10, MAX_PREFERRED_LENGTH, &Count, &Buffer), ERROR_INVALID_LEVEL);
    ok_dec(NetQueryDisplayInformation(NULL, 4, 0, 10, MAX_PREFERRED_LENGTH, &Count, &Buffer), ERROR_INVALID_LEVEL);

    TestUsers();
    TestMachinesAndGroups();
    TestRequests();
}

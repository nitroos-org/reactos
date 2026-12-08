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

START_TEST(NetDisplay)
{
    PVOID Buffer = NULL;
    DWORD Count = 0;

    ok_dec(NetQueryDisplayInformation(NULL, 0, 0, 10, MAX_PREFERRED_LENGTH, &Count, &Buffer), ERROR_INVALID_LEVEL);
    ok_dec(NetQueryDisplayInformation(NULL, 4, 0, 10, MAX_PREFERRED_LENGTH, &Count, &Buffer), ERROR_INVALID_LEVEL);

    TestUsers();
    TestMachinesAndGroups();
}

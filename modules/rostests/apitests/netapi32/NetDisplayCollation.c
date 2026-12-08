/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The order of the user display list and the index of a name prefix follow the linguistic collation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 with the accounts orm4_alpha, orm4_Bravo, orm4_charlie, orm4_delta and orm4std among the
 * system accounts: the list is in that order ('_' sorts before letters, case is ignored), the index of a prefix is
 * the first entry that is not before it ('~' and digits sort before the letters), a prefix after every entry and any
 * prefix on a class without entries answer ERROR_NO_MORE_ITEMS.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#include <wchar.h>

#define PW  L"Pw#Coll1x"

static const WCHAR *Names[] = { L"kbq4_alpha", L"kbq4_Bravo", L"kbq4_charlie", L"kbq4_delta", L"kbq4std" };

/* The position of every test name in the user list, -1 when it is missing */
static DWORD ReadList(LONG *Positions)
{
    DWORD Next = 0, Seen = 0, i;

    for (i = 0; i < ARRAYSIZE(Names); i++)
        Positions[i] = -1;

    for (;;)
    {
        PNET_DISPLAY_USER Buffer = NULL;
        DWORD Count = 0, j;
        NET_API_STATUS Status;

        Status = NetQueryDisplayInformation(NULL, 1, Next, 20, MAX_PREFERRED_LENGTH, &Count, (PVOID *)&Buffer);
        if (Status != NERR_Success && Status != ERROR_MORE_DATA)
            break;
        for (j = 0; j < Count; j++)
        {
            for (i = 0; i < ARRAYSIZE(Names); i++)
            {
                if (!wcscmp(Buffer[j].usri1_name, Names[i]))
                    Positions[i] = Next + j;
            }
        }
        Seen += Count;
        if (Count)
            Next = Buffer[Count - 1].usri1_next_index;
        NetApiBufferFree(Buffer);
        if (Status == NERR_Success || Count == 0)
            break;
    }
    return Seen;
}

static void CheckIndex(const WCHAR *Prefix, LONG Expected)
{
    DWORD Index = 12345;
    NET_API_STATUS Status = NetGetDisplayInformationIndex(NULL, 1, Prefix, &Index);

    ok(Status == NERR_Success, "prefix \"%ls\": status %lu\n", Prefix, Status);
    ok((LONG)Index == Expected, "prefix \"%ls\": index %lu, expected %ld\n", Prefix, Index, Expected);
}

START_TEST(NetDisplayCollation)
{
    USER_INFO_1 Info = { 0 };
    LONG Pos[ARRAYSIZE(Names)];
    NET_API_STATUS Status;
    DWORD i, ParmErr, Index, Count = 0;
    PVOID Buffer = NULL;

    for (i = 0; i < ARRAYSIZE(Names); i++)
        NetUserDel(NULL, Names[i]);
    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        Info.usri1_name = (LPWSTR)Names[i];
        Info.usri1_password = PW;
        Info.usri1_priv = USER_PRIV_USER;
        Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
        Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, &ParmErr);
        ok(Status == NERR_Success, "NetUserAdd(%ls) returned %lu\n", Names[i], Status);
    }

    ReadList(Pos);
    for (i = 0; i < ARRAYSIZE(Names); i++)
        ok(Pos[i] >= 0, "%ls is not in the list\n", Names[i]);
    for (i = 1; i < ARRAYSIZE(Names); i++)
        ok(Pos[i] == Pos[i - 1] + 1, "%ls is at %ld, %ls at %ld\n", Names[i - 1], Pos[i - 1], Names[i], Pos[i]);

    if (Pos[0] >= 0)
    {
        CheckIndex(L"kbq4", Pos[0]);
        CheckIndex(L"kbq4_", Pos[0]);
        CheckIndex(L"kbq4_a", Pos[0]);
        CheckIndex(L"kbq4_A", Pos[0]);
        CheckIndex(L"kbq4_alpha", Pos[0]);
        CheckIndex(L"kbq4_ALPHA", Pos[0]);
        CheckIndex(L"kbq4_alphb", Pos[1]);
        CheckIndex(L"kbq4_b", Pos[1]);
        CheckIndex(L"kbq4_B", Pos[1]);
        CheckIndex(L"kbq4_bravo", Pos[1]);
        CheckIndex(L"kbq4_bravoz", Pos[2]);
        CheckIndex(L"kbq4_c", Pos[2]);
        CheckIndex(L"kbq4_d", Pos[3]);
        CheckIndex(L"kbq4_e", Pos[4]);
        CheckIndex(L"kbq4_g", Pos[4]);
        CheckIndex(L"kbq4_g1", Pos[4]);
        CheckIndex(L"kbq4_g3", Pos[4]);
        /* every account name sorts after '~' and after the digits */
        CheckIndex(L"~", 0);
        CheckIndex(L"1", 0);
        CheckIndex(L"", 0);
    }

    Index = 123;
    Status = NetGetDisplayInformationIndex(NULL, 1, L"zzzzzzzz", &Index);
    ok(Status == ERROR_NO_MORE_ITEMS, "a prefix after every entry: %lu\n", Status);

    /* the machine accounts of this computer: none, and then every prefix answers ERROR_NO_MORE_ITEMS */
    Status = NetQueryDisplayInformation(NULL, 2, 0, 20, MAX_PREFERRED_LENGTH, &Count, &Buffer);
    if (Buffer)
        NetApiBufferFree(Buffer);
    if ((Status == NERR_Success || Status == ERROR_NO_MORE_ITEMS) && Count == 0)
    {
        static const WCHAR *Prefixes[] = { L"", L"a", L"A", L"kbq4", L"~", L"1", L"zzzz" };

        for (i = 0; i < ARRAYSIZE(Prefixes); i++)
        {
            Index = 123;
            Status = NetGetDisplayInformationIndex(NULL, 2, Prefixes[i], &Index);
            ok(Status == ERROR_NO_MORE_ITEMS, "class without entries, prefix \"%ls\": %lu\n", Prefixes[i], Status);
        }
    }
    else
    {
        skip("the computer has machine accounts\n");
    }

    for (i = 0; i < ARRAYSIZE(Names); i++)
        NetUserDel(NULL, Names[i]);
}

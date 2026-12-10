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

/* The position of every test name (Count of them) in the user list, -1 when it is missing */
static DWORD ReadList(const WCHAR **Accounts, DWORD Count, LONG *Positions)
{
    DWORD Next = 0, Seen = 0, i;

    for (i = 0; i < Count; i++)
        Positions[i] = -1;

    for (;;)
    {
        PNET_DISPLAY_USER Buffer = NULL;
        DWORD Got = 0, j;
        NET_API_STATUS Status;

        Status = NetQueryDisplayInformation(NULL, 1, Next, 20, MAX_PREFERRED_LENGTH, &Got, (PVOID *)&Buffer);
        if (Status != NERR_Success && Status != ERROR_MORE_DATA)
            break;
        for (j = 0; j < Got; j++)
        {
            for (i = 0; i < Count; i++)
            {
                if (!wcscmp(Buffer[j].usri1_name, Accounts[i]))
                    Positions[i] = Next + j;
            }
        }
        Seen += Got;
        if (Got)
            Next = Buffer[Got - 1].usri1_next_index;
        NetApiBufferFree(Buffer);
        if (Status == NERR_Success || Got == 0)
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

/*
 * Word sort (measured on Windows 10, ten accounts created in the order of WordCreate): a hyphen and an apostrophe are left
 * out of the first comparison and break a tie afterwards ("ab", "a'b", "a-b"; "coop", "co-op"), a space and an underscore
 * sort before the digits and the letters, case is ignored. The index of a prefix is the first entry that is not before it,
 * compared in the same way ("a-" is after "a" and before "a b").
 */
static const WCHAR *WordNames[] =
{
    L"kbq5a", L"kbq5a b", L"kbq5a_c", L"kbq5A2", L"kbq5ab", L"kbq5a'b", L"kbq5a-b", L"kbq5coop", L"kbq5co-op", L"kbq5std"
};
static const WCHAR *WordCreate[] =
{
    L"kbq5a", L"kbq5a-b", L"kbq5ab", L"kbq5a'b", L"kbq5A2", L"kbq5a_c", L"kbq5a b", L"kbq5co-op", L"kbq5coop", L"kbq5std"
};
static const struct { const WCHAR *Prefix; DWORD Entry; } WordIndexes[] =
{
    { L"kbq5", 0 }, { L"kbq5a", 0 }, { L"kbq5A", 0 }, { L"kbq5a-", 1 }, { L"kbq5a'", 1 }, { L"kbq5a ", 1 },
    { L"kbq5a_", 2 }, { L"kbq5a1", 3 }, { L"kbq5a~", 3 }, { L"kbq5ab", 4 }, { L"kbq5a'b", 5 }, { L"kbq5a-b", 6 },
    { L"kbq5ac", 7 }, { L"kbq5co", 7 }, { L"kbq5co-", 7 }, { L"kbq5coo", 7 }, { L"kbq5coop", 7 }, { L"kbq5cop", 9 },
};

static void TestWordSort(void)
{
    USER_INFO_1 Info = { 0 };
    LONG Pos[ARRAYSIZE(WordNames)];
    NET_API_STATUS Status;
    DWORD i, ParmErr;

    for (i = 0; i < ARRAYSIZE(WordCreate); i++)
        NetUserDel(NULL, WordCreate[i]);
    for (i = 0; i < ARRAYSIZE(WordCreate); i++)
    {
        Info.usri1_name = (LPWSTR)WordCreate[i];
        Info.usri1_password = PW;
        Info.usri1_priv = USER_PRIV_USER;
        Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
        Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, &ParmErr);
        ok(Status == NERR_Success, "NetUserAdd(%ls) returned %lu\n", WordCreate[i], Status);
    }

    ReadList(WordNames, ARRAYSIZE(WordNames), Pos);
    for (i = 0; i < ARRAYSIZE(WordNames); i++)
        ok(Pos[i] >= 0, "%ls is not in the list\n", WordNames[i]);
    for (i = 1; i < ARRAYSIZE(WordNames); i++)
        ok(Pos[i] == Pos[i - 1] + 1, "%ls is at %ld, %ls at %ld\n", WordNames[i - 1], Pos[i - 1], WordNames[i], Pos[i]);

    if (Pos[0] >= 0)
    {
        for (i = 0; i < ARRAYSIZE(WordIndexes); i++)
            CheckIndex(WordIndexes[i].Prefix, Pos[0] + WordIndexes[i].Entry);
    }

    for (i = 0; i < ARRAYSIZE(WordCreate); i++)
        NetUserDel(NULL, WordCreate[i]);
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

    ReadList(Names, ARRAYSIZE(Names), Pos);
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

    TestWordSort();
}

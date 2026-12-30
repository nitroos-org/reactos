/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the enumeration of subkeys through HKEY_CLASSES_ROOT
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CLASS_KEY       L"ApitestRegEnumKeyClasses"
#define CLASS_PATH      L"Software\\Classes\\" CLASS_KEY
#define NAME_LENGTH     16
#define MACHINE_KEYS    2000
#define USER_ONLY_KEYS  10
#define SHARED_STEP     100
#define MAX_KEYS        (MACHINE_KEYS + USER_ONLY_KEYS + 10)

typedef WCHAR KEYNAME[NAME_LENGTH];

static KEYNAME Expected[MAX_KEYS];
static ULONG ExpectedCount;
static HKEY MachineKey, UserKey, MergedKey;

static BOOL AddKey(HKEY Key, PCWSTR Name)
{
    HKEY SubKey;
    LONG Error;

    Error = RegCreateKeyExW(Key, Name, 0, NULL, REG_OPTION_VOLATILE, KEY_READ, NULL, &SubKey, NULL);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(SubKey);
    return Error == ERROR_SUCCESS;
}

static LONG NameAt(HKEY Key, DWORD Index, KEYNAME Name)
{
    DWORD Length = NAME_LENGTH;

    Name[0] = UNICODE_NULL;
    return RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL);
}

/* The subkeys of the user, then those of the machine that the user does not have */
static void BuildExpected(void)
{
    KEYNAME Name;
    ULONG i;
    HKEY SubKey;

    ExpectedCount = 0;
    for (i = 0; ExpectedCount < MAX_KEYS && NameAt(UserKey, i, Name) == ERROR_SUCCESS; i++)
        wcscpy(Expected[ExpectedCount++], Name);
    for (i = 0; ExpectedCount < MAX_KEYS && NameAt(MachineKey, i, Name) == ERROR_SUCCESS; i++)
    {
        if (RegOpenKeyExW(UserKey, Name, 0, READ_CONTROL, &SubKey) == ERROR_SUCCESS)
            RegCloseKey(SubKey);
        else
            wcscpy(Expected[ExpectedCount++], Name);
    }
}

static void CheckAt_(ULONG Index, int Line)
{
    KEYNAME Name;
    LONG Error = NameAt(MergedKey, Index, Name);

    if (Index < ExpectedCount)
    {
        ok_(__FILE__, Line)(Error == ERROR_SUCCESS, "[%lu] error %ld\n", Index, Error);
        ok_(__FILE__, Line)(!wcscmp(Name, Expected[Index]), "[%lu] got %ls, expected %ls\n",
                            Index, Name, Expected[Index]);
    }
    else
    {
        ok_(__FILE__, Line)(Error == ERROR_NO_MORE_ITEMS, "[%lu] error %ld\n", Index, Error);
    }
}
#define CheckAt(Index) CheckAt_(Index, __LINE__)

static void Test_FullEnumeration(void)
{
    KEYNAME Name;
    ULONG i, Wrong = 0;
    LONGLONG Plain, Merged;
    LARGE_INTEGER Start, End, Frequency;

    QueryPerformanceFrequency(&Frequency);

    QueryPerformanceCounter(&Start);
    for (i = 0; NameAt(MachineKey, i, Name) == ERROR_SUCCESS; i++);
    QueryPerformanceCounter(&End);
    ok(i == MACHINE_KEYS, "got %lu subkeys\n", i);
    Plain = (End.QuadPart - Start.QuadPart) * 1000000 / Frequency.QuadPart;

    QueryPerformanceCounter(&Start);
    for (i = 0; NameAt(MergedKey, i, Name) == ERROR_SUCCESS; i++)
    {
        if (i >= ExpectedCount || wcscmp(Name, Expected[i]))
            Wrong++;
    }
    QueryPerformanceCounter(&End);
    ok(i == ExpectedCount, "got %lu subkeys, expected %lu\n", i, ExpectedCount);
    ok(Wrong == 0, "%lu wrong names\n", Wrong);
    Merged = (End.QuadPart - Start.QuadPart) * 1000000 / Frequency.QuadPart;

    /* The cost of one step must not grow with the index */
    trace("%lu us for the machine key, %lu us for the merged key\n", (ULONG)Plain, (ULONG)Merged);
    ok(Merged < Plain * 200 + 500000, "%lu us for the machine key, %lu us for the merged key\n",
       (ULONG)Plain, (ULONG)Merged);
}

static void Test_AnyOrder(void)
{
    KEYNAME Name;
    DWORD Length;
    LONG Error;
    ULONG i;

    /* A second call with the same index, after one with a buffer that is too small */
    for (i = 700; i < 710; i++)
    {
        Length = 2;
        Error = RegEnumKeyExW(MergedKey, i, Name, &Length, NULL, NULL, NULL, NULL);
        ok(Error == ERROR_MORE_DATA, "[%lu] error %ld\n", i, Error);
        CheckAt(i);
        CheckAt(i);
    }

    /* Back, far ahead, over the end, and two enumerations in turn */
    CheckAt(650);
    CheckAt(1500);
    CheckAt(ExpectedCount);
    CheckAt(ExpectedCount - 1);
    CheckAt(ExpectedCount + 100);
    CheckAt(0);
    for (i = 0; i < 120; i++)
    {
        CheckAt(300 + i);
        CheckAt(1100 + i);
    }
    for (i = 420; i > 380; i--)
        CheckAt(i);
}

static void Test_Changes(void)
{
    ULONG i;

    for (i = 0; i < 40; i++)
    {
        CheckAt(1000);

        /* A subkey of the machine that the user gets too, and loses again */
        ok(AddKey(UserKey, L"K0050"), "[%lu] no key\n", i);
        BuildExpected();
        CheckAt(1000);
        CheckAt(1001);
        ok(RegDeleteKeyW(UserKey, L"K0050") == ERROR_SUCCESS, "[%lu] not deleted\n", i);

        /* The user has as many subkeys as before, but others */
        ok(AddKey(UserKey, L"U9999"), "[%lu] no key\n", i);
        BuildExpected();
        CheckAt(1001);
        CheckAt(1002);
        ok(RegDeleteKeyW(UserKey, L"U9999") == ERROR_SUCCESS, "[%lu] not deleted\n", i);

        /* The same for the machine */
        ok(RegDeleteKeyW(MachineKey, L"K0051") == ERROR_SUCCESS, "[%lu] not deleted\n", i);
        BuildExpected();
        CheckAt(1000);
        CheckAt(1001);
        ok(AddKey(MachineKey, L"K0051"), "[%lu] no key\n", i);
        BuildExpected();
    }
}

#define VIEW_BEFORE 3
#define VIEW_NAMES  10

typedef struct _VIEW
{
    HKEY Merged;
    HKEY User;
    WCHAR Names[VIEW_NAMES][MAX_PATH];
} VIEW;

static LONG LongNameAt(HKEY Key, DWORD Index, PWSTR Name)
{
    DWORD Length = MAX_PATH;

    Name[0] = UNICODE_NULL;
    return RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL);
}

static void CheckViewAt(const VIEW *View, ULONG UserKeys, ULONG First, ULONG i, PCSTR What)
{
    WCHAR Name[MAX_PATH];
    LONG Error = LongNameAt(View->Merged, UserKeys + First + i, Name);

    ok(Error == (View->Names[i][0] ? ERROR_SUCCESS : ERROR_NO_MORE_ITEMS), "%s [%lu] error %ld\n", What, i, Error);
    ok(!wcscmp(Name, View->Names[i]), "%s [%lu] got %ls, expected %ls\n", What, i, Name, View->Names[i]);
}

/* Two handles to the classes of the user, with one name. Which subkeys the user has depends on the view of the handle. */
static void Test_Views(void)
{
    static const PCWSTR Candidates[] = { L"MediaFoundation", L"Media Type", L"DirectShow", L"Interface", L"CLSID" };
    static const REGSAM Sam[2] = { KEY_READ | KEY_WOW64_64KEY, KEY_READ | KEY_WOW64_32KEY };
    static const PCSTR Title[2] = { "64-bit view", "32-bit view" };
    static VIEW Views[2];
    WCHAR Name[MAX_PATH];
    PCWSTR Shared = NULL;
    HKEY Machine = NULL, User = NULL, SubKey;
    ULONG i, j, Count, First = 0;
    BOOL Created = FALSE;
    DWORD UserKeys = 0;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Classes", 0, KEY_READ, &Machine);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, &User);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    for (i = 0; i < 2; i++)
    {
        /* The backslash asks for the key itself with an own handle */
        Error = RegOpenKeyExW(HKEY_CLASSES_ROOT, L"\\", 0, Sam[i], &Views[i].Merged);
        ok(Error == ERROR_SUCCESS, "%s: error %ld\n", Title[i], Error);
        Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, Sam[i], &Views[i].User);
        ok(Error == ERROR_SUCCESS, "%s: error %ld\n", Title[i], Error);
    }
    if (!Machine || !User || !Views[0].Merged || !Views[1].Merged || !Views[0].User || !Views[1].User)
        goto Cleanup;

    /* A subkey of the machine that the user has in one view only, or in none: then it is made in one */
    for (i = 0; i < RTL_NUMBER_OF(Candidates) && !Shared; i++)
    {
        if (RegOpenKeyExW(Machine, Candidates[i], 0, READ_CONTROL, &SubKey) != ERROR_SUCCESS)
            continue;
        RegCloseKey(SubKey);
        for (j = 0, Count = 0; j < 2; j++)
        {
            if (RegOpenKeyExW(Views[j].User, Candidates[i], 0, READ_CONTROL, &SubKey) == ERROR_SUCCESS)
            {
                RegCloseKey(SubKey);
                Count++;
            }
        }
        if (Count < 2)
        {
            Shared = Candidates[i];
            Created = (Count == 0);
        }
    }
    if (!Shared)
    {
        skip("The user has all the keys in both views\n");
        goto Cleanup;
    }

    if (Created)
        ok(AddKey(User, Shared), "no key %ls\n", Shared);
    /* A new key counts as unchanged only when the clock has ticked */
    Sleep(50);

    /* The names around the shared subkey, as each view has them */
    Error = RegQueryInfoKeyW(User, NULL, NULL, NULL, &UserKeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    for (i = 0, Count = 0; LongNameAt(Machine, i, Name) == ERROR_SUCCESS && _wcsicmp(Name, Shared); i++)
    {
        if (RegOpenKeyExW(Views[0].User, Name, 0, READ_CONTROL, &SubKey) == ERROR_SUCCESS)
            RegCloseKey(SubKey);
        else
            Count++;
    }
    First = Count > VIEW_BEFORE ? Count - VIEW_BEFORE : 0;
    for (j = 0; j < 2; j++)
    {
        for (i = 0, Count = 0; Count < First + VIEW_NAMES && LongNameAt(Machine, i, Name) == ERROR_SUCCESS; i++)
        {
            if (RegOpenKeyExW(Views[j].User, Name, 0, READ_CONTROL, &SubKey) == ERROR_SUCCESS)
            {
                RegCloseKey(SubKey);
                continue;
            }
            if (Count >= First)
                wcscpy(Views[j].Names[Count - First], Name);
            Count++;
        }
    }
    trace("%ls, %lu keys of the user, from index %lu\n", Shared, UserKeys, First);

    /* In turn, then one after the other */
    for (i = 0; i < VIEW_NAMES; i++)
    {
        for (j = 0; j < 2; j++)
            CheckViewAt(&Views[j], UserKeys, First, i, Title[j]);
    }
    for (j = 0; j < 4; j++)
    {
        for (i = 0; i < VIEW_NAMES; i++)
            CheckViewAt(&Views[j % 2], UserKeys, First, i, Title[j % 2]);
    }

    if (Created)
    {
        Error = RegDeleteKeyExW(User, Shared, KEY_WOW64_64KEY, 0);
        ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    }

Cleanup:
    for (i = 0; i < 2; i++)
    {
        if (Views[i].Merged)
            RegCloseKey(Views[i].Merged);
        if (Views[i].User)
            RegCloseKey(Views[i].User);
    }
    if (Machine)
        RegCloseKey(Machine);
    if (User)
        RegCloseKey(User);
}

static void DeleteSubkeys(HKEY Key)
{
    KEYNAME Name;

    while (NameAt(Key, 0, Name) == ERROR_SUCCESS && RegDeleteKeyW(Key, Name) == ERROR_SUCCESS);
}

START_TEST(RegEnumKeyClasses)
{
    KEYNAME Name;
    ULONG i, Failed = 0;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, CLASS_PATH, 0, NULL, REG_OPTION_VOLATILE,
                            KEY_ALL_ACCESS, NULL, &MachineKey, NULL);
    if (Error == ERROR_ACCESS_DENIED)
    {
        skip("The test needs administrator rights\n");
        return;
    }
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, CLASS_PATH, 0, NULL, REG_OPTION_VOLATILE,
                            KEY_ALL_ACCESS, NULL, &UserKey, NULL);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    if (Error != ERROR_SUCCESS)
    {
        RegCloseKey(MachineKey);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, CLASS_PATH);
        return;
    }

    for (i = 0; i < MACHINE_KEYS; i++)
    {
        _snwprintf(Name, NAME_LENGTH, L"K%04lu", i);
        Failed += !AddKey(MachineKey, Name);
        if (i % SHARED_STEP == 0)
            Failed += !AddKey(UserKey, Name);
    }
    for (i = 0; i < USER_ONLY_KEYS; i++)
    {
        _snwprintf(Name, NAME_LENGTH, L"U%04lu", i);
        Failed += !AddKey(UserKey, Name);
    }
    ok(Failed == 0, "%lu keys not created\n", Failed);

    Error = RegOpenKeyExW(HKEY_CLASSES_ROOT, CLASS_KEY, 0, KEY_READ, &MergedKey);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        BuildExpected();
        ok(ExpectedCount == MACHINE_KEYS + USER_ONLY_KEYS, "%lu subkeys\n", ExpectedCount);
        Test_FullEnumeration();
        Test_AnyOrder();
        Test_Changes();
        RegCloseKey(MergedKey);
    }
    Test_Views();

    DeleteSubkeys(UserKey);
    DeleteSubkeys(MachineKey);
    RegCloseKey(UserKey);
    RegCloseKey(MachineKey);
    Error = RegDeleteKeyW(HKEY_CURRENT_USER, CLASS_PATH);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
    Error = RegDeleteKeyW(HKEY_LOCAL_MACHINE, CLASS_PATH);
    ok(Error == ERROR_SUCCESS, "error %ld\n", Error);
}

/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for ClearUpdateDirectory: an update empties system32\nitro of the installed system, here in a directory
 *              of its own below the temporary one
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

extern HANDLE ProcessHeap;

#define HOLD "{\"v\":1,\"hold\":1}\n"

static WCHAR TestDir[MAX_PATH], NtTestDir[MAX_PATH + 8];
static USETUP_DATA SetupData;

static PCWSTR Full(PCWSTR Name)
{
    static WCHAR Buffers[4][MAX_PATH];
    static ULONG Next;
    PWSTR Buffer = Buffers[Next++ % RTL_NUMBER_OF(Buffers)];

    _snwprintf(Buffer, MAX_PATH - 1, L"%s\\%s", TestDir, Name);
    return Buffer;
}

static PCWSTR In(PCWSTR Name)
{
    WCHAR Path[MAX_PATH];

    _snwprintf(Path, RTL_NUMBER_OF(Path) - 1, L"system32\\nitro\\%s", Name);
    Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
    return Full(Path);
}

static BOOL IsThere(PCWSTR Path)
{
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

static void Write(PCWSTR Path, const char *Text)
{
    DWORD Written;
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    ok(File != INVALID_HANDLE_VALUE, "%S: error %lu\n", Path, GetLastError());
    WriteFile(File, Text, strlen(Text), &Written, NULL);
    CloseHandle(File);
}

static BOOL Has(PCWSTR Path, const char *Text)
{
    char Buffer[64] = "";
    DWORD Read = 0;
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    ReadFile(File, Buffer, sizeof(Buffer) - 1, &Read, NULL);
    CloseHandle(File);
    return Read == strlen(Text) && !memcmp(Buffer, Text, Read);
}

/* How many entries the directory has, and how many of them are named setup.removed.* */
static ULONG Count(PULONG Aside)
{
    WIN32_FIND_DATAW Data;
    ULONG Entries = 0;
    HANDLE Find = FindFirstFileW(In(L"*"), &Data);

    *Aside = 0;
    if (Find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
            continue;
        Entries++;
        if (!_wcsnicmp(Data.cFileName, L"setup.removed.", 14))
            (*Aside)++;
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
    return Entries;
}

/* What the update service leaves, and a tree deeper than the recursion goes */
static void Fill(void)
{
    WCHAR Path[MAX_PATH] = L"deep";
    ULONG i;

    CreateDirectoryW(Full(L"system32"), NULL);
    CreateDirectoryW(Full(L"system32\\nitro"), NULL);
    CreateDirectoryW(In(L"store"), NULL);
    CreateDirectoryW(In(L"store\\objects"), NULL);
    Write(In(L"store\\objects\\one"), "one");
    Write(In(L"journal"), "journal");
    Write(In(L"bootset"), "new");
    Write(In(L"read-only"), "read-only");
    SetFileAttributesW(In(L"read-only"), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN);
    CreateDirectoryW(In(Path), NULL);
    for (i = 0; i < 40; i++)
    {
        wcscat(Path, L"\\d");
        ok(CreateDirectoryW(In(Path), NULL), "level %lu: error %lu\n", i, GetLastError());
    }
    wcscat(Path, L"\\f");
    Write(In(Path), "deep");
}

/* Calls the function; Left is the entry that it must name, or NULL for success */
#define Clear(Left, ExpectedStatus) Clear_(__LINE__, Left, ExpectedStatus)
static void Clear_(int Line, PCWSTR Left, NTSTATUS ExpectedStatus)
{
    WCHAR Path[MAX_PATH] = L"", Expected[MAX_PATH];
    NTSTATUS Status = 0xdead;
    BOOLEAN Ret = ClearUpdateDirectory(&SetupData, Path, &Status);

    ok_(__FILE__, Line)(Ret == !Left, "returned %u, status 0x%08lx, '%S'\n", Ret, Status, Path);
    if (!Left)
        return;
    _snwprintf(Expected, RTL_NUMBER_OF(Expected) - 1, L"%s\\system32\\nitro\\%s", NtTestDir, Left);
    ok_(__FILE__, Line)(!_wcsicmp(Path, Expected), "named '%S', expected '%S'\n", Path, Expected);
    ok_(__FILE__, Line)(Status == ExpectedStatus, "status 0x%08lx, expected 0x%08lx\n", Status, ExpectedStatus);
}

#define ExpectEntries(Entries, Removed) do { \
    ULONG Aside, Found = Count(&Aside); \
    ok(Found == (Entries) && Aside == (Removed), "%lu entries, %lu of them renamed\n", Found, Aside); \
} while (0)

static HANDLE Hold(PCWSTR Path, DWORD Share)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, Share, NULL, OPEN_EXISTING, 0, NULL);

    ok(File != INVALID_HANDLE_VALUE, "%S: error %lu\n", Path, GetLastError());
    return File;
}

static void Test_Empty(void)
{
    /* Without the directory nothing happens */
    Clear(NULL, 0);
    ok(!IsThere(Full(L"system32")), "made a directory\n");
    CreateDirectoryW(Full(L"system32"), NULL);
    Clear(NULL, 0);
    ok(!IsThere(Full(L"system32\\nitro")), "made the directory\n");

    Fill();
    Clear(NULL, 0);
    ok(IsThere(Full(L"system32\\nitro")), "deleted the directory\n");
    ExpectEntries(0, 0);
    Clear(NULL, 0);
}

static void Test_Links(void)
{
    /* The file under its other name keeps its data and the attribute */
    Fill();
    Write(Full(L"outside"), "outside");
    Write(Full(L"outside-hold"), "outside hold");
    if (!CreateHardLinkW(In(L"linked"), Full(L"outside"), NULL) ||
        !CreateHardLinkW(In(L"hold.json"), Full(L"outside-hold"), NULL))
    {
        skip("no hard links here, error %lu\n", GetLastError());
    }
    else
    {
        SetFileAttributesW(Full(L"outside"), FILE_ATTRIBUTE_READONLY);
        Clear(NULL, 0);
        ExpectEntries(0, 0);
        ok(Has(Full(L"outside"), "outside"), "the file outside has changed\n");
        ok(GetFileAttributesW(Full(L"outside")) & FILE_ATTRIBUTE_READONLY, "the file outside is not read-only any more\n");
        ok(Has(Full(L"outside-hold"), "outside hold"), "the file outside has changed\n");
        SetFileAttributesW(Full(L"outside"), FILE_ATTRIBUTE_NORMAL);
    }
    DeleteFileW(Full(L"outside"));
    DeleteFileW(Full(L"outside-hold"));
}

static void Test_Hold(void)
{
    BOOLEAN (WINAPI *pCreateSymbolicLinkW)(LPCWSTR, LPCWSTR, DWORD);
    HANDLE File;

    /* The hold stays, as a new file */
    Fill();
    Write(In(L"hold.json"), "old");
    Clear(NULL, 0);
    ExpectEntries(1, 0);
    ok(Has(In(L"hold.json"), HOLD), "the hold is not the new file\n");

    /* Also when it is read-only, and when there is something in the way of the new file */
    Fill();
    Write(In(L"hold.json"), "old");
    SetFileAttributesW(In(L"hold.json"), FILE_ATTRIBUTE_READONLY);
    CreateDirectoryW(In(L"hold.new"), NULL);
    Write(In(L"hold.new\\file"), "file");
    Clear(NULL, 0);
    ExpectEntries(1, 0);
    ok(Has(In(L"hold.json"), HOLD), "the hold is not the new file\n");

    /* A directory is no hold, and neither is the new file alone */
    Fill();
    DeleteFileW(In(L"hold.json"));
    CreateDirectoryW(In(L"hold.json"), NULL);
    Write(In(L"hold.new"), HOLD);
    Clear(NULL, 0);
    ExpectEntries(0, 0);

    /* When the new file cannot be written, nothing is removed */
    Fill();
    Write(In(L"hold.json"), "old");
    Write(In(L"hold.new"), "old");
    File = Hold(In(L"hold.new"), 0);
    Clear(L"hold.new", STATUS_OBJECT_NAME_COLLISION);
    CloseHandle(File);
    ok(Has(In(L"hold.json"), "old"), "the hold has changed\n");
    ok(Has(In(L"journal"), "journal"), "the journal is gone\n");
    ok(Has(In(L"store\\objects\\one"), "one"), "the store is gone\n");

    /* The same with a link that stays: no file is made where it leads to */
    DeleteFileW(In(L"hold.new"));
    pCreateSymbolicLinkW = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW");
    if (!pCreateSymbolicLinkW || !pCreateSymbolicLinkW(In(L"hold.new"), Full(L"outside"), 0))
    {
        skip("no symbolic links here, error %lu\n", GetLastError());
    }
    else
    {
        File = CreateFileW(In(L"hold.new"), GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        ok(File != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
        Clear(L"hold.new", STATUS_OBJECT_NAME_COLLISION);
        CloseHandle(File);
        ok(!IsThere(Full(L"outside")), "made a file outside\n");
        DeleteFileW(Full(L"outside"));
        ok(Has(In(L"hold.json"), "old"), "the hold has changed\n");
        ok(Has(In(L"journal"), "journal"), "the journal is gone\n");
    }

    /* When it cannot replace the old one, the old one is still there */
    File = Hold(In(L"hold.json"), FILE_SHARE_READ | FILE_SHARE_WRITE);
    Clear(L"hold.json", STATUS_ACCESS_DENIED);
    ok(IsThere(In(L"hold.json")), "the hold is gone\n");
    CloseHandle(File);
    Clear(NULL, 0);
    ExpectEntries(1, 0);
    DeleteFileW(In(L"hold.json"));
}

static void Test_Failure(void)
{
    HANDLE File;

    /* An entry that can be neither deleted nor renamed is the answer. The rest goes, and the hold stays */
    Fill();
    Write(In(L"hold.json"), "old");
    File = Hold(In(L"journal"), 0);
    Clear(L"journal", STATUS_SHARING_VIOLATION);
    ok(Has(In(L"hold.json"), HOLD), "the hold is gone\n");
    ok(!IsThere(In(L"hold.new")), "the new hold has its first name\n");
    ExpectEntries(2, 0);

    CloseHandle(File);
    ok(Has(In(L"journal"), "journal"), "the journal has changed\n");

    Clear(NULL, 0);
    ExpectEntries(1, 0);
    DeleteFileW(In(L"hold.json"));
}

START_TEST(ClearUpdateDirectory)
{
    WCHAR Temp[MAX_PATH];

    if (!ProcessHeap)
        ProcessHeap = GetProcessHeap();
    GetTempPathW(RTL_NUMBER_OF(Temp), Temp);
    GetTempFileNameW(Temp, L"cud", 0, TestDir);
    DeleteFileW(TestDir);
    ok(CreateDirectoryW(TestDir, NULL), "error %lu\n", GetLastError());
    _snwprintf(NtTestDir, RTL_NUMBER_OF(NtTestDir) - 1, L"\\??\\%s", TestDir);
    RtlInitUnicodeString(&SetupData.DestinationPath, NtTestDir);

    Test_Empty();
    Test_Links();
    Test_Hold();
    Test_Failure();

    RemoveDirectoryW(Full(L"system32\\nitro"));
    RemoveDirectoryW(Full(L"system32"));
    ok(RemoveDirectoryW(TestDir), "error %lu\n", GetLastError());
}

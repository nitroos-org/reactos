/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for zipfldr with unusual extra fields
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

#include "precomp.h"

/* The archives are built here: stored entries, each with a given central extra field */
struct TestEntry
{
    const char* Name;
    const char* Data;
    const BYTE* Extra;
    WORD ExtraSize;
    WORD Flags;
};

static const BYTE s_Padding[] = { 0, 0 };
/* A record that claims 100 bytes and has none */
static const BYTE s_ShortRecord[] = { 0x34, 0x12, 100, 0 };

static void Put16(BYTE*& p, WORD v) { CopyMemory(p, &v, sizeof(v)); p += sizeof(v); }
static void Put32(BYTE*& p, DWORD v) { CopyMemory(p, &v, sizeof(v)); p += sizeof(v); }
static void PutData(BYTE*& p, const void* Data, size_t Size) { CopyMemory(p, Data, Size); p += Size; }

static DWORD Crc32(const char* Data)
{
    DWORD crc = 0xffffffff;
    for (; *Data; ++Data)
    {
        crc ^= (BYTE)*Data;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

static BOOL WriteZip(PCWSTR Path, const TestEntry* Entries, int Count)
{
    BYTE Buffer[2048], *p = Buffer;
    DWORD Offsets[8];

    for (int i = 0; i < Count; i++)
    {
        DWORD Size = (DWORD)strlen(Entries[i].Data);
        Offsets[i] = (DWORD)(p - Buffer);
        Put32(p, 0x04034b50);
        Put16(p, 20); Put16(p, Entries[i].Flags); Put16(p, 0);
        Put32(p, 0x00210000);
        Put32(p, Crc32(Entries[i].Data)); Put32(p, Size); Put32(p, Size);
        Put16(p, (WORD)strlen(Entries[i].Name)); Put16(p, 0);
        PutData(p, Entries[i].Name, strlen(Entries[i].Name));
        PutData(p, Entries[i].Data, Size);
    }

    DWORD Central = (DWORD)(p - Buffer);
    for (int i = 0; i < Count; i++)
    {
        DWORD Size = (DWORD)strlen(Entries[i].Data);
        Put32(p, 0x02014b50);
        Put16(p, 20); Put16(p, 20); Put16(p, Entries[i].Flags); Put16(p, 0);
        Put32(p, 0x00210000);
        Put32(p, Crc32(Entries[i].Data)); Put32(p, Size); Put32(p, Size);
        Put16(p, (WORD)strlen(Entries[i].Name)); Put16(p, Entries[i].ExtraSize);
        Put16(p, 0); Put16(p, 0); Put16(p, 0); Put32(p, 0);
        Put32(p, Offsets[i]);
        PutData(p, Entries[i].Name, strlen(Entries[i].Name));
        PutData(p, Entries[i].Extra, Entries[i].ExtraSize);
    }

    DWORD CentralSize = (DWORD)(p - Buffer) - Central;
    Put32(p, 0x06054b50);
    Put16(p, 0); Put16(p, 0); Put16(p, (WORD)Count); Put16(p, (WORD)Count);
    Put32(p, CentralSize); Put32(p, Central); Put16(p, 0);

    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD Written;
    BOOL Ret = WriteFile(File, Buffer, (DWORD)(p - Buffer), &Written, NULL);
    CloseHandle(File);
    return Ret && Written == (DWORD)(p - Buffer);
}

/* Returns a bit for every name the archive on disk still has in its central directory */
static DWORD ReadNames(PCWSTR Path, const TestEntry* Entries, int Count, BYTE* VersionOfLast)
{
    BYTE Buffer[4096];
    DWORD Size = 0, Found = 0;
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return 0;
    ReadFile(File, Buffer, sizeof(Buffer), &Size, NULL);
    CloseHandle(File);

    for (DWORD Offset = 0; Offset + 46 <= Size; Offset++)
    {
        DWORD Signature, Local;
        WORD NameLength;
        CopyMemory(&Signature, Buffer + Offset, sizeof(Signature));
        if (Signature != 0x02014b50)
            continue;
        CopyMemory(&NameLength, Buffer + Offset + 28, sizeof(NameLength));
        CopyMemory(&Local, Buffer + Offset + 42, sizeof(Local));
        for (int i = 0; i < Count; i++)
        {
            if (Offset + 46 + NameLength <= Size && NameLength == strlen(Entries[i].Name) &&
                !memcmp(Buffer + Offset + 46, Entries[i].Name, NameLength))
            {
                Found |= 1 << i;
                if (i == Count - 1 && Local + 6 <= Size)
                    *VersionOfLast = Buffer[Local + 4];
            }
        }
    }
    return Found;
}

static volatile LONG s_StopClicking;

/* Answers the confirmation and the error box of the delete command */
static DWORD WINAPI ClickProc(LPVOID)
{
    while (!s_StopClicking)
    {
        HWND hwnd = NULL;
        while ((hwnd = FindWindowExW(NULL, hwnd, L"#32770", NULL)) != NULL)
        {
            DWORD Process = 0;
            GetWindowThreadProcessId(hwnd, &Process);
            if (Process == GetCurrentProcessId() && IsWindowVisible(hwnd))
                PostMessageW(hwnd, WM_COMMAND, GetDlgItem(hwnd, IDYES) ? IDYES : IDOK, 0);
        }
        Sleep(100);
    }
    return 0;
}

static int CountItems(IShellFolder* pFolder)
{
    CComPtr<IEnumIDList> spEnum;
    if (pFolder->EnumObjects(NULL, SHCONTF_NONFOLDERS, &spEnum) != S_OK)
        return -1;

    int Count = 0;
    for (;;)
    {
        CComHeapPtr<ITEMID_CHILD> child;
        ULONG Fetched = 0;
        if (spEnum->Next(1, &child, &Fetched) != S_OK || Fetched != 1)
            return Count;
        Count++;
    }
}

static void DeleteFirstItem(IShellFolder* pFolder)
{
    CComPtr<IEnumIDList> spEnum;
    CComHeapPtr<ITEMID_CHILD> child;
    ULONG Fetched = 0;
    HRESULT hr = pFolder->EnumObjects(NULL, SHCONTF_NONFOLDERS, &spEnum);
    ok_hr(hr, S_OK);
    if (hr != S_OK)
        return;
    hr = spEnum->Next(1, &child, &Fetched);
    ok_hr(hr, S_OK);
    if (hr != S_OK)
        return;

    PCUITEMID_CHILD pidl = child;
    CComPtr<IContextMenu> spMenu;
    hr = pFolder->GetUIObjectOf(NULL, 1, &pidl, IID_IContextMenu, NULL, reinterpret_cast<LPVOID*>(&spMenu));
    ok_hr(hr, S_OK);
    if (hr != S_OK)
        return;

    HMENU hMenu = CreatePopupMenu();
    hr = spMenu->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
    ok(SUCCEEDED(hr), "QueryContextMenu returned 0x%lx\n", hr);

    CMINVOKECOMMANDINFO ici = { sizeof(ici) };
    ici.lpVerb = "delete";
    ici.nShow = SW_SHOWNORMAL;
    s_StopClicking = 0;
    HANDLE Thread = CreateThread(NULL, 0, ClickProc, NULL, 0, NULL);
    hr = spMenu->InvokeCommand(&ici);
    trace("delete returned 0x%lx\n", hr);
    InterlockedExchange(&s_StopClicking, 1);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    DestroyMenu(hMenu);
}

static void TestArchive(PCWSTR Path, const TestEntry* Entries, int Count, int Listed, BOOL MustDelete)
{
    BYTE Version = 0;

    ok(WriteZip(Path, Entries, Count), "Cannot write %ls\n", Path);
    {
        CComPtr<IShellFolder> spFolder;
        if (!InitializeShellFolder(Path, spFolder))
            return;
        if (Listed >= 0)
            ok_int(CountItems(spFolder), Listed);
        DeleteFirstItem(spFolder);
    }

    DWORD Found = ReadNames(Path, Entries, Count, &Version);
    DWORD All = (1 << Count) - 1;
    if (MustDelete)
    {
        /* Exactly the first entry is gone, and a small entry is copied without zip64 records */
        ok_hex(Found, All & ~1);
        ok_int(Version, 20);
    }
    else
    {
        /* Whether the delete works or not, no other entry may get lost */
        ok((Found & (All & ~1)) == (All & ~1), "Entries lost, only 0x%lx of 0x%lx left\n", Found, All);
    }
}

START_TEST(PaddedZip)
{
    HRESULT hr = CoInitialize(NULL);
    ok_hr(hr, S_OK);
    if (!SUCCEEDED(hr))
        return;

    WCHAR Temp[MAX_PATH], Path[MAX_PATH];
    GetTempPathW(_countof(Temp), Temp);

    /* Two bytes of padding after the extra records, as some archivers write them.
     * The second entry says its name is UTF-8. */
    const TestEntry Padded[] =
    {
        { "a.txt", "first", s_Padding, sizeof(s_Padding), 0 },
        { "b.txt", "second", s_Padding, sizeof(s_Padding), 0x800 },
    };
    StringCchPrintfW(Path, _countof(Path), L"%sTMPpad%u.zip", Temp, GetTickCount() & 0xffff);
    TestArchive(Path, Padded, _countof(Padded), 2, TRUE);
    DeleteFileW(Path);

    const TestEntry Short[] =
    {
        { "a.txt", "first", NULL, 0, 0 },
        { "b.txt", "second", NULL, 0, 0 },
        { "c.txt", "third", s_ShortRecord, sizeof(s_ShortRecord), 0 },
    };
    StringCchPrintfW(Path, _countof(Path), L"%sTMPsho%u.zip", Temp, GetTickCount() & 0xffff);
    TestArchive(Path, Short, _countof(Short), -1, FALSE);
    DeleteFileW(Path);

    CoUninitialize();
}

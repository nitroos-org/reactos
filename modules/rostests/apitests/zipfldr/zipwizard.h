/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Zip files built by the extraction tests, and the extraction wizard driven through them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <commctrl.h>
#include <stdio.h>

/* the paths are short and built from fixed parts */
#define swprintf _swprintf

static const GUID CLSID_RowZipFolder =
    { 0xe88dcce0, 0xb7b3, 0x11d1, { 0xa9, 0xf0, 0x00, 0xaa, 0x00, 0x60, 0xfa, 0x31 } };

#define ZIP_IDC_DIRECTORY       1001
#define ZIP_IDC_SHOW_EXTRACTED  1102

static DWORD ZipCrc(const BYTE *p, DWORD n)
{
    DWORD crc = ~0u;

    while (n--)
    {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

static void ZipPut16(BYTE *&p, WORD v) { memcpy(p, &v, sizeof(v)); p += sizeof(v); }
static void ZipPut32(BYTE *&p, DWORD v) { memcpy(p, &v, sizeof(v)); p += sizeof(v); }

/* A zip of stored entries. A name ending in '/' is a folder, every file holds its own name */
static BOOL WriteZip(PCWSTR Path, const char *const *Names, UINT Count)
{
    static BYTE Buffer[16384];
    DWORD Offsets[32];
    BYTE *p = Buffer;
    UINT i;

    for (i = 0; i < Count; i++)
    {
        WORD NameSize = (WORD)strlen(Names[i]);
        DWORD Size = (Names[i][NameSize - 1] == '/') ? 0 : NameSize;

        Offsets[i] = (DWORD)(p - Buffer);
        ZipPut32(p, 0x04034b50);
        ZipPut16(p, 20);
        ZipPut16(p, 0);
        ZipPut16(p, 0);
        ZipPut32(p, 0x21 << 16);
        ZipPut32(p, ZipCrc((const BYTE *)Names[i], Size));
        ZipPut32(p, Size);
        ZipPut32(p, Size);
        ZipPut16(p, NameSize);
        ZipPut16(p, 0);
        memcpy(p, Names[i], NameSize);
        p += NameSize;
        memcpy(p, Names[i], Size);
        p += Size;
    }

    DWORD Directory = (DWORD)(p - Buffer);
    for (i = 0; i < Count; i++)
    {
        WORD NameSize = (WORD)strlen(Names[i]);
        DWORD Size = (Names[i][NameSize - 1] == '/') ? 0 : NameSize;

        ZipPut32(p, 0x02014b50);
        ZipPut16(p, 20);
        ZipPut16(p, 20);
        ZipPut16(p, 0);
        ZipPut16(p, 0);
        ZipPut32(p, 0x21 << 16);
        ZipPut32(p, ZipCrc((const BYTE *)Names[i], Size));
        ZipPut32(p, Size);
        ZipPut32(p, Size);
        ZipPut16(p, NameSize);
        ZipPut32(p, 0); /* extra, comment */
        ZipPut32(p, 0); /* disk, internal attributes */
        ZipPut32(p, 0); /* external attributes */
        ZipPut32(p, Offsets[i]);
        memcpy(p, Names[i], NameSize);
        p += NameSize;
    }
    DWORD DirectorySize = (DWORD)(p - Buffer) - Directory;
    ZipPut32(p, 0x06054b50);
    ZipPut32(p, 0);
    ZipPut16(p, (WORD)Count);
    ZipPut16(p, (WORD)Count);
    ZipPut32(p, DirectorySize);
    ZipPut32(p, Directory);
    ZipPut16(p, 0);

    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD Written = 0;
    WriteFile(File, Buffer, (DWORD)(p - Buffer), &Written, NULL);
    CloseHandle(File);
    return Written == (DWORD)(p - Buffer);
}

static BOOL CALLBACK FindSheet(HWND hWnd, LPARAM lParam)
{
    DWORD Process;
    WCHAR Class[32];

    GetWindowThreadProcessId(hWnd, &Process);
    if (Process != GetCurrentProcessId() || !IsWindowVisible(hWnd))
        return TRUE;
    GetClassNameW(hWnd, Class, _countof(Class));
    if (wcscmp(Class, L"#32770") || !SendMessageW(hWnd, PSM_GETCURRENTPAGEHWND, 0, 0))
        return TRUE;
    *(HWND *)lParam = hWnd;
    return FALSE;
}

/* Waits for the wizard to show a page with the control */
static HWND WaitForPage(int Control, HWND *Page)
{
    for (int i = 0; i < 300; i++)
    {
        HWND Sheet = NULL;

        EnumWindows(FindSheet, (LPARAM)&Sheet);
        if (Sheet)
        {
            *Page = (HWND)SendMessageW(Sheet, PSM_GETCURRENTPAGEHWND, 0, 0);
            if (GetDlgItem(*Page, Control))
                return Sheet;
        }
        Sleep(50);
    }
    return NULL;
}

/* "Extract all" of the zip into the folder. TRUE when the wizard reached its last page */
static BOOL ExtractZip(PCWSTR Zip, PCWSTR Folder)
{
    IPersistFile *Persist = NULL;
    IContextMenu *Menu = NULL;
    HWND Sheet, Page = NULL;

    /* from the DLL itself: the class is not registered for 32-bit programs on a 64-bit system */
    typedef HRESULT (WINAPI *GETCLASSOBJECT)(REFCLSID, REFIID, void **);
    GETCLASSOBJECT GetClassObject = (GETCLASSOBJECT)GetProcAddress(LoadLibraryW(L"zipfldr.dll"), "DllGetClassObject");
    IClassFactory *Factory = NULL;
    HRESULT hr = E_FAIL;
    if (GetClassObject)
        hr = GetClassObject(CLSID_RowZipFolder, IID_IClassFactory, (void **)&Factory);
    if (hr == S_OK)
    {
        hr = Factory->CreateInstance(NULL, IID_IPersistFile, (void **)&Persist);
        Factory->Release();
    }
    ok(hr == S_OK, "no zip folder: %08lx\n", hr);
    if (hr != S_OK)
        return FALSE;
    Persist->Load(Zip, STGM_READ);
    hr = Persist->QueryInterface(IID_IContextMenu, (void **)&Menu);
    if (hr == S_OK)
    {
        CMINVOKECOMMANDINFO Command = { sizeof(Command) };
        Command.lpVerb = "extract";
        Command.nShow = SW_SHOWNORMAL;
        hr = Menu->InvokeCommand(&Command);
        Menu->Release();
    }
    Persist->Release();
    ok(hr == S_OK, "extract: %08lx\n", hr);
    if (hr != S_OK)
        return FALSE;

    Sheet = WaitForPage(ZIP_IDC_DIRECTORY, &Page);
    ok(Sheet != NULL, "no wizard\n");
    if (!Sheet)
        return FALSE;
    SetDlgItemTextW(Page, ZIP_IDC_DIRECTORY, Folder);
    PostMessageW(Sheet, PSM_PRESSBUTTON, PSBTN_NEXT, 0);

    Sheet = WaitForPage(ZIP_IDC_SHOW_EXTRACTED, &Page);
    ok(Sheet != NULL, "the extraction did not finish\n");
    if (!Sheet)
        return FALSE;
    Sleep(100);
    CheckDlgButton(Page, ZIP_IDC_SHOW_EXTRACTED, BST_UNCHECKED);
    PostMessageW(Sheet, PSM_PRESSBUTTON, PSBTN_FINISH, 0);
    for (int i = 0; i < 100 && IsWindow(Sheet); i++)
        Sleep(50);
    return TRUE;
}

/* Every file below the folder, one "\relative\path" each, in the order the file system lists them */
static void ListFiles(PCWSTR Folder, size_t RootLength, WCHAR *List, size_t ListSize)
{
    WCHAR Path[MAX_PATH];
    WIN32_FIND_DATAW Find;

    swprintf(Path, L"%s\\*", Folder);
    HANDLE Search = FindFirstFileW(Path, &Find);
    if (Search == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(Find.cFileName, L".") || !wcscmp(Find.cFileName, L".."))
            continue;
        swprintf(Path, L"%s\\%s", Folder, Find.cFileName);
        if (Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ListFiles(Path, RootLength, List, ListSize);
            RemoveDirectoryW(Path);
        }
        else
        {
            if (wcslen(List) + wcslen(Path + RootLength) + 2 < ListSize)
            {
                wcscat(List, Path + RootLength);
                wcscat(List, L";");
            }
            DeleteFileW(Path);
        }
    } while (FindNextFileW(Search, &Find));
    FindClose(Search);
}

/*
 * Extracts a zip of the names into <temp>\Folder\a\b\out and requires exactly the expected files
 * below <temp>\Folder afterwards (the zip itself aside). Everything is removed again.
 */
static void CheckExtraction(PCWSTR Folder, const char *const *Names, UINT Count, const WCHAR *const *Expected, UINT Files)
{
    WCHAR Root[MAX_PATH], Path[MAX_PATH], Zip[MAX_PATH], OldDirectory[MAX_PATH];
    static WCHAR List[4096];
    UINT i;

    GetTempPathW(MAX_PATH, Path);
    swprintf(Root, L"%s%s", Path, Folder);
    CreateDirectoryW(Root, NULL);
    swprintf(Path, L"%s\\a", Root);
    CreateDirectoryW(Path, NULL);
    swprintf(Path, L"%s\\a\\b", Root);
    CreateDirectoryW(Path, NULL);
    GetCurrentDirectoryW(MAX_PATH, OldDirectory);
    SetCurrentDirectoryW(Path); /* a drive relative name would land here, inside the test's folder */
    swprintf(Path, L"%s\\a\\b\\out", Root);
    CreateDirectoryW(Path, NULL);
    swprintf(Zip, L"%s\\in.zip", Root);
    ok(WriteZip(Zip, Names, Count), "cannot write the zip\n");

    ExtractZip(Zip, Path);

    SetCurrentDirectoryW(OldDirectory);
    DeleteFileW(Zip);
    List[0] = 0;
    ListFiles(Root, wcslen(Root), List, _countof(List));
    RemoveDirectoryW(Root);

    size_t Length = 0;
    for (i = 0; i < Files; i++)
    {
        WCHAR Entry[MAX_PATH];
        swprintf(Entry, L"\\a\\b\\out\\%s;", Expected[i]);
        ok(wcsstr(List, Entry) != NULL, "missing %s\n", wine_dbgstr_w(Entry));
        Length += wcslen(Entry);
    }
    ok(wcslen(List) == Length, "files: %s\n", wine_dbgstr_w(List));
}

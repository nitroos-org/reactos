/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HtmlHelpW: names of help files that are longer than a path, from the caller and from a help file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <ole2.h>
#include <htmlhelp.h>
#include <stdio.h>

#define NO_VALUE 0xFFFFFFFF
#define PAGE 4096

static HWND (WINAPI *s_HtmlHelpW)(HWND, LPCWSTR, UINT, DWORD_PTR);

static PUCHAR Put(PUCHAR Out, ULONGLONG Value, UINT Bytes)
{
    while (Bytes--)
    {
        *Out++ = (UCHAR)Value;
        Value >>= 8;
    }
    return Out;
}

static PUCHAR PutNumber(PUCHAR Out, UINT Value)
{
    if (Value >= 1 << 14)
        *Out++ = 0x80 | (Value >> 14);
    if (Value >= 1 << 7)
        *Out++ = 0x80 | ((Value >> 7) & 0x7F);
    *Out++ = Value & 0x7F;
    return Out;
}

static PUCHAR PutEntry(PUCHAR Out, PCSTR Name, UINT Start, UINT Length)
{
    UINT Size = strlen(Name);

    Out = PutNumber(Out, Size);
    memcpy(Out, Name, Size);
    Out = PutNumber(Out + Size, 0);
    Out = PutNumber(Out, Start);
    return PutNumber(Out, Length);
}

/* A help file without compressed contents: what it says about its table of contents, that table, and a page */
static void WriteHelpFile(PCWSTR FileName, PCSTR ContentsName, PCSTR Contents)
{
    enum { DIRECTORY = 0x78, PAGES = DIRECTORY + 0x54, DATA = PAGES + PAGE };
    static const char Page[] = "<html><head><title>t</title></head><body>p</body></html>";
    UINT NameSize = strlen(ContentsName) + 1, ContentsSize = strlen(Contents), SystemSize = 4 + 4 + NameSize;
    UINT Size = DATA + SystemSize + ContentsSize + sizeof(Page);
    PUCHAR File, Out;
    HANDLE Handle;
    DWORD Written;

    File = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    memcpy(File, "ITSF", 4);
    Out = Put(File + 4, 3, 4);
    Out = Put(Out, 0x60, 4);
    Put(Out, 1, 4);
    Out = Put(File + 0x38, 0x60, 8);
    Out = Put(Out, 0x18, 8);
    Out = Put(Out, DIRECTORY, 8);
    Out = Put(Out, 0x54 + PAGE, 8);
    Put(Out, DATA, 8);
    memcpy(File + DIRECTORY, "ITSP", 4);
    Out = Put(File + DIRECTORY + 4, 1, 4);
    Out = Put(Out, 0x54, 4);
    Out = Put(Out, 10, 4);
    Out = Put(Out, PAGE, 4);
    Out = Put(Out, 2, 4);
    Out = Put(Out, 1, 4);
    Out = Put(Out, NO_VALUE, 4);
    Out = Put(Out, 0, 8);
    Put(Out, NO_VALUE, 4);
    memcpy(File + PAGES, "PMGL", 4);
    Put(File + PAGES + 12, NO_VALUE, 4);
    Put(File + PAGES + 16, NO_VALUE, 4);
    Out = PutEntry(File + PAGES + 20, "/", 0, 0);
    Out = PutEntry(Out, "/#SYSTEM", 0, SystemSize);
    Out = PutEntry(Out, "/p.htm", SystemSize + ContentsSize, sizeof(Page) - 1);
    Out = PutEntry(Out, "/t.hhc", SystemSize, ContentsSize);
    Put(File + PAGES + 4, File + DATA - Out, 4);
    Out = Put(File + DATA, 3, 4);
    Out = Put(Out, 0, 2);
    Out = Put(Out, NameSize, 2);
    memcpy(Out, ContentsName, NameSize);
    memcpy(Out + NameSize, Contents, ContentsSize);
    memcpy(Out + NameSize + ContentsSize, Page, sizeof(Page));

    Handle = CreateFileW(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    ok(WriteFile(Handle, File, Size, &Written, NULL) && Written == Size, "WriteFile failed %lu\n", GetLastError());
    CloseHandle(Handle);
    HeapFree(GetProcessHeap(), 0, File);
}

static BOOL CALLBACK FindTree(HWND Window, LPARAM Param)
{
    WCHAR Class[32];

    if (GetClassNameW(Window, Class, _countof(Class)) && !wcsicmp(Class, L"SysTreeView32") &&
        SendMessageW(Window, 0x1105 /* TVM_GETCOUNT */, 0, 0))
        *(PINT)Param += SendMessageW(Window, 0x1105, 0, 0);
    return TRUE;
}

/* Entries: what the table of contents shows */
static void ShowHelpFile(int Line, PCWSTR FileName, PCSTR ContentsName, PCSTR Contents, INT Entries)
{
    HWND Window;
    INT Count = 0;

    WriteHelpFile(FileName, ContentsName, Contents);
    Window = s_HtmlHelpW(NULL, FileName, HH_DISPLAY_TOPIC, (DWORD_PTR)L"p.htm");
    ok_(__FILE__, Line)(Window != NULL, "no window\n");
    if (Window)
    {
        EnumChildWindows(Window, FindTree, (LPARAM)&Count);
        ok_(__FILE__, Line)(Count == Entries, "%d entries\n", Count);
        s_HtmlHelpW(NULL, NULL, HH_CLOSE_ALL, 0);
    }
    ok_(__FILE__, Line)(DeleteFileW(FileName), "DeleteFileW failed %lu\n", GetLastError());
}

static void TestCallerNames(void)
{
    static const UINT Lengths[] = { 1, 200, 240, 246, 247, 248, 255, 258, 259, 260, 261, 300, 5000, 32000 };
    static WCHAR Name[32768 + 16];
    UINT i, k;

    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("%u characters", Lengths[i]);
        for (k = 0; k < Lengths[i]; k++)
            Name[k] = L'a';
        Name[Lengths[i]] = 0;
        ok(s_HtmlHelpW(NULL, Name, HH_DISPLAY_TOPIC, 0) == NULL, "a window\n");
        ok(s_HtmlHelpW(NULL, Name, HH_HELP_CONTEXT, 1) == NULL, "a window\n");
        wcscpy(Name + Lengths[i], L"::/p.htm>w");
        ok(s_HtmlHelpW(NULL, Name, HH_DISPLAY_TOPIC, 0) == NULL, "a window\n");
        winetest_pop_context();
    }
}

static void TestFileNames(void)
{
    static const UINT Lengths[] = { 1, 200, 255, 258, 259, 260, 261, 300, 5000, 60000 };
    static CHAR Text[70000], Name[65536];
    static const char Item[] = "<ul><li><object type=\"text/sitemap\"><param name=\"Name\" value=\"n\"><param name=\"Local\" value=\"%s\"></object></ul>";
    WCHAR FileName[MAX_PATH], Path[MAX_PATH];
    CHAR FileNameA[MAX_PATH], *Base;
    UINT i;

    GetTempPathW(_countof(Path), Path);
    wsprintfW(FileName, L"%shh%lu.chm", Path, GetCurrentProcessId());
    WideCharToMultiByte(CP_ACP, 0, FileName, -1, FileNameA, sizeof(FileNameA), NULL, NULL);
    Base = strrchr(FileNameA, '\\') + 1;

    /* The table of contents in the file itself, by three names */
    sprintf(Text, Item, "p.htm");
    ShowHelpFile(__LINE__, FileName, "t.hhc", Text, 1);
    sprintf(Name, "%s::/t.hhc", Base);
    ShowHelpFile(__LINE__, FileName, Name, Text, 1);
    sprintf(Name, "ms-its:%s::/t.hhc", FileNameA);
    ShowHelpFile(__LINE__, FileName, Name, Text, 1);

    /* In a file that is not there */
    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("%u characters", Lengths[i]);
        memset(Name, 'a', Lengths[i]);
        strcpy(Name + Lengths[i], "::/t.hhc");
        ShowHelpFile(__LINE__, FileName, Name, Text, 0);
        winetest_pop_context();
    }

    /* A page in such a file: the entry is there */
    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("%u characters", Lengths[i]);
        memset(Name, 'a', Lengths[i]);
        strcpy(Name + Lengths[i], "::/p.htm");
        sprintf(Text, Item, Name);
        ShowHelpFile(__LINE__, FileName, "t.hhc", Text, 1);
        winetest_pop_context();
    }

    /* The two colons are not in the value */
    ShowHelpFile(__LINE__, FileName, "t.hhc",
                 "<ul><li><object type=\"text/sitemap\"><param name=\"Name\" value=\"n\"><param name=\"Local\" value=\"p\" x=\"a::&b\"></object></ul>", 1);
}

START_TEST(LongPaths)
{
    HMODULE Module;
    HRESULT hr;

    hr = OleInitialize(NULL);
    ok(SUCCEEDED(hr), "OleInitialize returned 0x%lx\n", hr);
    Module = LoadLibraryW(L"hhctrl.ocx");
    s_HtmlHelpW = Module ? (PVOID)GetProcAddress(Module, "HtmlHelpW") : NULL;
    ok(s_HtmlHelpW != NULL, "no HtmlHelpW\n");
    if (s_HtmlHelpW)
    {
        TestCallerNames();
        TestFileNames();
    }
    OleUninitialize();
}

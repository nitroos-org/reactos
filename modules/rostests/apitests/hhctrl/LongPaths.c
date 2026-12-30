/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HtmlHelpW: names of help files and pages that are too long, from the caller and from a help file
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
static int (WINAPI *s_doWinMain)(HINSTANCE, LPSTR);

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

/*
 * A help file without compressed contents: what it says about its table of contents and its first page,
 * that table, the page for the context number 1, and a page
 */
static void WriteHelpFile(PCWSTR FileName, PCSTR ContentsName, PCSTR Contents, PCSTR Topic, PCSTR Alias)
{
    enum { DIRECTORY = 0x78, PAGES = DIRECTORY + 0x54, DATA = PAGES + PAGE };
    static const char Page[] = "<html><head><title>t</title></head><body>p</body></html>";
    UINT NameSize = strlen(ContentsName) + 1, ContentsSize = strlen(Contents), SystemSize = 4 + 4 + NameSize;
    UINT TopicSize = Topic ? strlen(Topic) + 1 : 0, AliasSize = Alias ? strlen(Alias) + 1 : 0;
    UINT Table, TableSize = 12, Size;
    PUCHAR File, Out;
    HANDLE Handle;
    DWORD Written;

    if (Topic)
        SystemSize += 4 + TopicSize;
    Table = SystemSize + ContentsSize + sizeof(Page);
    Size = DATA + Table + TableSize + AliasSize;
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
    if (Alias)
    {
        Out = PutEntry(Out, "/#IVB", Table, TableSize);
        Out = PutEntry(Out, "/#STRINGS", Table + TableSize, AliasSize);
    }
    Out = PutEntry(Out, "/#SYSTEM", 0, SystemSize);
    Out = PutEntry(Out, "/p.htm", SystemSize + ContentsSize, sizeof(Page) - 1);
    Out = PutEntry(Out, "/t.hhc", SystemSize, ContentsSize);
    Put(File + PAGES + 4, File + DATA - Out, 4);
    Out = Put(File + DATA, 3, 4);
    Out = Put(Out, 0, 2);
    Out = Put(Out, NameSize, 2);
    memcpy(Out, ContentsName, NameSize);
    Out += NameSize;
    if (Topic)
    {
        Out = Put(Out, 2, 2);
        Out = Put(Out, TopicSize, 2);
        memcpy(Out, Topic, TopicSize);
        Out += TopicSize;
    }
    memcpy(Out, Contents, ContentsSize);
    memcpy(Out + ContentsSize, Page, sizeof(Page));
    Out = Put(File + DATA + Table, 8, 4);
    Out = Put(Out, 1, 4);
    Out = Put(Out, 0, 4);
    if (Alias)
        memcpy(Out, Alias, AliasSize);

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

    WriteHelpFile(FileName, ContentsName, Contents, NULL, NULL);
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

static void DrainMessages(void)
{
    MSG Message;

    while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
}

static BOOL CALLBACK SelectEntry(HWND Window, LPARAM Param)
{
    WCHAR Class[32];
    LRESULT Item;

    if (GetClassNameW(Window, Class, _countof(Class)) && !wcsicmp(Class, L"SysTreeView32") &&
        (Item = SendMessageW(Window, 0x110A /* TVM_GETNEXTITEM */, 0 /* TVGN_ROOT */, 0)))
    {
        SendMessageW(Window, 0x110B /* TVM_SELECTITEM */, 9 /* TVGN_CARET */, 0);
        SendMessageW(Window, 0x110B, 9, Item);
        *(PINT)Param += SendMessageW(Window, 0x110A, 9, 0) == Item;
    }
    return TRUE;
}

static void TestPageNames(void)
{
    static const char Item[] = "<ul><li><object type=\"text/sitemap\"><param name=\"Name\" value=\"n\"><param name=\"Local\" value=\"%s\"></object></ul>";
    static CHAR Text[70000], Name[65536];
    WCHAR FileName[MAX_PATH], Path[MAX_PATH];
    UINT Lengths[] = { 1, 200, 1500, 0, 0, 2083, 2084, 2085, 4000, 4095, 20000, 60000 }, i;
    HWND Window;
    INT Count;

    GetTempPathW(_countof(Path), Path);
    wsprintfW(FileName, L"%shp%lu.chm", Path, GetCurrentProcessId());
    /* The longest name that makes a URL of 2083 characters, and one more */
    Lengths[3] = 2083 - strlen("mk:@MSITStore:") - wcslen(FileName) - strlen("::/");
    Lengths[4] = Lengths[3] + 1;

    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("%u characters", Lengths[i]);
        memset(Name, 'a', Lengths[i]);
        Name[Lengths[i]] = 0;
        sprintf(Text, Item, Name);

        /* The first page of the file */
        WriteHelpFile(FileName, "t.hhc", Text, Name, NULL);
        Window = s_HtmlHelpW(NULL, FileName, HH_DISPLAY_TOPIC, 0);
        ok((Window != NULL) == (Lengths[i] <= Lengths[3]), "window %p\n", Window);
        DrainMessages();
        if (Window)
            s_HtmlHelpW(NULL, NULL, HH_CLOSE_ALL, 0);

        /* An entry of the table of contents */
        Window = s_HtmlHelpW(NULL, FileName, HH_DISPLAY_TOPIC, (DWORD_PTR)L"p.htm");
        ok(Window != NULL, "no window\n");
        if (Window)
        {
            Count = 0;
            EnumChildWindows(Window, SelectEntry, (LPARAM)&Count);
            ok(Count == 1, "%d entries\n", Count);
            DrainMessages();
            ok(IsWindow(Window), "the window is gone\n");
            s_HtmlHelpW(NULL, NULL, HH_CLOSE_ALL, 0);
        }

        /* The page of a context number; these names are in blocks of 4096 */
        if (Lengths[i] < 4096)
        {
            WriteHelpFile(FileName, "t.hhc", Text, "p.htm", Name);
            Window = s_HtmlHelpW(NULL, FileName, HH_HELP_CONTEXT, 1);
            ok(Window != NULL, "no window\n");
            DrainMessages();
            if (Window)
                s_HtmlHelpW(NULL, NULL, HH_CLOSE_ALL, 0);
        }
        ok(DeleteFileW(FileName), "DeleteFileW failed %lu\n", GetLastError());
        winetest_pop_context();
    }
}

static void TestCommandLine(void)
{
    static const UINT Lengths[] = { 1, 9, 10, 11, 100, 5000 };
    static CHAR Line[6000];
    UINT i;

    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("%u digits", Lengths[i]);
        strcpy(Line, "-mapid ");
        memset(Line + 7, '1', Lengths[i]);
        strcpy(Line + 7 + Lengths[i], " C:\\not\\there.chm");
        ok(s_doWinMain(GetModuleHandleW(NULL), Line) == 0, "not 0\n");
        winetest_pop_context();
    }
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
        TestPageNames();
        s_doWinMain = (PVOID)GetProcAddress(Module, "doWinMain");
        ok(s_doWinMain != NULL, "no doWinMain\n");
        if (s_doWinMain)
            TestCommandLine();
    }
    OleUninitialize();
}

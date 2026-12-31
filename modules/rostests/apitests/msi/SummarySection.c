/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test how the summary information stream of a database file is loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <objbase.h>
#include <msi.h>
#include <msiquery.h>

#define SECTION_AT 48
#define TITLE      2
#define PAGECOUNT  14

typedef struct
{
    DWORD cbSection;
    DWORD cProperties;
    DWORD TitleId, TitleOffset;
    DWORD PageId, PageOffset;
    DWORD TitleType, TitleLength;
    char Title[8];
    DWORD PageType, PageValue;
} SECTION;

/* A database whose summary information stream has this section, and Extra bytes behind it */
static BOOL MakeFile(LPCWSTR Path, const SECTION *Section, DWORD SectionBytes)
{
    static const WCHAR StreamName[] = L"\5SummaryInformation";
    static const GUID FormatId = { 0xF29F85E0, 0x4FF9, 0x1068, { 0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9 } };
    BYTE Data[256] = { 0 };
    MSIHANDLE Database;
    IStorage *Storage;
    IStream *Stream;
    ULONG Written = 0;
    UINT r;

    DeleteFileW(Path);
    if (MsiOpenDatabaseW(Path, (LPCWSTR)MSIDBOPEN_CREATE, &Database) != ERROR_SUCCESS)
        return FALSE;
    r = MsiDatabaseCommit(Database);
    MsiCloseHandle(Database);
    if (r != ERROR_SUCCESS)
        return FALSE;

    Data[0] = 0xFE;
    Data[1] = 0xFF;
    memcpy(Data + 28, &FormatId, sizeof(FormatId));
    Data[44] = SECTION_AT;
    memcpy(Data + SECTION_AT, Section, sizeof(*Section));

    if (FAILED(StgOpenStorage(Path, NULL, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, NULL, 0, &Storage)))
        return FALSE;
    r = 0;
    if (SUCCEEDED(IStorage_CreateStream(Storage, StreamName, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                        &Stream)))
    {
        r = SUCCEEDED(IStream_Write(Stream, Data, SECTION_AT + SectionBytes, &Written)) &&
            Written == SECTION_AT + SectionBytes;
        IStream_Release(Stream);
    }
    IStorage_Commit(Storage, STGC_DEFAULT);
    IStorage_Release(Storage);
    return r;
}

static void Init(SECTION *Section)
{
    SECTION s = { sizeof(SECTION), 2, TITLE, 24, PAGECOUNT, 40, VT_LPSTR, 6, "title", VT_I4, 200 };

    *Section = s;
}

static UINT GetType(MSIHANDLE Info, UINT Property, INT *Value, char *Text)
{
    UINT Type = 0xdead;
    DWORD Length = 16;
    FILETIME Time;

    Text[0] = 0;
    *Value = 0;
    MsiSummaryInfoGetPropertyA(Info, Property, &Type, Value, &Time, Text, &Length);
    return Type;
}

/* Opens the file's summary information and compares what it holds */
static void Check(int Line, LPCWSTR Path, const SECTION *Section, DWORD SectionBytes, UINT TitleType, UINT PageType)
{
    MSIHANDLE Info = 0;
    UINT r, Type;
    INT Value;
    char Text[16];

    ok_(__FILE__, Line)(MakeFile(Path, Section, SectionBytes), "cannot make the file\n");
    r = MsiGetSummaryInformationW(0, Path, 0, &Info);
    ok_(__FILE__, Line)(r == ERROR_SUCCESS, "got %u\n", r);
    if (r != ERROR_SUCCESS)
        return;

    Type = GetType(Info, TITLE, &Value, Text);
    ok_(__FILE__, Line)(Type == TitleType, "title: type %u\n", Type);
    if (TitleType == VT_LPSTR)
        ok_(__FILE__, Line)(!strcmp(Text, "title"), "title: '%s'\n", Text);
    Type = GetType(Info, PAGECOUNT, &Value, Text);
    ok_(__FILE__, Line)(Type == PageType, "page count: type %u\n", Type);
    if (PageType == VT_I4)
        ok_(__FILE__, Line)(Value == 200, "page count: %d\n", Value);
    MsiCloseHandle(Info);
}

START_TEST(SummarySection)
{
    static const DWORD Refused[] = { 0, 1, 4, 7, sizeof(SECTION) + 1, 0x10000, 0x80000000, 0xFFFFFFF8, 0xFFFFFFFF };
    WCHAR Temp[MAX_PATH], Path[MAX_PATH];
    SECTION Section;
    UINT i;

    GetTempPathW(MAX_PATH, Temp);
    GetTempFileNameW(Temp, L"sum", 0, Path);
    CoInitialize(NULL);

    /* Well formed: exactly as long as the section says, and with bytes behind it */
    Init(&Section);
    Check(__LINE__, Path, &Section, sizeof(Section), VT_LPSTR, VT_I4);
    Check(__LINE__, Path, &Section, sizeof(Section) + 64, VT_LPSTR, VT_I4);

    /* A section size below the header, or above what the stream holds: no property is read */
    for (i = 0; i < ARRAYSIZE(Refused); i++)
    {
        Init(&Section);
        Section.cbSection = Refused[i];
        winetest_push_context("size %#lx", Refused[i]);
        Check(__LINE__, Path, &Section, sizeof(Section), VT_EMPTY, VT_EMPTY);
        winetest_pop_context();
    }

    /* A section that is a header only, whatever number of properties it announces */
    Init(&Section);
    Section.cbSection = 8;
    Section.cProperties = 0;
    Check(__LINE__, Path, &Section, 8, VT_EMPTY, VT_EMPTY);
    Section.cProperties = 20;
    Check(__LINE__, Path, &Section, sizeof(Section), VT_EMPTY, VT_EMPTY);

    /* A type that is not read, and a value that does not convert, leave the property empty */
    Init(&Section);
    Section.TitleType = 0x55;
    Check(__LINE__, Path, &Section, sizeof(Section), VT_EMPTY, VT_I4);
    Init(&Section);
    Section.PageOffset = 24; /* the text "title" where a number belongs */
    Check(__LINE__, Path, &Section, sizeof(Section), VT_LPSTR, VT_EMPTY);

    CoUninitialize();
    DeleteFileW(Path);
}

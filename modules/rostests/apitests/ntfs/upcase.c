/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: names that differ only in case collide when the file system's $UpCase table maps them to the
 *              same upper-case characters (create, open, rename), and names that the table does not map do not
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The pairs are taken from the tree's own case table (media/nls/l_intl_upcase.h, the upper-case table of l_intl.nls),
 * which the formatter writes as $UpCase: a pair collides when both characters have the same upper-case character in it.
 */

#include "precomp.h"

#define UC_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

typedef struct _UC_PAIR
{
    WCHAR Low;
    WCHAR Other;
    BOOLEAN Collide;
} UC_PAIR;

/* Name = Prefix + one character + ".txt" */
static VOID PairName(PWSTR Out, PCWSTR Dir, WCHAR Ch)
{
    _snwprintf(Out, MAX_PATH, L"%ls\\uc%lc.txt", Dir, Ch);
}

static BOOLEAN MakeFile(PCWSTR Path, DWORD Disposition, PDWORD Error)
{
    HANDLE Handle;

    Handle = CreateFileW(Path, GENERIC_WRITE, UC_SHARE, NULL, Disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    *Error = GetLastError();
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(Handle);
    return TRUE;
}

static BOOLEAN NameInDirectory(PCWSTR Dir, PCWSTR Name)
{
    WIN32_FIND_DATAW Data;
    WCHAR Pattern[MAX_PATH];
    HANDLE Find;
    BOOLEAN Found = FALSE;

    _snwprintf(Pattern, MAX_PATH, L"%ls\\*", Dir);
    Find = FindFirstFileW(Pattern, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        if (!wcscmp(Data.cFileName, Name))
            Found = TRUE;
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
    return Found;
}

START_TEST(NtfsUpcaseNames)
{
    static const UC_PAIR Pairs[] =
    {
        { 0x00E9, 0x00C9, TRUE },   /* e acute: Latin-1 */
        { 0x00FF, 0x0178, TRUE },   /* y diaeresis: its upper-case form is outside the Latin-1 block */
        { 0x03B1, 0x0391, TRUE },   /* Greek alpha */
        { 0x03C3, 0x03A3, TRUE },   /* Greek sigma */
        { 0x0431, 0x0411, TRUE },   /* Cyrillic be */
        { 0x0451, 0x0401, TRUE },   /* Cyrillic io */
        { 0x0561, 0x0531, TRUE },   /* Armenian ayb */
        { 0x1E01, 0x1E00, TRUE },   /* Latin extended additional */
        { 0x24D0, 0x24B6, TRUE },   /* circled a */
        { 0xFF41, 0xFF21, TRUE },   /* full-width a */
        { 0x0131, L'I',   FALSE },  /* dotless i: no upper-case mapping in the table */
        { 0x017F, L'S',   FALSE },  /* long s */
        { 0x03C2, 0x03A3, FALSE },  /* final sigma */
        { 0x00B5, 0x039C, FALSE },  /* micro sign */
    };
    WCHAR Dir[MAX_PATH], Low[MAX_PATH], Other[MAX_PATH], Third[MAX_PATH];
    DWORD Error;
    ULONG i;

    if (!NtInit("NtfsUpcaseNames"))
        return;
    wcsncpy(Dir, NtTestDir(), MAX_PATH - 1);
    Dir[MAX_PATH - 1] = UNICODE_NULL;

    for (i = 0; i < RTL_NUMBER_OF(Pairs); i++)
    {
        WCHAR Name[16];
        BOOL Moved;

        PairName(Low, Dir, Pairs[i].Low);
        PairName(Other, Dir, Pairs[i].Other);
        PairName(Third, Dir, L'#');

        /* create */
        ok(MakeFile(Low, CREATE_NEW, &Error), "U+%04X: creating the first name failed %lu\n", Pairs[i].Low, Error);
        if (Pairs[i].Collide)
        {
            ok(!MakeFile(Other, CREATE_NEW, &Error) && Error == ERROR_FILE_EXISTS,
               "U+%04X / U+%04X: creating the case variant: error %lu, expected %u\n",
               Pairs[i].Low, Pairs[i].Other, Error, ERROR_FILE_EXISTS);
        }
        else
        {
            ok(MakeFile(Other, CREATE_NEW, &Error), "U+%04X / U+%04X: the names are different, creating the second failed %lu\n",
               Pairs[i].Low, Pairs[i].Other, Error);
            DeleteFileW(Other);
        }

        /* open */
        if (Pairs[i].Collide)
        {
            ok(MakeFile(Other, OPEN_EXISTING, &Error), "U+%04X / U+%04X: opening the case variant failed %lu\n",
               Pairs[i].Low, Pairs[i].Other, Error);
        }
        else
        {
            ok(!MakeFile(Other, OPEN_EXISTING, &Error) && Error == ERROR_FILE_NOT_FOUND,
               "U+%04X / U+%04X: opening the different name: error %lu, expected %u\n",
               Pairs[i].Low, Pairs[i].Other, Error, ERROR_FILE_NOT_FOUND);
        }

        /* rename: another file onto the name (a case variant of an existing name exists) */
        ok(MakeFile(Third, CREATE_NEW, &Error), "creating the third file failed %lu\n", Error);
        Moved = MoveFileW(Third, Other);
        Error = GetLastError();
        if (Pairs[i].Collide)
        {
            ok(!Moved && Error == ERROR_ALREADY_EXISTS, "U+%04X / U+%04X: renaming onto the case variant: %d, error %lu\n",
               Pairs[i].Low, Pairs[i].Other, Moved, Error);
        }
        else
        {
            ok(Moved, "U+%04X / U+%04X: renaming onto the different name failed %lu\n", Pairs[i].Low, Pairs[i].Other, Error);
            DeleteFileW(Other);
        }
        DeleteFileW(Third);

        /* a case-only rename of the file itself works and the directory shows the new spelling */
        if (Pairs[i].Collide)
        {
            Moved = MoveFileW(Low, Other);
            ok(Moved, "U+%04X / U+%04X: case-only rename failed %lu\n", Pairs[i].Low, Pairs[i].Other, GetLastError());
            _snwprintf(Name, RTL_NUMBER_OF(Name), L"uc%lc.txt", Pairs[i].Other);
            ok(NameInDirectory(Dir, Name), "U+%04X: the directory does not show the new spelling\n", Pairs[i].Other);
            DeleteFileW(Other);
        }
        DeleteFileW(Low);
    }
}

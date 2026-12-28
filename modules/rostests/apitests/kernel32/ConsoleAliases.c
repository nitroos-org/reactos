/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console aliases: add, get, list and delete with ANSI and Unicode strings
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winuser.h>

#define BIG_CHARS   16000   /* the target of one big alias */
#define BIG_COUNT   200     /* more of them than a console takes */

typedef struct
{
    ULONG Complete;
    ULONG Added;                /* big aliases until the first add that failed */
    ULONG Error;                /* of that add */
    ULONG Length[2];            /* of the aliases, before and after that add */
    ULONG ExesLength[2];        /* of the program names, before and after an add for a new program */
    BOOL NewProgram, FirstIntact, FailedListed;
    BOOL ReplacedBig, AddedSmall, ReplacedSmall, SmallIntact;
    BOOL OtherConsole;
    BOOL Deleted, AddedAgain, AddedOneMore;
    BOOL AllDeleted, AddedAtEnd;
} FILL_REPORT;

static WCHAR BigTarget[BIG_CHARS + 1], BigRead[BIG_CHARS + 1];

/* A program with a new console of its own, which is not shown */
static DWORD RunInNewConsole(PCSTR Arguments)
{
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    CHAR Path[MAX_PATH], Command[MAX_PATH + 100];
    DWORD Exit = 0xdeadbeef;

    GetModuleFileNameA(NULL, Path, sizeof(Path));
    sprintf(Command, "\"%s\" ConsoleAliases %s", Path, Arguments);
    Si.dwFlags = STARTF_USESHOWWINDOW;
    Si.wShowWindow = SW_HIDE;
    if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &Si, &Pi))
        return Exit;
    if (WaitForSingleObject(Pi.hProcess, 30000) != WAIT_OBJECT_0)
    {
        TerminateProcess(Pi.hProcess, 99);
        WaitForSingleObject(Pi.hProcess, 5000);
    }
    GetExitCodeProcess(Pi.hProcess, &Exit);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    return Exit;
}

static BOOL AddBig(ULONG Number, BOOL Delete)
{
    WCHAR Name[16];

    StringCchPrintfW(Name, _countof(Name), L"big%lu", Number);
    SetLastError(0xdeadbeef);
    return AddConsoleAliasW(Name, Delete ? NULL : BigTarget, (LPWSTR)L"aliasfill.exe");
}

/* Fills the console of this process with aliases */
static VOID FillConsole(PCSTR Name)
{
    static WCHAR Exe[] = L"aliasfill.exe";
    HANDLE Mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, Name);
    FILL_REPORT *Data;
    WCHAR Failed[16];
    ULONG i;

    if (!Mapping) ExitProcess(90);
    Data = MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(*Data));
    if (!Data) ExitProcess(91);

    for (i = 0; i < BIG_COUNT; ++i)
    {
        Data->Length[0] = GetConsoleAliasesLengthW(Exe);
        if (!AddBig(i, FALSE))
        {
            Data->Error = GetLastError();
            break;
        }
    }
    Data->Added = i;
    Data->Length[1] = GetConsoleAliasesLengthW(Exe);
    if (i != 0 && i != BIG_COUNT)
    {
        StringCchPrintfW(Failed, _countof(Failed), L"big%lu", i);
        Data->FailedListed = GetConsoleAliasW(Failed, BigRead, sizeof(BigRead), Exe) != 0;
        ZeroMemory(BigRead, sizeof(BigRead));
        Data->FirstIntact = GetConsoleAliasW((LPWSTR)L"big0", BigRead, sizeof(BigRead), Exe) &&
                            !wcscmp(BigRead, BigTarget);

        /* An alias that does not fit does not leave the name of its program either */
        Data->ExesLength[0] = GetConsoleAliasExesLengthW();
        Data->NewProgram = AddConsoleAliasW((LPWSTR)L"big", BigTarget, (LPWSTR)L"aliasfill2.exe");
        Data->ExesLength[1] = GetConsoleAliasExesLengthW();

        /* An alias of a name that is there takes the place of the old one: the same size fits, a bigger one does not */
        Data->ReplacedBig = AddBig(0, FALSE);
        Data->AddedSmall = AddConsoleAliasW((LPWSTR)L"small", (LPWSTR)L"x", Exe);
        Data->ReplacedSmall = AddConsoleAliasW((LPWSTR)L"small", BigTarget, Exe);
        ZeroMemory(BigRead, sizeof(BigRead));
        Data->SmallIntact = GetConsoleAliasW((LPWSTR)L"small", BigRead, sizeof(BigRead), Exe) && !wcscmp(BigRead, L"x");
        AddConsoleAliasW((LPWSTR)L"small", NULL, Exe);

        Data->OtherConsole = RunInNewConsole("other") == 1;

        Data->Deleted = AddBig(0, TRUE);
        Data->AddedAgain = AddBig(i, FALSE);
        Data->AddedOneMore = AddBig(i + 1, FALSE);

        Data->AllDeleted = TRUE;
        for (i = 1; i <= Data->Added; ++i)
            Data->AllDeleted &= AddBig(i, TRUE);
        Data->AddedAtEnd = AddBig(0, FALSE);
    }
    Data->Complete = 1;
    ExitProcess(0);
}

/*
 * The aliases of a console take a limited number of bytes: an add over it fails and changes nothing.
 * The limit is ours. Windows 10 takes 10000 short aliases and 100 programs (measured), and so must we.
 */
static VOID TestLimit(VOID)
{
    CHAR Name[64], Arguments[80];
    FILL_REPORT *Data = NULL;
    HANDLE Mapping;
    DWORD Exit;

    if (!is_reactos())
    {
        skip("No limit is known\n");
        return;
    }
    sprintf(Name, "ConsoleAliases-%lu", GetCurrentProcessId());
    Mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(*Data), Name);
    if (Mapping) Data = MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(*Data));
    if (!Data)
    {
        skip("No shared memory: %lu\n", GetLastError());
        if (Mapping) CloseHandle(Mapping);
        return;
    }
    sprintf(Arguments, "fill %s", Name);
    Exit = RunInNewConsole(Arguments);
    ok(Exit == 0 && Data->Complete, "the program that fills its console ended with %lu\n", Exit);
    if (Data->Complete)
    {
        ok(Data->Added >= 16, "only %lu aliases of %u characters fit\n", Data->Added, BIG_CHARS);
        ok(Data->Added < BIG_COUNT, "a console takes %lu aliases of %u characters\n", Data->Added, BIG_CHARS);
    }
    if (Data->Complete && Data->Added != 0 && Data->Added < BIG_COUNT)
    {
        ok(Data->Error == ERROR_NOT_ENOUGH_MEMORY, "the add that does not fit: error %lu\n", Data->Error);
        ok(Data->Length[0] == Data->Length[1] && !Data->FailedListed,
           "the add that does not fit changed the list: length %lu, then %lu, listed %d\n",
           Data->Length[0], Data->Length[1], Data->FailedListed);
        ok(Data->FirstIntact, "the first alias is not what it was\n");
        ok(!Data->NewProgram && Data->ExesLength[0] == Data->ExesLength[1],
           "an alias of another program that does not fit: %d, length of the names %lu, then %lu\n",
           Data->NewProgram, Data->ExesLength[0], Data->ExesLength[1]);
        ok(Data->ReplacedBig, "an alias cannot be replaced by one of the same size\n");
        ok(Data->AddedSmall && !Data->ReplacedSmall && Data->SmallIntact,
           "a small alias, then a big one of its name that does not fit: added %d, replaced %d, still there %d\n",
           Data->AddedSmall, Data->ReplacedSmall, Data->SmallIntact);
        ok(Data->OtherConsole, "a second console does not take an alias\n");
        ok(Data->Deleted && Data->AddedAgain, "no alias fits after one was deleted (%d, %d)\n", Data->Deleted, Data->AddedAgain);
        ok(!Data->AddedOneMore, "two aliases fit after one was deleted\n");
        ok(Data->AllDeleted && Data->AddedAtEnd, "no alias fits after all were deleted (%d, %d)\n",
           Data->AllDeleted, Data->AddedAtEnd);
    }
    UnmapViewOfFile(Data);
    CloseHandle(Mapping);
}

START_TEST(ConsoleAliases)
{
    static const WCHAR ExeW[] = L"aliastest.exe";
    static const CHAR ExeA[] = "aliastest.exe";
    WCHAR BufW[128];
    CHAR BufA[128];
    DWORD Ret, Len;
    BOOL Ok;
    CHAR **Argv;
    int Argc = winetest_get_mainargs(&Argv);
    ULONG i;

    for (i = 0; i < BIG_CHARS; ++i)
        BigTarget[i] = L'a' + i % 26;
    if (Argc >= 4 && !strcmp(Argv[2], "fill"))
        FillConsole(Argv[3]);
    if (Argc >= 3 && !strcmp(Argv[2], "other"))
        ExitProcess(AddBig(0, FALSE) ? 1 : 2);

    /* Unicode: add, get */
    Ok = AddConsoleAliasW((LPWSTR)L"ls", (LPWSTR)L"dir", (LPWSTR)ExeW);
    if (!Ok)
    {
        skip("AddConsoleAliasW failed with %lu\n", GetLastError());
        return;
    }
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)L"ls", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret != 0, "GetConsoleAliasW failed: %lu\n", GetLastError());
    ok(!wcscmp(BufW, L"dir"), "GetConsoleAliasW returned '%ls'\n", BufW);

    /* ANSI: add, get */
    Ok = AddConsoleAliasA((LPSTR)"ll", (LPSTR)"dir /w", (LPSTR)ExeA);
    ok(Ok, "AddConsoleAliasA failed: %lu\n", GetLastError());
    ZeroMemory(BufA, sizeof(BufA));
    Ret = GetConsoleAliasA((LPSTR)"ll", BufA, sizeof(BufA), (LPSTR)ExeA);
    ok(Ret != 0, "GetConsoleAliasA failed: %lu\n", GetLastError());
    ok(!strcmp(BufA, "dir /w"), "GetConsoleAliasA returned '%s'\n", BufA);

    /* The same alias can be read in the other character set */
    ZeroMemory(BufW, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)L"ll", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret != 0 && !wcscmp(BufW, L"dir /w"), "GetConsoleAliasW(ll) returned %lu '%ls'\n", Ret, BufW);

    /* The list holds both, in Unicode */
    Len = GetConsoleAliasesLengthW((LPWSTR)ExeW);
    ok(Len != 0, "GetConsoleAliasesLengthW returned 0: %lu\n", GetLastError());
    if (Len != 0 && Len <= sizeof(BufW))
    {
        ZeroMemory(BufW, sizeof(BufW));
        Ret = GetConsoleAliasesW(BufW, sizeof(BufW), (LPWSTR)ExeW);
        ok(Ret != 0, "GetConsoleAliasesW failed: %lu\n", GetLastError());
        {
            /* The list is a series of "name=target" strings, each ended by a 0 */
            PCWSTR Cur;
            BOOL FoundLs = FALSE, FoundLl = FALSE;

            for (Cur = BufW; *Cur; Cur += wcslen(Cur) + 1)
            {
                if (!wcscmp(Cur, L"ls=dir")) FoundLs = TRUE;
                if (!wcscmp(Cur, L"ll=dir /w")) FoundLl = TRUE;
            }
            ok(FoundLs && FoundLl, "the alias list does not hold both aliases (ls %d, ll %d)\n", FoundLs, FoundLl);
        }
    }

    /* The executable is listed */
    Len = GetConsoleAliasExesLengthW();
    ok(Len != 0, "GetConsoleAliasExesLengthW returned 0\n");

    /* A target of NULL deletes an alias */
    ok(AddConsoleAliasW((LPWSTR)L"ls", NULL, (LPWSTR)ExeW), "deleting 'ls' failed: %lu\n", GetLastError());
    SetLastError(0xDEADBEEF);
    Ret = GetConsoleAliasW((LPWSTR)L"ls", BufW, sizeof(BufW), (LPWSTR)ExeW);
    ok(Ret == 0, "the deleted alias 'ls' is still there\n");
    AddConsoleAliasA((LPSTR)"ll", NULL, (LPSTR)ExeA);
    Ret = GetConsoleAliasA((LPSTR)"ll", BufA, sizeof(BufA), (LPSTR)ExeA);
    ok(Ret == 0, "the deleted alias 'll' is still there\n");

    TestLimit();
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console aliases with non-ASCII names, targets and executables, read back through the ANSI functions
 *              under the console code pages 437, 1252, 932 and 65001: the strings come back whole, the length of a
 *              list is the length of what the list call writes, the list has the order in which the aliases were
 *              added, and a second add of a name replaces the target but not the case of the name; the Unicode
 *              functions with a buffer that is too small
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef struct _CASE
{
    UINT CodePage;
    PCWSTR Source;
    PCWSTR Target;
    PCWSTR Exe;
} CASE;

/* Western code pages: e, a with accents (both are in 437 and 1252); the others: Japanese */
static const CASE Cases[] =
{
    { 437,   L"caf\x00e9", L"d\x00e9j\x00e0 vu", L"alias\x00e9.exe" },
    { 1252,  L"caf\x00e9", L"d\x00e9j\x00e0 vu", L"alias\x00e9.exe" },
    { 932,   L"\x65e5\x672c", L"\x65e5\x672c\x8a9e \x3042\x3044", L"\x65e5\x672c.exe" },
    { 65001, L"\x65e5\x672c", L"\x65e5\x672c\x8a9e \x3042\x3044", L"\x65e5\x672c.exe" },
};

static int ToAnsi(UINT CodePage, PCWSTR Wide, PSTR Ansi, int Size)
{
    int Count = WideCharToMultiByte(CodePage, 0, Wide, -1, Ansi, Size, NULL, NULL);
    return Count;
}

static BOOL ListHas(PCSTR List, DWORD Length, PCSTR Wanted)
{
    PCSTR Cur = List, End = List + Length;

    while (Cur < End && *Cur)
    {
        if (!strcmp(Cur, Wanted))
            return TRUE;
        Cur += strlen(Cur) + 1;
    }
    return FALSE;
}

static void TestCase(const CASE *Case)
{
    CHAR SrcA[64], TgtA[64], ExeA[64], Expected[200], Buf[512];
    WCHAR BufW[256];
    DWORD Ret, Len, Got;
    UINT OldCP = GetConsoleCP();
    int Count;

    if (!SetConsoleCP(Case->CodePage))
    {
        skip("SetConsoleCP(%u) failed: %lu\n", Case->CodePage, GetLastError());
        return;
    }

    ToAnsi(Case->CodePage, Case->Source, SrcA, sizeof(SrcA));
    ToAnsi(Case->CodePage, Case->Target, TgtA, sizeof(TgtA));
    ToAnsi(Case->CodePage, Case->Exe, ExeA, sizeof(ExeA));

    /* Unicode add, ANSI get: the target comes back whole */
    ok(AddConsoleAliasW((LPWSTR)Case->Source, (LPWSTR)Case->Target, (LPWSTR)Case->Exe),
       "[%u] AddConsoleAliasW failed: %lu\n", Case->CodePage, GetLastError());
    memset(Buf, 'x', sizeof(Buf));
    Ret = GetConsoleAliasA(SrcA, Buf, sizeof(Buf), ExeA);
    ok(Ret != 0, "[%u] GetConsoleAliasA failed: %lu\n", Case->CodePage, GetLastError());
    ok(!strcmp(Buf, TgtA), "[%u] GetConsoleAliasA returned '%s', expected '%s'\n", Case->CodePage, Buf, TgtA);
    ok(Ret == strlen(TgtA) + 1, "[%u] GetConsoleAliasA returned the length %lu for %Iu bytes and the 0\n",
       Case->CodePage, Ret, strlen(TgtA));

    /* A buffer of exactly the length is enough */
    memset(Buf, 'x', sizeof(Buf));
    Ret = GetConsoleAliasA(SrcA, Buf, strlen(TgtA) + 1, ExeA);
    ok(Ret == strlen(TgtA) + 1 && !strcmp(Buf, TgtA), "[%u] GetConsoleAliasA with the exact length returned %lu: %lu\n",
       Case->CodePage, Ret, GetLastError());

    /* A second add of the name replaces the target */
    ok(AddConsoleAliasW((LPWSTR)Case->Source, (LPWSTR)L"other", (LPWSTR)Case->Exe),
       "[%u] the second AddConsoleAliasW failed: %lu\n", Case->CodePage, GetLastError());
    memset(BufW, 0, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)Case->Source, BufW, sizeof(BufW), (LPWSTR)Case->Exe);
    ok(Ret == sizeof(L"other") && !wcscmp(BufW, L"other"), "[%u] after the second add GetConsoleAliasW returned %lu '%ls'\n",
       Case->CodePage, Ret, BufW);
    Len = GetConsoleAliasesLengthW((LPWSTR)Case->Exe);
    ok(Len == (wcslen(Case->Source) + 1) * sizeof(WCHAR) + sizeof(L"other"), "[%u] after the second add the list has the length %lu\n",
       Case->CodePage, Len);

    /* ANSI add, Unicode get: the round trip is equal */
    ok(AddConsoleAliasA(SrcA, TgtA, ExeA), "[%u] AddConsoleAliasA failed: %lu\n", Case->CodePage, GetLastError());
    memset(BufW, 0, sizeof(BufW));
    Ret = GetConsoleAliasW((LPWSTR)Case->Source, BufW, sizeof(BufW), (LPWSTR)Case->Exe);
    ok(Ret != 0, "[%u] GetConsoleAliasW failed: %lu\n", Case->CodePage, GetLastError());
    ok(!wcscmp(BufW, Case->Target), "[%u] GetConsoleAliasW returned '%ls'\n", Case->CodePage, BufW);

    /* The ANSI list: the length call and the list call agree, and the list is "name=target" */
    Len = GetConsoleAliasesLengthA(ExeA);
    ok(Len != 0, "[%u] GetConsoleAliasesLengthA returned 0: %lu\n", Case->CodePage, GetLastError());
    if (Len != 0 && Len <= sizeof(Buf))
    {
        memset(Buf, 'x', sizeof(Buf));
        Got = GetConsoleAliasesA(Buf, sizeof(Buf), ExeA);
        ok(Got == Len, "[%u] GetConsoleAliasesA wrote %lu bytes, GetConsoleAliasesLengthA said %lu\n",
           Case->CodePage, Got, Len);
        sprintf(Expected, "%s=%s", SrcA, TgtA);
        ok(Got <= sizeof(Buf) && ListHas(Buf, Got, Expected), "[%u] the list does not hold '%s'\n",
           Case->CodePage, Expected);
        ok(Got == 0 || Buf[Got - 1] == '\0', "[%u] the list does not end with a 0\n", Case->CodePage);

        /* A buffer of exactly the length is enough */
        memset(Buf, 'x', sizeof(Buf));
        Got = GetConsoleAliasesA(Buf, Len, ExeA);
        ok(Got == Len, "[%u] GetConsoleAliasesA with the exact length wrote %lu of %lu\n", Case->CodePage, Got, Len);
    }

    /* An alias that is added later is behind the others in the list, wherever its name sorts */
    ok(AddConsoleAliasA("a0", "x", ExeA), "[%u] AddConsoleAliasA(a0) failed: %lu\n", Case->CodePage, GetLastError());
    sprintf(Expected, "%s=%s", SrcA, TgtA);
    memset(Buf, 'x', sizeof(Buf));
    Got = GetConsoleAliasesA(Buf, sizeof(Buf), ExeA);
    ok(Got == strlen(Expected) + 1 + sizeof("a0=x"), "[%u] the list of two aliases has the length %lu\n", Case->CodePage, Got);
    ok(Got != 0 && !strcmp(Buf, Expected) && !strcmp(Buf + strlen(Expected) + 1, "a0=x"),
       "[%u] the list does not have the order of the adds: '%s' is first\n", Case->CodePage, Got ? Buf : "");
    ok(AddConsoleAliasA("a0", NULL, ExeA), "[%u] deleting the alias a0 failed: %lu\n", Case->CodePage, GetLastError());

    /* The same in Unicode, in this code page */
    Len = GetConsoleAliasesLengthW((LPWSTR)Case->Exe);
    ok(Len != 0 && Len <= sizeof(BufW), "[%u] GetConsoleAliasesLengthW returned %lu\n", Case->CodePage, Len);
    if (Len != 0 && Len <= sizeof(BufW))
    {
        Got = GetConsoleAliasesW(BufW, sizeof(BufW), (LPWSTR)Case->Exe);
        ok(Got == Len, "[%u] GetConsoleAliasesW wrote %lu bytes, the length call said %lu\n", Case->CodePage, Got, Len);
    }

    /* The executables: the list call writes what the length call said, and it holds this executable */
    Len = GetConsoleAliasExesLengthA();
    ok(Len != 0, "[%u] GetConsoleAliasExesLengthA returned 0\n", Case->CodePage);
    if (Len != 0 && Len <= sizeof(Buf))
    {
        memset(Buf, 'x', sizeof(Buf));
        Got = GetConsoleAliasExesA(Buf, sizeof(Buf));
        ok(Got == Len, "[%u] GetConsoleAliasExesA wrote %lu bytes, GetConsoleAliasExesLengthA said %lu\n",
           Case->CodePage, Got, Len);
        ok(Got <= sizeof(Buf) && ListHas(Buf, Got, ExeA), "[%u] the executables do not hold '%s'\n",
           Case->CodePage, ExeA);
    }

    /* The list of an executable without aliases is empty, which is no error */
    SetLastError(0xdeadbeef);
    Got = GetConsoleAliasesA(Buf, sizeof(Buf), "noalias.exe");
    ok(Got == 0 && GetLastError() == 0xdeadbeef, "[%u] the list of an executable without aliases: %lu bytes, error %lu\n",
       Case->CodePage, Got, GetLastError());

    /* Delete */
    AddConsoleAliasW((LPWSTR)Case->Source, NULL, (LPWSTR)Case->Exe);
    Count = (int)GetConsoleAliasesLengthW((LPWSTR)Case->Exe);
    ok(Count == 0, "[%u] the alias is not deleted (list length %d)\n", Case->CodePage, Count);
    ok(AddConsoleAliasW((LPWSTR)Case->Source, NULL, (LPWSTR)Case->Exe), "[%u] deleting the alias a second time failed: %lu\n",
       Case->CodePage, GetLastError());

    SetConsoleCP(OldCP);
}

/* The Unicode functions with every size up to the one that is needed */
static void TestUnicodeSizes(void)
{
    static const WCHAR Exe[] = L"aliassize.exe";
    union { WCHAR W[64]; BYTE B[128]; } Buffer;
    DWORD Need, Size, Ret, Error, Wanted, i;
    int Kind;

    ok(AddConsoleAliasW((LPWSTR)L"ls", (LPWSTR)L"dir /w", (LPWSTR)Exe), "AddConsoleAliasW failed: %lu\n", GetLastError());
    for (Kind = 0; Kind < 3; Kind++)
    {
        Need = Kind == 0 ? sizeof(L"dir /w") : Kind == 1 ? sizeof(L"ls=dir /w") : GetConsoleAliasExesLengthW();
        ok(Need != 0 && Need < sizeof(Buffer), "[%d] the needed size is %lu\n", Kind, Need);
        for (Size = 0; Size <= Need && Need < sizeof(Buffer); Size++)
        {
            /* The server refuses a capture buffer that holds a single byte, before the call sees it */
            if (Kind == 2 && Size == 1)
                continue;
            memset(&Buffer, 0x55, sizeof(Buffer));
            SetLastError(0xdeadbeef);
            Ret = Kind == 0 ? GetConsoleAliasW((LPWSTR)L"ls", Buffer.W, Size, (LPWSTR)Exe) :
                  Kind == 1 ? GetConsoleAliasesW(Buffer.W, Size, (LPWSTR)Exe) :
                              GetConsoleAliasExesW(Buffer.W, Size);
            Error = GetLastError();
            if (Size == Need)
            {
                ok(Ret == Need, "[%d] the exact size %lu returned %lu, error %lu\n", Kind, Size, Ret, Error);
                continue;
            }
            for (i = 0; i < sizeof(Buffer) && Buffer.B[i] == 0x55; i++);
            ok(i == sizeof(Buffer), "[%d] with %lu bytes the call wrote at %lu\n", Kind, Size, i);
            /* One alias: the size of the buffer in whole characters. A list: 0 */
            Wanted = Kind == 0 ? (Size & ~1) : 0;
            ok(Ret == Wanted, "[%d] with %lu bytes the call returned %lu\n", Kind, Size, Ret);
            ok(Error == (Kind == 0 ? ERROR_INSUFFICIENT_BUFFER : ERROR_BUFFER_OVERFLOW), "[%d] with %lu bytes: error %lu\n",
               Kind, Size, Error);
        }
    }

    /* An alias that is not there is reported before the size of the buffer */
    SetLastError(0xdeadbeef);
    Ret = GetConsoleAliasW((LPWSTR)L"nothere", Buffer.W, 0, (LPWSTR)Exe);
    ok(Ret == 0 && GetLastError() == ERROR_GEN_FAILURE, "no alias, size 0: %lu, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = GetConsoleAliasW((LPWSTR)L"ls", Buffer.W, 0, (LPWSTR)L"noalias.exe");
    ok(Ret == 0 && GetLastError() == ERROR_GEN_FAILURE, "no executable, size 0: %lu, error %lu\n", Ret, GetLastError());
    ok(AddConsoleAliasW((LPWSTR)L"ls", NULL, (LPWSTR)Exe), "deleting the alias failed: %lu\n", GetLastError());
}

/* The names of aliases have no case, and the name of the first add stays */
static void TestNames(void)
{
    CHAR Buffer[64];
    DWORD Ret;

    ok(AddConsoleAliasA("bb", "first", "aliasname.exe"), "AddConsoleAliasA failed: %lu\n", GetLastError());
    ok(AddConsoleAliasA("BB", "longer target", "aliasname.exe"), "AddConsoleAliasA failed: %lu\n", GetLastError());
    ZeroMemory(Buffer, sizeof(Buffer));
    Ret = GetConsoleAliasesA(Buffer, sizeof(Buffer), "aliasname.exe");
    ok(Ret == sizeof("bb=longer target") && !strcmp(Buffer, "bb=longer target"), "the list is '%s', length %lu\n", Buffer, Ret);
    ok(AddConsoleAliasA("Bb", NULL, "aliasname.exe"), "deleting the alias failed: %lu\n", GetLastError());
    Ret = GetConsoleAliasesLengthA("aliasname.exe");
    ok(Ret == 0, "the alias is not deleted (list length %lu)\n", Ret);

    /* Deleting from an executable that never had an alias is no error, and does not add the executable */
    Ret = GetConsoleAliasExesLengthA();
    SetLastError(0xdeadbeef);
    ok(AddConsoleAliasA("bb", NULL, "noalias.exe"), "AddConsoleAliasA(NULL) failed: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(AddConsoleAliasW((LPWSTR)L"bb", NULL, (LPWSTR)L"noalias.exe"), "AddConsoleAliasW(NULL) failed: %lu\n", GetLastError());
    ok(GetConsoleAliasExesLengthA() == Ret, "the delete changed the list of the executables from %lu to %lu\n",
       Ret, GetConsoleAliasExesLengthA());
}

START_TEST(ConsoleAliasesMultiByte)
{
    UINT OldCP;
    unsigned int i;

    FreeConsole();
    ok(AllocConsole(), "Couldn't alloc console\n");
    OldCP = GetConsoleCP();

    for (i = 0; i < ARRAYSIZE(Cases); i++)
        TestCase(&Cases[i]);
    TestUnicodeSizes();
    TestNames();

    SetConsoleCP(OldCP);
    FreeConsole();
}

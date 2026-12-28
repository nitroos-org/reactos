/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A write to the console of any size succeeds and writes all of it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Windows writes all of the text of WriteFile, WriteConsoleA and WriteConsoleW to a console, whatever the
 * size (measured, 32-bit and 64-bit callers: 64 KB - 1, 64 KB, 64 KB + 1, 1 MiB and 16 MiB: result TRUE,
 * the whole count written, no error), and what is written is on the screen as sent, in UTF-8 as well. The calls run
 * in a child process with a new console; the child prints what failed and exits with the number of failures.
 * A long text goes to the console server in pieces: a piece must not end between the two units of a surrogate pair
 * or inside a character of a double byte code page, so those cuts have rows of their own.
 */
#define CHILD_TIMEOUT_MS 300000

static FILE *f;
static int Fails;
#define W 200
#define H 1000
static void Home(HANDLE out)
{
    COORD c = { 0, 0 }; DWORD n; CONSOLE_SCREEN_BUFFER_INFO i;
    GetConsoleScreenBufferInfo(out, &i);
    FillConsoleOutputCharacterW(out, L' ', i.dwSize.X * i.dwSize.Y, c, &n);
    SetConsoleCursorPosition(out, c);
}
/* reads Rows rows of Width cells from the top and compares with Expect(i) */
static int CheckCells(HANDLE out, DWORD Count, const WCHAR *Expect, const char *What)
{
    static WCHAR Row[W]; DWORD Got, i, y; COORD c = { 0, 0 }; DWORD bad = 0, first = 0;
    for (y = 0; y * W < Count; y++)
    {
        DWORD n = min(W, Count - y * W);
        c.Y = (SHORT)y;
        if (!ReadConsoleOutputCharacterW(out, Row, n, c, &Got) || Got != n) { fprintf(f, "  %s: read of row %lu failed err=%lu got=%lu\n", What, y, GetLastError(), Got); return 1; }
        for (i = 0; i < n; i++) if (Row[i] != Expect[y * W + i]) { if (!bad) first = y * W + i; bad++; }
    }
    if (bad) fprintf(f, "  %s: %lu of %lu cells differ, the first at %lu\n", What, bad, Count, first);
    else fprintf(f, "  %s: all %lu cells as written\n", What, Count);
    return bad != 0;
}
/* the first 120 rows of the screen, as ReadConsoleOutputCharacterW gives them (a full-width character is one unit) */
static void ReadRows(HANDLE out, WCHAR *Dst)
{
    DWORD y, Got; COORD c = { 0, 0 };
    ZeroMemory(Dst, 120 * W * sizeof(WCHAR));
    for (y = 0; y < 120; y++) { c.Y = (SHORT)y; ReadConsoleOutputCharacterW(out, Dst + y * W, W, c, &Got); }
}
static DWORD CountOf(const WCHAR *Rows, WCHAR Ch)
{
    DWORD i, n = 0; for (i = 0; i < 120 * W; i++) n += Rows[i] == Ch; return n;
}
static int CompareRows(const WCHAR *Got, const WCHAR *Ref, const char *What)
{
    DWORD i;
    for (i = 0; i < 120 * W; i++) if (Got[i] != Ref[i]) { fprintf(f, "  %s: the screen differs from the one written in two pieces, the first at unit %lu (%04X, expected %04X)\n", What, i, Got[i], Ref[i]); return 1; }
    fprintf(f, "  %s: the screen is as written in two pieces\n", What);
    return 0;
}
static int Child(const char *path_unused)
{
    static const DWORD sizes[] = { 65535, 65536, 65537, 1048576, 16777216 };
    HANDLE out; BYTE *buf; WCHAR *wbuf, *exp; DWORD i, got; BOOL Res; COORD big = { W, H };
    int s, a;
    f = stdout;
    out = CreateFileW(L"CONOUT$", GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    buf = VirtualAlloc(NULL, 16 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    wbuf = VirtualAlloc(NULL, 32 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    exp = VirtualAlloc(NULL, 4 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!SetConsoleScreenBufferSize(out, big)) fprintf(f, "SetConsoleScreenBufferSize err=%lu\n", GetLastError());
    fprintf(f, "(1) sizes\n");
    for (i = 0; i < (16 << 20); i++) { buf[i] = 'a' + (i % 26); wbuf[i] = L'a' + (i % 26); }
    for (s = 0; s < 5; s++) for (a = 0; a < 3; a++)
    {
        DWORD err; Home(out); got = 0xDEAD; SetLastError(0);
        if (a == 0) Res = WriteFile(out, buf, sizes[s], &got, NULL); else if (a == 1) Res = WriteConsoleA(out, buf, sizes[s], &got, NULL); else Res = WriteConsoleW(out, wbuf, sizes[s], &got, NULL);
        err = GetLastError();
        fprintf(f, "  %-14s %8lu: Res=%d written=%lu err=%lu\n", a == 0 ? "WriteFile" : a == 1 ? "WriteConsoleA" : "WriteConsoleW", sizes[s], Res, got, err);
        if (!Res || got != sizes[s]) Fails++;
    }
    fprintf(f, "(2) ASCII 100000 chars\n");
    for (i = 0; i < 100000; i++) { buf[i] = 'a' + ((i * 7) % 26); exp[i] = (WCHAR)buf[i]; }
    Home(out); Res = WriteConsoleA(out, buf, 100000, &got, NULL); fprintf(f, "  WriteConsoleA Res=%d got=%lu\n", Res, got); Fails += !Res || got != 100000; Fails += CheckCells(out, 100000, exp, "WriteConsoleA");
    Home(out); Res = WriteFile(out, buf, 100000, &got, NULL); fprintf(f, "  WriteFile Res=%d got=%lu\n", Res, got); Fails += !Res || got != 100000; Fails += CheckCells(out, 100000, exp, "WriteFile");
    fprintf(f, "(3) UTF-8 120000 bytes\n");
    {
        UINT oldcp = GetConsoleOutputCP(); BOOL cp = SetConsoleOutputCP(65001);
        fprintf(f, "  SetConsoleOutputCP(65001)=%d\n", cp);
        if (cp)
        {
            for (i = 0; i < 40000; i++) { buf[3*i] = 'a'; buf[3*i+1] = 0xC3; buf[3*i+2] = 0xA9; exp[2*i] = L'a'; exp[2*i+1] = 0xE9; }
            Home(out); got = 0; Res = WriteConsoleA(out, buf, 120000, &got, NULL); fprintf(f, "  WriteConsoleA Res=%d got=%lu\n", Res, got); Fails += !Res || got != 120000; Fails += CheckCells(out, 80000, exp, "WriteConsoleA utf-8");
            Home(out); got = 0; Res = WriteFile(out, buf, 120000, &got, NULL); fprintf(f, "  WriteFile Res=%d got=%lu\n", Res, got); Fails += !Res || got != 120000; Fails += CheckCells(out, 80000, exp, "WriteFile utf-8");
            SetConsoleOutputCP(oldcp);
        }
    }
    fprintf(f, "(4) UTF-16 60000 chars\n");
    for (i = 0; i < 60000; i++) { wbuf[i] = (i & 1) ? 0x00E9 : 0x20AC; exp[i] = wbuf[i]; }
    Home(out); Res = WriteConsoleW(out, wbuf, 60000, &got, NULL); fprintf(f, "  WriteConsoleW Res=%d got=%lu\n", Res, got); Fails += !Res || got != 60000; Fails += CheckCells(out, 60000, exp, "WriteConsoleW");
    fprintf(f, "(5) a surrogate pair at offset 16383: the cut of the first piece falls between its two units\n");
    {
        static WCHAR Ref[W * 120], Got2[W * 120]; DWORD n;
        for (i = 0; i < 16383; i++) wbuf[i] = L'a';
        wbuf[16383] = 0xD83D; wbuf[16384] = 0xDE00;
        for (i = 0; i < 1000; i++) wbuf[16385 + i] = L'b';
        n = 17385;
        /* the reference: two writes that are each below one piece, the pair whole in the second */
        Home(out); Res = WriteConsoleW(out, wbuf, 16383, &got, NULL); Res &= WriteConsoleW(out, wbuf + 16383, n - 16383, &got, NULL);
        Fails += !Res; ReadRows(out, Ref);
        Home(out); got = 0; Res = WriteConsoleW(out, wbuf, n, &got, NULL); fprintf(f, "  WriteConsoleW Res=%d got=%lu\n", Res, got); Fails += !Res || got != n;
        ReadRows(out, Got2);
        Fails += CompareRows(Got2, Ref, "surrogate pair");
        { DWORD bad = CountOf(Got2, 0xFFFD); fprintf(f, "  replacement cells: %lu\n", bad); Fails += bad != 0; }
    }
    fprintf(f, "(6) code page 932 with a lead byte at offset 16383\n");
    {
        static WCHAR Ref[W * 120], Got2[W * 120]; DWORD n = 16383 + 2 * 501;
        UINT oldcp = GetConsoleOutputCP(); BOOL cp = SetConsoleOutputCP(932);
        fprintf(f, "  SetConsoleOutputCP(932)=%d\n", cp);
        if (!cp) fprintf(f, "  SKIPPED: code page 932 is not available in this console (error %lu)\n", GetLastError());
        if (cp)
        {
            for (i = 0; i < 16383; i++) buf[i] = 'a';
            for (i = 0; i < 501; i++) { buf[16383 + 2 * i] = 0x82; buf[16383 + 2 * i + 1] = 0xA0; }
            Home(out); Res = WriteConsoleA(out, buf, 16383, &got, NULL); Res &= WriteConsoleA(out, buf + 16383, n - 16383, &got, NULL);
            Fails += !Res; ReadRows(out, Ref);
            Home(out); got = 0; Res = WriteConsoleA(out, buf, n, &got, NULL); fprintf(f, "  WriteConsoleA Res=%d got=%lu\n", Res, got); Fails += !Res || got != n;
            ReadRows(out, Got2);
            Fails += CompareRows(Got2, Ref, "code page 932");
            { DWORD bad = CountOf(Got2, 0xFFFD); fprintf(f, "  replacement cells: %lu, U+3042 cells: %lu\n", bad, CountOf(Got2, 0x3042)); Fails += bad != 0 || CountOf(Got2, 0x3042) != 501; }
            SetConsoleOutputCP(oldcp);
        }
    }
    fprintf(f, "(7) the count of a write that fails\n");
    {
        static const DWORD Sizes[] = { 1, 0x4000, 0x4001, 0x5000, 0x10000 };
        HANDLE Read = CreateFileW(L"CONOUT$", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL), Pipe[2];
        if (Read == INVALID_HANDLE_VALUE || !CreatePipe(&Pipe[0], &Pipe[1], NULL, 0)) { fprintf(f, "  no handles: %lu\n", GetLastError()); Fails++; }
        else
        {
            for (i = 0; i < _countof(Sizes) * 4; i++)
            {
                HANDLE h = (i & 1) ? Pipe[1] : Read; BOOL Ansi = (i & 2) != 0; DWORD n = Sizes[i / 4];
                got = 0x1234567;
                Res = Ansi ? WriteConsoleA(h, buf, n, &got, NULL) : WriteConsoleW(h, wbuf, n, &got, NULL);
                if (Res || got != 0x1234567) { fprintf(f, "  WriteConsole%c, %lu characters to %s: Res=%d got=%lu, expected 0 and an untouched count\n", Ansi ? 'A' : 'W', n, (i & 1) ? "a pipe" : "a handle for reading", Res, got); Fails++; }
            }
            CloseHandle(Pipe[0]); CloseHandle(Pipe[1]);
        }
        if (Read != INVALID_HANDLE_VALUE) CloseHandle(Read);
    }
    fprintf(f, "fails=%d\ndone\n", Fails); fflush(f); return Fails;
}

START_TEST(ConsoleBigWrite)
{
    int argc;
    char **argv;
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    CHAR Output[4096];
    DWORD Wait, Count, ExitCode = 1;
    BOOL Skipped = FALSE;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        ExitProcess(Child(NULL));
    }

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0x10000))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBigWrite child", FileName);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    StartupInfo.hStdOutput = hWrite;
    StartupInfo.hStdError = hWrite;
    StartupInfo.hStdInput = INVALID_HANDLE_VALUE;
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return;
    }
    CloseHandle(hWrite);
    CloseHandle(ProcessInfo.hThread);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIMEOUT_MS);
    ok(Wait == WAIT_OBJECT_0, "The child process did not exit: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    else
        GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);

    while (ReadFile(hRead, Output, sizeof(Output) - 1, &Count, NULL) && Count)
    {
        Output[Count] = 0;
        printf("%s", Output);
        if (strstr(Output, "SKIPPED:"))
            Skipped = TRUE;
    }
    CloseHandle(hRead);
    CloseHandle(ProcessInfo.hProcess);
    if (Skipped)
        skip("Code page 932 cannot be selected in this console (it needs a font): the row of the double byte cut did not run\n");

    ok(ExitCode == 0, "%lu checks of the large console writes failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WriteConsoleOutputCharacter and WriteConsoleOutputAttribute of any number of cells write all of them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Windows writes all the cells of WriteConsoleOutputCharacterA/W and WriteConsoleOutputAttribute, whatever the
 * number (measured, 65536 cells and more), a full-width character takes two cells and the string goes on at the cell
 * that follows, a full-width character that would cross the end of a row starts the next row, and the count of the
 * ANSI form is in bytes (30 bytes of UTF-8 with ten pairs of "a" and U+00E9 give 30; 20 bytes of code page 932 with ten
 * double byte characters give 20). A start outside of the screen buffer fails with error 87, the count is 0 and nothing is written. The calls
 * run in a child process with a new console; the child prints what failed and exits with the number of failures.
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
/* the first Rows rows of the screen, as ReadConsoleOutputCharacterW gives them (a full-width character is one unit) */
static void ReadRows(HANDLE out, WCHAR *Dst, DWORD Rows)
{
    DWORD y, Got; COORD c = { 0, 0 };
    ZeroMemory(Dst, Rows * W * sizeof(WCHAR));
    for (y = 0; y < Rows; y++) { c.Y = (SHORT)y; ReadConsoleOutputCharacterW(out, Dst + y * W, W, c, &Got); }
}
static int CompareRows(const WCHAR *Got, const WCHAR *Ref, DWORD Rows, const char *What)
{
    DWORD i, y, n, Shown = 0;
    for (i = 0; i < Rows * W; i++) if (Got[i] != Ref[i]) break;
    if (i == Rows * W)
    {
        fprintf(f, "  %s: the screen is as the reference\n", What);
        return 0;
    }
    fprintf(f, "  %s: the screen differs from the reference, the first at unit %lu (row %lu): %04X, expected %04X\n", What, i, i / W, Got[i], Ref[i]);
    for (y = 0; y < Rows && Shown < 6; y++)
    {
        for (i = 0, n = 0; i < W; i++) n += Got[y * W + i] != Ref[y * W + i];
        if (n) { Shown++; fprintf(f, "    row %lu: %lu units differ (units 0-3 %04X %04X %04X %04X, expected %04X %04X %04X %04X)\n", y, n, Got[y * W], Got[y * W + 1], Got[y * W + 2], Got[y * W + 3], Ref[y * W], Ref[y * W + 1], Ref[y * W + 2], Ref[y * W + 3]); }
    }
    return 1;
}
/* The reference: First (0 or an 'a') and Count full-width characters Ch written row by row, each row with one small request that starts at the left (the first row at StartX) */
static void WriteRef(HANDLE out, WCHAR First, WCHAR Ch, DWORD Count, SHORT StartX, WCHAR *Buf)
{
    DWORD Done = 0, Got, n, i; COORD c = { StartX, 0 };
    while (Done < Count)
    {
        DWORD Cells = W - c.X, Fit, Fw = 0;
        if (First) { Buf[Fw++] = First; Cells--; First = 0; }
        Fit = min(Count - Done, Cells / 2);
        for (i = 0; i < Fit; i++) Buf[Fw + i] = Ch;
        n = Fw + Fit;
        WriteConsoleOutputCharacterW(out, Buf, n, c, &Got);
        Done += Fit;
        c.Y++; c.X = 0;
    }
}
static int Child(const char *path_unused)
{
    static WCHAR Ref[W * 420], Got2[W * 420];
    HANDLE out; BYTE *buf; WCHAR *wbuf, *exp; DWORD i, got; BOOL Res; COORD big = { W, H };
    COORD c0 = { 0, 0 };
    f = stdout;
    out = CreateFileW(L"CONOUT$", GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    buf = VirtualAlloc(NULL, 16 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    wbuf = VirtualAlloc(NULL, 32 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    exp = VirtualAlloc(NULL, 4 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!SetConsoleScreenBufferSize(out, big)) fprintf(f, "SetConsoleScreenBufferSize err=%lu\n", GetLastError());
    fprintf(f, "(1) narrow cells: 65536 of them\n");
    for (i = 0; i < 65536; i++) { buf[i] = 'a' + (i % 26); wbuf[i] = L'a' + (i % 26); }
    {
        COORD c = { 0, 0 }; WORD *attr = (WORD *)(buf + (2 << 20)); 
        for (i = 0; i < 65536; i++) attr[i] = 0x1f;
        Home(out);
        got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputCharacterA(out, (LPCSTR)buf, 65536, c, &got); fprintf(f, "  WriteConsoleOutputCharacterA Res=%d count=%lu err=%lu\n", Res, got, GetLastError()); Fails += !Res || got != 65536;
        for (i = 0; i < 65536; i++) exp[i] = L'a' + (i % 26);
        Fails += CheckCells(out, 65536, exp, "WriteConsoleOutputCharacterA");
        Home(out);
        got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputCharacterW(out, wbuf, 65536, c, &got); fprintf(f, "  WriteConsoleOutputCharacterW Res=%d count=%lu err=%lu\n", Res, got, GetLastError()); Fails += !Res || got != 65536;
        Fails += CheckCells(out, 65536, exp, "WriteConsoleOutputCharacterW");
        got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputAttribute(out, attr, 65536, c, &got); fprintf(f, "  WriteConsoleOutputAttribute Res=%d count=%lu err=%lu\n", Res, got, GetLastError()); Fails += !Res || got != 65536;
        {   /* start in the middle of a row: the pieces must continue at the cell that follows */
            COORD m = { 150, 3 }; Home(out);
            got = 0xDEAD; Res = WriteConsoleOutputCharacterA(out, (LPCSTR)buf, 65536, m, &got); fprintf(f, "  from (150,3): Res=%d count=%lu\n", Res, got); Fails += !Res || got != 65536;
            {
                WCHAR shifted[W * 400]; DWORD n;
                for (n = 0; n < sizeof(shifted)/sizeof(WCHAR); n++) shifted[n] = n < 3 * W + 150 ? L' ' : (n - (3 * W + 150) < 65536 ? L'a' + ((n - (3 * W + 150)) % 26) : L' ');
                Fails += CheckCells(out, 3 * W + 150 + 65536, shifted, "from (150,3)");
            }
        }
    }
    fprintf(f, "(2) 20000 full-width characters (U+4E00) from the left, and from the second cell\n");
    {
        DWORD k;
        for (i = 0; i < 20000; i++) wbuf[i] = 0x4E00;
        for (k = 0; k < 2; k++)
        {
            COORD at = { (SHORT)k, 0 };
            Home(out); WriteRef(out, 0, 0x4E00, 20000, at.X, wbuf + 20000); ReadRows(out, Ref, 220);
            Home(out); got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputCharacterW(out, wbuf, 20000, at, &got);
            fprintf(f, "  from (%d,0): Res=%d count=%lu err=%lu\n", at.X, Res, got, GetLastError()); Fails += !Res || got != 20000;
            ReadRows(out, Got2, 220); Fails += CompareRows(Got2, Ref, 220, k ? "from (1,0)" : "from (0,0)");
        }
    }
    fprintf(f, "(3) 40000 x \"a\"+U+00E9 in UTF-8 through WriteConsoleOutputCharacterA\n");
    {
        UINT oldcp = GetConsoleOutputCP(); BOOL cp = SetConsoleOutputCP(65001);
        fprintf(f, "  SetConsoleOutputCP(65001)=%d\n", cp);
        if (cp)
        {
            for (i = 0; i < 40000; i++) { buf[3*i] = 'a'; buf[3*i+1] = 0xC3; buf[3*i+2] = 0xA9; exp[2*i] = L'a'; exp[2*i+1] = 0xE9; }
            Home(out); got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputCharacterA(out, (LPCSTR)buf, 120000, c0, &got);
            fprintf(f, "  Res=%d count=%lu err=%lu\n", Res, got, GetLastError()); Fails += !Res || got != 120000;
            Fails += CheckCells(out, 80000, exp, "utf-8");
            SetConsoleOutputCP(oldcp);
        }
    }
    fprintf(f, "(4) code page 932: 'a' and 40000 double byte characters, the cut of the first piece between a lead byte and its trail byte\n");
    {
        UINT oldcp = GetConsoleOutputCP(); BOOL cp = SetConsoleOutputCP(932);
        fprintf(f, "  SetConsoleOutputCP(932)=%d\n", cp);
        if (!cp) fprintf(f, "  SKIPPED: code page 932 is not available in this console (error %lu)\n", GetLastError());
        if (cp)
        {
            buf[0] = 'a';
            for (i = 0; i < 40000; i++) { buf[1 + 2*i] = 0x82; buf[2 + 2*i] = 0xA0; wbuf[i] = 0x3042; }
            Home(out); WriteRef(out, L'a', 0x3042, 40000, 0, wbuf + 40000); ReadRows(out, Ref, 420);
            Home(out); got = 0xDEAD; SetLastError(0); Res = WriteConsoleOutputCharacterA(out, (LPCSTR)buf, 80001, c0, &got);
            fprintf(f, "  Res=%d count=%lu err=%lu\n", Res, got, GetLastError()); Fails += !Res || got != 80001;
            ReadRows(out, Got2, 420); Fails += CompareRows(Got2, Ref, 420, "code page 932");
            SetConsoleOutputCP(oldcp);
        }
    }
    fprintf(f, "(5) a start outside the screen buffer: the call fails with error 87, the count is 0, nothing is written\n");
    {
        COORD cs[4] = { { -1, 0 }, { W, 0 }, { 0, H }, { 0, -1 } };
        static const DWORD Counts[2] = { 10, 65536 };
        WORD *attr = (WORD *)(buf + (2 << 20));
        DWORD a, k, call, err;
        for (i = 0; i < 65536; i++) { wbuf[i] = L'x'; buf[i] = 'x'; attr[i] = 0x1f; }
        for (a = 0; a < 4; a++) for (k = 0; k < 2; k++) for (call = 0; call < 3; call++)
        {
            Home(out); got = 0xDEAD; SetLastError(0);
            if (call == 0) Res = WriteConsoleOutputCharacterW(out, wbuf, Counts[k], cs[a], &got);
            else if (call == 1) Res = WriteConsoleOutputCharacterA(out, (LPCSTR)buf, Counts[k], cs[a], &got);
            else Res = WriteConsoleOutputAttribute(out, attr, Counts[k], cs[a], &got);
            err = GetLastError();
            ReadRows(out, Got2, 420);
            for (i = 0; i < 420 * W; i++) if (Got2[i] == L'x') break;
            fprintf(f, "  %s (%d,%d) %lu codes: Res=%d count=%lu err=%lu, cells written: %s\n", call == 0 ? "W" : call == 1 ? "A" : "Attribute", cs[a].X, cs[a].Y, Counts[k], Res, got, err, i < 420 * W ? "some" : "none");
            Fails += Res || got != 0 || err != ERROR_INVALID_PARAMETER || i < 420 * W;
        }
    }
    fprintf(f, "fails=%d\ndone\n", Fails); fflush(f); return Fails;
}

START_TEST(ConsoleBigCellWrite)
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
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBigCellWrite child", FileName);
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

    ok(ExitCode == 0, "%lu checks of the large console cell writes failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}

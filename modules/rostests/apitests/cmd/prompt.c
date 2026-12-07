/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the questions that COPY, MOVE, DEL /P, RD /S, ERASE and XCOPY ask when the
 *              standard input is not a console: no question for a command given with /C or run
 *              from a batch file, a redirected answer is read as a line, the end of the input
 *              answers "no", and nothing waits for a key that nobody can press. Every started
 *              program is bounded by a timeout and ended, with everything it started, when it
 *              runs longer. The expected values were measured on Windows Server 2022 (10.0.20348).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <stdio.h>

#define ROW_TIMEOUT 15000

typedef enum { IN_NUL, IN_CLOSED_PIPE, IN_OPEN_PIPE } IN_KIND;

static char g_Dir[MAX_PATH];

static void write_text(const char *name, const char *text)
{
    char path[MAX_PATH];
    HANDLE hFile;
    DWORD written;

    _snprintf(path, sizeof(path), "%s\\%s", g_Dir, name);
    hFile = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile(%s) failed: %lu\n", path, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    WriteFile(hFile, text, (DWORD)strlen(text), &written, NULL);
    CloseHandle(hFile);
}

/* Returns the first 15 bytes of the file, or "gone" when it does not exist */
static const char *read_text(const char *name)
{
    static char buf[4][16];
    static int next;
    char path[MAX_PATH];
    HANDLE hFile;
    DWORD got = 0;
    char *res = buf[next++ & 3];

    _snprintf(path, sizeof(path), "%s\\%s", g_Dir, name);
    hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        strcpy(res, "gone");
        return res;
    }
    ReadFile(hFile, res, 15, &got, NULL);
    res[got] = 0;
    CloseHandle(hFile);
    return res;
}

static void reset_files(void)
{
    char path[MAX_PATH];

    _snprintf(path, sizeof(path), "%s\\sub", g_Dir);
    RemoveDirectoryA(path);
    write_text("a.txt", "AAA");
    write_text("b.txt", "BBB");
}

typedef struct
{
    BOOL TimedOut;
    DWORD ExitCode;
    char Out[1024];
} RUN_RESULT;

/*
 * Starts cmdline in the directory g_Dir with the standard input of the given kind (and with
 * 'input' written to a pipe first), its output in a file, and waits at most timeout_ms.
 * A program that is still running then is ended with everything it started.
 */
static void run_program(const char *cmdline, const char *copycmd, IN_KIND kind, const char *input,
                        DWORD timeout_ms, RUN_RESULT *Result)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hIn = NULL, hOut, hWrite = NULL, hJob, hRead;
    char outPath[MAX_PATH], cmd[512];
    DWORD got = 0, written, wait;
    BOOL bRes;

    memset(Result, 0, sizeof(*Result));
    _snprintf(outPath, sizeof(outPath), "%s\\out.txt", g_Dir);
    _snprintf(cmd, sizeof(cmd), "%s", cmdline);

    hOut = CreateFileA(outPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hOut != INVALID_HANDLE_VALUE, "CreateFile(out) failed: %lu\n", GetLastError());
    if (hOut == INVALID_HANDLE_VALUE)
        return;

    if (kind == IN_NUL)
    {
        hIn = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    }
    else
    {
        bRes = CreatePipe(&hRead, &hWrite, &sa, 0);
        ok(bRes, "CreatePipe failed: %lu\n", GetLastError());
        SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, 0);
        hIn = hRead;
        if (input && *input)
            WriteFile(hWrite, input, (DWORD)strlen(input), &written, NULL);
    }

    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hIn;
    si.hStdOutput = hOut;
    si.hStdError = hOut;

    if (copycmd)
        SetEnvironmentVariableA("COPYCMD", copycmd);
    bRes = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, g_Dir, &si, &pi);
    if (copycmd)
        SetEnvironmentVariableA("COPYCMD", NULL);
    ok(bRes, "CreateProcess(%s) failed: %lu\n", cmdline, GetLastError());
    if (!bRes)
    {
        CloseHandle(hOut);
        CloseHandle(hIn);
        if (hWrite) CloseHandle(hWrite);
        return;
    }

    hJob = CreateJobObjectA(NULL, NULL);
    if (hJob)
        AssignProcessToJobObject(hJob, pi.hProcess);
    ResumeThread(pi.hThread);

    if (kind == IN_CLOSED_PIPE)
    {
        CloseHandle(hWrite);
        hWrite = NULL;
    }

    wait = WaitForSingleObject(pi.hProcess, timeout_ms);
    if (wait == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(pi.hProcess, &Result->ExitCode);
    }
    else
    {
        Result->TimedOut = TRUE;
        if (hJob)
            TerminateJobObject(hJob, 99);
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 5000);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (hJob)
        CloseHandle(hJob);
    if (hWrite)
        CloseHandle(hWrite);
    CloseHandle(hIn);
    CloseHandle(hOut);

    hOut = CreateFileA(outPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hOut != INVALID_HANDLE_VALUE)
    {
        ReadFile(hOut, Result->Out, sizeof(Result->Out) - 1, &got, NULL);
        Result->Out[got] = 0;
        CloseHandle(hOut);
    }
}

static int count_of(const char *text, const char *needle)
{
    int n = 0;
    const char *p = text;

    while ((p = strstr(p, needle)) != NULL)
    {
        n++;
        p += strlen(needle);
    }
    return n;
}

/* COPY and MOVE given with /C or from a batch file do not ask, whatever the standard input is */
static void test_no_question(void)
{
    static const struct { const char *cmd; IN_KIND kind; const char *copycmd; } rows[] =
    {
        { "cmd.exe /c \"copy a.txt b.txt\"",     IN_NUL,         NULL },
        { "cmd.exe /x/d/c \"copy a.txt b.txt\"", IN_NUL,         NULL },
        { "cmd.exe /c \"copy a.txt b.txt\"",     IN_CLOSED_PIPE, NULL },
        { "cmd.exe /x/d/c \"copy a.txt b.txt\"", IN_CLOSED_PIPE, NULL },
        { "cmd.exe /c \"copy a.txt b.txt\"",     IN_OPEN_PIPE,   NULL },
        { "cmd.exe /x/d/c \"copy a.txt b.txt\"", IN_OPEN_PIPE,   NULL },
        { "cmd.exe /c \"copy a.txt b.txt\"",     IN_OPEN_PIPE,   "/Y" },
        { "cmd.exe /c \"copy /Y a.txt b.txt\"",  IN_OPEN_PIPE,   NULL },
        { "cmd.exe /c copy.bat",                 IN_OPEN_PIPE,   NULL },
        { "cmd.exe /c copy.bat",                 IN_NUL,         NULL },
    };
    unsigned i;
    RUN_RESULT res;

    write_text("copy.bat", "@copy a.txt b.txt\r\n");
    for (i = 0; i < ARRAYSIZE(rows); i++)
    {
        reset_files();
        run_program(rows[i].cmd, rows[i].copycmd, rows[i].kind, "", ROW_TIMEOUT, &res);
        ok(!res.TimedOut, "copy %u (%s): still running after %u ms (waits for an answer?)\n",
           i, rows[i].cmd, ROW_TIMEOUT);
        ok(!strcmp(read_text("b.txt"), "AAA"), "copy %u (%s): b.txt is '%s', expected overwritten\n",
           i, rows[i].cmd, read_text("b.txt"));
        ok(!strstr(res.Out, "Overwrite"), "copy %u (%s): a question was asked: '%s'\n", i, rows[i].cmd, res.Out);
    }

    /* MOVE */
    for (i = 0; i < 3; i++)
    {
        static const char *cmds[3] = { "cmd.exe /c \"move a.txt b.txt\"", "cmd.exe /x/d/c \"move a.txt b.txt\"",
                                       "cmd.exe /c \"move a.txt b.txt\"" };

        reset_files();
        run_program(cmds[i], i == 2 ? "/Y" : NULL, i == 1 ? IN_NUL : IN_OPEN_PIPE, "", ROW_TIMEOUT, &res);
        ok(!res.TimedOut, "move %u: still running after %u ms\n", i, ROW_TIMEOUT);
        ok(!strcmp(read_text("b.txt"), "AAA"), "move %u: b.txt is '%s', expected 'AAA'\n", i, read_text("b.txt"));
        ok(!strcmp(read_text("a.txt"), "gone"), "move %u: a.txt is '%s', expected moved\n", i, read_text("a.txt"));
        ok(!strstr(res.Out, "Overwrite"), "move %u: a question was asked: '%s'\n", i, res.Out);
    }
}

/* With /-Y or COPYCMD=/-Y the question is asked; the redirected answer is read as a line */
static void test_answers(void)
{
    static const struct
    {
        const char *cmd;
        const char *copycmd;
        IN_KIND kind;
        const char *input;
        const char *expected;   /* b.txt after */
        int prompts;            /* how many times the question is written */
    } rows[] =
    {
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_NUL,         "",           "BBB", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "",           "BBB", 1 },
        { "cmd.exe /c \"copy a.txt b.txt\"",     "/-Y", IN_NUL,         "",           "BBB", 1 },
        { "cmd.exe /x/d/c \"copy a.txt b.txt\"", "/-Y", IN_CLOSED_PIPE, "",           "BBB", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "y\r\n",      "AAA", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "Y\r\n",      "AAA", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "yes\r\n",    "AAA", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "a\r\n",      "AAA", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "n\r\n",      "BBB", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_OPEN_PIPE,   "y\r\n",      "AAA", 1 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_OPEN_PIPE,   "n\r\n",      "BBB", 1 },
        /* an answer that is no answer is asked again */
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "x\r\ny\r\n", "AAA", 2 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "\r\ny\r\n",  "AAA", 2 },
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "\r\n",       "BBB", 2 },
        /* an unfinished line is no answer */
        { "cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL,  IN_CLOSED_PIPE, "y",          "BBB", 1 },
    };
    unsigned i;
    RUN_RESULT res;

    for (i = 0; i < ARRAYSIZE(rows); i++)
    {
        reset_files();
        run_program(rows[i].cmd, rows[i].copycmd, rows[i].kind, rows[i].input, ROW_TIMEOUT, &res);
        ok(!res.TimedOut, "answer %u (%s, input '%s'): still running after %u ms\n",
           i, rows[i].cmd, rows[i].input, ROW_TIMEOUT);
        ok(!strcmp(read_text("b.txt"), rows[i].expected), "answer %u (%s, input '%s'): b.txt is '%s', expected '%s'\n",
           i, rows[i].cmd, rows[i].input, read_text("b.txt"), rows[i].expected);
        ok(count_of(res.Out, "Overwrite") == rows[i].prompts,
           "answer %u (%s, input '%s'): question written %d times, expected %d: '%s'\n",
           i, rows[i].cmd, rows[i].input, count_of(res.Out, "Overwrite"), rows[i].prompts, res.Out);
    }

    /* MOVE asks with /-Y (the file name in the question is the full path) */
    reset_files();
    run_program("cmd.exe /c \"move /-Y a.txt b.txt\"", NULL, IN_NUL, "", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "move /-Y: still running after %u ms\n", ROW_TIMEOUT);
    ok(!strcmp(read_text("b.txt"), "BBB") && !strcmp(read_text("a.txt"), "AAA"),
       "move /-Y with no input: a.txt '%s', b.txt '%s'\n", read_text("a.txt"), read_text("b.txt"));
    ok(strstr(res.Out, "Overwrite") != NULL, "move /-Y with no input: no question: '%s'\n", res.Out);

    reset_files();
    run_program("cmd.exe /c \"move /-Y a.txt b.txt\"", NULL, IN_CLOSED_PIPE, "y\r\n", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "move /-Y y: still running after %u ms\n", ROW_TIMEOUT);
    ok(!strcmp(read_text("b.txt"), "AAA") && !strcmp(read_text("a.txt"), "gone"),
       "move /-Y with y: a.txt '%s', b.txt '%s'\n", read_text("a.txt"), read_text("b.txt"));

    /* The question waits for an answer when the input is open and empty (the only case that waits) */
    reset_files();
    run_program("cmd.exe /c \"copy /-Y a.txt b.txt\"", NULL, IN_OPEN_PIPE, "", 2500, &res);
    ok(res.TimedOut, "copy /-Y on an open empty input did not wait for the answer\n");
    ok(!strcmp(read_text("b.txt"), "BBB"), "copy /-Y waiting: b.txt is '%s'\n", read_text("b.txt"));
}

/* DEL /P, RD /S and ERASE of everything: the question is written, the end of the input is "no" */
static void test_other_questions(void)
{
    static const struct
    {
        const char *cmd;
        const char *question;
        IN_KIND kind;
        const char *input;
        BOOL expect_removed;
    } rows[] =
    {
        /* Windows writes "<path>, Delete (Y/N)?": only the end of the question is compared here */
        { "cmd.exe /c \"del /p a.txt\"",  "(Y/N)?",              IN_NUL,         "",      FALSE },
        { "cmd.exe /c \"del /p a.txt\"",  "(Y/N)?",              IN_CLOSED_PIPE, "",      FALSE },
        { "cmd.exe /c \"del /p a.txt\"",  "(Y/N)?",              IN_CLOSED_PIPE, "y\r\n", TRUE  },
        { "cmd.exe /c \"del /p a.txt\"",  "(Y/N)?",              IN_CLOSED_PIPE, "n\r\n", FALSE },
        { "cmd.exe /c \"erase *.*\"",     "Are you sure (Y/N)?", IN_NUL,         "",      FALSE },
        { "cmd.exe /c \"erase *.*\"",     "Are you sure (Y/N)?", IN_CLOSED_PIPE, "y\r\n", TRUE  },
    };
    unsigned i;
    RUN_RESULT res;

    for (i = 0; i < ARRAYSIZE(rows); i++)
    {
        reset_files();
        run_program(rows[i].cmd, NULL, rows[i].kind, rows[i].input, ROW_TIMEOUT, &res);
        ok(!res.TimedOut, "question %u (%s, input '%s'): still running after %u ms\n",
           i, rows[i].cmd, rows[i].input, ROW_TIMEOUT);
        ok(strstr(res.Out, rows[i].question) != NULL, "question %u (%s): no '%s' in '%s'\n",
           i, rows[i].cmd, rows[i].question, res.Out);
        ok((strcmp(read_text("a.txt"), "gone") == 0) == rows[i].expect_removed,
           "question %u (%s, input '%s'): a.txt is '%s'\n", i, rows[i].cmd, rows[i].input, read_text("a.txt"));
    }

    /* RD /S of a directory */
    for (i = 0; i < 3; i++)
    {
        static const char *inputs[3] = { "", "y\r\n", "n\r\n" };
        static const IN_KIND kinds[3] = { IN_NUL, IN_CLOSED_PIPE, IN_CLOSED_PIPE };
        char path[MAX_PATH];
        BOOL there;

        reset_files();
        _snprintf(path, sizeof(path), "%s\\sub", g_Dir);
        CreateDirectoryA(path, NULL);
        write_text("sub\\f.txt", "FFF");
        run_program("cmd.exe /c \"rd /s sub\"", NULL, kinds[i], inputs[i], ROW_TIMEOUT, &res);
        ok(!res.TimedOut, "rd /s %u: still running after %u ms\n", i, ROW_TIMEOUT);
        ok(strstr(res.Out, "Are you sure (Y/N)?") != NULL, "rd /s %u: no question in '%s'\n", i, res.Out);
        there = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
        ok(there == (i != 1), "rd /s %u: directory %s\n", i, there ? "still there" : "removed");
        _snprintf(path, sizeof(path), "%s\\sub\\f.txt", g_Dir);
        DeleteFileA(path);
        _snprintf(path, sizeof(path), "%s\\sub", g_Dir);
        RemoveDirectoryA(path);
    }
}

/* xcopy asks too (also under /C); the end of the input ends it with 2 instead of asking for ever */
static void test_xcopy(void)
{
    RUN_RESULT res;

    reset_files();
    run_program("cmd.exe /c \"xcopy a.txt b.txt\"", NULL, IN_NUL, "", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "xcopy with no input: still running after %u ms\n", ROW_TIMEOUT);
    ok(res.ExitCode == 2, "xcopy with no input: exit code %lu, expected 2\n", res.ExitCode);
    ok(!strcmp(read_text("b.txt"), "BBB"), "xcopy with no input: b.txt is '%s'\n", read_text("b.txt"));
    ok(strstr(res.Out, "Overwrite") != NULL, "xcopy with no input: no question in '%s'\n", res.Out);

    reset_files();
    run_program("cmd.exe /c \"xcopy a.txt b.txt\"", NULL, IN_CLOSED_PIPE, "y\r\n", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "xcopy y: still running after %u ms\n", ROW_TIMEOUT);
    ok(!strcmp(read_text("b.txt"), "AAA"), "xcopy y: b.txt is '%s'\n", read_text("b.txt"));

    reset_files();
    run_program("cmd.exe /c \"xcopy a.txt b.txt\"", NULL, IN_CLOSED_PIPE, "n\r\n", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "xcopy n: still running after %u ms\n", ROW_TIMEOUT);
    ok(!strcmp(read_text("b.txt"), "BBB"), "xcopy n: b.txt is '%s'\n", read_text("b.txt"));

    reset_files();
    run_program("cmd.exe /c \"xcopy a.txt b.txt\"", "/Y", IN_NUL, "", ROW_TIMEOUT, &res);
    ok(!res.TimedOut, "xcopy with COPYCMD=/Y: still running after %u ms\n", ROW_TIMEOUT);
    ok(!strcmp(read_text("b.txt"), "AAA"), "xcopy with COPYCMD=/Y: b.txt is '%s'\n", read_text("b.txt"));
}

START_TEST(prompt)
{
    char tmp[MAX_PATH], path[MAX_PATH];
    static const char *files[] = { "a.txt", "b.txt", "copy.bat", "out.txt", "sub\\f.txt", NULL };
    int i;

    GetTempPathA(sizeof(tmp), tmp);
    _snprintf(g_Dir, sizeof(g_Dir), "%scmdprompt%lu", tmp, GetCurrentProcessId());
    ok(CreateDirectoryA(g_Dir, NULL), "CreateDirectory(%s) failed: %lu\n", g_Dir, GetLastError());

    test_no_question();
    test_answers();
    test_other_questions();
    test_xcopy();

    for (i = 0; files[i]; i++)
    {
        _snprintf(path, sizeof(path), "%s\\%s", g_Dir, files[i]);
        DeleteFileA(path);
    }
    _snprintf(path, sizeof(path), "%s\\sub", g_Dir);
    RemoveDirectoryA(path);
    RemoveDirectoryA(g_Dir);
}

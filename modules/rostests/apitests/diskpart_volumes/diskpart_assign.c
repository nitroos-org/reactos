/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     diskpart.exe "assign letter=X" with a letter another volume holds: the command fails with the
 *              Virtual Disk Service error "drive letter not free" (level 0x8004255C in a script, as measured on
 *              Windows) and does not say it assigned the letter; the volume that holds the letter keeps it.
 *              Uses the first volume that has no letter and is neither a boot nor a system volume; without one
 *              the test is skipped.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define LETTER_NOT_FREE ((DWORD)0x8004255C)

static DWORD g_ExitCode;

static BOOL RunText(const char *Text, char *Out, size_t OutSize)
{
    char Dir[MAX_PATH], Script[MAX_PATH], Tmp[MAX_PATH], Sys[MAX_PATH], Cmd[3 * MAX_PATH];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE h;
    DWORD Got = 0, i;

    GetTempPathA(sizeof(Dir), Dir);
    GetTempFileNameA(Dir, "dpa", 0, Script);
    h = CreateFileA(Script, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(h, Text, (DWORD)strlen(Text), &Got, NULL);
    CloseHandle(h);
    GetTempFileNameA(Dir, "dpb", 0, Tmp);
    h = CreateFileA(Tmp, GENERIC_WRITE, FILE_SHARE_READ, &Sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    GetSystemDirectoryA(Sys, sizeof(Sys));
    sprintf(Cmd, "\"%s\\diskpart.exe\" /s \"%s\"", Sys, Script);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Si.hStdOutput = h;
    Si.hStdError = h;
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "cannot start %s: %lu\n", Cmd, GetLastError());
        CloseHandle(h);
        DeleteFileA(Tmp);
        DeleteFileA(Script);
        return FALSE;
    }
    if (WaitForSingleObject(Pi.hProcess, 60000) != WAIT_OBJECT_0)
    {
        TerminateProcess(Pi.hProcess, 99);
        ok(0, "diskpart /s did not end\n");
    }
    g_ExitCode = 0;
    GetExitCodeProcess(Pi.hProcess, &g_ExitCode);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    CloseHandle(h);
    h = CreateFileA(Tmp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    Got = 0;
    if (h != INVALID_HANDLE_VALUE)
    {
        ReadFile(h, Out, (DWORD)(OutSize - 1), &Got, NULL);
        CloseHandle(h);
    }
    Out[Got] = 0;
    /* a volume without a letter prints a NUL character in the letter column: make it a blank */
    for (i = 0; i < Got; i++)
        if (Out[i] == 0)
            Out[i] = ' ';
    DeleteFileA(Tmp);
    DeleteFileA(Script);
    return Got != 0;
}

START_TEST(diskpart_assign)
{
    static char Out[16384], After[16384];
    char *Head, *Line, *Next, Script[128];
    int LtrCol, Number, Free = -1;
    char BootLetter = 0;

    ok(RunText("list volume\r\n", Out, sizeof(Out)), "no output of list volume\n");
    Head = strstr(Out, "Volume ###");
    if (Head == NULL)
    {
        skip("no volume list\n");
        return;
    }
    while (Head > Out && Head[-1] != 10)
        Head--;
    LtrCol = (int)(strstr(Head, "Ltr") - Head) + 1;
    for (Line = strchr(Head, '\n'); Line != NULL; Line = Next)
    {
        Line++;
        Next = strchr(Line, '\n');
        if (Next)
            *Next = 0;
        if (sscanf(Line, " * Volume %d", &Number) == 1 || sscanf(Line, " Volume %d", &Number) == 1)
        {
            BOOL HasLetter = (int)strlen(Line) > LtrCol && isalpha((unsigned char)Line[LtrCol]);

            if (HasLetter && strstr(Line, "Boot"))
                BootLetter = Line[LtrCol];
            else if (!HasLetter && Free < 0 && !strstr(Line, "System") && !strstr(Line, "Boot") && !strstr(Line, "DVD"))
                Free = Number;
        }
        if (!Next)
            break;
    }
    if (!BootLetter || Free < 0)
    {
        skip("no volume without a letter (%d) or no boot letter (%c)\n", Free, BootLetter ? BootLetter : '?');
        return;
    }

    sprintf(Script, "select volume %d\r\nassign letter=%c\r\n", Free, BootLetter);
    ok(RunText(Script, Out, sizeof(Out)), "no output of assign\n");
    ok(strstr(Out, "successfully") == NULL, "the assign of the letter of the boot volume says it succeeded:\n%s\n", Out);
    ok(g_ExitCode == LETTER_NOT_FREE, "the level of the failed assign is 0x%lx, expected 0x%lx\n", g_ExitCode, LETTER_NOT_FREE);

    ok(RunText("list volume\r\n", After, sizeof(After)), "no output of list volume\n");
    ok(strstr(After, "Boot") != NULL, "the boot volume is gone from the list\n");
    {
        char *p = strstr(After, "Boot");
        char *ls = p;
        while (ls > After && ls[-1] != '\n')
            ls--;
        ok(isalpha((unsigned char)ls[LtrCol]) && ls[LtrCol] == BootLetter, "the boot volume lost its letter %c: %.60s\n", BootLetter, ls);
    }
}

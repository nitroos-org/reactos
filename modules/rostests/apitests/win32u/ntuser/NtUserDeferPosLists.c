/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Lists of deferred window positions do not stay behind: not when the list cannot be allocated,
 *              and not when the process goes without ending them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "../win32nt.h"

/* A count whose list has a size in bytes, but one that no pool holds */
#ifdef _WIN64
#define TOO_MANY 0x7FFFFFFF
#else
#define TOO_MANY 0x01000000
#endif

#define FAILED_ROUNDS   12000   /* more than one process may hold of user objects */
#define CHILD_LISTS     3000
#define ALL_LISTS       40000   /* more than the user handle table of a session has entries */
#define MAX_CHILDREN    60

/* Begins lists and goes without ending them; the exit code is the number of lists */
static DWORD
ChildMany(void)
{
    DWORD i;

    for (i = 0; i < CHILD_LISTS; i++)
    {
        if (BeginDeferWindowPos(1) == NULL)
            break;
    }
    return i;
}

/* Begins one list and goes without ending it; the exit code is its handle */
static DWORD
ChildOne(void)
{
    return (DWORD)(ULONG_PTR)BeginDeferWindowPos(1);
}

static BOOL
RunChild(const char *Mode, DWORD *ExitCode)
{
    char Path[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    BOOL Ended;

    *ExitCode = 0;
    if (!GetModuleFileNameA(NULL, Path, sizeof(Path)))
        return FALSE;
    sprintf(Command, "\"%s\" NtUserDeferPosLists %s", Path, Mode);
    if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
        return FALSE;
    Ended = (WaitForSingleObject(Process.hProcess, 120000) == WAIT_OBJECT_0) &&
            GetExitCodeProcess(Process.hProcess, ExitCode);
    if (!Ended)
        TerminateProcess(Process.hProcess, 0);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Ended;
}

static BOOL
ListWorks(HWND hwnd)
{
    HDWP Positions;

    Positions = BeginDeferWindowPos(1);
    if (Positions == NULL)
        return FALSE;
    Positions = DeferWindowPos(Positions, hwnd, NULL, 21, 31, 40, 50, SWP_NOZORDER | SWP_NOACTIVATE);
    if (Positions == NULL)
        return FALSE;
    return EndDeferWindowPos(Positions);
}

static void
Test_FailedList(HWND hwnd)
{
    HDWP Positions;
    DWORD i, Refused = 0, Ended = 0, Before, After;

    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);

    for (i = 0; i < FAILED_ROUNDS; i++)
    {
        Positions = BeginDeferWindowPos(TOO_MANY);
        if (Positions == NULL)
            Refused++;
        else if (EndDeferWindowPos(Positions))
            Ended++;
    }
    ok(Refused + Ended == FAILED_ROUNDS, "%lu lists refused and %lu ended of %u\n", Refused, Ended, FAILED_ROUNDS);
    ok(Refused == FAILED_ROUNDS, "A list of 0x%x entries was made %lu times\n", TOO_MANY, Ended);

    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(After == Before, "User objects of the process: %lu before, %lu after\n", Before, After);

    ok(ListWorks(hwnd), "A list after the refused ones failed (%lu)\n", GetLastError());
}

static void
Test_EndedList(HWND hwnd)
{
    DWORD i, Worked = 0, Before, After;

    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (i = 0; i < FAILED_ROUNDS; i++)
    {
        if (ListWorks(hwnd))
            Worked++;
    }
    ok(Worked == FAILED_ROUNDS, "%lu of %u lists were begun, used and ended\n", Worked, FAILED_ROUNDS);
    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(After == Before, "User objects of the process: %lu before, %lu after\n", Before, After);
}

static void
Test_ProcessExit(HWND hwnd)
{
    DWORD Code, Children = 0, Lists = 0, Fewest = MAXDWORD;
    HDWP Positions, Result;
    HWND hwnd2;

    /* The handle of a list is no handle any more when its process is gone */
    if (RunChild("one", &Code) && Code != 0)
    {
        Positions = (HDWP)(ULONG_PTR)Code;
        SetLastError(0xdeadbeef);
        Result = DeferWindowPos(Positions, hwnd, NULL, 22, 32, 40, 50, SWP_NOZORDER | SWP_NOACTIVATE);
        ok(Result == NULL, "DeferWindowPos took the list of a process that is gone\n");
        ok(GetLastError() == ERROR_INVALID_DWP_HANDLE, "Last error %lu\n", GetLastError());
        SetLastError(0xdeadbeef);
        ok(!EndDeferWindowPos(Positions), "EndDeferWindowPos took the list of a process that is gone\n");
        ok(GetLastError() == ERROR_INVALID_DWP_HANDLE, "Last error %lu\n", GetLastError());
    }
    else
    {
        ok(FALSE, "The child process with one list did not run (%lu)\n", GetLastError());
    }

    /* More lists left behind, by one process after the other, than there are user handles */
    while (Lists < ALL_LISTS && Children < MAX_CHILDREN)
    {
        if (!RunChild("many", &Code))
            break;
        Children++;
        Lists += Code;
        if (Code < Fewest)
            Fewest = Code;
    }
    trace("%lu processes left %lu lists behind\n", Children, Lists);
    ok(Lists >= ALL_LISTS, "%lu processes began %lu lists\n", Children, Lists);
    ok(Children != 0 && Fewest == CHILD_LISTS, "A process began %lu lists of %u\n", Fewest, CHILD_LISTS);

    ok(ListWorks(hwnd), "A list after those of the processes failed (%lu)\n", GetLastError());
    hwnd2 = CreateWindowExW(0, L"static", NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd2 != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (hwnd2 != NULL)
        DestroyWindow(hwnd2);
}

START_TEST(NtUserDeferPosLists)
{
    char **argv;
    int argc;
    HWND hwnd;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "many"))
        ExitProcess(ChildMany());
    if (argc >= 3 && !strcmp(argv[2], "one"))
        ExitProcess(ChildOne());

    hwnd = CreateWindowExW(0, L"static", NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (hwnd == NULL)
        return;

    Test_EndedList(hwnd);
    Test_FailedList(hwnd);
    Test_ProcessExit(hwnd);

    DestroyWindow(hwnd);
}

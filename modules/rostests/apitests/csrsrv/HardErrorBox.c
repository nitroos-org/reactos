/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hard error boxes stay off the CSR API threads: an unanswered box does not stop other clients or their
 *              boxes, a box stays when its client has ended, and the number of boxes is bounded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The boxes are service notification boxes with a timeout of their own, so none of them is left on the screen
 * whatever happens to this test: each one goes away by itself a few seconds after it appeared.
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <ndk/ntndk.h>
#include <winuser.h>
#include <stdio.h>
#include <string.h>

#define MANY_THREADS    6
#define MANY_TIMEOUT    7000
#define FLOOD_THREADS   90
#define FILL_TIMEOUT    10000   /* the boxes that fill the screen, raised one at a time */
#define FLOOD_TIMEOUT   1000    /* the boxes raised at once after them */
#define MAX_SHOWN       16
#define MAX_WAITING     64
#define BOX_CAPTION     L"HardErrorBox"

static volatile LONG g_Returned;
static ULONG g_Timeout;

static DWORD WINAPI RaiseThread(PVOID Context)
{
    UNICODE_STRING Text, Caption;
    ULONG_PTR Parameters[4];
    ULONG Response;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);
    RtlInitUnicodeString(&Text, L"HardErrorBox test: a box that goes away by itself");
    RtlInitUnicodeString(&Caption, BOX_CAPTION);
    Parameters[0] = (ULONG_PTR)&Text;
    Parameters[1] = (ULONG_PTR)&Caption;
    Parameters[2] = MB_OK;
    Parameters[3] = g_Timeout;
    Status = NtRaiseHardError(STATUS_SERVICE_NOTIFICATION, 4, 3, Parameters, OptionOk, &Response);
    if (NT_SUCCESS(Status))
        InterlockedIncrement(&g_Returned);
    return 0;
}

static void StartRaisers(int Threads, ULONG Timeout)
{
    int i;

    g_Timeout = Timeout;
    SetErrorMode(0);
    for (i = 0; i < Threads; i++)
    {
        HANDLE Thread = CreateThread(NULL, 0, RaiseThread, NULL, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
    }
}

/* Wait until Threads calls have come back; FALSE after about 50 seconds */
static BOOL WaitReturned(int Threads)
{
    int i;

    for (i = 0; i < 500 && g_Returned < Threads; i++)
        Sleep(100);
    return g_Returned >= Threads;
}

typedef struct
{
    DWORD Skip;
    int Count;
} COUNT;

static BOOL CALLBACK CountBox(HWND hWnd, LPARAM lParam)
{
    COUNT *Count = (COUNT *)lParam;
    WCHAR Class[32], Title[32];
    DWORD Pid;

    if (!IsWindowVisible(hWnd) || !GetClassNameW(hWnd, Class, _countof(Class)) || wcscmp(Class, L"#32770"))
        return TRUE;
    /* only the boxes of this test: another box may be on the screen, and may go away while the test runs */
    if (!GetWindowTextW(hWnd, Title, _countof(Title)) || wcscmp(Title, BOX_CAPTION))
        return TRUE;
    GetWindowThreadProcessId(hWnd, &Pid);
    if (Pid != Count->Skip)
        Count->Count++;
    return TRUE;
}

/* Visible message boxes of this test that this process does not own */
static int CountBoxes(void)
{
    COUNT Count;

    Count.Skip = GetCurrentProcessId();
    Count.Count = 0;
    EnumWindows(CountBox, (LPARAM)&Count);
    return Count.Count;
}

/* Wait until no more than Limit boxes are on the screen; the count at the end */
static int WaitBoxes(int Limit, int Seconds)
{
    int i, Count = 0;

    for (i = 0; i < Seconds * 5; i++)
    {
        Count = CountBoxes();
        if (Count <= Limit)
            break;
        Sleep(200);
    }
    return Count;
}

/* Wait until at least Wanted boxes are on the screen; the count at the end */
static int WaitForBoxes(int Wanted, int Seconds)
{
    int i, Count = 0;

    for (i = 0; i < Seconds * 10; i++)
    {
        Count = CountBoxes();
        if (Count >= Wanted)
            break;
        Sleep(100);
    }
    return Count;
}

/* The exit code is the number of calls that came back, by the time Hold has passed */
static void RunChild(PCSTR Mode)
{
    if (!strcmp(Mode, "many"))
    {
        StartRaisers(MANY_THREADS, MANY_TIMEOUT);
        ExitProcess(WaitReturned(MANY_THREADS) ? (UINT)g_Returned : 0x1000 + (UINT)g_Returned);
    }
    if (!strcmp(Mode, "one"))
    {
        /* The process ends with its box on the screen */
        StartRaisers(1, MANY_TIMEOUT);
        Sleep(600);
        ExitProcess(0);
    }
    if (!strcmp(Mode, "flood"))
    {
        UINT First;
        int i;

        /* A hard error that finds no free CSR API thread is answered at once without a box, so a burst does not say how
           many boxes it leaves (ours today, Windows not measured): the boxes that fill the screen are raised one at a
           time, each has to appear, and only then the others are raised at once */
        for (i = 0; i < MAX_SHOWN; i++)
        {
            StartRaisers(1, FILL_TIMEOUT);
            if (WaitForBoxes(i + 1, 5) < i + 1)
                ExitProcess(0x2000 + i);
        }
        StartRaisers(FLOOD_THREADS - MAX_SHOWN, FLOOD_TIMEOUT);
        Sleep(1000);
        First = (UINT)g_Returned;
        ExitProcess(WaitReturned(FLOOD_THREADS) ? First : 0x1000 + First);
    }
}

static BOOL StartSelf(PCSTR Mode, PROCESS_INFORMATION *pi)
{
    CHAR Path[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    int Len = GetModuleFileNameA(NULL, Path, MAX_PATH);

    sprintf(Path + Len, "\" HardErrorBox %s", Mode);
    memmove(Path + 1, Path, strlen(Path) + 1);
    Path[0] = '"';
    return CreateProcessA(NULL, Path, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_DEFAULT_ERROR_MODE, NULL, NULL, &si, pi);
}

/* The exit code of a process of this test, 0xdead when it did not end */
static DWORD EndOf(PROCESS_INFORMATION *pi, DWORD Seconds)
{
    DWORD Wait = WaitForSingleObject(pi->hProcess, Seconds * 1000), Code = 0xdead;

    ok(Wait == WAIT_OBJECT_0, "A process of the test did not end: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(pi->hProcess, 1);
    else
        GetExitCodeProcess(pi->hProcess, &Code);
    CloseHandle(pi->hThread);
    CloseHandle(pi->hProcess);
    return Code;
}

START_TEST(HardErrorBox)
{
    PCHAR *Argv;
    int Argc, Before, Now, After, Most, i;
    USEROBJECTFLAGS Flags;
    PROCESS_INFORMATION Many, One, Quick, Flood;
    BOOL Started;
    UINT Mode;
    DWORD Code;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 3 && strcmp(Argv[2], "quick"))
    {
        RunChild(Argv[2]);
        return;
    }
    if (Argc >= 3)
        return;

    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &Flags, sizeof(Flags), NULL) ||
        !(Flags.dwFlags & WSF_VISIBLE))
    {
        skip("No interactive window station\n");
        return;
    }

    Mode = SetErrorMode(0);
    SetErrorMode(Mode);
    Before = CountBoxes();
    trace("error mode of this process 0x%x, boxes on the screen before: %d\n", Mode, Before);

    /* One client's boxes are on the screen together, and the API threads are not held */
    Started = StartSelf("many", &Many);
    ok(Started, "Cannot start the first client: %lu\n", GetLastError());
    if (!Started)
        return;
    Now = WaitForBoxes(Before + MANY_THREADS, 5);
    trace("with the first client: %d\n", Now);
    ok(Now - Before == MANY_THREADS, "%d boxes on the screen, expected %d\n", Now - Before, MANY_THREADS);

    /* The box of a client that has ended stays, and another client's box appears while the first ones are unanswered */
    Started = StartSelf("one", &One);
    ok(Started, "Cannot start the second client: %lu\n", GetLastError());
    if (Started)
    {
        Code = EndOf(&One, 15);
        ok(Code == 0, "The second client ended with %lx\n", Code);
        /* time in which a box of the ended client would wrongly be taken away */
        Sleep(1000);
        Now = CountBoxes();
        trace("with the second client, which has ended: %d\n", Now);
        ok(Now - Before == MANY_THREADS + 1, "%d boxes on the screen, expected %d\n", Now - Before, MANY_THREADS + 1);
    }

    /* A call another client makes through the CSR server completes while those boxes are unanswered */
    Started = StartSelf("quick", &Quick);
    ok(Started, "Cannot start the third client: %lu\n", GetLastError());
    if (Started)
    {
        Code = EndOf(&Quick, 15);
        ok(Code == 0, "The third client ended with %lx\n", Code);
    }

    /* The boxes end by their timeouts: every call of the first client comes back, and no box is left */
    Code = EndOf(&Many, 40);
    ok(Code == MANY_THREADS, "%lx calls of the first client came back, expected %d\n", Code, MANY_THREADS);
    After = WaitBoxes(Before, 15);
    ok(After <= Before, "%d boxes are still on the screen\n", After - Before);

    /* Many boxes: HE_MAX_SHOWN_BOXES are shown, no more than HE_MAX_WAITING_BOXES wait, the others are answered at once */
    Started = StartSelf("flood", &Flood);
    ok(Started, "Cannot start the fourth client: %lu\n", GetLastError());
    if (!Started)
        return;
    Now = WaitForBoxes(Before + MAX_SHOWN, 15);
    trace("with %d raising threads: %d boxes\n", FLOOD_THREADS, Now);
    ok(Now - Before == MAX_SHOWN, "%d boxes on the screen, expected %d\n", Now - Before, MAX_SHOWN);
    /* While waiting boxes take the places of the ones that time out, there are never more */
    Most = Now;
    for (i = 0; i < 600 && WaitForSingleObject(Flood.hProcess, 100) == WAIT_TIMEOUT; i++)
    {
        Now = CountBoxes();
        if (Now > Most)
            Most = Now;
    }
    ok(Most - Before <= MAX_SHOWN, "%d boxes on the screen at once, at most %d expected\n", Most - Before, MAX_SHOWN);
    /* Every call gets an answer. At least the ones beyond the bounds get it at once; there may be more of those, the
       ones that found no free API thread */
    Code = EndOf(&Flood, 60);
    ok(Code < 0x1000 || Code >= 0x2000, "Not every call came back, %lu had at once\n", Code - 0x1000);
    ok(Code < 0x2000, "Box %lu, raised alone, did not appear\n", Code - 0x2000 + 1);
    if (Code < 0x1000)
    {
        trace("calls that came back at once: %lu\n", Code);
        ok(Code >= FLOOD_THREADS - MAX_SHOWN - MAX_WAITING, "%lu calls came back at once, expected %d or more\n",
           Code, FLOOD_THREADS - MAX_SHOWN - MAX_WAITING);
    }
    After = WaitBoxes(Before, 20);
    ok(After <= Before, "%d boxes are still on the screen at the end\n", After - Before);
}

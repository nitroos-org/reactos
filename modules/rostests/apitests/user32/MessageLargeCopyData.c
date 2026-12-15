/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_COPYDATA with up to 64 MB of data sent to a window of another thread and of another process (of
 *              the same and of the other bitness): the window procedure gets the record and all of the data, and
 *              nothing it changes comes back to the sender
 *
 * Over 16 KB the data does not fit on the stack of the receiving thread: win32k hands the window procedure a block
 * of the receiving process. A 32-bit program on a 64-bit system gets the 32-bit record there.
 */

#include "precomp.h"
#include <ndk/psfuncs.h>

#define LC_CLASS   L"MsgLargeCopyData"
#define LC_EXIT    0x7e1  /* wParam: the receiving thread ends inside the window procedure */
#define LC_EXIT_SIZE (2 * 1024 * 1024)
#define LC_DWDATA  0x5a17c0deu
/* the result of the window procedure: one bit per check that held */
#define LC_REPLY   0x700
#define LC_SIZE    0x01  /* cbData is wParam */
#define LC_DATA    0x02  /* dwData is LC_DWDATA */
#define LC_POINTER 0x04  /* lpData is not NULL */
#define LC_BYTES   0x08  /* every byte as the sender wrote it */
#define LC_ALL     (LC_REPLY | LC_SIZE | LC_DATA | LC_POINTER | LC_BYTES)

static const SIZE_T g_Sizes[] = { 16000, 16384, 17408, 1024 * 1024, 16 * 1024 * 1024, 64 * 1024 * 1024 };

static LONG g_ExitCalls;

static BYTE Pattern(SIZE_T i, SIZE_T Size)
{
    return (BYTE)(i ^ (i >> 9) ^ Size);
}

/* A 32-bit process of a 32-bit system, the first message to a new process with a record and data that still go
   onto its stack (16 KB at most; see the rows) */
static BOOL OnNewStack(SIZE_T Size, BOOL Process)
{
    BOOL Wow64 = FALSE;

    if (sizeof(void *) != 4 || (IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64))
        return FALSE;
    return Process && Size == g_Sizes[0] && Size + sizeof(COPYDATASTRUCT) <= 16384;
}

static LRESULT CALLBACK LcWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_COPYDATA && wParam == LC_EXIT)
    {
        COPYDATASTRUCT *Cds = (COPYDATASTRUCT *)lParam;

        if (Cds && Cds->cbData == LC_EXIT_SIZE && Cds->lpData)
            InterlockedIncrement(&g_ExitCalls);
        ExitThread(0);
    }
    if (Msg == WM_COPYDATA)
    {
        COPYDATASTRUCT *Cds = (COPYDATASTRUCT *)lParam;
        PBYTE Data;
        LRESULT Ret = LC_REPLY;
        SIZE_T i, Size;

        if (!Cds)
            return 0;
        Size = Cds->cbData;
        Data = Cds->lpData;
        if (Size == wParam)
            Ret |= LC_SIZE;
        if (Cds->dwData == LC_DWDATA)
            Ret |= LC_DATA;
        if (Data)
        {
            Ret |= LC_POINTER;
            for (i = 0; i < Size && Data[i] == Pattern(i, Size); i++)
                ;
            if (i == Size)
                Ret |= LC_BYTES;
            /* the receiver's copy: none of this may reach the sender */
            for (i = 0; i < Size; i += 4096)
                Data[i] = ~Data[i];
            if (Size)
                Data[Size - 1] = ~Data[Size - 1];
        }
        Cds->cbData = 0;
        Cds->dwData = 0;
        Cds->lpData = NULL;
        return Ret;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void Register(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = LcWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = LC_CLASS;
    RegisterClassW(&wc);
}

static DWORD WINAPI LcThread(LPVOID Param)
{
    HWND *Window = Param;
    MSG Msg;

    *Window = CreateWindowExW(0, LC_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                              GetModuleHandleW(NULL), NULL);
    if (!*Window)
        return 1;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

static void ChildProcess(const char *Title)
{
    WCHAR wTitle[64];
    HWND Window;
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    Register();
    Window = CreateWindowExW(0, LC_CLASS, wTitle, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                             GetModuleHandleW(NULL), NULL);
    while (Window && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void Rows(HWND Window, const char *Who, BOOL Process)
{
    PBYTE Buffer;
    SIZE_T Max = g_Sizes[ARRAYSIZE(g_Sizes) - 1], i, k;

    Buffer = VirtualAlloc(NULL, Max, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Buffer != NULL, "%s: VirtualAlloc failed with %lu\n", Who, GetLastError());
    if (!Buffer)
        return;

    for (i = 0; i < ARRAYSIZE(g_Sizes); i++)
    {
        SIZE_T Size = g_Sizes[i];
        COPYDATASTRUCT Cds;
        DWORD_PTR Result = 0xdead;
        DWORD Error, Start, Took;
        LRESULT Ret;

        for (k = 0; k < Size; k++)
            Buffer[k] = Pattern(k, Size);
        Cds.dwData = LC_DWDATA;
        Cds.cbData = (DWORD)Size;
        Cds.lpData = Buffer;
        SetLastError(0xbeef);
        Start = GetTickCount();
        Ret = SendMessageTimeoutW(Window, WM_COPYDATA, Size, (LPARAM)&Cds, SMTO_NORMAL, 30000, &Result);
        Took = GetTickCount() - Start;
        Error = GetLastError();
        trace("%s: WM_COPYDATA of %Iu bytes: returned %Id, result 0x%Ix, last error %lu, %lu ms\n", Who, Size, Ret,
              Result, Error, Took);
        ok(Ret != 0, "%s: WM_COPYDATA of %Iu bytes: SendMessageTimeout failed with %lu\n", Who, Size, Error);
        /* A 32-bit system: 16 KB copied onto the stack of a new receiving process does not reach the window
           procedure (the same as MessageLargeBlock on another thread) */
        todo_ros_if(OnNewStack(Size, Process))
            ok(Result == LC_ALL, "%s: WM_COPYDATA of %Iu bytes: the window procedure returned 0x%Ix (all: 0x%x)\n",
               Who, Size, Result, LC_ALL);
        ok(Error == 0xbeef, "%s: WM_COPYDATA of %Iu bytes: the last error is %lu\n", Who, Size, Error);

        /* WM_COPYDATA is read-only: the sender's record and data are as it sent them */
        ok(Cds.dwData == LC_DWDATA && Cds.cbData == Size && Cds.lpData == Buffer, "%s: WM_COPYDATA of %Iu bytes: "
           "the sender's record changed (0x%Ix, %lu, %p)\n", Who, Size, Cds.dwData, Cds.cbData, Cds.lpData);
        for (k = 0; k < Size && Buffer[k] == Pattern(k, Size); k++)
            ;
        ok(k == Size, "%s: WM_COPYDATA of %Iu bytes: the sender's data changed at byte %Iu\n", Who, Size, k);
    }

    VirtualFree(Buffer, 0, MEM_RELEASE);
}

/* The memory this process has committed */
static SIZE_T Committed(void)
{
    VM_COUNTERS Counters;
    NTSTATUS Status;

    ZeroMemory(&Counters, sizeof(Counters));
    Status = NtQueryInformationProcess(GetCurrentProcess(), ProcessVmCounters, &Counters, sizeof(Counters), NULL);
    ok(NT_SUCCESS(Status), "NtQueryInformationProcess failed 0x%lx\n", Status);
    return Counters.PagefileUsage;
}

/* 30 receiving threads of this process end inside the window procedure of a WM_COPYDATA of 2 MB: the procedure
   was called with the data, and on ReactOS the copies it got do not stay in the process (30 of 2 MB are 60 MB) */
static void ExitRows(void)
{
    COPYDATASTRUCT Cds;
    PBYTE Buffer;
    SIZE_T Before, After;
    int i;

    Buffer = VirtualAlloc(NULL, LC_EXIT_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc failed with %lu\n", GetLastError());
    if (!Buffer)
        return;
    memset(Buffer, 0x5a, LC_EXIT_SIZE);
    g_ExitCalls = 0;
    Before = Committed();
    for (i = 0; i < 30; i++)
    {
        volatile HWND Window = NULL;
        DWORD_PTR Result = 0;
        HANDLE Thread = CreateThread(NULL, 0, LcThread, (LPVOID)&Window, 0, NULL);

        ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
        if (!Thread)
            break;
        while (!Window && WaitForSingleObject(Thread, 10) == WAIT_TIMEOUT)
            ;
        ok(Window != NULL, "ends inside: round %d: no receiver window\n", i);
        if (Window)
        {
            Cds.dwData = LC_DWDATA;
            Cds.cbData = LC_EXIT_SIZE;
            Cds.lpData = Buffer;
            SendMessageTimeoutW(Window, WM_COPYDATA, LC_EXIT, (LPARAM)&Cds, SMTO_NORMAL, 10000, &Result);
        }
        if (WaitForSingleObject(Thread, 10000) != WAIT_OBJECT_0)
        {
            /* the procedure was not called: the receiver is still in its message loop */
            ok(FALSE, "ends inside: round %d: the receiver did not end\n", i);
            if (Window)
                PostMessageW(Window, WM_QUIT, 0, 0);
            WaitForSingleObject(Thread, 10000);
        }
        CloseHandle(Thread);
        /* one round without the call is enough to know */
        if (g_ExitCalls != i + 1)
        {
            i++;
            break;
        }
    }
    After = Committed();
    ok(i == 30 && g_ExitCalls == 30, "ends inside: the window procedure was called with the data %ld times in %d "
       "rounds\n", g_ExitCalls, i);
    /* Windows 10 keeps them (measured: +63 MB for 64-bit and 32-bit programs); ReactOS frees them with the thread */
    if (is_reactos())
        ok(After < Before + 12 * 1024 * 1024, "ends inside: the process's commit grew from %Iu to %Iu bytes\n",
           Before, After);
    trace("ends inside: commit %Iu -> %Iu bytes\n", Before, After);
    VirtualFree(Buffer, 0, MEM_RELEASE);
}

static void RunWith(const char *Exe, const char *Who)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Window = NULL;
    DWORD Start;
    int i;

    sprintf(Title, "MsgLargeCopyDataChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MessageLargeCopyData child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed with %lu\n", Who, GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Window && GetTickCount() - Start < 15000; )
    {
        Window = FindWindowW(LC_CLASS, wTitle);
        if (!Window)
            Sleep(20);
    }
    ok(Window != NULL, "%s: the child window was not found\n", Who);
    if (Window)
        Rows(Window, Who, TRUE);
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageLargeCopyData)
{
    CHAR Path[MAX_PATH], *Slash;
    volatile HWND Window = NULL;
    HANDLE Thread;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }
    Register();

    /* another thread of this process */
    Thread = CreateThread(NULL, 0, LcThread, (LPVOID)&Window, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        while (!Window && WaitForSingleObject(Thread, 10) == WAIT_TIMEOUT)
            ;
        ok(Window != NULL, "the window of the other thread was not created\n");
        if (Window)
        {
            Rows(Window, "another thread", FALSE);
            PostMessageW(Window, WM_QUIT, 0, 0);
        }
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the other thread did not end\n");
        CloseHandle(Thread);
    }
    ExitRows();

    /* another process of the same program, and the program of the other bitness next to it */
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    RunWith(Path, "another process");
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\user32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "user32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
            RunWith(Path, "a process of the other bitness");
        else
            trace("no %s: one bitness only\n", Path);
    }
}

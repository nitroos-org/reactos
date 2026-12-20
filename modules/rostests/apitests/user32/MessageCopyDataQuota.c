/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_COPYDATA of 1 MB and 64 MB sent to a window of another thread is not charged to the paged pool
 *              quota of the sender; in a job with a memory limit of 512 MB a block of 256 MB is not delivered
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The 256 MB row needs about 256 MB for the block of the test and room for the copies the system makes, up to
 * 768 MB in all.
 */

#include "precomp.h"

#include <ndk/psfuncs.h>

#define CDQ_CLASS L"MessageCopyDataQuotaClass"

static volatile LONG g_Stop;
static SIZE_T g_MaxQuota;

static LRESULT CALLBACK CdqProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_COPYDATA)
    {
        PCOPYDATASTRUCT Data = (PCOPYDATASTRUCT)lParam;
        PBYTE Bytes = Data->lpData;

        return Data->cbData && Bytes[0] == 0xA5 && Bytes[Data->cbData - 1] == 0x5A;
    }
    if (Msg == WM_CLOSE)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void Register(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = CdqProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CDQ_CLASS;
    RegisterClassW(&wc);
}

static DWORD WINAPI CdqThread(LPVOID Param)
{
    MSG Msg;
    HWND Window = CreateWindowW(CDQ_CLASS, L"cdq", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL,
                                GetModuleHandleW(NULL), NULL);

    *(HWND volatile *)Param = Window;
    while (Window && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

static SIZE_T PagedQuota(void)
{
    VM_COUNTERS Counters;

    ZeroMemory(&Counters, sizeof(Counters));
    NtQueryInformationProcess(GetCurrentProcess(), ProcessVmCounters, &Counters, sizeof(Counters), NULL);
    return Counters.QuotaPagedPoolUsage;
}

static DWORD WINAPI Sampler(LPVOID Param)
{
    while (!g_Stop)
    {
        SIZE_T Quota = PagedQuota();

        if (Quota > g_MaxQuota)
            g_MaxQuota = Quota;
        Sleep(5);
    }
    return 0;
}

static PBYTE MakeBlock(SIZE_T Size)
{
    PBYTE Block = VirtualAlloc(NULL, Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

    if (Block)
    {
        Block[0] = 0xA5;
        Block[Size - 1] = 0x5A;
    }
    return Block;
}

static LRESULT SendBlock(HWND Window, SIZE_T Size, BOOL *Allocated)
{
    COPYDATASTRUCT Data;
    PBYTE Block = MakeBlock(Size);
    LRESULT Ret = -1;

    *Allocated = Block != NULL;
    if (!Block)
        return Ret;
    Data.dwData = 1;
    Data.cbData = (DWORD)Size;
    Data.lpData = Block;
    Ret = SendMessageW(Window, WM_COPYDATA, 0, (LPARAM)&Data);
    VirtualFree(Block, 0, MEM_RELEASE);
    return Ret;
}

static void TestQuota(HWND Window, SIZE_T MegaBytes)
{
    HANDLE Thread;
    SIZE_T Before;
    LRESULT Ret;
    BOOL Allocated;

    Before = PagedQuota();
    g_Stop = 0;
    g_MaxQuota = 0;
    Thread = CreateThread(NULL, 0, Sampler, NULL, 0, NULL);
    Ret = SendBlock(Window, MegaBytes * 1024 * 1024, &Allocated);
    g_Stop = 1;
    if (Thread)
    {
        WaitForSingleObject(Thread, 5000);
        CloseHandle(Thread);
    }
    if (!Allocated)
    {
        skip("%lu MB: no memory for the block\n", (ULONG)MegaBytes);
        return;
    }
    ok(Ret == 1, "%lu MB: SendMessage returned %Id\n", (ULONG)MegaBytes, Ret);
    ok(g_MaxQuota <= Before + 0x10000, "%lu MB: paged pool quota %lu before, %lu during the send\n",
       (ULONG)MegaBytes, (ULONG)Before, (ULONG)g_MaxQuota);
}

/* the child process: it is in a job with a memory limit of 512 MB */
static int JobChild(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
    volatile HWND Window = NULL;
    HANDLE Job, Thread;
    BOOL Allocated;
    LRESULT Ret;
    DWORD Start;

    ZeroMemory(&Limits, sizeof(Limits));
    Job = CreateJobObjectW(NULL, NULL);
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY;
    Limits.JobMemoryLimit = 512 * 1024 * 1024;
    if (!Job ||
        !SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)) ||
        !AssignProcessToJobObject(Job, GetCurrentProcess()))
        return 2;

    Register();
    Thread = CreateThread(NULL, 0, CdqThread, (LPVOID)&Window, 0, NULL);
    for (Start = GetTickCount(); Thread && !Window && GetTickCount() - Start < 10000; )
        Sleep(10);
    if (!Window)
        return 3;

    Ret = SendBlock(Window, 256 * 1024 * 1024, &Allocated);
    if (!Allocated)
        return 4;
    if (Ret != 0)
        return 5;
    Ret = SendBlock(Window, 1024 * 1024, &Allocated);
    if (Ret != 1)
        return 6;
    return 0;
}

static void TestJob(void)
{
    CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Exit = 99;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" MessageCopyDataQuota job", Path);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    ok(WaitForSingleObject(pi.hProcess, 120000) == WAIT_OBJECT_0, "the job child did not end\n");
    GetExitCodeProcess(pi.hProcess, &Exit);
    if (Exit == 2)
        skip("a job with a memory limit cannot be set up here\n");
    else
        ok(Exit == 0, "the job child failed with step %lu\n", Exit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageCopyDataQuota)
{
    volatile HWND Window = NULL;
    HANDLE Thread;
    char **argv;
    int argc;
    DWORD Start;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "job"))
    {
        ExitProcess(JobChild());
    }

    Register();
    Thread = CreateThread(NULL, 0, CdqThread, (LPVOID)&Window, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        for (Start = GetTickCount(); !Window && GetTickCount() - Start < 10000; )
            Sleep(10);
        ok(Window != NULL, "the window of the other thread was not created\n");
        if (Window)
        {
            TestQuota(Window, 1);
            TestQuota(Window, 64);
            PostMessageW(Window, WM_CLOSE, 0, 0);
        }
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }

    TestJob();
}

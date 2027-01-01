/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetTimer, KillTimer and the window value calls on a window of another process
 *              (same user) and of another thread of the caller. Windows 10 (19045), 32 and 64 bit:
 *                - SetTimer on a window of another process returns 0 with ERROR_ACCESS_DENIED, with
 *                  or without a procedure, also for an id the owner uses; nothing reaches the owner,
 *                - KillTimer on it returns FALSE without setting an error and the owner's timer
 *                  keeps running,
 *                - the extra bytes, GWLP_USERDATA, DWLP_USER and DWLP_MSGRESULT of the other
 *                  process's window are read and written; DWLP_DLGPROC of its dialog is neither
 *                  (0, ERROR_ACCESS_DENIED),
 *                - not measured on Windows, checked on ReactOS only: a write of any size that reaches a
 *                  byte of that procedure is refused in the same way, every other write is served,
 *                - for a window of another thread of the caller everything works and a timer
 *                  procedure runs in the window's thread.
 *              Every value written is the value the owner has, so nothing changes.
 *              "WindowOwner with PROGRAM" runs the part about the dialog procedure with PROGRAM as the
 *              other process: this test built for the other pointer size.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define ID_OWN      100         /* the owner's own timer */
#define ID_PLAIN    0x7101      /* set by the caller without a procedure */
#define ID_PROC     0x7102      /* set by the caller with a procedure */
#define EXTRA0      ((LONG_PTR)0x11223344)
#define EXTRA1      ((LONG_PTR)0x55667788)
#define USERVAL     ((LONG_PTR)0x5151)
#define NO_ERROR_SET 0xdeadbeef

typedef struct _SHARED
{
    LONG Ready, Quit, Snap;
    DWORD ChildPid;
    ULONG64 Wnd, Dlg, ProcAddr;
    LONG Own, Plain, Proc, Other;   /* WM_TIMER messages the child's loop got, by id */
    LONG WithAddress;               /* ... of them with a procedure address */
    LONG ProcRan;                   /* calls of ChildTimerProc */
    ULONG64 Extra0, Extra1, UserData, DlgProc, DlgUser, DlgResult;  /* as the child reads its own windows */
    ULONG PointerSize;              /* of the child */
} SHARED;

static SHARED *Sh;

static INT_PTR CALLBACK ChildDlgProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return FALSE;
}

static VOID CALLBACK ChildTimerProc(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    InterlockedIncrement(&Sh->ProcRan);
}

static HWND MakePlainWindow(void)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"WindowOwnerTestPlain";
    wc.cbWndExtra = 2 * sizeof(LONG_PTR);
    RegisterClassW(&wc);
    hWnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    if (hWnd)
    {
        SetWindowLongPtrW(hWnd, 0, EXTRA0);
        SetWindowLongPtrW(hWnd, sizeof(LONG_PTR), EXTRA1);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, USERVAL);
    }
    return hWnd;
}

static void Snapshot(HWND hWnd, HWND hDlg)
{
    Sh->Extra0 = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hWnd, 0);
    Sh->Extra1 = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hWnd, sizeof(LONG_PTR));
    Sh->UserData = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
    Sh->DlgProc = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hDlg, DWLP_DLGPROC);
    Sh->DlgUser = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hDlg, DWLP_USER);
    Sh->DlgResult = (ULONG64)(ULONG_PTR)GetWindowLongPtrW(hDlg, DWLP_MSGRESULT);
    InterlockedIncrement(&Sh->Snap);
}

/* The other process: two hidden windows and one timer of its own; publishes what it has and counts what it gets */
static void ChildProcess(const char *Name)
{
    struct { DLGTEMPLATE Template; WORD Menu, Class, Title; } Dlg;
    HANDLE hMap;
    HWND hWnd, hDlg;
    MSG msg;
    DWORD Start = GetTickCount();

    hMap = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, Name);
    Sh = hMap ? MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED)) : NULL;
    if (!Sh)
        return;

    hWnd = MakePlainWindow();
    ZeroMemory(&Dlg, sizeof(Dlg));
    Dlg.Template.style = WS_POPUP;
    Dlg.Template.cx = 10;
    Dlg.Template.cy = 10;
    hDlg = CreateDialogIndirectParamW(GetModuleHandleW(NULL), &Dlg.Template, NULL, ChildDlgProc, 0);
    if (!hWnd || !hDlg)
        return;
    SetWindowLongPtrW(hDlg, DWLP_USER, USERVAL);
    SetTimer(hWnd, ID_OWN, 50, NULL);

    Sh->ChildPid = GetCurrentProcessId();
    Sh->PointerSize = sizeof(PVOID);
    Sh->Wnd = (ULONG64)(ULONG_PTR)hWnd;
    Sh->Dlg = (ULONG64)(ULONG_PTR)hDlg;
    Sh->ProcAddr = (ULONG64)(ULONG_PTR)ChildTimerProc;
    Snapshot(hWnd, hDlg);
    InterlockedExchange(&Sh->Ready, 1);

    /* Does not depend on a timer: wakes every 50 ms and publishes its values; one minute at most */
    while (!Sh->Quit && GetTickCount() - Start < 60000)
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_TIMER)
            {
                if (msg.lParam) InterlockedIncrement(&Sh->WithAddress);
                if (msg.wParam == ID_OWN) InterlockedIncrement(&Sh->Own);
                else if (msg.wParam == ID_PLAIN) InterlockedIncrement(&Sh->Plain);
                else if (msg.wParam == ID_PROC) InterlockedIncrement(&Sh->Proc);
                else InterlockedIncrement(&Sh->Other);
            }
            DispatchMessageW(&msg);
        }
        Snapshot(hWnd, hDlg);
    }
}

static BOOL OwnTimerTicks(void)
{
    LONG Before = Sh->Own;
    DWORD Start = GetTickCount();

    while (Sh->Own == Before && GetTickCount() - Start < 3000)
        Sleep(20);
    return Sh->Own != Before;
}

static void WaitSnapshot(void)
{
    LONG Before = Sh->Snap;
    DWORD Start = GetTickCount();

    while (Sh->Snap - Before < 2 && GetTickCount() - Start < 3000)
        Sleep(20);
    ok(Sh->Snap - Before >= 2, "The other process published nothing\n");
}

#define ok_refused_timer(call) do { \
        UINT_PTR Ret_; DWORD Error_; \
        SetLastError(NO_ERROR_SET); Ret_ = (call); Error_ = GetLastError(); \
        ok(Ret_ == 0, "%s returned %Iu\n", #call, Ret_); \
        ok(Error_ == ERROR_ACCESS_DENIED, "%s: error %lu\n", #call, Error_); \
    } while (0)

#define ok_no_timer_killed(call) do { \
        BOOL Ret_; DWORD Error_; \
        SetLastError(NO_ERROR_SET); Ret_ = (call); Error_ = GetLastError(); \
        ok(Ret_ == FALSE, "%s returned %d\n", #call, Ret_); \
        ok(Error_ == NO_ERROR_SET, "%s: error %lu\n", #call, Error_); \
    } while (0)

/* A read or a write of the value the owner has: the call returns that value and sets no error */
#define ok_value(call, expected) do { \
        ULONG_PTR Ret_; DWORD Error_; \
        SetLastError(NO_ERROR_SET); Ret_ = (ULONG_PTR)(call); Error_ = GetLastError(); \
        ok(Ret_ == (ULONG_PTR)(expected), "%s returned %Ix, expected %Ix\n", #call, Ret_, (ULONG_PTR)(expected)); \
        ok(Error_ == NO_ERROR_SET, "%s: error %lu\n", #call, Error_); \
    } while (0)

#define ok_value_refused(call) do { \
        ULONG_PTR Ret_; DWORD Error_; \
        SetLastError(NO_ERROR_SET); Ret_ = (ULONG_PTR)(call); Error_ = GetLastError(); \
        ok(Ret_ == 0, "%s returned %Ix\n", #call, Ret_); \
        ok(Error_ == ERROR_ACCESS_DENIED, "%s: error %lu\n", #call, Error_); \
    } while (0)

static void TestTimersOtherProcess(HWND hWnd, TIMERPROC ChildProc)
{
    ok(OwnTimerTicks(), "The timer of the other process does not run\n");

    ok_refused_timer(SetTimer(hWnd, ID_PLAIN, 50, NULL));
    ok_no_timer_killed(KillTimer(hWnd, ID_PLAIN));
    ok_refused_timer(SetTimer(hWnd, ID_PROC, 50, ChildProc));
    ok_no_timer_killed(KillTimer(hWnd, ID_PROC));
    ok_no_timer_killed(KillTimer(hWnd, 0x7103));

    /* The id of the owner's timer: neither removed nor replaced */
    ok_no_timer_killed(KillTimer(hWnd, ID_OWN));
    ok(OwnTimerTicks(), "The timer of the other process was removed\n");
    ok_refused_timer(SetTimer(hWnd, ID_OWN, 60000, NULL));
    ok(OwnTimerTicks(), "The timer of the other process was replaced\n");

    Sleep(400);
    ok(Sh->Plain == 0 && Sh->Proc == 0 && Sh->Other == 0,
       "The other process got timer messages: %ld %ld %ld\n", Sh->Plain, Sh->Proc, Sh->Other);
    ok(Sh->WithAddress == 0, "%ld timer messages with a procedure reached the other process\n", Sh->WithAddress);
    ok(Sh->ProcRan == 0, "The procedure ran %ld times in the other process\n", Sh->ProcRan);
}

static void TestValuesOtherProcess(HWND hWnd, HWND hDlg)
{
    WaitSnapshot();
    ok(Sh->Extra0 == (ULONG64)EXTRA0 && Sh->Extra1 == (ULONG64)EXTRA1 && Sh->UserData == (ULONG64)USERVAL,
       "Unexpected values of the other process\n");
    ok(Sh->DlgProc != 0 && Sh->DlgUser == (ULONG64)USERVAL, "Unexpected dialog values of the other process\n");

    ok_value(GetWindowLongPtrW(hWnd, 0), Sh->Extra0);
    ok_value(SetWindowLongPtrW(hWnd, 0, (LONG_PTR)Sh->Extra0), Sh->Extra0);
    ok_value(SetWindowLongPtrW(hWnd, sizeof(LONG_PTR), (LONG_PTR)Sh->Extra1), Sh->Extra1);
    ok_value(SetWindowLongW(hWnd, 0, (LONG)Sh->Extra0), (ULONG)Sh->Extra0);
    ok_value(SetWindowWord(hWnd, 0, (WORD)Sh->Extra0), (WORD)Sh->Extra0);
    ok_value(GetWindowLongPtrW(hWnd, GWLP_USERDATA), Sh->UserData);
    ok_value(SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)Sh->UserData), Sh->UserData);

    ok_value_refused(GetWindowLongPtrW(hDlg, DWLP_DLGPROC));
    ok_value_refused(SetWindowLongPtrW(hDlg, DWLP_DLGPROC, (LONG_PTR)Sh->DlgProc));
    ok_value(GetWindowLongPtrW(hDlg, DWLP_USER), Sh->DlgUser);
    ok_value(SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Sh->DlgUser), Sh->DlgUser);
    ok_value(SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, (LONG_PTR)Sh->DlgResult), Sh->DlgResult);

    WaitSnapshot();
    ok(Sh->Extra0 == (ULONG64)EXTRA0 && Sh->Extra1 == (ULONG64)EXTRA1 && Sh->UserData == (ULONG64)USERVAL,
       "The values of the other process changed\n");
    ok(Sh->DlgProc != 0 && Sh->DlgUser == (ULONG64)USERVAL, "The dialog values of the other process changed\n");
}

/* Every write of 2, 4 and 8 bytes in the message result, the procedure and the user value of the dialog. What is
   written is what the owner has there, so nothing changes, whatever the answer is. */
static void TestDialogProcBytes(HWND hDlg)
{
    const ULONG PtrSize = Sh->PointerSize;
    UCHAR Bytes[3 * sizeof(ULONG64)];
    ULONG64 Proc, Value, Ret;
    ULONG Index, Size;
    DWORD Error;
    BOOL Reaches;

    if (!is_reactos())
    {
        skip("Parts of the dialog procedure: not measured\n");
        return;
    }

    WaitSnapshot();
    Proc = Sh->DlgProc;
    ok(Proc != 0, "The dialog of the other process has no procedure\n");
    CopyMemory(Bytes, &Sh->DlgResult, PtrSize);
    CopyMemory(Bytes + PtrSize, &Sh->DlgProc, PtrSize);
    CopyMemory(Bytes + 2 * PtrSize, &Sh->DlgUser, PtrSize);

    for (Size = sizeof(WORD); Size <= sizeof(LONG_PTR); Size *= 2)
    {
        for (Index = 0; Index + Size <= 3 * PtrSize; Index++)
        {
            Value = 0;
            CopyMemory(&Value, Bytes + Index, Size);
            SetLastError(NO_ERROR_SET);
            if (Size == sizeof(WORD))
                Ret = SetWindowWord(hDlg, Index, (WORD)Value);
            else if (Size == sizeof(LONG))
                Ret = (ULONG)SetWindowLongW(hDlg, Index, (LONG)Value);
            else
                Ret = (ULONG_PTR)SetWindowLongPtrW(hDlg, Index, (LONG_PTR)Value);
            Error = GetLastError();

            Reaches = Index < 2 * PtrSize && Index + Size > PtrSize;
            ok(Ret == (Reaches ? 0 : Value), "index %lu, %lu bytes: returned %I64x, expected %I64x\n",
               Index, Size, Ret, Reaches ? 0 : Value);
            ok(Error == (Reaches ? ERROR_ACCESS_DENIED : NO_ERROR_SET), "index %lu, %lu bytes: error %lu\n",
               Index, Size, Error);
        }
    }

    WaitSnapshot();
    ok(Sh->DlgProc == Proc && Sh->DlgUser == (ULONG64)USERVAL, "The dialog values of the other process changed\n");
}

/* ---- another thread of this process ---- */

static HWND ThreadWnd, ThreadDlg;
static DWORD ThreadId, ProcThreadId;
static LONG ThreadTimers, ThreadProcRan;
static volatile LONG ThreadQuit;
static HANDLE ThreadReady;

static VOID CALLBACK OwnTimerProc(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    ProcThreadId = GetCurrentThreadId();
    InterlockedIncrement(&ThreadProcRan);
}

static DWORD WINAPI OtherThread(LPVOID Param)
{
    struct { DLGTEMPLATE Template; WORD Menu, Class, Title; } Dlg;
    MSG msg;

    ThreadWnd = MakePlainWindow();
    ZeroMemory(&Dlg, sizeof(Dlg));
    Dlg.Template.style = WS_POPUP;
    ThreadDlg = CreateDialogIndirectParamW(GetModuleHandleW(NULL), &Dlg.Template, NULL, ChildDlgProc, 0);
    ThreadId = GetCurrentThreadId();
    SetTimer(ThreadWnd, ID_OWN, 50, NULL);
    SetEvent(ThreadReady);
    while (!ThreadQuit && GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (msg.message == WM_TIMER && msg.wParam != ID_OWN)
            InterlockedIncrement(&ThreadTimers);
        DispatchMessageW(&msg);
    }
    DestroyWindow(ThreadDlg);
    DestroyWindow(ThreadWnd);
    return 0;
}

static void TestOtherThread(void)
{
    HANDLE hThread;
    LONG Before;

    ThreadReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, OtherThread, NULL, 0, NULL);
    if (!hThread || WaitForSingleObject(ThreadReady, 5000) != WAIT_OBJECT_0 || !ThreadWnd || !ThreadDlg)
    {
        skip("No second thread with windows\n");
        return;
    }

    ok_value(SetTimer(ThreadWnd, ID_PLAIN, 50, NULL), ID_PLAIN);
    Sleep(400);
    ok(ThreadTimers > 0, "No WM_TIMER in the thread of the window\n");
    ok_value(KillTimer(ThreadWnd, ID_PLAIN), TRUE);

    Before = ThreadTimers;
    ok_value(SetTimer(ThreadWnd, ID_PROC, 50, OwnTimerProc), ID_PROC);
    Sleep(400);
    ok(ThreadTimers > Before, "No WM_TIMER with a procedure in the thread of the window\n");
    ok(ThreadProcRan > 0, "The procedure did not run\n");
    ok(ProcThreadId == ThreadId, "The procedure ran in thread %lu, the window's is %lu\n", ProcThreadId, ThreadId);
    ok_value(KillTimer(ThreadWnd, ID_PROC), TRUE);
    ok_value(KillTimer(ThreadWnd, ID_OWN), TRUE);

    ok_value(SetWindowLongPtrW(ThreadWnd, 0, EXTRA0), EXTRA0);
    ok_value(GetWindowLongPtrW(ThreadDlg, DWLP_DLGPROC), ChildDlgProc);
    ok_value(SetWindowLongPtrW(ThreadDlg, DWLP_DLGPROC, (LONG_PTR)ChildDlgProc), ChildDlgProc);

    ThreadQuit = 1;
    PostThreadMessageW(ThreadId, WM_NULL, 0, 0);
    ok(WaitForSingleObject(hThread, 5000) == WAIT_OBJECT_0, "The second thread did not end\n");
    CloseHandle(hThread);
    CloseHandle(ThreadReady);
}

START_TEST(WindowOwner)
{
    char **argv;
    int argc;
    CHAR Name[64], Path[MAX_PATH], CmdLine[MAX_PATH + 100];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hMap;
    DWORD Start;
    BOOL OtherProgram;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }

    sprintf(Name, "WindowOwnerTest_%lu_%lu", GetCurrentProcessId(), GetTickCount());
    hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED), Name);
    Sh = hMap ? MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED)) : NULL;
    if (!Sh)
    {
        skip("No section (%lu)\n", GetLastError());
        return;
    }
    ZeroMemory(Sh, sizeof(*Sh));

    OtherProgram = (argc >= 4 && !strcmp(argv[2], "with"));
    if (OtherProgram)
        lstrcpynA(Path, argv[3], ARRAYSIZE(Path));
    else
        GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" WindowOwner child %s", Path, Name);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Sh->Ready && GetTickCount() - Start < 15000; )
        Sleep(20);
    if (!Sh->Ready)
    {
        skip("The other process did not make its windows\n");
        TerminateProcess(pi.hProcess, 1);
        return;
    }

    trace("pointer size %u, the other process %lu\n", (UINT)sizeof(PVOID), Sh->PointerSize);
    if (!OtherProgram)
    {
        TestTimersOtherProcess((HWND)(ULONG_PTR)Sh->Wnd, (TIMERPROC)(ULONG_PTR)Sh->ProcAddr);
        TestValuesOtherProcess((HWND)(ULONG_PTR)Sh->Wnd, (HWND)(ULONG_PTR)Sh->Dlg);
    }
    TestDialogProcBytes((HWND)(ULONG_PTR)Sh->Dlg);

    InterlockedExchange(&Sh->Quit, 1);
    if (WaitForSingleObject(pi.hProcess, 5000) != WAIT_OBJECT_0)
    {
        ok(FALSE, "The other process did not end\n");
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (!OtherProgram)
        TestOtherThread();
}

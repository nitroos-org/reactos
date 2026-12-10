/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A fault inside a procedure that the kernel called back into the process (hook, WinEvent,
 *              SendMessageCallback completion, the window procedure of a message sent from another thread)
 */

#include "precomp.h"

/*
 * Measured on Windows 10 22H2, one child process per case, with and without a structured handler of the caller:
 * the process ends with STATUS_FATAL_USER_CALLBACK_EXCEPTION (0xC000041D) after the unhandled-exception filter ran
 * with 0xC0000005, and the handler of the caller does not see the fault. EnumWindows (no kernel callback) is the
 * control: the plain case ends with 0xC0000005 after the filter ran, and the caller's handler catches the fault.
 */

#define FATAL_CALLBACK  0xC000041D  /* STATUS_FATAL_USER_CALLBACK_EXCEPTION */
#define ACCESS_FAULT    0xC0000005  /* STATUS_ACCESS_VIOLATION */
#define EXIT_RETURNED   0x600D     /* the call that made the fault returned normally */
#define EXIT_CAUGHT     0xCA11      /* the caller's handler caught the fault */
#define EXIT_NOT_CALLED 0x5C1D      /* the procedure was never called */
#define EXIT_SETUP      0x5E7F      /* the child could not set its case up */

static HANDLE g_FilterEvent;
static BOOL g_Seh;
static BOOL g_Called;
static HWND g_Wnd;

static LONG WINAPI ChildFilter(EXCEPTION_POINTERS *ExceptionInfo)
{
    if (ExceptionInfo->ExceptionRecord->ExceptionCode == ACCESS_FAULT)
        SetEvent(g_FilterEvent);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void Fault(void)
{
    g_Called = TRUE;
    *(volatile int *)0 = 1;
}

static LRESULT CALLBACK GetMsgProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION && ((MSG *)lParam)->message == WM_APP)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK QuietGetMsgProc(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CbtProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HCBT_CREATEWND)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CallWndProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION && ((CWPSTRUCT *)lParam)->message == WM_APP)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CallWndRetProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION && ((CWPRETSTRUCT *)lParam)->message == WM_APP)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK MsgFilterProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == 0x1234)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK DebugProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION && wParam == WH_GETMESSAGE)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK KeyboardProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK LowLevelProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION)
        Fault();
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static void CALLBACK WinEventProc(HWINEVENTHOOK Hook, DWORD Event, HWND hwnd, LONG idObject, LONG idChild,
                                  DWORD dwEventThread, DWORD dwmsEventTime)
{
    if (Event == EVENT_OBJECT_CREATE && hwnd && hwnd == g_Wnd)
        Fault();
}

static void CALLBACK SendAsyncProc(HWND hwnd, UINT Msg, ULONG_PTR Data, LRESULT Result)
{
    if (Msg == WM_APP)
        Fault();
}

static LRESULT CALLBACK FaultWndProc(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_APP)
        Fault();
    return DefWindowProcW(hwnd, Msg, wParam, lParam);
}

static BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lParam)
{
    Fault();
    return FALSE;
}

static HWND CreatePlainWindow(void)
{
    return CreateWindowExW(0, L"STATIC", L"cbfault", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
}

/* Pumps the messages of this thread until the procedure was called or the time is over */
static void Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG msg;

    while (!g_Called && GetTickCount() - Start < Milliseconds)
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static HANDLE g_WindowReady;

/* The thread of the window for the cases that cross threads; its message loop is the code the kernel interrupts */
static DWORD WINAPI WindowThread(LPVOID Param)
{
    WNDCLASSW wc = { 0 };
    MSG msg;

    wc.lpfnWndProc = Param ? FaultWndProc : DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"CallbackFaultClass";
    RegisterClassW(&wc);
    g_Wnd = CreateWindowExW(0, wc.lpszClassName, L"cbfault", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    SetEvent(g_WindowReady);
    if (!g_Wnd)
        return 1;

    if (Param && g_Seh)
    {
        _SEH2_TRY
        {
            while (GetMessageW(&msg, NULL, 0, 0) > 0)
                DispatchMessageW(&msg);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ExitProcess(EXIT_CAUGHT);
        }
        _SEH2_END;
    }
    else
    {
        while (GetMessageW(&msg, NULL, 0, 0) > 0)
            DispatchMessageW(&msg);
    }
    return 0;
}

static BOOL StartWindowThread(BOOL Faulting)
{
    HANDLE Thread;

    g_WindowReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, WindowThread, (LPVOID)(ULONG_PTR)Faulting, 0, NULL);
    if (!Thread)
        return FALSE;
    WaitForSingleObject(g_WindowReady, 10000);
    CloseHandle(Thread);
    return g_Wnd != NULL;
}

/* Sets the case up; returns FALSE when it cannot */
static BOOL Prepare(const char *Mode)
{
    if (!strcmp(Mode, "getmessage"))
        return SetWindowsHookExW(WH_GETMESSAGE, GetMsgProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "cbt"))
        return SetWindowsHookExW(WH_CBT, CbtProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "callwndproc"))
        return (g_Wnd = CreatePlainWindow()) &&
               SetWindowsHookExW(WH_CALLWNDPROC, CallWndProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "callwndprocret"))
        return (g_Wnd = CreatePlainWindow()) &&
               SetWindowsHookExW(WH_CALLWNDPROCRET, CallWndRetProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "msgfilter"))
        return SetWindowsHookExW(WH_MSGFILTER, MsgFilterProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "debug"))
        return SetWindowsHookExW(WH_DEBUG, DebugProc, NULL, GetCurrentThreadId()) != NULL &&
               SetWindowsHookExW(WH_GETMESSAGE, QuietGetMsgProc, NULL, GetCurrentThreadId()) != NULL;
    if (!strcmp(Mode, "keyboard") || !strcmp(Mode, "mouse"))
    {
        /* a visible window that has the focus and sits under the cursor: the keys and the mouse move go to it */
        g_Wnd = CreateWindowExW(0, L"BUTTON", L"cbfault", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200,
                                NULL, NULL, NULL, NULL);
        if (!g_Wnd)
            return FALSE;
        SetForegroundWindow(g_Wnd);
        SetFocus(g_Wnd);
        SetCursorPos(200, 200);
        return SetWindowsHookExW(strcmp(Mode, "mouse") ? WH_KEYBOARD : WH_MOUSE, KeyboardProc, NULL,
                                 GetCurrentThreadId()) != NULL;
    }
    if (!strcmp(Mode, "keyboardll"))
        return SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelProc, GetModuleHandleW(NULL), 0) != NULL;
    if (!strcmp(Mode, "mousell"))
        return SetWindowsHookExW(WH_MOUSE_LL, LowLevelProc, GetModuleHandleW(NULL), 0) != NULL;
    if (!strcmp(Mode, "winevent"))
        return SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, NULL, WinEventProc,
                               GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT) != NULL;
    if (!strcmp(Mode, "sendcallback"))
        return StartWindowThread(FALSE);
    if (!strcmp(Mode, "crossthread"))
        return StartWindowThread(TRUE);
    if (!strcmp(Mode, "enumwindows"))
        return TRUE;
    return FALSE;
}

/* Makes the procedure run (and fault) */
static void Trigger(const char *Mode)
{
    MSG msg = { 0 };
    INPUT Input = { 0 };

    if (!strcmp(Mode, "getmessage") || !strcmp(Mode, "debug"))
    {
        PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);
        PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE);
    }
    else if (!strcmp(Mode, "cbt"))
    {
        CreatePlainWindow();
    }
    else if (!strcmp(Mode, "callwndproc") || !strcmp(Mode, "callwndprocret"))
    {
        SendMessageW(g_Wnd, WM_APP, 0, 0);
    }
    else if (!strcmp(Mode, "msgfilter"))
    {
        msg.message = WM_NULL;
        CallMsgFilterW(&msg, 0x1234);
    }
    else if (!strcmp(Mode, "keyboard"))
    {
        Input.type = INPUT_KEYBOARD;
        Input.ki.wVk = VK_F24;
        SendInput(1, &Input, sizeof(Input));
        Input.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &Input, sizeof(Input));
        Pump(5000);
    }
    else if (!strcmp(Mode, "mouse"))
    {
        Input.type = INPUT_MOUSE;
        Input.mi.dx = 3;
        Input.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &Input, sizeof(Input));
        Pump(5000);
    }
    else if (!strcmp(Mode, "keyboardll"))
    {
        Input.type = INPUT_KEYBOARD;
        Input.ki.wVk = VK_F24;
        SendInput(1, &Input, sizeof(Input));
        Input.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &Input, sizeof(Input));
        Pump(5000);
    }
    else if (!strcmp(Mode, "mousell"))
    {
        Input.type = INPUT_MOUSE;
        Input.mi.dx = 1;
        Input.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &Input, sizeof(Input));
        Pump(5000);
    }
    else if (!strcmp(Mode, "winevent"))
    {
        g_Wnd = CreatePlainWindow();
        NotifyWinEvent(EVENT_OBJECT_CREATE, g_Wnd, OBJID_WINDOW, CHILDID_SELF);
        Pump(5000);
    }
    else if (!strcmp(Mode, "sendcallback"))
    {
        SendMessageCallbackW(g_Wnd, WM_APP, 0, 0, SendAsyncProc, 0);
        Pump(5000);
    }
    else if (!strcmp(Mode, "crossthread"))
    {
        g_Called = TRUE;
        SendMessageTimeoutW(g_Wnd, WM_APP, 0, 0, SMTO_NORMAL, 10000, NULL);
    }
    else if (!strcmp(Mode, "enumwindows"))
    {
        EnumWindows(EnumProc, 0);
    }
}

static void Child(const char *Mode, BOOL Seh, const char *EventName)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    g_Seh = Seh;
    g_FilterEvent = OpenEventA(EVENT_MODIFY_STATE, FALSE, EventName);
    if (!g_FilterEvent || !Prepare(Mode))
        ExitProcess(EXIT_SETUP);
    SetUnhandledExceptionFilter(ChildFilter);

    /* For the cross-thread case the handler is around the message loop of the window's thread */
    if (Seh && strcmp(Mode, "crossthread"))
    {
        _SEH2_TRY
        {
            Trigger(Mode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ExitProcess(EXIT_CAUGHT);
        }
        _SEH2_END;
    }
    else
    {
        Trigger(Mode);
    }

    ExitProcess(g_Called ? EXIT_RETURNED : EXIT_NOT_CALLED);
}

static void RunCase(const char *Mode, BOOL Seh, DWORD ExpectedExit, BOOL ExpectFilter)
{
    char Path[MAX_PATH], CmdLine[MAX_PATH * 2], EventName[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE Event;
    DWORD Exit = 0, Wait;
    BOOL FilterRan;

    sprintf(EventName, "CallbackFaultFilter-%lu-%s-%d", GetCurrentProcessId(), Mode, Seh);
    Event = CreateEventA(NULL, TRUE, FALSE, EventName);
    ok(Event != NULL, "%s/%d: CreateEvent failed, error %lu\n", Mode, Seh, GetLastError());
    if (!Event)
        return;

    GetModuleFileNameA(NULL, Path, MAX_PATH);
    sprintf(CmdLine, "\"%s\" CallbackFault child %s %d %s", Path, Mode, Seh, EventName);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "%s/%d: CreateProcess failed, error %lu\n", Mode, Seh, GetLastError());
        CloseHandle(Event);
        return;
    }

    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "%s/%d: the child did not end (%lu)\n", Mode, Seh, Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &Exit);
    FilterRan = (WaitForSingleObject(Event, 0) == WAIT_OBJECT_0);

    if (Exit == EXIT_NOT_CALLED || Exit == EXIT_SETUP)
    {
        skip("%s/%d: the procedure was not called (exit 0x%lx)\n", Mode, Seh, Exit);
    }
    else
    {
        ok(Exit == ExpectedExit, "%s/%d: exit code 0x%lx, expected 0x%lx\n", Mode, Seh, Exit, ExpectedExit);
        ok(FilterRan == ExpectFilter, "%s/%d: the unhandled-exception filter %s\n", Mode, Seh,
           FilterRan ? "ran" : "did not run");
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(Event);
}

START_TEST(CallbackFault)
{
    static const char *Modes[] =
    {
        "getmessage", "cbt", "callwndproc", "callwndprocret", "msgfilter", "debug",
        "keyboardll", "mousell", "winevent", "sendcallback", "crossthread"
    };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    ULONG i;

    if (argc >= 6 && !strcmp(argv[2], "child"))
    {
        Child(argv[3], atoi(argv[4]), argv[5]);
        return;
    }

    for (i = 0; i < _countof(Modes); i++)
    {
        RunCase(Modes[i], FALSE, FATAL_CALLBACK, TRUE);
        RunCase(Modes[i], TRUE, FATAL_CALLBACK, TRUE);
    }

    /* WH_KEYBOARD and WH_MOUSE: measured on Windows 10 22H2 (lane orameas7, Y13) without a handler of the caller: a
       filter that resumes lets the process go on, one that searches on ends it with STATUS_FATAL_USER_CALLBACK_EXCEPTION */
    RunCase("keyboard", FALSE, FATAL_CALLBACK, TRUE);
    RunCase("mouse", FALSE, FATAL_CALLBACK, TRUE);

    /* No kernel callback: the fault is an ordinary one */
    RunCase("enumwindows", FALSE, ACCESS_FAULT, TRUE);
    RunCase("enumwindows", TRUE, EXIT_CAUGHT, FALSE);
}

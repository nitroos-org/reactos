/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that a window procedure or a hook procedure destroys while the message system still
 *              works with it: the window whose procedure is running in DispatchMessage, the window a message
 *              is sent to through a call-window-procedure hook. Each row runs in a child process of its own,
 *              200 rounds, and checks that the calls come back and that the numbers of USER and GDI objects
 *              of the process stay the same.
 */

#include "precomp.h"

#define CSM_CLASS L"CbStateMsgClass"
#define CSM_ROUNDS 200

static HINSTANCE ghInst;
static int gBad;
static HWND gTarget;
static int gRound;
static int gFired;

static void Check(BOOL Ok, const char *Text, int Round)
{
    if (!Ok)
        gBad++;
    ok(Ok, "round %d: %s\n", Round, Text);
}

static LRESULT CALLBACK CsmWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (hwnd == gTarget && msg == WM_PAINT && gRound < 0)
    {
        /* destroys itself inside its paint, without painting */
        gFired++;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void CsmRegister(void)
{
    WNDCLASSW wc = { 0 };

    ghInst = GetModuleHandleW(NULL);
    wc.lpfnWndProc = CsmWndProc;
    wc.hInstance = ghInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = CSM_CLASS;
    RegisterClassW(&wc);
}

static HWND CsmCreate(DWORD Style)
{
    return CreateWindowExW(0, CSM_CLASS, L"csm", Style, 10, 10, 120, 80, NULL, NULL, ghInst, NULL);
}

static void CsmPump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (msg.message == WM_QUIT)
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

/* The number of USER objects once it stays the same over three looks (an object that is let go of by a message
   of the thread, or by the thread that was in the call, is gone by then) */
static DWORD StableUserObjects(void)
{
    DWORD Last = 0xFFFFFFFF, n = 0;
    int i, Same = 0;

    for (i = 0; i < 40; i++)
    {
        CsmPump();
        Sleep(25);
        n = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        if (n == Last)
        {
            if (++Same >= 3)
                break;
        }
        else
            Same = 0;
        Last = n;
    }
    return n;
}

/* Runs Row for CSM_ROUNDS rounds, three rounds first to settle, then compares the object counts */
static void CsmRun(void (*Row)(int Round))
{
    DWORD User0, Gdi0, User1, Gdi1;
    int i;

    CsmRegister();
    for (i = 0; i < 3; i++)
        Row(i);
    CsmPump();
    User0 = StableUserObjects();
    Gdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (i = 0; i < CSM_ROUNDS; i++)
    {
        Row(i);
        if (i % 25 == 24)
        {
            CsmPump();
            User1 = StableUserObjects();
            trace("after round %d: USER objects %lu\n", i, User1);
        }
    }
    CsmPump();
    User1 = StableUserObjects();
    Gdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Check(User1 == User0, "the number of USER objects changed", i);
    Check(Gdi1 == Gdi0, "the number of GDI objects changed", i);
    Check(gFired == CSM_ROUNDS + 3, "the window was not destroyed in the callout in every round", i);
    trace("USER objects %lu -> %lu, GDI objects %lu -> %lu\n", User0, User1, Gdi0, Gdi1);
}

/* The parent: one child process per row, 60 s at most */
static BOOL CsmIsChild(const char *Name, char **pargv0)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    *pargv0 = argv[0];
    return argc >= 3 && !lstrcmpA(argv[2], "child") && !lstrcmpA(argv[1], Name);
}

static void CsmRunChild(const char *Name, const char *Argv0)
{
    char CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD ExitCode = 1;

    sprintf(CmdLine, "\"%s\" %s child", Argv0, Name);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "the child did not end\n");
        TerminateProcess(pi.hProcess, 99);
    }
    GetExitCodeProcess(pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "the child ended with %lu\n", ExitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

/*
 * DispatchPaintDestroy: the window procedure of a window destroys the window while DispatchMessage
 * dispatches its WM_PAINT.
 */
static void DispatchPaintRow(int Round)
{
    MSG msg;
    int Spin;

    gTarget = CsmCreate(WS_OVERLAPPED | WS_VISIBLE);
    gRound = -1;
    for (Spin = 0; Spin < 50 && IsWindow(gTarget); Spin++)
    {
        InvalidateRect(gTarget, NULL, TRUE);
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    if (IsWindow(gTarget))
        DestroyWindow(gTarget);
    gRound = 0;
}

START_TEST(CallbackStateDispatchPaint)
{
    char *Argv0;

    if (CsmIsChild("CallbackStateDispatchPaint", &Argv0))
    {
        CsmRun(DispatchPaintRow);
        ExitProcess(gBad ? 1 : 0);
    }
    CsmRunChild("CallbackStateDispatchPaint", Argv0);
}

/*
 * CallWndProcDestroy: a message sent to a window of the same thread, with a call-window-procedure hook
 * that destroys the window. SendMessage, SendMessageTimeout and SendMessageCallback.
 */
static HHOOK ghCwpHook;

static LRESULT CALLBACK CwpHookProc(int Code, WPARAM wParam, LPARAM lParam)
{
    CWPSTRUCT *cwp = (CWPSTRUCT *)lParam;

    if (Code == HC_ACTION && cwp->message == WM_USER + 2 && cwp->hwnd == gTarget && IsWindow(gTarget))
    {
        gFired++;
        DestroyWindow(gTarget);
    }
    return CallNextHookEx(ghCwpHook, Code, wParam, lParam);
}

static void CALLBACK CwpCallback(HWND hwnd, UINT msg, ULONG_PTR Data, LRESULT Result)
{
}

static void CallWndProcRow(int Round)
{
    DWORD_PTR Result;

    ghCwpHook = SetWindowsHookExW(WH_CALLWNDPROC, CwpHookProc, NULL, GetCurrentThreadId());
    Check(ghCwpHook != NULL, "the hook was not set", Round);
    gRound = Round;
    gTarget = CsmCreate(0);
    switch (Round % 3)
    {
        case 0:
            SendMessageW(gTarget, WM_USER + 2, 0, 0);
            break;
        case 1:
            SendMessageTimeoutW(gTarget, WM_USER + 2, 0, 0, SMTO_NORMAL, 1000, &Result);
            break;
        default:
            SendMessageCallbackW(gTarget, WM_USER + 2, 0, 0, CwpCallback, 0);
            break;
    }
    if (IsWindow(gTarget))
        DestroyWindow(gTarget);
    if (ghCwpHook)
        UnhookWindowsHookEx(ghCwpHook);
    ghCwpHook = NULL;
}

START_TEST(CallbackStateCallWndProcDestroy)
{
    char *Argv0;

    if (CsmIsChild("CallbackStateCallWndProcDestroy", &Argv0))
    {
        CsmRun(CallWndProcRow);
        ExitProcess(gBad ? 1 : 0);
    }
    CsmRunChild("CallbackStateCallWndProcDestroy", Argv0);
}

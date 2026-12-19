/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that its own window procedure destroys while win32k is in the middle of its destruction
 *              (the activation, focus and caret handling before WM_DESTROY). The row runs in a child process
 *              of its own, 200 rounds, and checks that the calls come back and that the numbers of USER and
 *              GDI objects of the process stay the same.
 */

#include "precomp.h"

#define CSW_CLASS L"CbStateWndClass"
#define CSW_ROUNDS 200

static HINSTANCE ghInst;
static int gBad;
static HWND gVictim;
static BOOL gInner;
static int gFired;

static void Check(BOOL Ok, const char *Text, int Round)
{
    if (!Ok)
        gBad++;
    ok(Ok, "round %d: %s\n", Round, Text);
}

static LRESULT CALLBACK CswWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_KILLFOCUS:
        case WM_ACTIVATE:
            if (hwnd == gVictim && !gInner && (msg == WM_KILLFOCUS || LOWORD(wParam) == WA_INACTIVE))
            {
                /* the window ends itself while it is being ended */
                gInner = TRUE;
                gFired++;
                DestroyWindow(hwnd);
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void CswRegister(void)
{
    WNDCLASSW wc = { 0 };

    ghInst = GetModuleHandleW(NULL);
    wc.lpfnWndProc = CswWndProc;
    wc.hInstance = ghInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = CSW_CLASS;
    RegisterClassW(&wc);
}

static void CswPump(void)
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
        CswPump();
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

static void CswRun(void (*Row)(int Round), int MinFired)
{
    DWORD User0, Gdi0, User1, Gdi1;
    int i;

    CswRegister();
    for (i = 0; i < 3; i++)
        Row(i);
    CswPump();
    User0 = StableUserObjects();
    Gdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (i = 0; i < CSW_ROUNDS; i++)
    {
        Row(i);
        if (i % 25 == 24)
        {
            CswPump();
            User1 = StableUserObjects();
            trace("after round %d: USER objects %lu\n", i, User1);
        }
    }
    CswPump();
    User1 = StableUserObjects();
    Gdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Check(User1 == User0, "the number of USER objects changed", i);
    Check(Gdi1 == Gdi0, "the number of GDI objects changed", i);
    trace("the callback destroyed the window in %d of %d rounds\n", gFired, CSW_ROUNDS + 3);
    Check(gFired >= MinFired, "the window was not destroyed in the callback in enough rounds", i);
    trace("USER objects %lu -> %lu, GDI objects %lu -> %lu\n", User0, User1, Gdi0, Gdi1);
}

static void CswParent(const char *Name)
{
    char **argv;
    char CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD ExitCode = 1;

    winetest_get_mainargs(&argv);
    sprintf(CmdLine, "\"%s\" %s child", argv[0], Name);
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

static BOOL CswIsChild(const char *Name)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    return argc >= 3 && !lstrcmpA(argv[2], "child") && !lstrcmpA(argv[1], Name);
}

/*
 * DestroyMessageSelfDestroy: the window that is being destroyed is active (or has the focus), and ends itself
 * when it is told that it loses the activation or the focus.
 */
static void SelfDestroyRow(int Round)
{
    HWND hwndTop, hwndChild;

    hwndTop = CreateWindowExW(0, CSW_CLASS, L"top", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, 10, 200, 120, NULL, NULL,
                              ghInst, NULL);
    hwndChild = CreateWindowExW(0, CSW_CLASS, L"child", WS_CHILD | WS_VISIBLE, 5, 5, 50, 50, hwndTop, NULL, ghInst,
                                NULL);
    SetActiveWindow(hwndTop);
    SetFocus((Round % 3) ? hwndChild : hwndTop);
    gInner = FALSE;
    gVictim = (Round % 3 == 1) ? hwndChild : hwndTop;
    DestroyWindow(hwndTop);
    gVictim = NULL;
    CswPump();
    if (IsWindow(hwndTop))
        DestroyWindow(hwndTop);
}

START_TEST(CallbackStateDestroyMessageSelfDestroy)
{
    if (CswIsChild("CallbackStateDestroyMessageSelfDestroy"))
    {
        /* (the activation and the focus move only when the window has them: most rounds) */
        CswRun(SelfDestroyRow, (CSW_ROUNDS + 3) / 2);
        ExitProcess(gBad ? 1 : 0);
    }
    CswParent("CallbackStateDestroyMessageSelfDestroy");
}


/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages whose parameter is a buffer, sent with a NULL parameter to windows whose procedure runs in
 *              win32k (a popup menu window #32768 and the desktop window), from this thread and from another one
 */

#include "precomp.h"

typedef struct
{
    UINT Msg;
    WPARAM wParam;
    LRESULT Result;
    BOOL ClearsText;
    const char *Name;
} NP_CASE;

/* Windows 10, 64-bit and 32-bit programs, measured: nothing is written or read, the last error stays */
static const NP_CASE g_Cases[] =
{
    { WM_GETTEXT, 10, 0, FALSE, "WM_GETTEXT/10" },
    { WM_GETTEXT, 0, 0, FALSE, "WM_GETTEXT/0" },
    { WM_SETTEXT, 0, 1, TRUE, "WM_SETTEXT" },
    { WM_WINDOWPOSCHANGING, 0, 0, FALSE, "WM_WINDOWPOSCHANGING" },
    { WM_WINDOWPOSCHANGED, 0, 0, FALSE, "WM_WINDOWPOSCHANGED" },
    { WM_NCCALCSIZE, 0, 0, FALSE, "WM_NCCALCSIZE/0" },
    { WM_NCCALCSIZE, 1, 0, FALSE, "WM_NCCALCSIZE/1" },
};

typedef struct
{
    HWND Window;
    UINT Msg;
    WPARAM wParam;
    LRESULT Result;
    DWORD Error;
} SEND_ARGS;

static void SendOne(SEND_ARGS *Args)
{
    SetLastError(0xbeef);
    Args->Result = SendMessageW(Args->Window, Args->Msg, Args->wParam, 0);
    Args->Error = GetLastError();
}

static DWORD WINAPI SendThread(LPVOID Param)
{
    SendOne(Param);
    return 0;
}

/* The send from another thread; this thread receives it while it waits */
static void SendFromOtherThread(SEND_ARGS *Args)
{
    HANDLE Thread = CreateThread(NULL, 0, SendThread, Args, 0, NULL);
    MSG Msg;

    if (!Thread)
        return;
    while (MsgWaitForMultipleObjects(1, &Thread, FALSE, 20000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    CloseHandle(Thread);
}

static void CheckMenuWindow(HWND Window, BOOL OtherThread)
{
    const char *How = OtherThread ? "other thread" : "this thread";
    SIZE_T i;

    for (i = 0; i < ARRAYSIZE(g_Cases); i++)
    {
        SEND_ARGS Args = { Window, g_Cases[i].Msg, g_Cases[i].wParam, 0xbad, 0 };
        WCHAR Text[16];

        SetWindowTextW(Window, L"before");
        if (OtherThread)
            SendFromOtherThread(&Args);
        else
            SendOne(&Args);
        ok(Args.Result == g_Cases[i].Result, "#32768 %s %s: result %Id\n", How, g_Cases[i].Name, Args.Result);
        ok(Args.Error == 0xbeef, "#32768 %s %s: last error %lu\n", How, g_Cases[i].Name, Args.Error);
        Text[0] = 0;
        InternalGetWindowText(Window, Text, ARRAYSIZE(Text));
        ok(!wcscmp(Text, g_Cases[i].ClearsText ? L"" : L"before"), "#32768 %s %s: the window text is '%ls'\n",
           How, g_Cases[i].Name, Text);
    }
}

/* The desktop window (its text is not changed: WM_SETTEXT is left out) */
static void CheckDesktopWindow(void)
{
    HWND Desktop = GetDesktopWindow();
    SIZE_T i;

    for (i = 0; i < ARRAYSIZE(g_Cases); i++)
    {
        SEND_ARGS Args = { Desktop, g_Cases[i].Msg, g_Cases[i].wParam, 0xbad, 0 };

        if (g_Cases[i].Msg == WM_SETTEXT)
            continue;
        SendOne(&Args);
        ok(Args.Result == g_Cases[i].Result, "desktop %s: result %Id\n", g_Cases[i].Name, Args.Result);
        ok(Args.Error == 0xbeef, "desktop %s: last error %lu\n", g_Cases[i].Name, Args.Error);
    }
    ok(IsWindow(Desktop), "the desktop window is gone\n");
}

/* DefWindowProcW of a window of this thread, called directly, with WM_WINDOWPOSCHANGING and WM_WINDOWPOSCHANGED
   and a NULL parameter. The expected value differs from Windows by decision: Windows 10 (measured, 64-bit and
   32-bit programs) raises an access violation in the caller for both; ReactOS returns 0, as the window procedure of
   win32k does on Windows. So these rows run on ReactOS only. */
static void CheckOwnWindowDefProc(void)
{
    static const UINT Msgs[] = { WM_WINDOWPOSCHANGING, WM_WINDOWPOSCHANGED };
    HWND Window;
    SIZE_T i;

    if (!is_reactos())
    {
        skip("Windows raises an access violation here (measured); ReactOS returns 0 by decision\n");
        return;
    }
    Window = CreateWindowExW(0, L"STATIC", L"before", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "no window, error %lu\n", GetLastError());
    if (!Window)
        return;
    for (i = 0; i < ARRAYSIZE(Msgs); i++)
    {
        LRESULT Result;

        SetLastError(0xbeef);
        Result = DefWindowProcW(Window, Msgs[i], 0, 0);
        ok(Result == 0, "own window 0x%x: DefWindowProcW gave %Id\n", Msgs[i], Result);
        ok(GetLastError() == 0xbeef, "own window 0x%x: last error %lu\n", Msgs[i], GetLastError());
    }
    DestroyWindow(Window);
}

START_TEST(KernelProcNullParam)
{
    HWND Window;

    Window = CreateWindowExW(WS_EX_TOOLWINDOW, L"#32768", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "no #32768 window, error %lu\n", GetLastError());
    if (!Window)
        return;

    CheckMenuWindow(Window, FALSE);
    CheckMenuWindow(Window, TRUE);
    CheckDesktopWindow();
    CheckOwnWindowDefProc();

    DestroyWindow(Window);
}

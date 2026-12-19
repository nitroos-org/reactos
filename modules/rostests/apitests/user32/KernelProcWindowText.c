/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_SETTEXT and WM_GETTEXT of a popup menu window (class #32768), whose window procedure runs in win32k:
 *              the text is stored and comes back, from this thread and from another one, up to the longest text the
 *              default window procedure stores
 */

#include "precomp.h"

static const SIZE_T g_Sizes[] = { 5, 100, 40000, 65535, 65536 };

static PWSTR MakeText(SIZE_T n)
{
    PWSTR Text = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    SIZE_T i;

    if (!Text)
        return NULL;
    for (i = 0; i < n; i++)
        Text[i] = L'a' + (WCHAR)(i % 26);
    Text[n] = 0;
    return Text;
}

typedef struct
{
    HWND Window;
    PCWSTR Text;
    LRESULT Result;
} SEND_ARGS;

static DWORD WINAPI SendThread(LPVOID Param)
{
    SEND_ARGS *Args = Param;

    Args->Result = SendMessageW(Args->Window, WM_SETTEXT, 0, (LPARAM)Args->Text);
    return 0;
}

/* WM_SETTEXT of Text from another thread; this thread receives it while it waits */
static LRESULT SendFromOtherThread(HWND Window, PCWSTR Text)
{
    SEND_ARGS Args = { Window, Text, 0xbad };
    HANDLE Thread = CreateThread(NULL, 0, SendThread, &Args, 0, NULL);
    MSG Msg;

    if (!Thread)
        return 0xbad;
    while (MsgWaitForMultipleObjects(1, &Thread, FALSE, 20000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    CloseHandle(Thread);
    return Args.Result;
}

/* The window text: its length, and whether it is the n characters of MakeText */
static void CheckText(HWND Window, const char *How, SIZE_T n, BOOL Stored)
{
    PWSTR Back = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (n + 2) * sizeof(WCHAR));
    PWSTR Expect = MakeText(n);
    INT Len = GetWindowTextLengthW(Window);
    INT Got;

    ok(Len == (Stored ? (INT)n : 0), "%s %lu: the window text has %d characters\n", How, (ULONG)n, Len);
    if (!Back || !Expect)
    {
        skip("no memory\n");
    }
    else
    {
        Got = GetWindowTextW(Window, Back, (INT)n + 2);
        ok(Got == (Stored ? (INT)n : 0) && (Stored ? !wcscmp(Back, Expect) : !Back[0]),
           "%s %lu: GetWindowTextW gave %d characters\n", How, (ULONG)n, Got);
    }
    HeapFree(GetProcessHeap(), 0, Back);
    HeapFree(GetProcessHeap(), 0, Expect);
}

START_TEST(KernelProcWindowText)
{
    HWND Window;
    SIZE_T i;

    Window = CreateWindowExW(WS_EX_TOOLWINDOW, L"#32768", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "no #32768 window, error %lu\n", GetLastError());
    if (!Window)
        return;

    for (i = 0; i < ARRAYSIZE(g_Sizes); i++)
    {
        SIZE_T n = g_Sizes[i];
        BOOL Stored = (n <= 65535);
        PWSTR Text = MakeText(n);
        LRESULT Result;
        DWORD Error;

        if (!Text)
        {
            skip("no memory for %lu characters\n", (ULONG)n);
            continue;
        }

        /* from this thread */
        SetWindowTextW(Window, L"before");
        SetLastError(0xbeef);
        Result = SendMessageW(Window, WM_SETTEXT, 0, (LPARAM)Text);
        Error = GetLastError();
        ok(Result == (LRESULT)Stored, "this thread %lu: WM_SETTEXT gave %Id\n", (ULONG)n, Result);
        ok(Error == 0xbeef, "this thread %lu: last error %lu\n", (ULONG)n, Error);
        CheckText(Window, "this thread", n, Stored);

        /* from another thread */
        SetWindowTextW(Window, L"before");
        Result = SendFromOtherThread(Window, Text);
        ok(Result == (LRESULT)Stored, "other thread %lu: WM_SETTEXT gave %Id\n", (ULONG)n, Result);
        CheckText(Window, "other thread", n, Stored);

        HeapFree(GetProcessHeap(), 0, Text);
    }

    /* an empty text */
    SetWindowTextW(Window, L"before");
    ok(SendMessageW(Window, WM_SETTEXT, 0, (LPARAM)L"") == TRUE, "WM_SETTEXT of an empty text failed\n");
    ok(GetWindowTextLengthW(Window) == 0, "the empty text has %d characters\n", GetWindowTextLengthW(Window));

    DestroyWindow(Window);
}

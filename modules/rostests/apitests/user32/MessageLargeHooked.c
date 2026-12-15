/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_SETTEXT, WM_GETTEXT and WM_COPYDATA of 100 to 1000000 characters (bytes) sent to a window of another
 *              thread and of another process, with and without WH_CALLWNDPROC and WH_CALLWNDPROCRET hooks on the
 *              receiving thread: the window procedure and the hooks see all of it, the window text is set, the text
 *              comes back
 */

#include "precomp.h"

#define LH_CLASS     L"MsgLargeHookedRecv"
#define LH_HOOK_ON   (WM_APP + 1)
#define LH_HOOK_OFF  (WM_APP + 2)
#define LH_RESET     (WM_APP + 3)
#define LH_QUERY     (WM_APP + 4)

/* what LH_QUERY returns, by wParam */
enum { Q_PROCLEN, Q_PROCSUM, Q_HOOKLEN, Q_HOOKSUM, Q_HOOKRETLEN, Q_HOOKRETSUM };

static const SIZE_T g_Sizes[] = { 100, 8192, 8200, 40000, 1000000 };

/* What the receiving thread saw: by the window procedure and by the hooks */
static LONG g_ProcLen, g_HookLen, g_HookRetLen;
static ULONG g_ProcSum, g_HookSum, g_HookRetSum;
static HHOOK g_Hook, g_HookRet;

static ULONG SumW(PCWSTR s, SIZE_T n)
{
    ULONG Sum = 0;
    SIZE_T i;

    for (i = 0; i < n; i++)
        Sum = Sum * 31 + s[i];
    return Sum;
}

static ULONG SumB(const BYTE *b, SIZE_T n)
{
    ULONG Sum = 0;
    SIZE_T i;

    for (i = 0; i < n; i++)
        Sum = Sum * 31 + b[i];
    return Sum;
}

/* The length and sum of the lParam of message Msg, -2 when the message has nothing this test looks at */
static LONG Measure(UINT Msg, LPARAM lParam, ULONG *Sum)
{
    if (Msg == WM_SETTEXT && lParam)
    {
        SIZE_T n = wcslen((PCWSTR)lParam);
        *Sum = SumW((PCWSTR)lParam, n);
        return (LONG)n;
    }
    if (Msg == WM_COPYDATA && lParam)
    {
        const COPYDATASTRUCT *Cds = (const COPYDATASTRUCT *)lParam;
        *Sum = Cds->lpData ? SumB(Cds->lpData, Cds->cbData) : 0;
        return (LONG)Cds->cbData;
    }
    return -2;
}

static LRESULT CALLBACK LhCallWnd(int Code, WPARAM wParam, LPARAM lParam)
{
    const CWPSTRUCT *c = (const CWPSTRUCT *)lParam;
    ULONG Sum = 0;
    LONG Len;

    if (Code == HC_ACTION && c && (Len = Measure(c->message, c->lParam, &Sum)) != -2)
    {
        g_HookLen = Len;
        g_HookSum = Sum;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK LhCallWndRet(int Code, WPARAM wParam, LPARAM lParam)
{
    const CWPRETSTRUCT *c = (const CWPRETSTRUCT *)lParam;
    ULONG Sum = 0;
    LONG Len;

    if (Code == HC_ACTION && c && (Len = Measure(c->message, c->lParam, &Sum)) != -2)
    {
        g_HookRetLen = Len;
        g_HookRetSum = Sum;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK LhWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    ULONG Sum = 0;
    LONG Len;

    switch (Msg)
    {
    case LH_HOOK_ON:
        g_Hook = SetWindowsHookExW(WH_CALLWNDPROC, LhCallWnd, NULL, GetCurrentThreadId());
        g_HookRet = SetWindowsHookExW(WH_CALLWNDPROCRET, LhCallWndRet, NULL, GetCurrentThreadId());
        return g_Hook && g_HookRet;
    case LH_HOOK_OFF:
        if (g_Hook) UnhookWindowsHookEx(g_Hook);
        if (g_HookRet) UnhookWindowsHookEx(g_HookRet);
        g_Hook = g_HookRet = NULL;
        return 1;
    case LH_RESET:
        g_ProcLen = g_HookLen = g_HookRetLen = -1;
        g_ProcSum = g_HookSum = g_HookRetSum = 0;
        return 1;
    case LH_QUERY:
        switch (wParam)
        {
        case Q_PROCLEN: return g_ProcLen;
        case Q_PROCSUM: return g_ProcSum;
        case Q_HOOKLEN: return g_HookLen;
        case Q_HOOKSUM: return g_HookSum;
        case Q_HOOKRETLEN: return g_HookRetLen;
        case Q_HOOKRETSUM: return g_HookRetSum;
        }
        return 0;
    case WM_SETTEXT:
    case WM_COPYDATA:
        Len = Measure(Msg, lParam, &Sum);
        g_ProcLen = Len;
        g_ProcSum = Sum;
        if (Msg == WM_COPYDATA)
            return 0x600d;
        break;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static HWND CreateReceiver(PCWSTR Title)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = LhWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = LH_CLASS;
    RegisterClassW(&wc);
    return CreateWindowExW(0, LH_CLASS, Title, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static DWORD WINAPI LhThread(LPVOID Param)
{
    HWND *Window = Param;
    MSG Msg;

    *Window = CreateReceiver(L"");
    if (!*Window)
        return 1;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

/* What the receiver saw */
static ULONG Seen(HWND Window, WPARAM What)
{
    DWORD_PTR Result = 0;

    SendMessageTimeoutW(Window, LH_QUERY, What, 0, SMTO_NORMAL, 20000, &Result);
    return (ULONG)Result;
}

static void Check(HWND Window, const char *How, const char *Msg, SIZE_T n, ULONG Sum, BOOL Hooked)
{
    LONG ProcLen = (LONG)Seen(Window, Q_PROCLEN), HookLen = (LONG)Seen(Window, Q_HOOKLEN);
    LONG HookRetLen = (LONG)Seen(Window, Q_HOOKRETLEN);

    trace("%s: %s %lu: proc %ld hook %ld hookret %ld\n", How, Msg, (ULONG)n, ProcLen, HookLen, HookRetLen);
    ok(ProcLen == (LONG)n && Seen(Window, Q_PROCSUM) == Sum, "%s: %s %lu: the procedure got %ld\n", How, Msg,
       (ULONG)n, ProcLen);
    if (Hooked)
    {
        ok(HookLen == (LONG)n && Seen(Window, Q_HOOKSUM) == Sum, "%s: %s %lu: the hook got %ld\n", How, Msg,
           (ULONG)n, HookLen);
        ok(HookRetLen == (LONG)n && Seen(Window, Q_HOOKRETSUM) == Sum, "%s: %s %lu: the return hook got %ld\n", How,
           Msg, (ULONG)n, HookRetLen);
    }
}

static void Rows(HWND Window, const char *Who, BOOL Hooked)
{
    char How[64];
    SIZE_T Max = g_Sizes[ARRAYSIZE(g_Sizes) - 1], k, i;
    PWSTR Text = HeapAlloc(GetProcessHeap(), 0, (Max + 1) * sizeof(WCHAR));
    PWSTR Back = HeapAlloc(GetProcessHeap(), 0, (Max + 1) * sizeof(WCHAR));
    COPYDATASTRUCT Cds;
    DWORD_PTR Result;
    BOOL Ret;

    sprintf(How, "%s, %s", Who, Hooked ? "hooked" : "no hook");
    if (!Text || !Back)
    {
        skip("no memory\n");
        goto Done;
    }
    for (k = 0; k < ARRAYSIZE(g_Sizes); k++)
    {
        SIZE_T n = g_Sizes[k];
        ULONG Sum;
        LONG Len;
        BOOL Stored;

        for (i = 0; i < n; i++)
            Text[i] = L'a' + (WCHAR)((i * 7 + k) % 26);
        Text[n] = 0;
        Sum = SumW(Text, n);

        /* WM_SETTEXT */
        SendMessageW(Window, LH_RESET, 0, 0);
        Result = 0;
        Ret = SendMessageTimeoutW(Window, WM_SETTEXT, 0, (LPARAM)Text, SMTO_NORMAL, 20000, &Result) != 0;
        Len = GetWindowTextLengthW(Window);
        trace("%s: WM_SETTEXT %lu: ret %d result %lu textlen %ld\n", How, (ULONG)n, Ret, (ULONG)Result, Len);
        Check(Window, How, "WM_SETTEXT", n, Sum, Hooked);
        /* Windows 10 (measured): the procedure and the hooks get all 1000000 characters, but the default procedure
           does not store a text over 65535 characters (TextLimit); WM_SETTEXT gives FALSE and the window text is
           left empty */
        Stored = (n <= 65535);
        ok(Ret && Result == (DWORD_PTR)Stored, "%s: WM_SETTEXT %lu: ret %d result %lu\n", How, (ULONG)n, Ret,
           (ULONG)Result);
        ok(Len == (Stored ? (LONG)n : 0), "%s: WM_SETTEXT %lu: the window text has %ld characters\n", How, (ULONG)n,
           Len);

        /* WM_GETTEXT */
        memset(Back, 0xcc, (n + 1) * sizeof(WCHAR));
        Result = 0;
        Ret = SendMessageTimeoutW(Window, WM_GETTEXT, n + 1, (LPARAM)Back, SMTO_NORMAL, 20000, &Result) != 0;
        if (Stored)
            ok(Ret && Result == n && !Back[n] && SumW(Back, n) == Sum, "%s: WM_GETTEXT %lu: ret %d result %lu\n", How,
               (ULONG)n, Ret, (ULONG)Result);
        else
            ok(Ret && Result == 0 && !Back[0], "%s: WM_GETTEXT %lu: ret %d result %lu\n", How, (ULONG)n, Ret,
               (ULONG)Result);

        /* WM_COPYDATA (n bytes): the receiver reads the data behind its own record */
        Cds.dwData = 0x1234;
        Cds.cbData = (DWORD)n;
        Cds.lpData = Text;
        SendMessageW(Window, LH_RESET, 0, 0);
        Result = 0;
        Ret = SendMessageTimeoutW(Window, WM_COPYDATA, 0, (LPARAM)&Cds, SMTO_NORMAL, 20000, &Result) != 0;
        ok(Ret && Result == 0x600d, "%s: WM_COPYDATA %lu: ret %d result 0x%lx\n", How, (ULONG)n, Ret, (ULONG)Result);
        Check(Window, How, "WM_COPYDATA", n, SumB((const BYTE *)Text, n), Hooked);
    }
Done:
    if (Text) HeapFree(GetProcessHeap(), 0, Text);
    if (Back) HeapFree(GetProcessHeap(), 0, Back);
}

/* The longest text the default window procedure stores: 65535 characters (Windows 10, measured), wide and ANSI,
   called directly and sent to the window of the other thread; a longer one is refused (FALSE, the last error
   unchanged) and the window is left without a text */
static void TextLimit(HWND Other)
{
    static const SIZE_T Sizes[] = { 65535, 65536 };
    SIZE_T Max = 65536, k, i;
    PWSTR Text = HeapAlloc(GetProcessHeap(), 0, (Max + 1) * sizeof(WCHAR));
    PSTR TextA = HeapAlloc(GetProcessHeap(), 0, Max + 1);
    HWND Window = CreateWindowExW(0, L"static", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    DWORD_PTR SendResult;
    LRESULT Result;
    BOOL Ret;

    ok(Window != NULL, "the window was not created\n");
    if (!Text || !TextA || !Window)
    {
        skip("no memory or window\n");
        goto Done;
    }
    for (k = 0; k < ARRAYSIZE(Sizes); k++)
    {
        SIZE_T n = Sizes[k];
        BOOL Stored = (n <= 65535);

        for (i = 0; i < n; i++)
        {
            Text[i] = L'a' + (WCHAR)(i % 26);
            TextA[i] = 'a' + (CHAR)(i % 26);
        }
        Text[n] = 0;
        TextA[n] = 0;

        /* a text before, so that a refusal shows as an empty window text */
        SetWindowTextW(Window, L"before");
        SetLastError(0xdeadbeef);
        Result = DefWindowProcW(Window, WM_SETTEXT, 0, (LPARAM)Text);
        ok(Result == Stored && GetLastError() == 0xdeadbeef, "DefWindowProcW WM_SETTEXT %lu: result %ld error %lu\n",
           (ULONG)n, (LONG)Result, GetLastError());
        ok(GetWindowTextLengthW(Window) == (Stored ? (int)n : 0), "DefWindowProcW WM_SETTEXT %lu: textlen %d\n",
           (ULONG)n, GetWindowTextLengthW(Window));

        SetWindowTextW(Window, L"before");
        SetLastError(0xdeadbeef);
        Result = DefWindowProcA(Window, WM_SETTEXT, 0, (LPARAM)TextA);
        ok(Result == Stored && GetLastError() == 0xdeadbeef, "DefWindowProcA WM_SETTEXT %lu: result %ld error %lu\n",
           (ULONG)n, (LONG)Result, GetLastError());
        ok(GetWindowTextLengthA(Window) == (Stored ? (int)n : 0), "DefWindowProcA WM_SETTEXT %lu: textlen %d\n",
           (ULONG)n, GetWindowTextLengthA(Window));

        SendMessageW(Other, WM_SETTEXT, 0, (LPARAM)L"before");
        SendResult = 0;
        Ret = SendMessageTimeoutW(Other, WM_SETTEXT, 0, (LPARAM)Text, SMTO_NORMAL, 20000, &SendResult) != 0;
        ok(Ret && SendResult == (DWORD_PTR)Stored, "other thread WM_SETTEXT %lu: ret %d result %lu\n", (ULONG)n, Ret,
           (ULONG)SendResult);
        ok(GetWindowTextLengthW(Other) == (Stored ? (int)n : 0), "other thread WM_SETTEXT %lu: textlen %d\n",
           (ULONG)n, GetWindowTextLengthW(Other));
    }
Done:
    if (Window) DestroyWindow(Window);
    if (Text) HeapFree(GetProcessHeap(), 0, Text);
    if (TextA) HeapFree(GetProcessHeap(), 0, TextA);
}

static void AllRows(HWND Window, const char *Who)
{
    Rows(Window, Who, FALSE);
    ok(SendMessageW(Window, LH_HOOK_ON, 0, 0) == 1, "%s: the hooks were not set\n", Who);
    Rows(Window, Who, TRUE);
    SendMessageW(Window, LH_HOOK_OFF, 0, 0);
}

/* The receiver in another process: a window with the title given, until the parent ends the process */
static void Child(const char *Title)
{
    WCHAR wTitle[64];
    HWND Window;
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    Window = CreateReceiver(wTitle);
    if (!Window)
        return;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void OtherProcess(void)
{
    CHAR Exe[MAX_PATH], CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Window = NULL;
    DWORD Start;
    int i;

    GetModuleFileNameA(NULL, Exe, ARRAYSIZE(Exe));
    sprintf(Title, "MsgLargeHookedChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MessageLargeHooked child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Window && GetTickCount() - Start < 15000; )
    {
        Window = FindWindowW(LH_CLASS, wTitle);
        if (!Window)
            Sleep(20);
    }
    ok(Window != NULL, "the window of the other process was not found\n");
    if (Window)
        AllRows(Window, "other process");
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageLargeHooked)
{
    volatile HWND Window = NULL;
    HANDLE Thread;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        Child(argv[3]);
        return;
    }

    Thread = CreateThread(NULL, 0, LhThread, (LPVOID)&Window, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Thread)
        return;
    while (!Window && WaitForSingleObject(Thread, 10) == WAIT_TIMEOUT)
        ;
    ok(Window != NULL, "the window of the other thread was not created\n");
    if (Window)
    {
        AllRows(Window, "other thread");
        TextLimit(Window);
        PostMessageW(Window, WM_QUIT, 0, 0);
    }
    ok(WaitForSingleObject(Thread, 20000) == WAIT_OBJECT_0, "the other thread did not end\n");
    CloseHandle(Thread);

    OtherProcess();
}

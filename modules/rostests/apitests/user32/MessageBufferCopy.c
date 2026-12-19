/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The buffer of a message sent through the kernel: a hooked send to a window of the calling thread, and a
 *              send to a window of another process
 *
 * Expected results were measured on Windows 10 22H2 (19045) with a probe of our own, the same for a 64-bit and a
 * 32-bit caller and for both kinds of send:
 * - the whole buffer the message describes must be readable (and writable when the window procedure fills it):
 *   WM_GETTEXT for 33 characters into 64 bytes that end where a no-access page starts gives 0 and touches nothing;
 * - a buffer that is not one of user mode, or cannot be read, fails the message: result 0, last error unchanged;
 * - WM_GETTEXT for 0x7fffffff or 0x80000001 characters gives 0 and sets the last error to 0;
 * - WM_COPYDATA with a cbData larger than its data is not delivered (result 0); 16 MB of data is delivered;
 * - a string without a terminator before a no-access page is not delivered.
 */

#include "precomp.h"
#include <versionhelpers.h>

#define CHILD_CLASS L"MsgBufCopyChild"
#define MY_ERR      0xdead0000UL
#define WM_CDCOUNT  (WM_APP + 1)
#define WM_CDLAST   (WM_APP + 2)

static LONG g_CopyDataCalls;
static DWORD g_CopyDataLast;

static LRESULT CALLBACK TestProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_COPYDATA:
            g_CopyDataCalls++;
            g_CopyDataLast = ((COPYDATASTRUCT *)lParam)->cbData;
            return 5;
        case WM_CDCOUNT:
            return g_CopyDataCalls;
        case WM_CDLAST:
            return g_CopyDataLast;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static LRESULT CALLBACK CallWndHook(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

/* n bytes that end where a no-access page starts */
static BYTE *EdgeBuffer(SIZE_T n)
{
    BYTE *p = VirtualAlloc(NULL, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD Old;

    if (!p)
        return NULL;
    VirtualProtect(p + 0x1000, 0x1000, PAGE_NOACCESS, &Old);
    return p + 0x1000 - n;
}

static void FreeEdge(BYTE *p)
{
    VirtualFree((PVOID)((ULONG_PTR)p & ~(ULONG_PTR)0xfff), 0, MEM_RELEASE);
}

static int Touched(const BYTE *p, SIZE_T n, BYTE v)
{
    SIZE_T i;
    int Last = 0;

    for (i = 0; i < n; i++)
    {
        if (p[i] != v)
            Last = (int)i + 1;
    }
    return Last;
}

static void Cases(HWND hWnd, const char *Who)
{
    WCHAR *Buf, Title[40];
    BYTE *Ro, *Big;
    COPYDATASTRUCT Cds;
    char Data[16] = "copydata";
    LRESULT Ret, CallsBefore;
    DWORD_PTR Res;
    DWORD Old;

    SetWindowTextW(hWnd, L"boundary title");

    /* WM_GETTEXT: the buffer of wParam characters must be there */
    Buf = (WCHAR *)EdgeBuffer(64);
    if (!Buf)
    {
        skip("%s: no memory\n", Who);
        return;
    }
    memset(Buf, 0xab, 64);
    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETTEXT, 32, (LPARAM)Buf);
    ok(Ret == 14, "%s: WM_GETTEXT 32 into 64 bytes returned %Id\n", Who, Ret);
    ok(!wcscmp(Buf, L"boundary title"), "%s: WM_GETTEXT gave %S\n", Who, Buf);
    ok(Touched((BYTE *)Buf, 64, 0xab) == 30, "%s: WM_GETTEXT touched %d bytes\n", Who, Touched((BYTE *)Buf, 64, 0xab));
    ok(GetLastError() == MY_ERR, "%s: the last error is %lu\n", Who, GetLastError());

    memset(Buf, 0xab, 64);
    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETTEXT, 33, (LPARAM)Buf);
    ok(Ret == 0, "%s: WM_GETTEXT 33 into 64 bytes returned %Id\n", Who, Ret);
    ok(Touched((BYTE *)Buf, 64, 0xab) == 0, "%s: WM_GETTEXT 33 touched %d bytes\n", Who, Touched((BYTE *)Buf, 64, 0xab));
    ok(GetLastError() == MY_ERR, "%s: WM_GETTEXT 33: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETTEXT, 10, (LPARAM)1);
    ok(Ret == 0, "%s: WM_GETTEXT to address 1 returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_GETTEXT to address 1: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETTEXT, 0x7fffffff, (LPARAM)Buf);
    ok(Ret == 0, "%s: WM_GETTEXT 0x7fffffff returned %Id\n", Who, Ret);
    ok(GetLastError() == 0, "%s: WM_GETTEXT 0x7fffffff: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETTEXT, (WPARAM)0x80000001u, (LPARAM)Buf);
    ok(Ret == 0, "%s: WM_GETTEXT 0x80000001 returned %Id\n", Who, Ret);
    ok(GetLastError() == 0, "%s: WM_GETTEXT 0x80000001: the last error is %lu\n", Who, GetLastError());
    ok(Touched((BYTE *)Buf, 64, 0xab) == 0, "%s: WM_GETTEXT 0x80000001 touched %d bytes\n", Who, Touched((BYTE *)Buf, 64, 0xab));
    FreeEdge((BYTE *)Buf);

    Ro = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (Ro)
    {
        VirtualProtect(Ro, 0x1000, PAGE_READONLY, &Old);
        SetLastError(MY_ERR);
        Ret = SendMessageW(hWnd, WM_GETTEXT, 10, (LPARAM)Ro);
        ok(Ret == 0, "%s: WM_GETTEXT to a read-only page returned %Id\n", Who, Ret);
        ok(Ro[0] == 0, "%s: the read-only page was changed\n", Who);
        ok(GetLastError() == MY_ERR, "%s: WM_GETTEXT read-only: the last error is %lu\n", Who, GetLastError());
        VirtualFree(Ro, 0, MEM_RELEASE);
    }

    /* WM_SETTEXT: the string with its terminator */
    Buf = (WCHAR *)EdgeBuffer(10 * sizeof(WCHAR));
    if (Buf)
    {
        memcpy(Buf, L"edge text", 10 * sizeof(WCHAR));
        Ret = SendMessageW(hWnd, WM_SETTEXT, 0, (LPARAM)Buf);
        ok(Ret == 1, "%s: WM_SETTEXT ending at a page end returned %Id\n", Who, Ret);
        GetWindowTextW(hWnd, Title, ARRAYSIZE(Title));
        ok(!wcscmp(Title, L"edge text"), "%s: the title is %S\n", Who, Title);
        FreeEdge((BYTE *)Buf);
    }
    Buf = (WCHAR *)EdgeBuffer(4 * sizeof(WCHAR));
    if (Buf)
    {
        memcpy(Buf, L"abcd", 4 * sizeof(WCHAR));
        SetLastError(MY_ERR);
        Ret = SendMessageW(hWnd, WM_SETTEXT, 0, (LPARAM)Buf);
        ok(Ret == 0, "%s: WM_SETTEXT without a terminator returned %Id\n", Who, Ret);
        ok(GetLastError() == MY_ERR, "%s: WM_SETTEXT unterminated: the last error is %lu\n", Who, GetLastError());
        GetWindowTextW(hWnd, Title, ARRAYSIZE(Title));
        ok(!wcscmp(Title, L"edge text"), "%s: the title is %S\n", Who, Title);
        FreeEdge((BYTE *)Buf);
    }
    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_SETTEXT, 0, (LPARAM)1);
    ok(Ret == 0, "%s: WM_SETTEXT from address 1 returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_SETTEXT from address 1: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_GETMINMAXINFO, 0, (LPARAM)1);
    ok(Ret == 0, "%s: WM_GETMINMAXINFO to address 1 returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_GETMINMAXINFO: the last error is %lu\n", Who, GetLastError());

    /* WM_COPYDATA: cbData bytes of data must be there */
    CallsBefore = SendMessageW(hWnd, WM_CDCOUNT, 0, 0);
    Cds.dwData = 1;
    Cds.cbData = 9;
    Cds.lpData = Data;
    Ret = SendMessageW(hWnd, WM_COPYDATA, 0, (LPARAM)&Cds);
    ok(Ret == 5, "%s: WM_COPYDATA of 9 bytes returned %Id\n", Who, Ret);
    ok(SendMessageW(hWnd, WM_CDLAST, 0, 0) == 9, "%s: the receiver got cbData %Id\n", Who, SendMessageW(hWnd, WM_CDLAST, 0, 0));
    Cds.cbData = 0xfffffff0;
    Ret = SendMessageW(hWnd, WM_COPYDATA, 0, (LPARAM)&Cds);
    ok(Ret == 0, "%s: WM_COPYDATA with cbData 0xfffffff0 returned %Id\n", Who, Ret);
    Cds.cbData = 0x01000000;
    Ret = SendMessageW(hWnd, WM_COPYDATA, 0, (LPARAM)&Cds);
    ok(Ret == 0, "%s: WM_COPYDATA of 16 MB with 16 bytes of data returned %Id\n", Who, Ret);
    ok(SendMessageW(hWnd, WM_CDCOUNT, 0, 0) == CallsBefore + 1, "%s: the receiver was called %Id times\n", Who,
       SendMessageW(hWnd, WM_CDCOUNT, 0, 0) - CallsBefore);
    Big = VirtualAlloc(NULL, 0x01000000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (Big)
    {
        Cds.lpData = Big;
        Ret = SendMessageW(hWnd, WM_COPYDATA, 0, (LPARAM)&Cds);
        ok(Ret == 5, "%s: WM_COPYDATA of 16 MB returned %Id\n", Who, Ret);
        ok(SendMessageW(hWnd, WM_CDLAST, 0, 0) == 0x01000000, "%s: the receiver got cbData %Id\n", Who,
           SendMessageW(hWnd, WM_CDLAST, 0, 0));
        VirtualFree(Big, 0, MEM_RELEASE);
    }

    Res = 0xbad;
    SetLastError(MY_ERR);
    Ret = SendMessageTimeoutW(hWnd, WM_GETTEXT, 10, (LPARAM)1, SMTO_NORMAL, 5000, &Res);
    ok(Ret == 0, "%s: SendMessageTimeout WM_GETTEXT to address 1 returned %Id\n", Who, Ret);
    ok(Res == 0, "%s: SendMessageTimeout WM_GETTEXT to address 1 gave the result %Id\n", Who, (LRESULT)Res);

    SetWindowTextW(hWnd, L"boundary title");
}

/* An address of the kernel is never passed on Windows (nothing to learn there). Only a message whose buffer is
   read (WM_SETTEXT) is used, so that the row changes nothing whatever the kernel does with it. */
static void KernelRangeCases(HWND hWnd)
{
#ifdef _WIN64
    const LPARAM KernelAddress = (LPARAM)0xFFFFF78000000000ULL;
#else
    const LPARAM KernelAddress = (LPARAM)0xFFDF0000UL;
#endif
    WCHAR Title[40];
    LRESULT Ret;

    if (!IsReactOS())
    {
        skip("an address of the kernel is passed on ReactOS only\n");
        return;
    }
    SetWindowTextW(hWnd, L"kernel row");
    SetLastError(MY_ERR);
    Ret = SendMessageW(hWnd, WM_SETTEXT, 0, KernelAddress);
    ok(Ret == 0, "WM_SETTEXT from an address of the kernel returned %Id\n", Ret);
    ok(GetLastError() == MY_ERR, "WM_SETTEXT from an address of the kernel: the last error is %lu\n", GetLastError());
    GetWindowTextW(hWnd, Title, ARRAYSIZE(Title));
    ok(!wcscmp(Title, L"kernel row"), "the title is %S\n", Title);
}

static void ChildProcess(const char *Title)
{
    WNDCLASSW wc = { 0 };
    WCHAR wTitle[80];
    HWND Top;
    MSG Msg;
    int i;

    wc.lpfnWndProc = TestProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHILD_CLASS;
    RegisterClassW(&wc);
    for (i = 0; i < ARRAYSIZE(wTitle) - 1 && Title[i]; i++)
        wTitle[i] = (WCHAR)(unsigned char)Title[i];
    wTitle[i] = 0;
    Top = CreateWindowExW(0, CHILD_CLASS, wTitle, WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, wc.hInstance, NULL);
    if (!Top)
        return;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void CrossProcess(void)
{
    CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Child = NULL;
    DWORD Start;
    int i;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(Title, "MsgBufCopyChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MessageBufferCopy child %s", Path, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Child && GetTickCount() - Start < 15000; )
    {
        Child = FindWindowW(CHILD_CLASS, wTitle);
        if (!Child)
            Sleep(20);
    }
    ok(Child != NULL, "the child window was not found\n");
    if (Child)
        Cases(Child, "another process");
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageBufferCopy)
{
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }
    CrossProcess();
}

START_TEST(MessageBufferCopyHooked)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd;
    HHOOK Hook;
    WCHAR Title[40];
    RECT Rect;

    wc.lpfnWndProc = TestProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MsgBufCopyTest";
    RegisterClassW(&wc);
    hWnd = CreateWindowExW(0, L"MsgBufCopyTest", L"boundary title", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL,
                           wc.hInstance, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed with %lu\n", GetLastError());
    if (!hWnd)
        return;

    /* a WH_CALLWNDPROC hook of this thread: a send to its own window goes through the kernel */
    Hook = SetWindowsHookExW(WH_CALLWNDPROC, CallWndHook, NULL, GetCurrentThreadId());
    ok(Hook != NULL, "SetWindowsHookExW failed with %lu\n", GetLastError());
    if (Hook)
    {
        Cases(hWnd, "this thread, hooked");
        KernelRangeCases(hWnd);

        /* ordinary sends still work on that path */
        ok(SendMessageW(hWnd, WM_SETTEXT, 0, (LPARAM)L"hooked text") == 1, "WM_SETTEXT failed\n");
        ok(SendMessageW(hWnd, WM_GETTEXT, ARRAYSIZE(Title), (LPARAM)Title) == 11, "WM_GETTEXT failed\n");
        ok(!wcscmp(Title, L"hooked text"), "the title is %S\n", Title);
        ok(SetWindowPos(hWnd, NULL, 10, 20, 150, 120, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED),
           "SetWindowPos failed\n");
        GetWindowRect(hWnd, &Rect);
        ok(Rect.right - Rect.left == 150 && Rect.bottom - Rect.top == 120, "the window is %ld x %ld\n",
           Rect.right - Rect.left, Rect.bottom - Rect.top);
        UnhookWindowsHookEx(Hook);
    }

    DestroyWindow(hWnd);
    UnregisterClassW(L"MsgBufCopyTest", wc.hInstance);
}

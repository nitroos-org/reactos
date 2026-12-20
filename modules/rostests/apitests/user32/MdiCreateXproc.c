/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_MDICREATE sent to the MDI client of this thread and of another thread of this process: the
 *              child is made with the title, class and size that were sent (values as measured on Windows 10)
 */

#include "precomp.h"

#define MX_FRAME L"MdiXprocFrame"
#define MX_CHILD L"MdiXprocChild"
#define MX_TITLE L"MdiXprocTitle"

static LRESULT CALLBACK FrameProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefFrameProcW(hWnd, (HWND)GetWindowLongPtrW(hWnd, GWLP_USERDATA), Msg, wParam, lParam);
}

static LRESULT CALLBACK ChildProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefMDIChildProcW(hWnd, Msg, wParam, lParam);
}

static void Register(void)
{
    WNDCLASSW wc = { 0 };

    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = FrameProc;
    wc.lpszClassName = MX_FRAME;
    RegisterClassW(&wc);
    wc.lpfnWndProc = ChildProc;
    wc.lpszClassName = MX_CHILD;
    RegisterClassW(&wc);
}

/* a frame window with its MDI client; the client is returned */
static HWND MakeFrame(PCWSTR Title, HWND *pFrame)
{
    CLIENTCREATESTRUCT Ccs = { NULL, 1 };
    HWND Frame, Client;

    Frame = CreateWindowExW(0, MX_FRAME, Title, WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, NULL, NULL,
                            GetModuleHandleW(NULL), NULL);
    if (!Frame)
        return NULL;
    Client = CreateWindowExW(0, L"MDICLIENT", NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 300, 200, Frame,
                             NULL, GetModuleHandleW(NULL), &Ccs);
    SetWindowLongPtrW(Frame, GWLP_USERDATA, (LONG_PTR)Client);
    *pFrame = Frame;
    return Client;
}

static void MakeRow(HWND Client, const char *Who)
{
    MDICREATESTRUCTW Cs = { 0 };
    WCHAR Text[64], Class[64];
    RECT Rect;
    HWND Child;

    Cs.szClass = MX_CHILD;
    Cs.szTitle = MX_TITLE;
    Cs.hOwner = GetModuleHandleW(NULL);
    Cs.x = 10;
    Cs.y = 20;
    Cs.cx = 150;
    Cs.cy = 100;
    Cs.style = WS_VISIBLE;
    Cs.lParam = 0;
    SetLastError(0xdeadbeef);
    Child = (HWND)SendMessageW(Client, WM_MDICREATE, 0, (LPARAM)&Cs);
    ok(Child != NULL, "%s: WM_MDICREATE returned NULL (error %lu)\n", Who, GetLastError());
    if (!Child)
        return;
    ok(GetParent(Child) == Client, "%s: the parent of the child is %p, not the client %p\n", Who, GetParent(Child), Client);
    Text[0] = 0;
    GetWindowTextW(Child, Text, ARRAYSIZE(Text));
    ok(!wcscmp(Text, MX_TITLE), "%s: the title is %ls\n", Who, Text);
    Class[0] = 0;
    GetClassNameW(Child, Class, ARRAYSIZE(Class));
    ok(!wcscmp(Class, MX_CHILD), "%s: the class is %ls\n", Who, Class);
    GetWindowRect(Child, &Rect);
    ok(Rect.right - Rect.left == 150 && Rect.bottom - Rect.top == 100, "%s: the size is %ldx%ld\n", Who,
       Rect.right - Rect.left, Rect.bottom - Rect.top);
    DestroyWindow(Child);
}

static DWORD WINAPI MxThread(LPVOID Param)
{
    volatile HWND *Out = Param;
    MSG Msg;
    HWND Frame, Client;

    Client = MakeFrame(L"MdiXprocThread", &Frame);
    *Out = Client;
    while (Client && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    if (Frame)
        DestroyWindow(Frame);
    return 0;
}

START_TEST(MdiCreateXproc)
{
    volatile HWND Remote = NULL;
    HWND Frame = NULL, Client;
    HANDLE Thread;

    Register();
    Client = MakeFrame(L"MdiXproc", &Frame);
    ok(Client != NULL, "the MDI client was not created\n");
    if (Client)
    {
        MakeRow(Client, "this thread");
        DestroyWindow(Frame);
    }

    Thread = CreateThread(NULL, 0, MxThread, (LPVOID)&Remote, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        DWORD Start = GetTickCount();

        while (!Remote && GetTickCount() - Start < 10000)
            Sleep(10);
        ok(Remote != NULL, "the MDI client of the other thread was not created\n");
        if (Remote)
        {
            MakeRow(Remote, "another thread");
            PostMessageW(GetParent(Remote), WM_QUIT, 0, 0);
            PostThreadMessageW(GetThreadId(Thread), WM_QUIT, 0, 0);
        }
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }
}

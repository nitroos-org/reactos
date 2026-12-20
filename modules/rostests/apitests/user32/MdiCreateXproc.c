/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_MDICREATE sent to the MDI client of this thread and of another thread of this process: the
 *              child is made with the title, class and size that were sent (values as measured on Windows 10).
 *              EM_SETWORDBREAKPROC with a NULL procedure sent to an edit control of another process, of the same and
 *              of the other bitness, returns 1 and leaves the last error alone; EM_GETWORDBREAKPROC returns 0.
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

static void ChildMain(const char *Title)
{
    WCHAR wTitle[64];
    HWND Frame, Client;
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    Register();
    Client = MakeFrame(wTitle, &Frame);
    if (Frame)
        CreateWindowExW(0, L"EDIT", L"MdiXprocEdit", WS_CHILD | WS_VISIBLE, 0, 0, 50, 20, Frame, NULL, GetModuleHandleW(NULL), NULL);
    while (Client && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

/* The program of another process: a frame with its MDI client and an edit control; the edit control gets
   EM_SETWORDBREAKPROC with a NULL procedure */
static void PeerRow(const char *Exe)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Frame = NULL, Client, Edit = NULL;
    DWORD Start, Error;
    LRESULT Result;
    int i;

    sprintf(Title, "MdiXprocChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MdiCreateXproc child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    Client = NULL;
    for (Start = GetTickCount(); !Client && GetTickCount() - Start < 15000; )
    {
        /* the frame is there before its client is */
        Frame = FindWindowW(MX_FRAME, wTitle);
        if (Frame)
            Client = FindWindowExW(Frame, NULL, L"MDICLIENT", NULL);
        if (!Client)
            Sleep(20);
    }
    ok(Client != NULL, "the MDI client of the other process was not found\n");
    if (Client)
    {
        /* the edit control is made after the client */
        for (Start = GetTickCount(); !Edit && GetTickCount() - Start < 15000; )
        {
            Edit = FindWindowExW(Frame, NULL, L"EDIT", NULL);
            if (!Edit)
                Sleep(20);
        }
        ok(Edit != NULL, "the edit control of the other process was not found\n");
        if (Edit)
        {
            SetLastError(0xdeadbeef);
            Result = SendMessageW(Edit, EM_SETWORDBREAKPROC, 0, 0);
            Error = GetLastError();
            ok(Result == 1, "EM_SETWORDBREAKPROC returned %Ix\n", (LONG_PTR)Result);
            ok(Error == 0xdeadbeef, "the last error is %lu\n", Error);
            Result = SendMessageW(Edit, EM_GETWORDBREAKPROC, 0, 0);
            ok(Result == 0, "EM_GETWORDBREAKPROC returned %Ix\n", (LONG_PTR)Result);
        }
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MdiCreateXproc)
{
    CHAR Path[MAX_PATH + 40], Root[MAX_PATH];
    volatile HWND Remote = NULL;
    HWND Frame = NULL, Client;
    HANDLE Thread;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildMain(argv[3]);
        return;
    }
    Register();
    if (GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path)))
        PeerRow(Path);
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

    /* the program of the other bitness: the 32-bit user32_wow64_apitest of SysWOW64 for this 64-bit program, the
       64-bit user32_apitest (bin) for a 32-bit program under WoW64 */
    if (!GetEnvironmentVariableA("SystemRoot", Root, ARRAYSIZE(Root)))
    {
        skip("no SystemRoot\n");
        return;
    }
    if (sizeof(void *) == 8)
    {
        sprintf(Path, "%s\\SysWOW64\\user32_wow64_apitest.exe", Root);
    }
    else
    {
        BOOL Wow64 = FALSE;

        if (!IsWow64Process(GetCurrentProcess(), &Wow64) || !Wow64)
        {
            skip("no program of the other bitness: native 32-bit system\n");
            return;
        }
        sprintf(Path, "%s\\bin\\user32_apitest.exe", Root);
    }
    if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
        PeerRow(Path);
    else
        skip("no %s: one bitness only\n", Path);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A GUI process ended while its thread is inside a menu, a modal loop or another state leaves no
 *              win32k process record behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Each child process makes a window and puts its thread into one state (a popup menu of TrackPopupMenu, the
 * menu bar, a modal dialog, a message box, a tooltip, DragDetect, the move loop, the capture, a message loop
 * inside a hook), then the parent ends it: TerminateProcess, or the messages of a logoff (WM_QUERYENDSESSION
 * and WM_ENDSESSION) and TerminateProcess when it is still there, or a child that calls ExitProcess in its
 * WM_ENDSESSION. Whatever the state left open must not keep the process record (PROCESSINFO, pool tag Uspi)
 * of the ended process: the record count must not grow with the number of children.
 */

#include "precomp.h"
#include <commctrl.h>

#define CHILD_COUNT 8

typedef struct
{
    ULONG Tag;
    ULONG PagedAllocs, PagedFrees;
    SIZE_T PagedUsed;
    ULONG NonPagedAllocs, NonPagedFrees;
    SIZE_T NonPagedUsed;
} PES_POOLTAG;

typedef LONG (WINAPI *PNTQSI)(ULONG, PVOID, ULONG, PULONG);

/* Live allocations (allocations - frees) of a pool tag, -1 if the pool tags cannot be read */
static LONG PoolLive(ULONG Tag)
{
    static PNTQSI pNtQsi;
    static BYTE *Info;
    ULONG Size = 1 << 20, Ret, Count, i;
    PES_POOLTAG *t;

    if (!pNtQsi)
        pNtQsi = (PNTQSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    if (!Info)
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!pNtQsi || !Info || pNtQsi(22 /* SystemPoolTagInformation */, Info, Size, &Ret) != 0)
        return -1;
    Count = *(ULONG *)Info;
    t = (PES_POOLTAG *)(Info + sizeof(SIZE_T));
    for (i = 0; i < Count; i++)
    {
        if (t[i].Tag == Tag)
            return (LONG)(t[i].PagedAllocs - t[i].PagedFrees + t[i].NonPagedAllocs - t[i].NonPagedFrees);
    }
    return 0;
}

#define TAG_USPI ((ULONG)'U' | ((ULONG)'s' << 8) | ((ULONG)'p' << 16) | ((ULONG)'i' << 24))

/* The child */
static const char *gMode, *gEnd;
static HANDLE gReady;
static HHOOK gHook;
static BOOL gNested;

static void Ready(void)
{
    if (gReady)
        SetEvent(gReady);
}

static LRESULT CALLBACK GetMsgHook(int Code, WPARAM wParam, LPARAM lParam)
{
    MSG *pMsg = (MSG *)lParam, msg;

    if (Code == HC_ACTION && wParam == PM_REMOVE && pMsg->message == WM_APP + 1 && !gNested)
    {
        /* A message loop inside the hook */
        gNested = TRUE;
        Ready();
        while (GetMessageW(&msg, NULL, 0, 0))
            DispatchMessageW(&msg);
    }
    return CallNextHookEx(gHook, Code, wParam, lParam);
}

static LRESULT CALLBACK CbtHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HCBT_ACTIVATE)
        Ready();
    return CallNextHookEx(gHook, Code, wParam, lParam);
}

static INT_PTR CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return msg == WM_INITDIALOG;
}

static void ShowTooltip(HWND hwnd)
{
    BOOL (WINAPI *pInitCommonControlsEx)(const INITCOMMONCONTROLSEX *);
    INITCOMMONCONTROLSEX Icc = { sizeof(Icc), ICC_WIN95_CLASSES };
    TOOLINFOW Tool = { 0 };
    HMODULE hComctl32 = LoadLibraryW(L"comctl32.dll");
    HWND hwndTip;

    pInitCommonControlsEx = (void *)GetProcAddress(hComctl32, "InitCommonControlsEx");
    if (pInitCommonControlsEx)
        pInitCommonControlsEx(&Icc);
    hwndTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0,
                              hwnd, NULL, NULL, NULL);
    Tool.cbSize = TTTOOLINFOW_V1_SIZE;
    Tool.uFlags = TTF_TRACK | TTF_ABSOLUTE | TTF_IDISHWND;
    Tool.hwnd = hwnd;
    Tool.uId = (UINT_PTR)hwnd;
    Tool.lpszText = L"ProcessEndState";
    SendMessageW(hwndTip, TTM_ADDTOOLW, 0, (LPARAM)&Tool);
    SendMessageW(hwndTip, TTM_TRACKPOSITION, 0, MAKELPARAM(60, 60));
    SendMessageW(hwndTip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&Tool);
    if (hwndTip && IsWindowVisible(hwndTip))
        Ready();
}

static LRESULT CALLBACK ChildWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ENTERIDLE:
        /* The menu loop (MSGF_MENU) and the dialog loops (MSGF_DIALOGBOX) wait for input */
        Ready();
        break;

    case WM_ENTERSIZEMOVE:
        Ready();
        break;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam && !strcmp(gEnd, "exit"))
            ExitProcess(0);
        return 0;

    case WM_APP:
        if (!strcmp(gMode, "popup"))
        {
            HMENU hMenu = CreatePopupMenu(), hSub = CreatePopupMenu();

            AppendMenuW(hSub, MF_STRING, 11, L"inner");
            AppendMenuW(hMenu, MF_STRING, 1, L"copy");
            AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSub, L"more");
            SetForegroundWindow(hwnd);
            TrackPopupMenu(hMenu, TPM_RETURNCMD, 40, 40, 0, hwnd, NULL);
        }
        else if (!strcmp(gMode, "menubar"))
        {
            /* Opens the menu of the bar with the mnemonic m */
            DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_KEYMENU, 'm');
        }
        else if (!strcmp(gMode, "dialog"))
        {
            static struct { DLGTEMPLATE Template; WORD Menu, Class, Title; } Dialog;

            Dialog.Template.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_MODALFRAME;
            Dialog.Template.cx = 100;
            Dialog.Template.cy = 50;
            DialogBoxIndirectParamW(GetModuleHandleW(NULL), &Dialog.Template, hwnd, DialogProc, 0);
        }
        else if (!strcmp(gMode, "msgbox"))
        {
            /* The message box signals when it is activated */
            gHook = SetWindowsHookExW(WH_CBT, CbtHook, NULL, GetCurrentThreadId());
            MessageBoxW(hwnd, L"ProcessEndState", L"ProcessEndState", MB_OK);
        }
        else if (!strcmp(gMode, "tooltip"))
        {
            ShowTooltip(hwnd);
        }
        else if (!strcmp(gMode, "dragdetect"))
        {
            POINT pt;

            BYTE Keys[256];

            /* DragDetect follows the mouse only while the left button is down: mark it down in this
               thread's own key state (no real input is sent) */
            GetKeyboardState(Keys);
            Keys[VK_LBUTTON] |= 0x80;
            SetKeyboardState(Keys);
            /* the point is judged against the position of the mouse messages of this window, which are in
               client coordinates */
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            Ready();
            DragDetect(hwnd, pt);
        }
        else if (!strcmp(gMode, "sizemove"))
        {
            /* The keyboard move loop */
            DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MOVE, 0);
        }
        else if (!strcmp(gMode, "capture"))
        {
            SetCapture(hwnd);
            Ready();
        }
        else if (!strcmp(gMode, "hookloop"))
        {
            gHook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgHook, NULL, GetCurrentThreadId());
            PostMessageW(hwnd, WM_APP + 1, 0, 0);
        }
        else
        {
            Ready();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void RunChild(const char *Mode, const char *EventName, const char *End)
{
    WNDCLASSW wc = { 0 };
    HMENU hBar = NULL;
    HWND hwnd;
    MSG msg;

    gMode = Mode;
    gEnd = End;
    gReady = OpenEventA(EVENT_MODIFY_STATE, FALSE, EventName);
    wc.lpfnWndProc = ChildWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ProcessEndState";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    if (!strcmp(Mode, "menubar"))
    {
        HMENU hSub = CreatePopupMenu();

        hBar = CreateMenu();
        AppendMenuW(hSub, MF_STRING, 1, L"item");
        AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hSub, L"&menu");
    }
    hwnd = CreateWindowExW(0, L"ProcessEndState", L"ProcessEndState", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           50, 50, 300, 200, NULL, hBar, wc.hInstance, NULL);
    if (!hwnd)
        ExitProcess(2);
    PostMessageW(hwnd, WM_APP, 0, 0);
    while (GetMessageW(&msg, NULL, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}

/* The parent */
typedef struct
{
    DWORD Pid;
    HWND hwnd;
} FIND_WINDOW;

static BOOL CALLBACK FindChildWindow(HWND hwnd, LPARAM lParam)
{
    FIND_WINDOW *Find = (FIND_WINDOW *)lParam;
    WCHAR Class[32];
    DWORD Pid;

    GetWindowThreadProcessId(hwnd, &Pid);
    if (Pid == Find->Pid && GetClassNameW(hwnd, Class, ARRAYSIZE(Class)) && !wcscmp(Class, L"ProcessEndState"))
    {
        Find->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

static void RunChildren(const char *Mode, const char *End)
{
    CHAR Self[MAX_PATH], CommandLine[MAX_PATH + 128], EventName[64];
    LONG Before, After;
    UINT i, Ready = 0, Ended = 0, Waited;

    Before = PoolLive(TAG_USPI);
    if (Before < 0)
    {
        skip("%s/%s: no pool tag information\n", Mode, End);
        return;
    }

    GetModuleFileNameA(NULL, Self, sizeof(Self));
    for (i = 0; i < CHILD_COUNT; i++)
    {
        STARTUPINFOA Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Info;
        HANDLE hEvent;

        sprintf(EventName, "ProcessEndState-%lu-%u", GetCurrentProcessId(), i);
        hEvent = CreateEventA(NULL, TRUE, FALSE, EventName);
        sprintf(CommandLine, "\"%s\" ProcessEndState child %s %s %s", Self, Mode, EventName, End);
        if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            ok(0, "%s/%s: CreateProcess %u failed, error %lu\n", Mode, End, i, GetLastError());
            CloseHandle(hEvent);
            break;
        }
        if (WaitForSingleObject(hEvent, 15000) == WAIT_OBJECT_0)
            Ready++;
        /* The child is in its state (the wait of its loop follows the signal) */
        Sleep(150);
        if (!strcmp(Mode, "dragdetect"))
        {
            FIND_WINDOW Find = { Info.dwProcessId, NULL };
            GUITHREADINFO Gti = { sizeof(Gti) };

            /* A child in DragDetect has the mouse captured */
            EnumWindows(FindChildWindow, (LPARAM)&Find);
            ok(Find.hwnd != NULL, "%s/%s: child %u has no window\n", Mode, End, i);
            if (Find.hwnd)
            {
                ok(GetGUIThreadInfo(GetWindowThreadProcessId(Find.hwnd, NULL), &Gti), "GetGUIThreadInfo failed\n");
                ok(Gti.hwndCapture == Find.hwnd, "%s/%s: child %u has the capture %p, expected %p\n",
                   Mode, End, i, Gti.hwndCapture, Find.hwnd);
            }
        }
        if (!strcmp(End, "term"))
        {
            TerminateProcess(Info.hProcess, 1);
        }
        else
        {
            FIND_WINDOW Find = { Info.dwProcessId, NULL };
            DWORD_PTR Result;

            /* What a logoff sends, then the termination of a program that is still there */
            EnumWindows(FindChildWindow, (LPARAM)&Find);
            ok(Find.hwnd != NULL, "%s/%s: child %u has no window\n", Mode, End, i);
            if (Find.hwnd)
            {
                SendMessageTimeoutW(Find.hwnd, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 3000, &Result);
                SendMessageTimeoutW(Find.hwnd, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 3000, &Result);
            }
            if (WaitForSingleObject(Info.hProcess, 500) != WAIT_OBJECT_0)
                TerminateProcess(Info.hProcess, 1);
        }
        if (WaitForSingleObject(Info.hProcess, 20000) == WAIT_OBJECT_0)
            Ended++;
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
        CloseHandle(hEvent);
    }
    ok(Ready == CHILD_COUNT, "%s/%s: %u of %u children reached the state\n", Mode, End, Ready, CHILD_COUNT);
    ok(Ended == CHILD_COUNT, "%s/%s: %u of %u children ended\n", Mode, End, Ended, CHILD_COUNT);

    /* The record of an ended process goes with its last reference: give the cleanup a moment */
    for (Waited = 0; ; Waited += 250)
    {
        After = PoolLive(TAG_USPI);
        if (After - Before < (LONG)CHILD_COUNT / 2 || Waited >= 3000)
            break;
        Sleep(250);
    }
    trace("%s/%s: process records (Uspi) %ld -> %ld after %u children\n", Mode, End, Before, After, Ended);
    ok(After - Before < (LONG)CHILD_COUNT / 2, "%s/%s: %ld process records of ended children are left (%ld -> %ld, %u children)\n",
       Mode, End, After - Before, Before, After, Ended);
}

START_TEST(ProcessEndState)
{
    static const char *Modes[] = { "plain", "popup", "menubar", "dialog", "msgbox", "tooltip", "sizemove", "capture",
                                   "hookloop" };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    UINT i;

    if (argc >= 6 && !strcmp(argv[2], "child"))
    {
        RunChild(argv[3], argv[4], argv[5]);
        return;
    }

    /* Terminated from outside in each state */
    for (i = 0; i < ARRAYSIZE(Modes); i++)
        RunChildren(Modes[i], "term");

    /* Ended as a logoff ends it: with the end-session messages, then terminated, or exiting in WM_ENDSESSION */
    RunChildren("popup", "endsession");
    RunChildren("popup", "exit");
    RunChildren("menubar", "endsession");
    RunChildren("dialog", "exit");

    /* Last: a thread in DragDetect with its window not painted yet went round in the kernel without waiting,
       holding the USER lock, and could not be terminated (every other GUI thread stopped with it) */
    RunChildren("dragdetect", "term");
}

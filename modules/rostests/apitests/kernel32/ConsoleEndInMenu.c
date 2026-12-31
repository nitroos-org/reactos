/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A console starts and ends while a menu, or the move, of a console window of the desktop is open
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The windows of all the consoles of a desktop can belong to one thread. While that thread is in the loop of a menu or
 * of the move of a window, another console must still get its window and lose it, and the console whose window has the
 * menu must end with its program. The loop can be opened by a posted message, or by one another thread sends, as the
 * taskbar does for the system menu of a window.
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>

#define WAIT_MS 15000

#ifndef WM_POPUPSYSTEMMENU
#define WM_POPUPSYSTEMMENU 0x0313
#endif

typedef struct _CONSOLE_CHILD
{
    HANDLE hSection, hReady;
    HWND* pWindow;
    PROCESS_INFORMATION Process;
} CONSOLE_CHILD;

static void
MakeNames(DWORD Id, PWSTR Section, PWSTR Event)
{
    StringCchPrintfW(Section, 64, L"Local\\ConsoleEndInMenu-s-%lu", Id);
    StringCchPrintfW(Event, 64, L"Local\\ConsoleEndInMenu-e-%lu", Id);
}

/* Tells its console window and stays until it is ended */
static DWORD
ChildMain(DWORD Id)
{
    WCHAR Section[64], Event[64];
    HANDLE hSection, hReady;
    HWND* pWindow;

    MakeNames(Id, Section, Event);
    hSection = OpenFileMappingW(FILE_MAP_WRITE, FALSE, Section);
    hReady = OpenEventW(EVENT_MODIFY_STATE, FALSE, Event);
    pWindow = hSection ? MapViewOfFile(hSection, FILE_MAP_WRITE, 0, 0, sizeof(*pWindow)) : NULL;
    if (!pWindow || !hReady)
        return 100;
    *pWindow = GetConsoleWindow();
    SetEvent(hReady);
    Sleep(120000);
    return 0;
}

/* FALSE: the program did not get its console in time */
static BOOL
StartConsole(CONSOLE_CHILD* Child)
{
    static DWORD Count;
    DWORD Id = GetCurrentProcessId() * 16 + (Count++ & 15);
    WCHAR Section[64], Event[64], FileName[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOW StartupInfo;

    RtlZeroMemory(Child, sizeof(*Child));
    MakeNames(Id, Section, Event);
    Child->hSection = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(HWND), Section);
    Child->hReady = CreateEventW(NULL, TRUE, FALSE, Event);
    Child->pWindow = MapViewOfFile(Child->hSection, FILE_MAP_WRITE, 0, 0, sizeof(HWND));
    if (!Child->pWindow)
        return FALSE;

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" ConsoleEndInMenu child %lu", FileName, Id);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &StartupInfo,
                        &Child->Process))
    {
        return FALSE;
    }
    return WaitForSingleObject(Child->hReady, WAIT_MS) == WAIT_OBJECT_0;
}

static BOOL
EndConsole(CONSOLE_CHILD* Child)
{
    HWND hWnd = Child->pWindow ? *Child->pWindow : NULL;
    DWORD Start = GetTickCount();
    BOOL Gone;

    if (Child->Process.hProcess)
    {
        TerminateProcess(Child->Process.hProcess, 0);
        WaitForSingleObject(Child->Process.hProcess, WAIT_MS);
        CloseHandle(Child->Process.hThread);
        CloseHandle(Child->Process.hProcess);
    }
    while (!(Gone = !hWnd || !IsWindow(hWnd)) && GetTickCount() - Start < WAIT_MS)
        Sleep(50);
    if (Child->pWindow) UnmapViewOfFile(Child->pWindow);
    if (Child->hSection) CloseHandle(Child->hSection);
    if (Child->hReady) CloseHandle(Child->hReady);
    return Gone;
}

/* Whether a menu is shown on the desktop, or a window of the foreground thread is being moved */
static BOOL
IsInLoop(BOOL Move)
{
    GUITHREADINFO Info;
    HWND hMenu;

    if (!Move)
    {
        hMenu = FindWindowW(L"#32768", NULL);
        return hMenu && IsWindowVisible(hMenu);
    }
    Info.cbSize = sizeof(Info);
    return GetGUIThreadInfo(0, &Info) && (Info.flags & GUI_INMOVESIZE);
}

static BOOL
WaitForLoop(BOOL Move, BOOL Wanted)
{
    int i;

    for (i = 0; i < 100 && IsInLoop(Move) != Wanted; i++)
        Sleep(50);
    return IsInLoop(Move) == Wanted;
}

typedef enum _LOOP_START
{
    ByPost,
    ByNotify,
    ByCallback
} LOOP_START;

static VOID CALLBACK
LoopEnded(HWND hWnd, UINT Message, ULONG_PTR Data, LRESULT Result)
{
}

static void
StartLoop(LOOP_START Start, HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Start == ByPost)
        PostMessageW(hWnd, Message, wParam, lParam);
    else if (Start == ByNotify)
        SendNotifyMessageW(hWnd, Message, wParam, lParam);
    else
        SendMessageCallbackW(hWnd, Message, wParam, lParam, LoopEnded, 0);
}

static void
Test_Loop(const char* Name, LOOP_START Start, UINT Message, WPARAM wParam, LPARAM lParam, BOOL Move)
{
    CONSOLE_CHILD First, Second;
    HWND hWnd;
    RECT Rect;

    winetest_push_context("%s", Name);
    if (!StartConsole(&First))
    {
        ok(0, "the first console did not start\n");
        EndConsole(&First);
        goto Done;
    }
    hWnd = *First.pWindow;
    if (!hWnd || !IsWindowVisible(hWnd))
    {
        skip("the console has no visible window\n");
        EndConsole(&First);
        goto Done;
    }

    SetForegroundWindow(hWnd);
    Sleep(300);
    if (Message == WM_CONTEXTMENU || Message == WM_POPUPSYSTEMMENU)
    {
        GetClientRect(hWnd, &Rect);
        MapWindowPoints(hWnd, NULL, (POINT*)&Rect, 2);
        lParam = MAKELPARAM((Rect.left + Rect.right) / 2, (Rect.top + Rect.bottom) / 2);
        wParam = (Message == WM_CONTEXTMENU) ? (WPARAM)hWnd : 0;
    }
    StartLoop(Start, hWnd, Message, wParam, lParam);
    if (!WaitForLoop(Move, TRUE))
    {
        skip("the loop did not start\n");
        EndConsole(&First);
        goto Done;
    }

    ok(StartConsole(&Second), "a second console did not start\n");
    ok(EndConsole(&Second), "the window of the second console stays after its program\n");
    trace("after the second console the loop %s\n", IsInLoop(Move) ? "still runs" : "has ended");

    if (!IsInLoop(Move))
    {
        SetForegroundWindow(hWnd);
        Sleep(300);
        StartLoop(Start, hWnd, Message, wParam, lParam);
        if (!WaitForLoop(Move, TRUE))
            skip("the loop did not start again\n");
    }
    ok(EndConsole(&First), "the window of the console stays after its program\n");
    ok(WaitForLoop(Move, FALSE), "the loop goes on without its console\n");

Done:
    winetest_pop_context();
}

START_TEST(ConsoleEndInMenu)
{
    CONSOLE_CHILD Last;
    int argc;
    char** argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(ChildMain(strtoul(argv[3], NULL, 10)));

    Test_Loop("context menu", ByPost, WM_CONTEXTMENU, 0, 0, FALSE);
    Test_Loop("system menu", ByPost, WM_SYSCOMMAND, SC_KEYMENU, L' ', FALSE);
    Test_Loop("move", ByPost, WM_SYSCOMMAND, SC_MOVE, 0, TRUE);
    Test_Loop("system menu, sent", ByNotify, WM_SYSCOMMAND, SC_KEYMENU, L' ', FALSE);
    Test_Loop("move, sent", ByNotify, WM_SYSCOMMAND, SC_MOVE, 0, TRUE);
    Test_Loop("system menu of the taskbar", ByCallback, WM_POPUPSYSTEMMENU, 0, 0, FALSE);

    ok(StartConsole(&Last), "a console does not start afterwards\n");
    ok(EndConsole(&Last), "the window of the last console stays after its program\n");
}

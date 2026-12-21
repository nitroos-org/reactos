/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The caret functions called from an in-context WinEvent procedure of the same thread: the
 *              procedure runs inside CreateCaret, ShowCaret and SetCaretPos, and what it does with the caret
 *              (show it, create one, move it) is what the thread has when the call returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations are not measured on Windows: they are the contract of this system (which events a call
 * sends, and what the procedure and the thread see at the show, location and create events).
 */

#include "precomp.h"

#define WEV_ACTION_NONE     0
#define WEV_ACTION_SHOW     1
#define WEV_ACTION_CREATE   2
#define WEV_ACTION_SETPOS   3
#define WEV_ACTION_READ     4

typedef VOID (WINAPI *PWEVCARETSET)(DWORD, DWORD, HWND);
typedef LONG (WINAPI *PWEVCARETCOUNT)(DWORD);
typedef LONG (WINAPI *PWEVCARETSEEN)(POINT *, DWORD *, HWND *);

static PWEVCARETSET WevCaretSet;
static PWEVCARETCOUNT WevCaretCount;
static PWEVCARETSEEN WevCaretSeen;
static HWND Window;

static BOOL Blinking(HWND *pCaretWindow)
{
    GUITHREADINFO Info = { sizeof(Info) };

    ok(GetGUIThreadInfo(GetCurrentThreadId(), &Info), "GetGUIThreadInfo failed: %lu\n", GetLastError());
    *pCaretWindow = Info.hwndCaret;
    return (Info.flags & GUI_CARETBLINKING) != 0;
}

static void CleanUp(void)
{
    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    DestroyCaret();
}

/* The events of a caret that is created, moved, shown and destroyed: one of each */
static void test_events(void)
{
    HWND CaretWindow;
    POINT Pos;

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);

    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_CREATE) == 1, "create events: %ld\n", WevCaretCount(EVENT_OBJECT_CREATE));
    ok(!Blinking(&CaretWindow), "a new caret is hidden\n");
    ok(CaretWindow == Window, "caret window %p, expected %p\n", CaretWindow, Window);

    ok(SetCaretPos(30, 40), "SetCaretPos failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_LOCATIONCHANGE) == 1, "location events: %ld\n", WevCaretCount(EVENT_OBJECT_LOCATIONCHANGE));
    ok(GetCaretPos(&Pos) && Pos.x == 30 && Pos.y == 40, "position %ld,%ld\n", Pos.x, Pos.y);

    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_SHOW) == 1, "show events: %ld\n", WevCaretCount(EVENT_OBJECT_SHOW));
    ok(Blinking(&CaretWindow), "the caret is not shown\n");

    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_DESTROY) == 1, "destroy events: %ld\n", WevCaretCount(EVENT_OBJECT_DESTROY));
    ok(!Blinking(&CaretWindow), "a destroyed caret blinks\n");
    ok(CaretWindow == NULL, "caret window %p after DestroyCaret\n", CaretWindow);
}

/* The procedure of the create event shows the new caret */
static void test_show_in_create(void)
{
    HWND CaretWindow;

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_SHOW, Window);
    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_SHOW) == 1, "show events: %ld\n", WevCaretCount(EVENT_OBJECT_SHOW));
    ok(Blinking(&CaretWindow), "the caret the procedure showed is not shown\n");
    ok(CaretWindow == Window, "caret window %p, expected %p\n", CaretWindow, Window);
    CleanUp();
}

/* The procedure of the create event moves the new caret */
static void test_move_in_create(void)
{
    POINT Pos;

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_SETPOS, Window);
    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(GetCaretPos(&Pos) && Pos.x == 11 && Pos.y == 12, "position %ld,%ld\n", Pos.x, Pos.y);
    CleanUp();
}

/* The procedure of the destroy event creates a caret: the thread has it when DestroyCaret returns */
static void test_create_in_destroy(void)
{
    HWND CaretWindow;

    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    WevCaretSet(EVENT_OBJECT_DESTROY, WEV_ACTION_CREATE, Window);
    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_CREATE) == 1, "create events: %ld\n", WevCaretCount(EVENT_OBJECT_CREATE));
    ok(!Blinking(&CaretWindow), "the caret the procedure created is shown\n");
    ok(CaretWindow == Window, "caret window %p, expected %p\n", CaretWindow, Window);
    CleanUp();
}

/* What the thread has at the show event and at the location event */
static void test_state_at_events(void)
{
    HWND CaretWindow = NULL;
    POINT Pos = { 0, 0 };
    DWORD Flags = 0;

    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());

    WevCaretSet(EVENT_OBJECT_SHOW, WEV_ACTION_READ, Window);
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    ok(WevCaretSeen(&Pos, &Flags, &CaretWindow) == 1, "the procedure did not run\n");
    ok((Flags & GUI_CARETBLINKING) != 0, "no blinking caret at the show event (%08lx)\n", Flags);
    ok(CaretWindow == Window, "caret window %p at the show event\n", CaretWindow);

    WevCaretSet(EVENT_OBJECT_LOCATIONCHANGE, WEV_ACTION_READ, Window);
    ok(SetCaretPos(50, 60), "SetCaretPos failed: %lu\n", GetLastError());
    ok(WevCaretSeen(&Pos, &Flags, &CaretWindow) == 1, "the procedure did not run\n");
    ok(Pos.x == 50 && Pos.y == 60, "position %ld,%ld at the location event\n", Pos.x, Pos.y);
    ok(CaretWindow == Window, "caret window %p at the location event\n", CaretWindow);

    CleanUp();
}

START_TEST(CaretWinEventContext)
{
    HMODULE Module;
    FARPROC Proc;
    HWINEVENTHOOK Hook;

    Module = LoadLibraryW(L"user32_wevcaret.dll");
    if (!Module)
    {
        skip("user32_wevcaret.dll is not available (%lu)\n", GetLastError());
        return;
    }
    Proc = GetProcAddress(Module, "WevCaretProc");
    WevCaretSet = (PWEVCARETSET)GetProcAddress(Module, "WevCaretSet");
    WevCaretCount = (PWEVCARETCOUNT)GetProcAddress(Module, "WevCaretCount");
    WevCaretSeen = (PWEVCARETSEEN)GetProcAddress(Module, "WevCaretSeen");
    if (!Proc || !WevCaretSet || !WevCaretCount || !WevCaretSeen)
    {
        skip("the exports of user32_wevcaret.dll are missing\n");
        FreeLibrary(Module);
        return;
    }

    Window = CreateWindowExW(0, L"STATIC", L"CaretWinEventContext", WS_POPUP | WS_VISIBLE,
                             10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window)
    {
        FreeLibrary(Module);
        return;
    }

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    Hook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE, Module, (WINEVENTPROC)Proc,
                           GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_INCONTEXT);
    ok(Hook != NULL, "SetWinEventHook failed: %lu\n", GetLastError());
    if (Hook)
    {
        test_events();
        test_show_in_create();
        test_move_in_create();
        test_create_in_destroy();
        test_state_at_events();
        UnhookWinEvent(Hook);
    }

    DestroyWindow(Window);
    FreeLibrary(Module);
}

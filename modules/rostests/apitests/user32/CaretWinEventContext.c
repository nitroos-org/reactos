/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The caret functions called from an in-context WinEvent procedure of the same thread: the
 *              procedure runs inside CreateCaret, ShowCaret and SetCaretPos, and what it does with the caret
 *              (show it, create one, move it) is what the thread has when the call returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations of test_events, test_show_in_create, test_move_in_create, test_create_in_destroy and
 * test_state_at_events are not measured on Windows: they are the contract of this system (which events a call
 * sends, and what the procedure and the thread see at the show, location and create events).
 * The tests whose name ends in _measured were measured on Windows 10 (19045): the events a call sends, in order,
 * with the blinking flag and the caret window that GetGUIThreadInfo reports inside the procedure.
 */

#include "precomp.h"

#define WEV_ACTION_NONE     0
#define WEV_ACTION_SHOW     1
#define WEV_ACTION_CREATE   2
#define WEV_ACTION_SETPOS   3
#define WEV_ACTION_READ     4

#define WEV_ACTION_DESTROY  5
#define WEV_ACTION_KILLWND  6
#define WEV_ACTION_HIDE     7

typedef VOID (WINAPI *PWEVCARETSET)(DWORD, DWORD, HWND);
typedef LONG (WINAPI *PWEVCARETCOUNT)(DWORD);
typedef LONG (WINAPI *PWEVCARETSEEN)(POINT *, DWORD *, HWND *);
typedef LONG (WINAPI *PWEVCARETLOGCOUNT)(VOID);
typedef LONG (WINAPI *PWEVCARETLOGGET)(LONG, DWORD *, HWND *, DWORD *, HWND *);

static PWEVCARETSET WevCaretSet;
static PWEVCARETCOUNT WevCaretCount;
static PWEVCARETSEEN WevCaretSeen;
static PWEVCARETLOGCOUNT WevCaretLogCount;
static PWEVCARETLOGGET WevCaretLogGet;
static HWND Window;
static HWND Window2;

/* The event at Index of the log: TRUE when it is this event, for this window, with the blinking flag and the caret
   window the procedure saw */
static BOOL LogIs(LONG Index, DWORD Event, HWND EventWindow, BOOL Blinking, HWND CaretWindow)
{
    DWORD LogEvent = 0, Flags = 0;
    HWND LogWindow = NULL, LogCaret = NULL;

    if (WevCaretLogGet(Index, &LogEvent, &LogWindow, &Flags, &LogCaret) < 0)
        return FALSE;
    return LogEvent == Event && LogWindow == EventWindow && ((Flags & GUI_CARETBLINKING) != 0) == Blinking &&
           LogCaret == CaretWindow;
}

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

/* SetCaretPos moves the caret and sends EVENT_OBJECT_LOCATIONCHANGE only: no hide event (measured) */
static void test_setcaretpos_measured(void)
{
    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(5, 5), "SetCaretPos failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    ok(SetCaretPos(20, 20), "SetCaretPos failed: %lu\n", GetLastError());
    ok(WevCaretLogCount() == 1, "SetCaretPos sent %ld events\n", WevCaretLogCount());
    ok(LogIs(0, EVENT_OBJECT_LOCATIONCHANGE, Window, TRUE, Window), "the first event is not the location change of the shown caret\n");
    ok(WevCaretCount(EVENT_OBJECT_HIDE) == 0, "SetCaretPos sent %ld hide events\n", WevCaretCount(EVENT_OBJECT_HIDE));
    CleanUp();
}

/* DestroyCaret on a shown caret: the hide event is sent with the caret already hidden (the blinking flag is clear and
   the caret window is still the caret's), then the destroy event with no caret (measured) */
static void test_destroycaret_measured(void)
{
    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(5, 5), "SetCaretPos failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    SetLastError(0);
    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    ok(GetLastError() == 0, "DestroyCaret: last error %lu\n", GetLastError());
    ok(WevCaretLogCount() == 2, "DestroyCaret sent %ld events\n", WevCaretLogCount());
    ok(LogIs(0, EVENT_OBJECT_HIDE, Window, FALSE, Window), "the first event is not the hide of the hidden caret\n");
    ok(LogIs(1, EVENT_OBJECT_DESTROY, Window, FALSE, NULL), "the second event is not the destroy with no caret\n");
}

/* CreateCaret over a shown caret of another window: hide, destroy (the old caret), create (the new one), all with the
   new caret in place and hidden (measured) */
static void test_createcaret_over_measured(void)
{
    HWND CaretWindow;

    ok(CreateCaret(Window, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(5, 5), "SetCaretPos failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());

    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    ok(CreateCaret(Window2, NULL, 5, 10), "CreateCaret failed: %lu\n", GetLastError());
    ok(WevCaretLogCount() == 3, "CreateCaret sent %ld events\n", WevCaretLogCount());
    ok(LogIs(0, EVENT_OBJECT_HIDE, Window, FALSE, Window2), "the first event is not the hide of the old caret\n");
    ok(LogIs(1, EVENT_OBJECT_DESTROY, Window, FALSE, Window2), "the second event is not the destroy of the old caret\n");
    ok(LogIs(2, EVENT_OBJECT_CREATE, Window2, FALSE, Window2), "the third event is not the create of the new caret\n");
    ok(!Blinking(&CaretWindow), "the new caret is shown\n");
    ok(CaretWindow == Window2, "caret window %p, expected %p\n", CaretWindow, Window2);
    CleanUp();
}

static COLORREF CaretPixel(void)
{
    HDC Dc = GetDC(Window);
    COLORREF Pixel = GetPixel(Dc, 20, 25);

    ReleaseDC(Window, Dc);
    return Pixel;
}

static void Pump(DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
}

/* HideCaret of a shown caret sends the hide event whether the blink has the caret on or off the screen at that moment
   (measured: five of five in each phase). The phase is read from the pixel and HideCaret is called without a message
   in between. */
static void test_hidecaret_phases_measured(void)
{
    COLORREF Base;
    DWORD End;
    BOOL OffSeen = FALSE;
    UINT Blink = GetCaretBlinkTime();

    if (Blink < 100 || Blink > 1500)
    {
        skip("the blink time is %u\n", Blink);
        return;
    }

    SetForegroundWindow(Window);
    SetFocus(Window);
    Pump(100);
    Base = CaretPixel();
    ok(CreateCaret(Window, NULL, 2, 12), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(20, 20), "SetCaretPos failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    if (CaretPixel() == Base)
    {
        skip("the caret does not show in this session\n");
        CleanUp();
        return;
    }

    /* the on phase: a caret shown at once is on the screen */
    WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
    ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
    ok(WevCaretCount(EVENT_OBJECT_HIDE) == 1, "hide events in the on phase: %ld\n", WevCaretCount(EVENT_OBJECT_HIDE));

    /* the off phase: wait until the blink has taken it off */
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    End = GetTickCount() + 4 * Blink;
    while ((LONG)(End - GetTickCount()) > 0)
    {
        Pump(10);
        if (CaretPixel() == Base)
        {
            OffSeen = TRUE;
            break;
        }
    }
    if (OffSeen)
    {
        WevCaretSet(EVENT_OBJECT_CREATE, WEV_ACTION_NONE, NULL);
        ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
        ok(WevCaretCount(EVENT_OBJECT_HIDE) == 1, "hide events in the off phase: %ld\n", WevCaretCount(EVENT_OBJECT_HIDE));
    }
    else
    {
        skip("the caret was never off the screen\n");
    }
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
    WevCaretLogCount = (PWEVCARETLOGCOUNT)GetProcAddress(Module, "WevCaretLogCount");
    WevCaretLogGet = (PWEVCARETLOGGET)GetProcAddress(Module, "WevCaretLogGet");
    WevCaretSet = (PWEVCARETSET)GetProcAddress(Module, "WevCaretSet");
    WevCaretCount = (PWEVCARETCOUNT)GetProcAddress(Module, "WevCaretCount");
    WevCaretSeen = (PWEVCARETSEEN)GetProcAddress(Module, "WevCaretSeen");
    if (!Proc || !WevCaretSet || !WevCaretCount || !WevCaretSeen || !WevCaretLogCount || !WevCaretLogGet)
    {
        skip("the exports of user32_wevcaret.dll are missing\n");
        FreeLibrary(Module);
        return;
    }

    Window = CreateWindowExW(0, L"STATIC", L"CaretWinEventContext", WS_POPUP | WS_VISIBLE,
                             10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Window2 = CreateWindowExW(0, L"STATIC", L"CaretWinEventContext 2", WS_POPUP | WS_VISIBLE,
                              230, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    ok(Window2 != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window || !Window2)
    {
        if (Window)
            DestroyWindow(Window);
        if (Window2)
            DestroyWindow(Window2);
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
        test_setcaretpos_measured();
        test_destroycaret_measured();
        test_createcaret_over_measured();
        test_hidecaret_phases_measured();
        UnhookWinEvent(Hook);
    }

    DestroyWindow(Window);
    DestroyWindow(Window2);
    FreeLibrary(Module);
}

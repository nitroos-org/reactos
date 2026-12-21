/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DLL with an in-context WinEvent procedure for the caret events: it counts them and, for one
 *              event, does one thing in the thread that raised it (CaretWinEventContext)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>

#define WEV_ACTION_NONE     0   /* only count */
#define WEV_ACTION_SHOW     1   /* ShowCaret(window) */
#define WEV_ACTION_CREATE   2   /* CreateCaret(window, NULL, 3, 4) */
#define WEV_ACTION_SETPOS   3   /* SetCaretPos(11, 12) */
#define WEV_ACTION_READ     4   /* GetCaretPos and GetGUIThreadInfo: what the thread has at the event */
#define WEV_ACTION_DESTROY  5   /* DestroyCaret() */
#define WEV_ACTION_KILLWND  6   /* DestroyWindow(window) */
#define WEV_ACTION_HIDE     7   /* HideCaret(window) */

#define LOG_MAX         32

#define EVENT_FIRST     EVENT_OBJECT_CREATE
#define EVENT_COUNT     (EVENT_OBJECT_LOCATIONCHANGE - EVENT_OBJECT_CREATE + 1)

static volatile LONG Counts[EVENT_COUNT];
static DWORD ActEvent;
static DWORD ActAction;
static HWND ActWindow;
static volatile LONG InAction;
static POINT SeenPos;
static DWORD SeenFlags;
static HWND SeenCaretWindow;
static LONG SeenValid;

/* Every caret event in the order it arrived, with what GetGUIThreadInfo said inside the procedure */
typedef struct
{
    DWORD Event;
    HWND Window;
    DWORD Flags;
    HWND CaretWindow;
    LONG Depth;
} WEV_LOG_ENTRY;
static WEV_LOG_ENTRY Log[LOG_MAX];
static volatile LONG LogCount;
static volatile LONG Depth;

VOID WINAPI
WevCaretProc(HWINEVENTHOOK hHook, DWORD Event, HWND hWnd, LONG idObject, LONG idChild, DWORD EventThread, DWORD EventTime)
{
    GUITHREADINFO Info = { sizeof(Info) };

    if (idObject != OBJID_CARET || Event < EVENT_FIRST || Event > EVENT_OBJECT_LOCATIONCHANGE)
        return;
    InterlockedIncrement(&Counts[Event - EVENT_FIRST]);

    {
        LONG At = LogCount;

        if (At < LOG_MAX)
        {
            Log[At].Event = Event;
            Log[At].Window = hWnd;
            Log[At].Depth = Depth;
            Log[At].Flags = 0;
            Log[At].CaretWindow = NULL;
            if (GetGUIThreadInfo(GetCurrentThreadId(), &Info))
            {
                Log[At].Flags = Info.flags;
                Log[At].CaretWindow = Info.hwndCaret;
            }
            LogCount = At + 1;
        }
    }

    if (Event != ActEvent || ActAction == WEV_ACTION_NONE || InterlockedExchange(&InAction, 1))
        return;

    InterlockedIncrement(&Depth);
    switch (ActAction)
    {
        case WEV_ACTION_DESTROY:
            DestroyCaret();
            break;
        case WEV_ACTION_KILLWND:
            DestroyWindow(ActWindow);
            break;
        case WEV_ACTION_HIDE:
            HideCaret(ActWindow);
            break;
        case WEV_ACTION_SHOW:
            ShowCaret(ActWindow);
            break;
        case WEV_ACTION_CREATE:
            CreateCaret(ActWindow, NULL, 3, 4);
            break;
        case WEV_ACTION_SETPOS:
            SetCaretPos(11, 12);
            break;
        case WEV_ACTION_READ:
            GetCaretPos(&SeenPos);
            if (GetGUIThreadInfo(GetCurrentThreadId(), &Info))
            {
                SeenFlags = Info.flags;
                SeenCaretWindow = Info.hwndCaret;
                SeenValid = 1;
            }
            break;
    }
    InterlockedDecrement(&Depth);
    InterlockedExchange(&InAction, 0);
}

/* The one thing to do, at one event; WEV_ACTION_NONE ends it. Counting starts again. */
VOID WINAPI
WevCaretSet(DWORD Event, DWORD Action, HWND hWnd)
{
    int i;

    for (i = 0; i < EVENT_COUNT; i++)
        Counts[i] = 0;
    ActEvent = Event;
    ActAction = Action;
    ActWindow = hWnd;
    SeenValid = 0;
    LogCount = 0;
}

LONG WINAPI
WevCaretCount(DWORD Event)
{
    return Counts[Event - EVENT_FIRST];
}

/* What WEV_ACTION_READ found: 1 when it ran */
LONG WINAPI
WevCaretSeen(POINT *pPos, DWORD *pFlags, HWND *pCaretWindow)
{
    *pPos = SeenPos;
    *pFlags = SeenFlags;
    *pCaretWindow = SeenCaretWindow;
    return SeenValid;
}

/* The events since WevCaretSet, in the order they arrived: the number, and for each index the event, its window, the GUI
   thread flags and the caret window seen inside the procedure, and how deep inside an action of the procedure it was sent */
LONG WINAPI
WevCaretLogCount(VOID)
{
    return LogCount;
}

LONG WINAPI
WevCaretLogGet(LONG Index, DWORD *pEvent, HWND *pWindow, DWORD *pFlags, HWND *pCaretWindow)
{
    if (Index < 0 || Index >= LogCount)
        return -1;
    *pEvent = Log[Index].Event;
    *pWindow = Log[Index].Window;
    *pFlags = Log[Index].Flags;
    *pCaretWindow = Log[Index].CaretWindow;
    return Log[Index].Depth;
}

BOOL WINAPI
DllMain(HINSTANCE hInstDll, DWORD Reason, LPVOID Reserved)
{
    return TRUE;
}

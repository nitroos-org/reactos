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

VOID WINAPI
WevCaretProc(HWINEVENTHOOK hHook, DWORD Event, HWND hWnd, LONG idObject, LONG idChild, DWORD EventThread, DWORD EventTime)
{
    GUITHREADINFO Info = { sizeof(Info) };

    if (idObject != OBJID_CARET || Event < EVENT_FIRST || Event > EVENT_OBJECT_LOCATIONCHANGE)
        return;
    InterlockedIncrement(&Counts[Event - EVENT_FIRST]);

    if (Event != ActEvent || ActAction == WEV_ACTION_NONE || InterlockedExchange(&InAction, 1))
        return;

    switch (ActAction)
    {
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

BOOL WINAPI
DllMain(HINSTANCE hInstDll, DWORD Reason, LPVOID Reserved)
{
    return TRUE;
}

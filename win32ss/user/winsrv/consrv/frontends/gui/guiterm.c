/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/guiterm.c
 * PURPOSE:         GUI Terminal Front-End
 * PROGRAMMERS:     Gé van Geldorp
 *                  Johannes Anderwald
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

#include "concfg/font.h"
#include "guiterm.h"
#include "resource.h"

#define PM_CREATE_CONSOLE     (WM_APP + 1)
#define PM_DESTROY_CONSOLE    (WM_APP + 2)

/* The window of each console input thread that PM_CREATE_CONSOLE and PM_DESTROY_CONSOLE are posted to */
#define GUI_NOTIFY_CLASS      L"ConsoleNotifyWindow"
#define GUI_NOTIFY_TIMER      1
#define GUI_NOTIFY_RETRY      20    /* ms between two looks at a window that cannot end yet */

/* How long the end of a console waits for its input thread, in ms (see GuiDeinitFrontEnd) */
#define GUI_DEINIT_TIMEOUT    10000
#define GUI_DEINIT_LATE       1000  /* the same while the thread has not taken the end of an earlier console yet */

/* How long the creation waits for the thread to take it, and then for the window, in ms (see GuiWaitForWindow) */
#define GUI_INIT_TIMEOUT      10000


/* GLOBALS ********************************************************************/

typedef struct _GUI_INIT_INFO
{
    ULONG_PTR InputThreadId;
    struct _GUI_INPUT_THREAD *InputThread; // Reserved by GuiInit until the thread creates the console window
    HWINSTA WinSta;
    HDESK Desktop;
    HICON hIcon;
    HICON hIconSm;
    BOOLEAN IsWindowVisible;
    CLIENT_ID LeaderId;
    GUI_CONSOLE_INFO TermInfo;
} GUI_INIT_INFO, *PGUI_INIT_INFO;

/*
 * The one-time initialization (the window class, the font cache) runs under
 * ConsInitLock. Two programs that allocate their first console at the same
 * moment are served by two CSR threads: without the lock both see
 * ConsInitialized == FALSE, the second registration of the window class fails,
 * and that program ends with c0000142 (the console it needs is not created).
 */
static volatile LONG ConsInitialized = FALSE;
static RTL_SRWLOCK ConsInitLock = RTL_SRWLOCK_INIT;

/*
 * Console input threads, one per desktop (identified by window station and
 * desktop name: csrss serves one session). A console created on a desktop that
 * has an input thread, or one being started, reserves it in GuiInit (Pending)
 * until the thread has handled the console's PM_CREATE_CONSOLE. The thread
 * leaves only when its last window is gone and nothing is pending, decided under
 * the lock GuiInit looks threads up with: otherwise a console that was just handed
 * the thread would post its creation to a thread that has quit (error 87, and the
 * process that wanted the console fails with c0000142) or is about to (the
 * creator waits for ever). A second console on a desktop whose thread is still
 * starting finds the record and waits for the same Ready event, so only one thread
 * is started per desktop. The lock is never held across a wait, and the thread
 * signals Ready before it takes the lock, also when it fails to start.
 */
#define GUI_DESKTOP_KEY_CCH 130

typedef struct _GUI_INPUT_THREAD
{
    LIST_ENTRY Entry;
    ULONG_PTR ThreadId;     // Valid once Ready is signalled
    LONG Pending;           // Consoles holding the thread (lock)
    volatile LONG Failed;   // The thread did not start, or has left (set before Ready)
    BOOLEAN Listed;         // Still in GuiInputThreads (lock)
    HANDLE Ready;           // Manual-reset: the thread runs (or Failed)
    HWND hNotify;           // The thread's notification window, valid once Ready is signalled
    WCHAR Key[GUI_DESKTOP_KEY_CCH];

    /* Used by the thread itself only */
    HANDLE hWakeEvent;
    LIST_ENTRY WindowList;  // GUI_CONSOLE_DATA.InputThreadLink
    LONG WindowCount;
    BOOLEAN LastWindowGone; // WindowCount went to zero: the main loop decides whether the thread leaves
    BOOLEAN RetryTimer;     // GUI_NOTIFY_TIMER runs
} GUI_INPUT_THREAD, *PGUI_INPUT_THREAD;

static RTL_SRWLOCK GuiInputThreadLock = RTL_SRWLOCK_INIT;
static LIST_ENTRY GuiInputThreads = { &GuiInputThreads, &GuiInputThreads };

/*
 * csrss's own records of window data (GUI_CONSOLE_DATA.OwnLink): csrss has posted PM_CREATE_CONSOLE or
 * PM_DESTROY_CONSOLE for it to an input thread, or that thread is creating a window for it. The two messages carry
 * nothing: the thread takes the window data from here. The creation parameter of WM_NCCREATE is compared with the
 * records by address and is used only when it is one of them, so a value another process puts into a message is never
 * read as window data.
 */
static RTL_SRWLOCK GuiOwnLock = RTL_SRWLOCK_INIT;
static LIST_ENTRY GuiOwnRecords = { &GuiOwnRecords, &GuiOwnRecords };

/*
 * GUI_CONSOLE_DATA.OwnState: csrss has posted PM_CREATE_CONSOLE or PM_DESTROY_CONSOLE for the window data to its
 * input thread, or that thread is creating the window for it
 */
#define GUI_OWN_CREATING        1
#define GUI_OWN_CREATE_POSTED   2
#define GUI_OWN_DESTROY_POSTED  3

static
VOID
GuiAddOwnRecord(IN PGUI_CONSOLE_DATA GuiData, IN UINT State, IN ULONG_PTR ThreadId)
{
    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    if (GuiData->OwnState == 0)
        InsertTailList(&GuiOwnRecords, &GuiData->OwnLink);
    GuiData->OwnState = State;
    GuiData->OwnThread = ThreadId;
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
}

static
VOID
GuiRemoveOwnRecord(IN PGUI_CONSOLE_DATA GuiData)
{
    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    if (GuiData->OwnState != 0)
    {
        RemoveEntryList(&GuiData->OwnLink);
        GuiData->OwnState = 0;
        GuiData->OwnThread = 0;
    }
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
}

/* Lock held: the record whose window data is Param, in State, for this thread; NULL if there is none */
static
PGUI_CONSOLE_DATA
GuiFindOwnRecord(IN PVOID Param, IN UINT State)
{
    ULONG_PTR ThreadId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
    PLIST_ENTRY Entry;

    for (Entry = GuiOwnRecords.Flink; Entry != &GuiOwnRecords; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, OwnLink);
        if ((PVOID)GuiData == Param && GuiData->OwnState == State && GuiData->OwnThread == ThreadId)
            return GuiData;
    }
    return NULL;
}

/*
 * The window data of the next console whose creation is posted to this thread, NULL if there is none. The record stays,
 * as GUI_OWN_CREATING, for WM_NCCREATE: it takes the window data only while it is there.
 */
static
PGUI_CONSOLE_DATA
GuiTakePostedCreation(VOID)
{
    ULONG_PTR ThreadId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
    PGUI_CONSOLE_DATA Found = NULL;
    PLIST_ENTRY Entry;

    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    for (Entry = GuiOwnRecords.Flink; Entry != &GuiOwnRecords && !Found; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, OwnLink);

        if (GuiData->OwnState != GUI_OWN_CREATE_POSTED || GuiData->OwnThread != ThreadId) continue;
        GuiData->OwnState = GUI_OWN_CREATING;
        Found = GuiData;
    }
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
    return Found;
}

/*
 * Take a posted creation back. TRUE: the input thread has not taken it, and never will: the window data is the caller's
 * again. FALSE: the thread has it, and sets hGuiInitEvent.
 */
static
BOOLEAN
GuiWithdrawCreation(IN PGUI_CONSOLE_DATA GuiData)
{
    BOOLEAN Withdrawn;

    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    Withdrawn = (GuiData->OwnState == GUI_OWN_CREATE_POSTED);
    if (Withdrawn)
    {
        RemoveEntryList(&GuiData->OwnLink);
        GuiData->OwnState = 0;
        GuiData->OwnThread = 0;
    }
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
    return Withdrawn;
}

/* Whether a creation or an end is posted to this thread and not taken yet */
static
BOOLEAN
GuiIsWorkPosted(VOID)
{
    ULONG_PTR ThreadId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;

    RtlAcquireSRWLockShared(&GuiOwnLock);
    for (Entry = GuiOwnRecords.Flink; Entry != &GuiOwnRecords && !Found; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, OwnLink);
        Found = (GuiData->OwnThread == ThreadId && GuiData->OwnState != GUI_OWN_CREATING);
    }
    RtlReleaseSRWLockShared(&GuiOwnLock);
    return Found;
}

/*
 * The window data of the next console of this thread whose end is posted and whose window data no call of this thread
 * is using: the record is removed. NULL if there is none; *Busy tells whether one has to wait for such a call.
 */
static
PGUI_CONSOLE_DATA
GuiTakeEndingConsole(OUT PBOOLEAN Busy)
{
    ULONG_PTR ThreadId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
    PGUI_CONSOLE_DATA Found = NULL;
    PLIST_ENTRY Entry;

    *Busy = FALSE;
    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    for (Entry = GuiOwnRecords.Flink; Entry != &GuiOwnRecords; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, OwnLink);

        if (GuiData->OwnState != GUI_OWN_DESTROY_POSTED || GuiData->OwnThread != ThreadId) continue;
        if (GuiData->InputThreadUse != 0)
        {
            *Busy = TRUE;
            continue;
        }
        RemoveEntryList(&GuiData->OwnLink);
        GuiData->OwnState = 0;
        GuiData->OwnThread = 0;
        Found = GuiData;
        break;
    }
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
    return Found;
}

/*
 * The input thread has made the window, or failed to: it removes its record. The front end goes on from WM_NCCREATE on,
 * so the end of this console can be posted by now: that record stays. FALSE: the front end gave the creation up
 * (GuiWaitForWindow), nobody else ends the window.
 */
static
BOOLEAN
GuiEndCreation(IN PGUI_CONSOLE_DATA GuiData)
{
    BOOLEAN Wanted = TRUE;

    RtlAcquireSRWLockExclusive(&GuiOwnLock);
    if (GuiData->OwnState == GUI_OWN_CREATING)
    {
        RemoveEntryList(&GuiData->OwnLink);
        GuiData->OwnState = 0;
        GuiData->OwnThread = 0;
        Wanted = !GuiData->Abandoned;
    }
    RtlReleaseSRWLockExclusive(&GuiOwnLock);
    return Wanted;
}

/* Whether the end of a console already waited in vain for this input thread, and the thread has not taken it since */
static
BOOLEAN
GuiIsInputThreadLate(IN ULONG_PTR ThreadId)
{
    PLIST_ENTRY Entry;
    BOOLEAN Late = FALSE;

    RtlAcquireSRWLockShared(&GuiOwnLock);
    for (Entry = GuiOwnRecords.Flink; Entry != &GuiOwnRecords && !Late; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, OwnLink);
        Late = (GuiData->OwnThread == ThreadId && GuiData->Abandoned);
    }
    RtlReleaseSRWLockShared(&GuiOwnLock);
    return Late;
}

BOOLEAN
GuiIsCreatingWindowHere(PVOID Param)
{
    BOOLEAN Found;

    if (Param == NULL) return FALSE;
    RtlAcquireSRWLockShared(&GuiOwnLock);
    Found = (GuiFindOwnRecord(Param, GUI_OWN_CREATING) != NULL);
    RtlReleaseSRWLockShared(&GuiOwnLock);
    return Found;
}

/*
 * win32k marks the message a thread is handling as sent only when it comes from its queue of messages sent by other
 * threads (SendMessage, SendNotifyMessage, SendMessageCallback). The mark stays until that message returns, so it is
 * also there for all that the loop of a menu opened by such a message dispatches. The messages USER sends to a window while
 * its own thread creates or destroys it are calls on that thread and are not marked.
 */
BOOLEAN
GuiInForeignSend(VOID)
{
    return (InSendMessageEx(NULL) & (ISMEX_SEND | ISMEX_NOTIFY | ISMEX_CALLBACK)) != 0;
}

static
VOID
GuiFreeInputThread(IN PGUI_INPUT_THREAD Thread)
{
    if (Thread->Ready) NtClose(Thread->Ready);
    ConsoleFreeHeap(Thread);
}

/* Lock held; Thread->Pending is zero and it is out of the list, or it is not ours to keep */
static
VOID
GuiMaybeFreeInputThread(IN PGUI_INPUT_THREAD Thread)
{
    if (Thread->Failed && !Thread->Listed && Thread->Pending == 0)
        GuiFreeInputThread(Thread);
}

/* Lock held */
static
PGUI_INPUT_THREAD
GuiFindInputThread(IN PCWSTR Key)
{
    PLIST_ENTRY Entry;

    if (!Key[0]) return NULL;
    for (Entry = GuiInputThreads.Flink; Entry != &GuiInputThreads; Entry = Entry->Flink)
    {
        PGUI_INPUT_THREAD Thread = CONTAINING_RECORD(Entry, GUI_INPUT_THREAD, Entry);
        if (!Thread->Failed && !_wcsicmp(Thread->Key, Key)) return Thread;
    }
    return NULL;
}

static
VOID
GuiReleaseInputThread(IN PGUI_INPUT_THREAD Thread)
{
    if (!Thread) return;
    RtlAcquireSRWLockExclusive(&GuiInputThreadLock);
    Thread->Pending--;
    GuiMaybeFreeInputThread(Thread);
    RtlReleaseSRWLockExclusive(&GuiInputThreadLock);
}

/* The creator could not start the thread: wake the consoles waiting for it and give up the record */
static
VOID
GuiAbortInputThread(IN PGUI_INPUT_THREAD Thread)
{
    InterlockedExchange(&Thread->Failed, 1);
    NtSetEvent(Thread->Ready, NULL);
    RtlAcquireSRWLockExclusive(&GuiInputThreadLock);
    if (Thread->Listed)
    {
        RemoveEntryList(&Thread->Entry);
        Thread->Listed = FALSE;
    }
    Thread->Pending--;
    GuiMaybeFreeInputThread(Thread);
    RtlReleaseSRWLockExclusive(&GuiInputThreadLock);
}

static
VOID
GuiDesktopKey(IN HWINSTA hWinSta, IN HDESK hDesk, OUT PWCHAR Key)
{
    WCHAR WinStaName[64], DeskName[64];
    ULONG Needed;

    Key[0] = UNICODE_NULL;
    if (!GetUserObjectInformationW(hWinSta, UOI_NAME, WinStaName, sizeof(WinStaName), &Needed) ||
        !GetUserObjectInformationW(hDesk, UOI_NAME, DeskName, sizeof(DeskName), &Needed))
    {
        DPRINT1("CONSRV: Cannot name the desktop, error %lu\n", GetLastError());
        return;
    }
    _snwprintf(Key, GUI_DESKTOP_KEY_CCH, L"%s\\%s", WinStaName, DeskName);
    Key[GUI_DESKTOP_KEY_CCH - 1] = UNICODE_NULL;
}

extern HICON   ghDefaultIcon;
extern HICON   ghDefaultIconSm;
extern HCURSOR ghDefaultCursor;

BOOLEAN
RegisterConWndClass(IN HINSTANCE hInstance);
BOOLEAN
UnRegisterConWndClass(HINSTANCE hInstance);

/* FUNCTIONS ******************************************************************/

VOID
GuiConsoleMoveWindow(PGUI_CONSOLE_DATA GuiData)
{
    /* Move the window if needed (not positioned by the system) */
    if (!GuiData->GuiInfo.AutoPosition)
    {
        SetWindowPos(GuiData->hWindow,
                     NULL,
                     GuiData->GuiInfo.WindowOrigin.x,
                     GuiData->GuiInfo.WindowOrigin.y,
                     0, 0,
                     SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

/*
 * Locking
 *
 * Order: the console lock (Console->Lock), then the terminal lock
 * (GuiData->Lock), then USER. A thread holding the terminal lock never takes
 * the console lock and never calls USER, and no thread calls USER or waits for
 * another thread while it holds the console lock, except as listed below.
 *
 * - Writers and the frontend callbacks run with the console locked, on any
 *   thread. They only record what the window needs in GuiData (and move the
 *   view to the cursor, GuiShowCursorInView) and wake the console input
 *   thread through its wake event, a kernel event (GuiRequestWork).
 * - The console input thread owns the console windows of its desktop and
 *   their timers. It copies the recorded work and the buffer geometry under
 *   the console lock, releases it, and then calls USER (GuiProcessWork).
 *   WM_PAINT takes the console lock (and the terminal lock just to read the
 *   active buffer), composes the framebuffer, and releases the console lock
 *   before copying the framebuffer to the screen.
 * - GuiData->ActiveBuffer changes only with both locks held, and a screen
 *   buffer is destroyed only with the console locked, so a buffer read under
 *   the console lock stays valid until that lock is released.
 *
 * Exceptions: GuiChangeIcon, GuiGetLargestConsoleWindowSize and GuiSetCodePage
 * return a result computed by USER, RealizePalette on the
 * framebuffer (a memory DC) goes through USER, and the input thread's keyboard,
 * mouse, selection and sizing handlers act on their own window, all with the
 * console locked. None of them sends a message to another thread, so they wait
 * only for the USER lock, whose owner never waits for a console lock. The
 * clipboard is used with the console unlocked. The full-screen switch
 * (Alt+Enter, SetConsoleDisplayMode) also runs in the input thread with the
 * console locked; it keeps the display mode and only moves, restyles and
 * activates its own window (SetWindowPos, SetWindowPlacement,
 * SetForegroundWindow) and creates or destroys the black window behind it.
 * The activation reaches the window's previous foreground thread as a posted
 * event, not a sent message.
 */

/* Work that GuiProcessAllWork may defer: it repaints the whole view */
#define GUI_WORK_DEFERRABLE (GUI_WORK_UPDATE | GUI_WORK_RESIZE)

/*
 * Record work for the window thread and wake it. Never calls USER.
 * Other work wakes the thread even if a repaint is pending, because a
 * pending repaint may be deferred (see GuiProcessAllWork).
 */
VOID
GuiRequestWork(PGUI_CONSOLE_DATA GuiData, LONG Work)
{
    LONG Old = InterlockedOr(&GuiData->PendingWork, Work);

    if ((Old == 0 || (Work & ~Old & ~GUI_WORK_DEFERRABLE)) && GuiData->hWakeEvent)
        NtSetEvent(GuiData->hWakeEvent, NULL);
}

/*
 * Console window events (EVENT_CONSOLE_*)
 *
 * The writers record them while a WinEvent hook is installed (a cheap test of the session's hook mask, see
 * IsWinEventHookInstalled; with no hook nothing is recorded and the writer's thread is not woken). The window
 * thread raises them with NotifyWinEvent after it released the console lock (GuiProcessWork), so no writer
 * ever calls USER for them. Region, simple and scroll events are queued in order (the queue holds
 * GUI_EVENT_QUEUE_MAX; past that, regions are merged into the last one and other events are dropped); the caret
 * and layout events are coalesced into one each, the caret event after GUI_CARET_EVENT_DELAY ms, with the cursor
 * position of that time.
 */
#define GUI_CARET_EVENT_DELAY 100

/*
 * Console and terminal callbacks: the console has a window it shows (none for CREATE_NO_WINDOW and the headless
 * host of a pseudoconsole: no events there) and a hook that may want a console event is installed
 */
static BOOLEAN
GuiWinEventsOn(PGUI_CONSOLE_DATA GuiData)
{
    return GuiData && GuiData->hWindow && GuiData->IsWindowVisible && IsWinEventHookInstalled(EVENT_CONSOLE_CARET);
}

/* The console must be locked */
static VOID
GuiQueueWinEvent(PGUI_CONSOLE_DATA GuiData, DWORD Event, LONG idObject, LONG idChild)
{
    switch (Event)
    {
        case EVENT_CONSOLE_CARET:
            if (!GuiData->EvCaret)
            {
                DWORD Due = GetTickCount() + GUI_CARET_EVENT_DELAY;

                GuiData->EvCaretDue = Due ? Due : 1;
                GuiData->EvCaret = TRUE;
            }
            break;

        case EVENT_CONSOLE_LAYOUT:
            GuiData->EvLayout = TRUE;
            break;

        default:
            if (GuiData->EvCount < GUI_EVENT_QUEUE_MAX)
            {
                PGUI_WINEVENT Slot = &GuiData->EvQueue[GuiData->EvCount++];

                Slot->Event = Event;
                Slot->idObject = idObject;
                Slot->idChild = idChild;
            }
            else if (Event == EVENT_CONSOLE_UPDATE_REGION &&
                     GuiData->EvQueue[GUI_EVENT_QUEUE_MAX - 1].Event == EVENT_CONSOLE_UPDATE_REGION)
            {
                PGUI_WINEVENT Last = &GuiData->EvQueue[GUI_EVENT_QUEUE_MAX - 1];

                /* Packed rectangles: left,top in idObject, right,bottom in idChild */
                Last->idObject = MAKELONG(min(LOWORD(Last->idObject), LOWORD(idObject)),
                                          min(HIWORD(Last->idObject), HIWORD(idObject)));
                Last->idChild = MAKELONG(max(LOWORD(Last->idChild), LOWORD(idChild)),
                                         max(HIWORD(Last->idChild), HIWORD(idChild)));
            }
            break;
    }
    GuiRequestWork(GuiData, GUI_WORK_EVENTS);
}

static BOOL NTAPI
GuiWinEventsWanted(IN OUT PFRONTEND This)
{
    return GuiWinEventsOn(This->Context);
}

static VOID NTAPI
GuiWinEvent(IN OUT PFRONTEND This, DWORD Event, LONG idObject, LONG idChild)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    if (GuiData && GuiData->hWindow)
        GuiQueueWinEvent(GuiData, Event, idObject, idChild);
}

/*
 * Take the events to raise, with the console locked (Final: the window is going away, so the caret is not due).
 * Events must hold GUI_EVENT_BATCH_MAX entries.
 */
UINT
GuiTakeWinEvents(PGUI_CONSOLE_DATA GuiData, PGUI_WINEVENT Events, BOOLEAN Final)
{
    UINT Count = GuiData->EvCount;

    RtlCopyMemory(Events, GuiData->EvQueue, Count * sizeof(*Events));
    GuiData->EvCount = 0;

    if (GuiData->EvLayout)
    {
        Events[Count].Event = EVENT_CONSOLE_LAYOUT;
        Events[Count].idObject = 0;
        Events[Count].idChild = 0;
        Count++;
        GuiData->EvLayout = FALSE;
    }

    if (GuiData->EvCaret && !Final && (LONG)(GetTickCount() - GuiData->EvCaretDue) >= 0)
    {
        PCONSOLE_SCREEN_BUFFER Buff = GuiData->ActiveBuffer;

        GuiData->EvCaret = FALSE;
        if (Buff && GetType(Buff) == TEXTMODE_BUFFER)
        {
            Events[Count].Event = EVENT_CONSOLE_CARET;
            Events[Count].idObject = CONSOLE_CARET_VISIBLE;
            Events[Count].idChild = MAKELONG(Buff->CursorPosition.X, Buff->CursorPosition.Y);
            Count++;
        }
    }
    return Count;
}

/* With nothing locked */
VOID
GuiRaiseWinEvents(PGUI_CONSOLE_DATA GuiData, PGUI_WINEVENT Events, UINT Count)
{
    UINT i;

    for (i = 0; i < Count; i++)
        NotifyWinEvent(Events[i].Event, GuiData->hWindow, Events[i].idObject, Events[i].idChild);
}

/* The window thread, with the console on its way out (nothing else records events any more): the last events */
VOID
GuiFlushWinEvents(PGUI_CONSOLE_DATA GuiData)
{
    GUI_WINEVENT Events[GUI_EVENT_BATCH_MAX];
    UINT Count = GuiTakeWinEvents(GuiData, Events, TRUE);

    GuiRaiseWinEvents(GuiData, Events, Count);
}

/* The console must be locked */
static VOID
DrawRegion(PGUI_CONSOLE_DATA GuiData,
           SMALL_RECT* Region)
{
    PSMALL_RECT Dirty = &GuiData->DirtyRegion;

    if (!GuiData->DirtyCells)
    {
        *Dirty = *Region;
        GuiData->DirtyCells = TRUE;
    }
    else
    {
        Dirty->Left   = min(Dirty->Left  , Region->Left  );
        Dirty->Top    = min(Dirty->Top   , Region->Top   );
        Dirty->Right  = max(Dirty->Right , Region->Right );
        Dirty->Bottom = max(Dirty->Bottom, Region->Bottom);
    }
    GuiRequestWork(GuiData, GUI_WORK_UPDATE);
}

/*
 * Bring the cursor into the view after output or SetConsoleCursorPosition
 * moved it out, as the console does when it moves the cursor. The view
 * origin is part of the screen buffer state that GetConsoleScreenBufferInfo
 * reports, so it moves here, under the console lock, together with the
 * cursor, also when the window is hidden; the window thread only moves the
 * scroll bars and repaints. A direction scrolls only if it has a scroll bar.
 * The console must be locked.
 */
static VOID
GuiShowCursorInView(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff)
{
    COORD Origin = Buff->ViewOrigin;

    if ((Buff->ScreenBufferSize.X > Buff->ViewSize.X) &&
        ((Buff->CursorPosition.X < Origin.X) ||
         (Buff->CursorPosition.X >= Origin.X + Buff->ViewSize.X)))
    {
        if (Buff->CursorPosition.X >= Buff->ViewSize.X)
            Origin.X = Buff->CursorPosition.X - Buff->ViewSize.X + 1;
        else
            Origin.X = 0;
    }
    if ((Buff->ScreenBufferSize.Y > Buff->ViewSize.Y) &&
        ((Buff->CursorPosition.Y < Origin.Y) ||
         (Buff->CursorPosition.Y >= Origin.Y + Buff->ViewSize.Y)))
    {
        if (Buff->CursorPosition.Y >= Buff->ViewSize.Y)
            Origin.Y = Buff->CursorPosition.Y - Buff->ViewSize.Y + 1;
        else
            Origin.Y = 0;
    }

    if ((Origin.X != Buff->ViewOrigin.X) || (Origin.Y != Buff->ViewOrigin.Y))
    {
        if (GuiWinEventsOn(GuiData))
        {
            /* The view followed the cursor: the text shifted by the opposite of the move (the scroll event) */
            GuiQueueWinEvent(GuiData, EVENT_CONSOLE_UPDATE_SCROLL,
                             Buff->ViewOrigin.X - Origin.X, Buff->ViewOrigin.Y - Origin.Y);
            GuiQueueWinEvent(GuiData, EVENT_CONSOLE_LAYOUT, 0, 0);
        }
        Buff->ViewOrigin = Origin;
        if (!GuiData->IsWindowVisible) return;
        GuiData->DirtyView = TRUE;
        GuiData->ViewMoved = TRUE;
        GuiRequestWork(GuiData, GUI_WORK_UPDATE);
    }
}

static VOID
InvalidateCell(PGUI_CONSOLE_DATA GuiData,
               SHORT x, SHORT y)
{
    SMALL_RECT CellRect = { x, y, x, y };
    DrawRegion(GuiData, &CellRect);
}


/******************************************************************************
 *                        GUI Terminal Initialization                         *
 ******************************************************************************/

// FIXME: HACK: Potential HACK for CORE-8129; see revision 63595.
VOID
CreateSysMenu(HWND hWnd);

/*
 * Run the recorded work of every console window of this thread.
 *
 * While output streams, every pass repaints the whole view, and copying the
 * framebuffer to the screen can take tens of milliseconds (about 20 ms per
 * repaint on i386 in QEMU). Run back to back, the repaints took most of the
 * processor, and on one processor the programs writing to the console, and
 * the server threads that serve them, advanced slowly. When a window has
 * only a repaint of the whole view pending (output scrolled or moved the
 * view, or the buffer was switched or resized) and its last paint ended less
 * than three times that paint's duration ago, its work therefore waits:
 * painting then takes at most about a quarter of the time. The work waits at
 * most GUI_PAINT_MAX_DEFER ms from when it was first deferred. Repaints of a
 * few cells (typing, the caret) and any other work (title, display mode,
 * ...) run at once. Writers are not affected: they only record the work.
 *
 * DirtyView is read without the console lock, as a hint: a stale value only
 * runs a pass early or defers it within the same bound.
 *
 * Returns TRUE and the time at which to run again in *Deadline when a
 * window's work was deferred; its PendingWork stays set, so the writers do
 * not set the wake event for another repaint.
 */
#define GUI_PAINT_MAX_DEFER 100

static BOOLEAN
GuiProcessAllWork(PLIST_ENTRY WindowList, PDWORD Deadline)
{
    PLIST_ENTRY Entry;
    BOOLEAN Deferred = FALSE;
    DWORD Now = GetTickCount();

    for (Entry = WindowList->Flink; Entry != WindowList; Entry = Entry->Flink)
    {
        PGUI_CONSOLE_DATA GuiData = CONTAINING_RECORD(Entry, GUI_CONSOLE_DATA, InputThreadLink);
        LONG Work = GuiData->PendingWork;
        DWORD Rest = min(3 * GuiData->PaintCost, GUI_PAINT_MAX_DEFER);

        /* A caret event waits for its time (GUI_CARET_EVENT_DELAY), as the deferred repaint does */
        if (GuiData->EvCaret)
        {
            DWORD CaretDue = GuiData->EvCaretDue;

            if ((LONG)(Now - CaretDue) >= 0)
            {
                InterlockedOr(&GuiData->PendingWork, GUI_WORK_EVENTS);
                Work = GuiData->PendingWork;
            }
            else
            {
                if (!Deferred || (LONG)(CaretDue - *Deadline) < 0)
                    *Deadline = CaretDue;
                Deferred = TRUE;
            }
        }

        if (!Work)
        {
            GuiData->WorkDeferred = FALSE;
            continue;
        }

        if (!(Work & ~GUI_WORK_DEFERRABLE) &&
            ((Work & GUI_WORK_RESIZE) || GuiData->DirtyView) &&
            (Now - GuiData->PaintEndTick) < Rest)
        {
            DWORD Due = GuiData->PaintEndTick + Rest;

            if (!GuiData->WorkDeferred)
            {
                GuiData->WorkDeferred = TRUE;
                GuiData->DeferredSince = Now;
            }
            if ((LONG)(Due - (GuiData->DeferredSince + GUI_PAINT_MAX_DEFER)) > 0)
                Due = GuiData->DeferredSince + GUI_PAINT_MAX_DEFER;

            if ((LONG)(Now - Due) < 0)
            {
                if (!Deferred || (LONG)(Due - *Deadline) < 0)
                    *Deadline = Due;
                Deferred = TRUE;
                continue;
            }
        }

        GuiData->WorkDeferred = FALSE;
        GuiData->InputThreadUse++;
        GuiProcessWork(GuiData, FALSE);
        GuiData->InputThreadUse--;
    }

    return Deferred;
}

/* The record of the calling input thread. Only the thread itself ends it, so it stays valid here without the lock */
static
PGUI_INPUT_THREAD
GuiGetCurrentInputThread(VOID)
{
    HANDLE ThreadId = NtCurrentTeb()->ClientId.UniqueThread;
    PGUI_INPUT_THREAD Found = NULL;
    PLIST_ENTRY Entry;

    RtlAcquireSRWLockShared(&GuiInputThreadLock);
    for (Entry = GuiInputThreads.Flink; Entry != &GuiInputThreads && !Found; Entry = Entry->Flink)
    {
        PGUI_INPUT_THREAD Thread = CONTAINING_RECORD(Entry, GUI_INPUT_THREAD, Entry);
        if (Thread->ThreadId == (ULONG_PTR)ThreadId) Found = Thread;
    }
    RtlReleaseSRWLockShared(&GuiInputThreadLock);
    return Found;
}

/* Create the window of a console */
static
VOID
GuiCreateConsoleWindow(IN PGUI_INPUT_THREAD InputThread, IN PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    HWND NewWindow;
    RECT rcWnd;

    GuiData->InputThreadUse++;

    DPRINT("PM_CREATE_CONSOLE -- creating window\n");

    GuiData->hWakeEvent = InputThread->hWakeEvent;

    NewWindow = CreateWindowExW(WS_EX_CLIENTEDGE,
                                GUI_CONWND_CLASS,
                                Console->Title.Buffer,
                                WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT,
                                CW_USEDEFAULT,
                                CW_USEDEFAULT,
                                CW_USEDEFAULT,
                                GuiData->IsWindowVisible ? HWND_DESKTOP : HWND_MESSAGE,
                                NULL,
                                ConSrvDllInstance,
                                (PVOID)GuiData);
    if (!GuiEndCreation(GuiData))
    {
        DPRINT1("CONSRV: The window of console 0x%p came too late\n", Console);
        if (NewWindow != NULL)
        {
            GuiData->WindowDestroying = TRUE;
            DestroyWindow(NewWindow);
            GuiData->WindowDestroying = FALSE;
        }
        if (InputThread->WindowCount == 0) InputThread->LastWindowGone = TRUE;
        GuiReleaseInputThread(InputThread);
        GuiData->InputThreadUse--;
        return;
    }
    if (NewWindow == NULL)
    {
        DPRINT1("Failed to create a new console window\n");
        /* GuiInitFrontEnd waits for this and then sees hWindow == NULL */
        GuiData->hWindow = NULL;
        GuiData->hWakeEvent = NULL;
        if (!GuiData->InitEventSet)
        {
            GuiData->InitEventSet = TRUE;
            NtSetEvent(GuiData->hGuiInitEvent, NULL);
        }
        GuiReleaseInputThread(InputThread);
        GuiData->InputThreadUse--;
        return;
    }

    ASSERT(NewWindow == GuiData->hWindow);

    InputThread->WindowCount++;
    InsertTailList(&InputThread->WindowList, &GuiData->InputThreadLink);

    /* The console is accounted for in WindowCount: the thread no longer needs to be held for it */
    GuiReleaseInputThread(InputThread);

    //
    // FIXME: TODO: Move everything there into conwnd.c!OnNcCreate()
    //

    /* Retrieve our real position */
    // See conwnd.c!OnMove()
    GetWindowRect(GuiData->hWindow, &rcWnd);
    GuiData->GuiInfo.WindowOrigin.x = rcWnd.left;
    GuiData->GuiInfo.WindowOrigin.y = rcWnd.top;

    if (GuiData->IsWindowVisible)
    {
        /* Move and resize the window to the user's values */
        /* CAN WE DEADLOCK ?? */
        GuiConsoleMoveWindow(GuiData); // FIXME: This MUST be done via the CreateWindowExW call.
        SendMessageW(GuiData->hWindow, PM_RESIZE_TERMINAL, 0, 0);
    }

    // FIXME: HACK: Potential HACK for CORE-8129; see revision 63595.
    CreateSysMenu(GuiData->hWindow);

    if (GuiData->IsWindowVisible)
    {
        /* Switch to full-screen mode if necessary */
        // FIXME: Move elsewhere, it cause misdrawings of the window.
        if (GuiData->GuiInfo.FullScreen) SwitchFullScreen(GuiData, TRUE);

        DPRINT("PM_CREATE_CONSOLE -- showing window\n");
        ShowWindowAsync(NewWindow, (int)GuiData->GuiInfo.ShowWindow);
    }
    else
    {
        DPRINT("PM_CREATE_CONSOLE -- hidden window\n");
        ShowWindowAsync(NewWindow, SW_HIDE);
    }

    GuiData->InputThreadUse--;
}

/* Destroy the window of a console and let GuiDeinitFrontEnd go on: GuiData is not valid afterwards */
static
VOID
GuiEndConsoleWindow(IN PGUI_INPUT_THREAD InputThread, IN PGUI_CONSOLE_DATA GuiData)
{
    /* The creation failed: there is no window, and GuiInitFrontEnd waits for the end of its own console */
    if (GuiData->hWindow == NULL)
    {
        NtSetEvent(GuiData->hGuiTermEvent, NULL);
        return;
    }

    /* Exit the full screen mode if it was already set */
    // LeaveFullScreen(GuiData);

    RemoveEntryList(&GuiData->InputThreadLink);
    InitializeListHead(&GuiData->InputThreadLink);

    /* The last events (the end of the last program) go out while the window is still there */
    GuiFlushWinEvents(GuiData);

    /* WM_NCDESTROY ends the window's data only during this call */
    GuiData->WindowDestroying = TRUE;
    DestroyWindow(GuiData->hWindow);
    GuiData->WindowDestroying = FALSE;

    GuiData->hWakeEvent = NULL;
    NtSetEvent(GuiData->hGuiTermEvent, NULL);

    if (--InputThread->WindowCount == 0) InputThread->LastWindowGone = TRUE;
}

/* End the menu, or the move or size of a window, that this thread is in the loop of */
static
VOID
GuiEndModalLoop(VOID)
{
    GUITHREADINFO Info;

    Info.cbSize = sizeof(Info);
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &Info)) return;

    if (Info.flags & GUI_INMENUMODE)
        EndMenu();
    else if ((Info.flags & GUI_INMOVESIZE) && Info.hwndMoveSize)
        PostMessageW(Info.hwndMoveSize, WM_KEYDOWN, VK_ESCAPE, 0);
}

/*
 * PM_CREATE_CONSOLE, PM_DESTROY_CONSOLE: create and destroy the windows whose creation and end are posted. This can run
 * inside a menu, or a move or size, of a window of this thread: USER dispatches the messages of the thread from a loop
 * of its own then. Two cases have to wait until the calls below this one have returned; the loop is ended for them, and
 * a timer looks again:
 * - the window with the menu ends: its window procedure is still to return and uses the window data. The other
 *   windows end at once.
 * - the thread is handling a message another thread sent (the taskbar opens the system menu of a window with one).
 *   Windows are made and destroyed only outside of these, so that a message someone else sends to a console window can
 *   be told from the ones USER sends for the creation and the destruction (see ConWndProc).
 */
static
VOID
GuiRunPostedWork(IN PGUI_INPUT_THREAD InputThread)
{
    PGUI_CONSOLE_DATA GuiData;
    BOOLEAN Busy;

    if (GuiInForeignSend())
    {
        Busy = GuiIsWorkPosted();
    }
    else
    {
        while ((GuiData = GuiTakePostedCreation()) != NULL)
            GuiCreateConsoleWindow(InputThread, GuiData);

        while ((GuiData = GuiTakeEndingConsole(&Busy)) != NULL)
            GuiEndConsoleWindow(InputThread, GuiData);
    }

    if (Busy)
    {
        GuiEndModalLoop();
        if (!InputThread->RetryTimer)
            InputThread->RetryTimer = (SetTimer(InputThread->hNotify, GUI_NOTIFY_TIMER, GUI_NOTIFY_RETRY, NULL) != 0);
    }
    else if (InputThread->RetryTimer)
    {
        KillTimer(InputThread->hNotify, GUI_NOTIFY_TIMER);
        InputThread->RetryTimer = FALSE;
    }
}

/*
 * The notification window of an input thread. The creation and the end of a console are posted to a window, not to the
 * thread: the loop of a menu, and that of the move or size of a window, take every message of the thread, and a message
 * without a window is lost there, with the thread that posted it waiting for the answer.
 */
static LRESULT CALLBACK
GuiConsoleNotifyWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PGUI_INPUT_THREAD InputThread;

    switch (msg)
    {
        case PM_CREATE_CONSOLE:
        case PM_DESTROY_CONSOLE:
        case WM_TIMER:
            /* Nothing in the message is used: the posted work is in csrss's own records */
            InputThread = GuiGetCurrentInputThread();
            if (InputThread == NULL || InputThread->hNotify != hWnd) return 0;

            GuiRunPostedWork(InputThread);
            return 0;

        /* The window ends with its thread only */
        case WM_CLOSE:
            return 0;
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static BOOLEAN
RegisterNotifyWndClass(IN HINSTANCE hInstance)
{
    WNDCLASSEXW WndClass;

    RtlZeroMemory(&WndClass, sizeof(WndClass));
    WndClass.cbSize = sizeof(WndClass);
    WndClass.lpszClassName = GUI_NOTIFY_CLASS;
    WndClass.lpfnWndProc = GuiConsoleNotifyWndProc;
    WndClass.hInstance = hInstance;
    return (RegisterClassExW(&WndClass) != 0);
}

static ULONG NTAPI
GuiConsoleInputThread(PVOID Param)
{
    NTSTATUS Status;
    PCSR_THREAD pcsrt = NULL;
    PGUI_INIT_INFO GuiInitInfo = (PGUI_INIT_INFO)Param;
    DESKTOP_CONSOLE_THREAD DesktopConsoleThreadInfo;
    ULONG_PTR InputThreadId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
    HANDLE hThread = NULL;
    PGUI_INPUT_THREAD InputThread = GuiInitInfo->InputThread;
    BOOLEAN StartupSignalled = FALSE, Unregistered = FALSE;
    BOOLEAN Deferred = FALSE;
    DWORD Deadline = 0;
    HANDLE hWakeEvent;
    MSG msg;

    /*
     * This thread dispatches all the console notifications to the
     * notification window. It is common for all the console windows
     * in a given desktop in a window station.
     */

    InitializeListHead(&InputThread->WindowList);

    /*
     * Writers set this event when they record work for one of our windows.
     * Without it the windows still update from their blink timer.
     */
    if (!NT_SUCCESS(NtCreateEvent(&InputThread->hWakeEvent, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE)))
        InputThread->hWakeEvent = NULL;
    hWakeEvent = InputThread->hWakeEvent;

    /* Assign this console input thread to this desktop */
    DesktopConsoleThreadInfo.DesktopHandle = GuiInitInfo->Desktop; // Duplicated desktop handle
    DesktopConsoleThreadInfo.ThreadId = InputThreadId;
    Status = NtUserConsoleControl(ConsoleCtrlDesktopConsoleThread,
                                  &DesktopConsoleThreadInfo,
                                  sizeof(DesktopConsoleThreadInfo));
    if (!NT_SUCCESS(Status)) goto Quit;

    /* Connect this CSR thread to the USER subsystem */
    pcsrt = CsrConnectToUser();
    if (pcsrt == NULL) goto Quit;
    hThread = pcsrt->ThreadHandle;

    /* Assign the desktop to this thread */
    if (!SetThreadDesktop(DesktopConsoleThreadInfo.DesktopHandle)) goto Quit;
#ifdef CONSRV_TEST_FAIL_INPUT_THREAD_START
    goto Quit; /* test knob: the thread fails to start */
#endif

    /* The consoles of this desktop post their creation and their end to this window */
    InputThread->hNotify = CreateWindowExW(0, GUI_NOTIFY_CLASS, NULL, 0, 0, 0, 0, 0,
                                           HWND_MESSAGE, NULL, ConSrvDllInstance, NULL);
    if (InputThread->hNotify == NULL)
    {
        DPRINT1("CONSRV: Cannot create the notification window, error %lu\n", GetLastError());
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    /* The thread has been initialized, set the event */
    NtSetEvent(InputThread->Ready, NULL);
    StartupSignalled = TRUE;
    Status = STATUS_SUCCESS;

    for (;;)
    {
        if (!PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            DWORD Timeout = INFINITE, Result;

            /* Deferred work runs at its deadline (see GuiProcessAllWork) */
            if (Deferred)
            {
                LONG Left = (LONG)(Deadline - GetTickCount());
                Timeout = (Left > 0) ? (DWORD)Left : 0;
            }

            /* Wait for a message or for work recorded by a writer */
            Result = MsgWaitForMultipleObjectsEx(hWakeEvent ? 1 : 0, &hWakeEvent, Timeout,
                                                 QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if ((Result == WAIT_OBJECT_0 && hWakeEvent) || Result == WAIT_TIMEOUT)
                Deferred = GuiProcessAllWork(&InputThread->WindowList, &Deadline);
            continue;
        }


        /* Do not let a stream of messages delay the output */
        if ((hWakeEvent && WaitForSingleObject(hWakeEvent, 0) == WAIT_OBJECT_0) ||
            (Deferred && (LONG)(GetTickCount() - Deadline) >= 0))
        {
            Deferred = GuiProcessAllWork(&InputThread->WindowList, &Deadline);
        }

        /*
         * This thread serves the windows of every console of its desktop and ends only when
         * the last of them is gone (see below); a quit posted to its queue does
         * not end it.
         */
        if (msg.message == WM_QUIT) continue;

        TranslateMessage(&msg);
        DispatchMessageW(&msg);

        if (InputThread->LastWindowGone)
        {
            BOOLEAN Leave;

            InputThread->LastWindowGone = FALSE;

            /*
             * Leave only if no console has been handed this thread and is still to create
             * its window; the decision and the removal from the desktop are atomic with
             * GuiInit's lookup
             */
            RtlAcquireSRWLockExclusive(&GuiInputThreadLock);
            Leave = (InputThread->WindowCount == 0 && InputThread->Pending == 0);
            if (Leave)
            {
                RemoveEntryList(&InputThread->Entry);
                InputThread->Listed = FALSE;
                DesktopConsoleThreadInfo.ThreadId = 0;
                NtUserConsoleControl(ConsoleCtrlDesktopConsoleThread,
                                     &DesktopConsoleThreadInfo,
                                     sizeof(DesktopConsoleThreadInfo));
                Unregistered = TRUE;
            }
            RtlReleaseSRWLockExclusive(&GuiInputThreadLock);

            if (Leave)
            {
                DPRINT("CONSRV: Going to quit the Input Thread 0x%p\n", InputThreadId);
                DestroyWindow(InputThread->hNotify);
                GuiFreeInputThread(InputThread);
                InputThread = NULL;
                goto Quit;
            }
        }
    }

Quit:
    DPRINT("CONSRV: Quit the Input Thread 0x%p, Status = 0x%08lx\n", InputThreadId, Status);

    /*
     * Remove this console input thread from this desktop, unless it did already when it decided to
     * leave (the desktop may have another input thread by now). The creator, or a console waiting
     * for the thread to start, must not be left waiting: signal Ready (Failed set first) before
     * taking the lock. The record is freed by the last console that holds it.
     */
    if (!Unregistered)
    {
        InterlockedExchange(&InputThread->Failed, 1);
        if (!StartupSignalled)
        {
            NtSetEvent(InputThread->Ready, NULL);
            StartupSignalled = TRUE;
        }
        RtlAcquireSRWLockExclusive(&GuiInputThreadLock);
        if (InputThread->Listed)
        {
            RemoveEntryList(&InputThread->Entry);
            InputThread->Listed = FALSE;
        }
        DesktopConsoleThreadInfo.ThreadId = 0;
        NtUserConsoleControl(ConsoleCtrlDesktopConsoleThread,
                             &DesktopConsoleThreadInfo,
                             sizeof(DesktopConsoleThreadInfo));
        GuiMaybeFreeInputThread(InputThread);
        RtlReleaseSRWLockExclusive(&GuiInputThreadLock);
        InputThread = NULL;
    }

    /*
     * Close the duplicated desktop handle. A thread cannot close the desktop
     * handle it is assigned to (win32k refuses it: the handle would be left
     * open in CSRSS for every console input thread that ever ran), so detach
     * this thread from its desktop first. Its windows are all gone by now.
     * If the detach fails (the thread still owns a window), the close below
     * is refused as well and the handle is left, as before.
     */
    if (DesktopConsoleThreadInfo.DesktopHandle)
    {
        if (!SetThreadDesktop(NULL))
            DPRINT1("CONSRV: Input thread 0x%p cannot leave its desktop, error %lu\n", InputThreadId, GetLastError());
        CloseDesktop(DesktopConsoleThreadInfo.DesktopHandle); // NtUserCloseDesktop
    }

    /* Cleanup CSR thread */
    if (pcsrt)
    {
        if (hThread != pcsrt->ThreadHandle)
            DPRINT1("WARNING!! hThread (0x%p) != pcsrt->ThreadHandle (0x%p), you may expect crashes soon!!\n", hThread, pcsrt->ThreadHandle);

        CsrDereferenceThread(pcsrt);
    }

    if (hWakeEvent) NtClose(hWakeEvent);

    /* Exit the thread */
    RtlExitUserThread(Status);
    return 0;
}

/* What a console window needs, as on Windows 10: with less the program does not start */
#define CONSOLE_STATION_RIGHTS  (WINSTA_ACCESSGLOBALATOMS | WINSTA_EXITWINDOWS)
#define CONSOLE_DESKTOP_RIGHTS  (DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_WRITEOBJECTS)

/*
 * Whether an opened window station or desktop gives the needed rights. The handle was
 * opened for whatever the object allows. The owner always gets the rights to read and to
 * change its security, so it exists even when no entry of the object lets the program in.
 */
static BOOL
IsAccessUsable(IN HANDLE Object,
               IN ACCESS_MASK Needed)
{
    OBJECT_BASIC_INFORMATION BasicInfo;

    return NT_SUCCESS(NtQueryObject(Object, ObjectBasicInformation,
                                    &BasicInfo, sizeof(BasicInfo), NULL)) &&
           (BasicInfo.GrantedAccess & Needed) == Needed;
}

/* STATUS_ACCESS_DENIED: the window station or the desktop refuses the program that asks for the console */
static NTSTATUS
GuiInit(IN PCONSOLE_INIT_INFO ConsoleInitInfo,
        IN HANDLE ConsoleLeaderProcessHandle,
        IN OUT PGUI_INIT_INFO GuiInitInfo)
{
    BOOL Success = TRUE;
    UNICODE_STRING DesktopPath;
    HWINSTA hWinSta;
    HDESK hDesk;
    WCHAR Key[GUI_DESKTOP_KEY_CCH];

    NTSTATUS Status;
    HANDLE hInputThread;
    CLIENT_ID ClientId;
    PGUI_INPUT_THREAD InputThread;

    /* Perform one-time initialization */
    if (!ConsInitialized)
    {
        RtlAcquireSRWLockExclusive(&ConsInitLock);
        if (!ConsInitialized)
        {
            /* Initialize and register the console window class */
            if (!RegisterConWndClass(ConSrvDllInstance))
            {
                RtlReleaseSRWLockExclusive(&ConsInitLock);
                return STATUS_UNSUCCESSFUL;
            }

            /* And the class of the notification windows of the input threads */
            if (!RegisterNotifyWndClass(ConSrvDllInstance))
            {
                DPRINT1("CONSRV: Failed to register the notification window class\n");
                UnRegisterConWndClass(ConSrvDllInstance);
                RtlReleaseSRWLockExclusive(&ConsInitLock);
                return STATUS_UNSUCCESSFUL;
            }

            /* Initialize the font support -- additional TrueType font cache */
            InitTTFontCache();

            InterlockedExchange(&ConsInitialized, TRUE);
        }
        RtlReleaseSRWLockExclusive(&ConsInitLock);
    }

    /*
     * Set-up the console input thread. We have
     * one console input thread per desktop.
     */

    if (!CsrImpersonateClient(NULL))
        return STATUS_BAD_IMPERSONATION_LEVEL;

    if (ConsoleInitInfo->DesktopLength >= sizeof(WCHAR))
    {
        /* Whole characters of the buffer, the last one being the terminator */
        DesktopPath.MaximumLength = (USHORT)(min(ConsoleInitInfo->DesktopLength, UNICODE_STRING_MAX_BYTES) &
                                             ~(sizeof(WCHAR) - 1));
        DesktopPath.Length = DesktopPath.MaximumLength - sizeof(UNICODE_NULL);
        DesktopPath.Buffer = ConsoleInitInfo->Desktop;
    }
    else
    {
        RtlInitUnicodeString(&DesktopPath, L"Default");
    }

    SetLastError(ERROR_SUCCESS);
    hDesk = NtUserResolveDesktop(ConsoleLeaderProcessHandle,
                                 &DesktopPath,
                                 FALSE,
                                 &hWinSta);
    Status = STATUS_UNSUCCESSFUL;
    if (hDesk == NULL && GetLastError() == ERROR_ACCESS_DENIED)
        Status = STATUS_ACCESS_DENIED;
    DPRINT("NtUserResolveDesktop(DesktopPath = '%wZ') returned hDesk = 0x%p; hWinSta = 0x%p\n",
           &DesktopPath, hDesk, hWinSta);

    CsrRevertToSelf();

    if (hDesk == NULL) return Status;

    if (!IsAccessUsable(hWinSta, CONSOLE_STATION_RIGHTS) || !IsAccessUsable(hDesk, CONSOLE_DESKTOP_RIGHTS))
    {
        DPRINT1("The program has no rights on '%wZ'\n", &DesktopPath);
        CloseDesktop(hDesk); // NtUserCloseDesktop
        CloseWindowStation(hWinSta); // NtUserCloseWindowStation
        return STATUS_ACCESS_DENIED;
    }

    /*
     * Save the opened window station and desktop handles in the initialization
     * structure. They will be used later on, and released, by the GUI frontend.
     */
    GuiInitInfo->WinSta  = hWinSta;
    GuiInitInfo->Desktop = hDesk;

    /* Here GuiInitInfo contains original handles */

    /*
     * We need to see whether we need to create a
     * new console input thread for this desktop.
     */
    GuiDesktopKey(hWinSta, hDesk, Key);

    RtlAcquireSRWLockExclusive(&GuiInputThreadLock);
    InputThread = GuiFindInputThread(Key);
    if (InputThread != NULL)
    {
        /* ... just use it (it stays until this console has created its window)... */
        InputThread->Pending++;
        RtlReleaseSRWLockExclusive(&GuiInputThreadLock);

        /* ... once it runs */
        NtWaitForSingleObject(InputThread->Ready, FALSE, NULL);
        if (InputThread->Failed)
        {
            DPRINT1("CONSRV: The console input thread of the desktop failed to start.\n");
            GuiReleaseInputThread(InputThread);
            Success = FALSE;
            goto Quit;
        }
        DPRINT("Using input thread InputThreadId = 0x%p\n", InputThread->ThreadId);
        GuiInitInfo->InputThread = InputThread;
        GuiInitInfo->InputThreadId = InputThread->ThreadId;
        goto Quit;
    }

    /* ... otherwise create a new one. Its record, held for this console, tells the next console to wait. */
    InputThread = ConsoleAllocHeap(HEAP_ZERO_MEMORY, sizeof(*InputThread));
    if (InputThread == NULL)
    {
        RtlReleaseSRWLockExclusive(&GuiInputThreadLock);
        Success = FALSE;
        goto Quit;
    }
    Status = NtCreateEvent(&InputThread->Ready, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        RtlReleaseSRWLockExclusive(&GuiInputThreadLock);
        ConsoleFreeHeap(InputThread);
        Success = FALSE;
        goto Quit;
    }
    InputThread->Pending = 1;
    InputThread->Listed = TRUE;
    RtlCopyMemory(InputThread->Key, Key, sizeof(Key));
    InsertTailList(&GuiInputThreads, &InputThread->Entry);
    RtlReleaseSRWLockExclusive(&GuiInputThreadLock);

    GuiInitInfo->InputThread = InputThread;

    /*
     * Duplicate the desktop handle for the console input thread internal needs.
     * If it happens to need also a window station handle in the future, then
     * it is there that you also need to duplicate the window station handle!
     *
     * Note also that we are going to temporarily overwrite the stored handles
     * in GuiInitInfo because it happens that we use also this structure to give
     * the duplicated handles to the input thread that is going to initialize.
     * After the input thread finishes its initialization, we restore the handles
     * in GuiInitInfo to their old values.
     */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               hDesk,
                               NtCurrentProcess(),
                               (PHANDLE)&GuiInitInfo->Desktop,
                               0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status))
    {
        GuiInitInfo->Desktop = hDesk;
        GuiAbortInputThread(InputThread);
        Success = FALSE;
        goto Quit;
    }

    /* Here GuiInitInfo contains duplicated handles */

    Status = RtlCreateUserThread(NtCurrentProcess(),
                                 NULL,
                                 TRUE, // Start the thread in suspended state
                                 0,
                                 0,
                                 0,
                                 (PVOID)GuiConsoleInputThread,
                                 (PVOID)GuiInitInfo,
                                 &hInputThread,
                                 &ClientId);
    if (NT_SUCCESS(Status))
    {
        /* The consoles waiting for the thread read its id once Ready is signalled */
        InputThread->ThreadId = (ULONG_PTR)ClientId.UniqueThread;

        /* Add it as a static server thread and resume it */
        CsrAddStaticServerThread(hInputThread, &ClientId, 0);
        Status = NtResumeThread(hInputThread, NULL);
    }
    DPRINT("Thread creation hInputThread = 0x%p, InputThreadId = 0x%p, Status = 0x%08lx\n",
           hInputThread, ClientId.UniqueThread, Status);

    if (!NT_SUCCESS(Status) || hInputThread == NULL)
    {
        /* Close the thread's handle */
        if (hInputThread) NtClose(hInputThread);

        /* We need to close here the duplicated desktop handle */
        CloseDesktop(GuiInitInfo->Desktop); // NtUserCloseDesktop
        GuiInitInfo->Desktop = hDesk;

        GuiAbortInputThread(InputThread);

        DPRINT1("CONSRV: Failed to create graphics console thread.\n");
        Success = FALSE;
        goto Quit;
    }

    /* No need to close hInputThread, this is done by CSR automatically */

    /* Wait for the thread to finish its initialization (it signals also when it fails) */
    NtWaitForSingleObject(InputThread->Ready, FALSE, NULL);

    /* Restore the original handles. The copy is held (and closed) by the console input thread. */
    GuiInitInfo->WinSta  = hWinSta;
    GuiInitInfo->Desktop = hDesk;

    if (InputThread->Failed)
    {
        DPRINT1("CONSRV: The graphics console thread failed to start.\n");
        GuiReleaseInputThread(InputThread);
        Success = FALSE;
        goto Quit;
    }

    /* Save the input thread ID for later use */
    GuiInitInfo->InputThreadId = (ULONG_PTR)ClientId.UniqueThread;

    /* Here GuiInitInfo contains again original handles */

Quit:
    if (!Success)
    {
        /*
         * Close the original handles. Do not use the copies in GuiInitInfo
         * because we may have failed in the middle of the duplicate operation
         * and the handles stored in GuiInitInfo may have changed.
         */
        CloseDesktop(hDesk); // NtUserCloseDesktop
        CloseWindowStation(hWinSta); // NtUserCloseWindowStation
    }

    return (Success ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}


/******************************************************************************
 *                             GUI Console Driver                             *
 ******************************************************************************/

static VOID NTAPI
GuiDeinitFrontEnd(IN OUT PFRONTEND This);

static VOID
GuiFreeConsoleData(IN OUT PFRONTEND This);

static VOID
GuiCloseDesktopHandles(IN OUT PGUI_CONSOLE_DATA GuiData);

typedef enum _GUI_WINDOW_WAIT
{
    GuiWindowAnswered,  /* The input thread has answered: hWindow, or NULL if the creation failed */
    GuiWindowNotTaken,  /* It did not take the creation and never will: the data is the caller's again */
    GuiWindowLeft       /* It is still creating the window and uses the data and the console: both are left to it */
} GUI_WINDOW_WAIT;

/*
 * Wait for the window of a new console. The input thread gets GUI_INIT_TIMEOUT to take the creation. If it did, it is
 * alive, and gets the same time once more to finish. After that the program is refused its console.
 */
static GUI_WINDOW_WAIT
GuiWaitForWindow(IN PGUI_CONSOLE_DATA GuiData)
{
    GUI_WINDOW_WAIT Result = GuiWindowAnswered;
    BOOLEAN Taken = FALSE;
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = GUI_INIT_TIMEOUT * -10000LL;
    while (Result == GuiWindowAnswered &&
           NtWaitForSingleObject(GuiData->hGuiInitEvent, FALSE, &Timeout) != STATUS_SUCCESS)
    {
        RtlAcquireSRWLockExclusive(&GuiOwnLock);
        if (GuiData->OwnState == GUI_OWN_CREATE_POSTED)
        {
            /* Without the record the thread does not know the window data */
            RemoveEntryList(&GuiData->OwnLink);
            GuiData->OwnState = 0;
            GuiData->OwnThread = 0;
            Result = GuiWindowNotTaken;
        }
        else if (GuiData->OwnState == GUI_OWN_CREATING && Taken)
        {
            GuiData->Abandoned = TRUE;
            Result = GuiWindowLeft;
        }
        /* Otherwise it is creating the window, or done with it and about to set the event */
        Taken = TRUE;
        RtlReleaseSRWLockExclusive(&GuiOwnLock);
    }

    if (Result != GuiWindowAnswered)
        DPRINT1("CONSRV: Input thread 0x%p does not create the window of console 0x%p (%s)\n", GuiData->InputThreadId,
                GuiData->Console, Result == GuiWindowLeft ? "started, both are left" : "not started");
    return Result;
}

static NTSTATUS NTAPI
GuiInitFrontEnd(IN OUT PFRONTEND This,
                IN PCONSRV_CONSOLE Console)
{
    PGUI_INIT_INFO GuiInitInfo;
    PGUI_CONSOLE_DATA GuiData;
    PGUI_INPUT_THREAD InputThread;

    if (This == NULL || Console == NULL || This->Context2 == NULL)
        return STATUS_INVALID_PARAMETER;

    ASSERT(This->Console == Console);

    GuiInitInfo = This->Context2;

    /* Terminal data allocation */
    GuiData = ConsoleAllocHeap(HEAP_ZERO_MEMORY, sizeof(*GuiData));
    if (!GuiData)
    {
        DPRINT1("CONSRV: Failed to create GUI_CONSOLE_DATA\n");
        return STATUS_UNSUCCESSFUL;
    }
    /// /* HACK */ Console->FrontEndIFace.Context = (PVOID)GuiData; /* HACK */
    GuiData->Console      = Console;
    GuiData->ActiveBuffer = Console->ActiveBuffer;
    GuiData->hWindow = NULL;
    GuiData->IsWindowVisible = GuiInitInfo->IsWindowVisible;
    GuiData->InitialLeader = GuiInitInfo->LeaderId;

    /* The console can be resized */
    Console->FixedSize = FALSE;

    InitializeCriticalSection(&GuiData->Lock);
    InitializeListHead(&GuiData->InputThreadLink);

    /*
     * Set up GUI data
     */
    RtlCopyMemory(&GuiData->GuiInfo, &GuiInitInfo->TermInfo, sizeof(GuiInitInfo->TermInfo));

    /* Initialize the icon handles */
    if (GuiInitInfo->hIcon != NULL)
        GuiData->hIcon = GuiInitInfo->hIcon;
    else
        GuiData->hIcon = ghDefaultIcon;

    if (GuiInitInfo->hIconSm != NULL)
        GuiData->hIconSm = GuiInitInfo->hIconSm;
    else
        GuiData->hIconSm = ghDefaultIconSm;

    ASSERT(GuiData->hIcon && GuiData->hIconSm);

    /* Mouse is shown by default with its default cursor shape */
    GuiData->hCursor = ghDefaultCursor;
    GuiData->MouseCursorRefCount = 0;

    /* A priori don't ignore mouse events */
    GuiData->IgnoreNextMouseEvent = FALSE;
    /* Initialize HACK FOR CORE-8394. See conwnd.c!OnMouse for more details. */
    GuiData->HackCORE8394IgnoreNextMove = FALSE;

    /* Close button and the corresponding system menu item are enabled by default */
    GuiData->IsCloseButtonEnabled = TRUE;

    /* There is no user-reserved menu id range by default */
    GuiData->CmdIdLow = GuiData->CmdIdHigh = 0;

    /* Initialize the selection */
    RtlZeroMemory(&GuiData->Selection, sizeof(GuiData->Selection));
    GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;
    RtlZeroMemory(&GuiData->dwSelectionCursor, sizeof(GuiData->dwSelectionCursor));
    GuiData->LineSelection = FALSE; // Default to block selection
    // TODO: Retrieve the selection mode via the registry.

    GuiData->InputThreadId = GuiInitInfo->InputThreadId;
    InputThread = GuiInitInfo->InputThread;
    GuiData->hNotify = InputThread->hNotify;
    GuiData->WinSta  = GuiInitInfo->WinSta;
    GuiData->Desktop = GuiInitInfo->Desktop;

    /* Finally, finish to initialize the frontend structure */
    This->Context  = GuiData;
    ConsoleFreeHeap(This->Context2);
    This->Context2 = NULL;

    /*
     * We need to wait until the GUI has been fully initialized
     * to retrieve custom settings i.e. WindowSize etc...
     * Ideally we could use SendNotifyMessage for this but its not
     * yet implemented.
     */
    NtCreateEvent(&GuiData->hGuiInitEvent, EVENT_ALL_ACCESS,
                  NULL, SynchronizationEvent, FALSE);
    NtCreateEvent(&GuiData->hGuiTermEvent, EVENT_ALL_ACCESS,
                  NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(NtCreateEvent(&GuiData->hDisplayModeEvent, EVENT_ALL_ACCESS,
                                  NULL, SynchronizationEvent, FALSE)))
    {
        GuiData->hDisplayModeEvent = NULL;
    }

    DPRINT("GUI - Checkpoint\n");

    /* Create the terminal window; the input thread sets hGuiInitEvent. It takes GuiData only with this record. */
    GuiAddOwnRecord(GuiData, GUI_OWN_CREATE_POSTED, GuiData->InputThreadId);
    if (!PostMessageW(GuiData->hNotify, PM_CREATE_CONSOLE, 0, 0))
    {
        DPRINT1("CONSRV: Cannot post PM_CREATE_CONSOLE to the input thread, error %lu\n", GetLastError());

        /* Another message or the timer may have made the thread take the record: then it uses GuiData, and answers */
        if (GuiWithdrawCreation(GuiData))
        {
            GuiReleaseInputThread(InputThread);
            GuiFreeConsoleData(This);
            return STATUS_UNSUCCESSFUL;
        }
    }

    /* Wait until initialization has finished */
    switch (GuiWaitForWindow(GuiData))
    {
        case GuiWindowAnswered:
            break;

        case GuiWindowNotTaken:
            GuiReleaseInputThread(InputThread);
            GuiFreeConsoleData(This);
            return STATUS_IO_TIMEOUT;

        case GuiWindowLeft:
            GuiCloseDesktopHandles(GuiData);
            Console->TerminalLeft = TRUE;
            return STATUS_IO_TIMEOUT;
    }
    DPRINT("OK we created the console window\n");
    NtClose(GuiData->hGuiInitEvent);
    GuiData->hGuiInitEvent = NULL;

    /* Check whether we really succeeded in initializing the terminal window */
    if (GuiData->hWindow == NULL)
    {
        DPRINT("GuiInitConsole - We failed at creating a new terminal window\n");
        GuiDeinitFrontEnd(This);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static VOID NTAPI
GuiDeinitFrontEnd(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    LARGE_INTEGER Timeout;
    BOOL Posted;

    /* One console waited for this thread already, and it still did not answer: do not add up the long waits */
    Timeout.QuadPart = (GuiIsInputThreadLate(GuiData->InputThreadId) ? GUI_DEINIT_LATE : GUI_DEINIT_TIMEOUT) * -10000LL;

    DPRINT("Send PM_DESTROY_CONSOLE message and wait on hGuiTermEvent...\n");
    /* The input thread takes GuiData only with this record */
    GuiAddOwnRecord(GuiData, GUI_OWN_DESTROY_POSTED, GuiData->InputThreadId);
    Posted = PostMessageW(GuiData->hNotify, PM_DESTROY_CONSOLE, 0, 0);
    if (!Posted)
        DPRINT1("CONSRV: Cannot post PM_DESTROY_CONSOLE to the input thread, error %lu\n", GetLastError());

    if (!Posted || NtWaitForSingleObject(GuiData->hGuiTermEvent, FALSE, &Timeout) != STATUS_SUCCESS)
    {
        /*
         * The input thread does not answer. The program, or the shutdown, that ends the console goes on without
         * it. The thread can still be using the window data and the console, and it destroys the window when it
         * takes the message after all: both stay allocated for good.
         */
        DPRINT1("CONSRV: Input thread 0x%p does not end the window of console 0x%p, both are left\n",
                GuiData->InputThreadId, GuiData->Console);
        RtlAcquireSRWLockExclusive(&GuiOwnLock);
        GuiData->Abandoned = TRUE;
        RtlReleaseSRWLockExclusive(&GuiOwnLock);
        GuiCloseDesktopHandles(GuiData);

        if (GuiData->hWindow != NULL)
            GuiData->Console->TerminalLeft = TRUE;
        else
            This->Context = NULL; /* the creation failed: nothing uses the console */
        return;
    }
    GuiFreeConsoleData(This);

    DPRINT("Quit GuiDeinitFrontEnd\n");
}

/* The handles of the console. The input thread has its own and never uses these */
static VOID
GuiCloseDesktopHandles(IN OUT PGUI_CONSOLE_DATA GuiData)
{
    if (GuiData->Desktop) CloseDesktop(GuiData->Desktop); // NtUserCloseDesktop
    if (GuiData->WinSta) CloseWindowStation(GuiData->WinSta); // NtUserCloseWindowStation
    GuiData->Desktop = NULL;
    GuiData->WinSta = NULL;
}

/* Free the window data. The input thread does not know it, or no longer */
static VOID
GuiFreeConsoleData(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* No record of freed window data stays in the list */
    GuiRemoveOwnRecord(GuiData);

    if (GuiData->hGuiInitEvent) NtClose(GuiData->hGuiInitEvent);
    GuiData->hGuiInitEvent = NULL;
    NtClose(GuiData->hGuiTermEvent);
    GuiData->hGuiTermEvent = NULL;
    if (GuiData->hDisplayModeEvent) NtClose(GuiData->hDisplayModeEvent);
    GuiData->hDisplayModeEvent = NULL;

    GuiCloseDesktopHandles(GuiData);

    DPRINT("Destroying icons !! - GuiData->hIcon = 0x%p ; ghDefaultIcon = 0x%p ; GuiData->hIconSm = 0x%p ; ghDefaultIconSm = 0x%p\n",
            GuiData->hIcon, ghDefaultIcon, GuiData->hIconSm, ghDefaultIconSm);
    if (GuiData->hIcon != NULL && GuiData->hIcon != ghDefaultIcon)
    {
        DPRINT("Destroy hIcon\n");
        DestroyIcon(GuiData->hIcon);
    }
    if (GuiData->hIconSm != NULL && GuiData->hIconSm != ghDefaultIconSm)
    {
        DPRINT("Destroy hIconSm\n");
        DestroyIcon(GuiData->hIconSm);
    }

    This->Context = NULL;
    DeleteCriticalSection(&GuiData->Lock);
    ConsoleFreeHeap(GuiData);
}

static VOID NTAPI
GuiDrawRegion(IN OUT PFRONTEND This,
              SMALL_RECT* Region)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return;

    DrawRegion(GuiData, Region);
}

static VOID NTAPI
GuiWriteStream(IN OUT PFRONTEND This,
               SMALL_RECT* Region,
               SHORT CursorStartX,
               SHORT CursorStartY,
               UINT ScrolledLines,
               PWCHAR Buffer,
               UINT Length)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    PCONSOLE_SCREEN_BUFFER Buff;
    SHORT CursorEndX, CursorEndY;

    if (NULL == GuiData || NULL == GuiData->hWindow) return;

    Buff = GuiData->ActiveBuffer;
    if (Buff == NULL || GetType(Buff) != TEXTMODE_BUFFER) return;

    /* The view follows the cursor even if the window is hidden */
    GuiShowCursorInView(GuiData, Buff);

    if (GuiWinEventsOn(GuiData))
        GuiQueueWinEvent(GuiData, EVENT_CONSOLE_CARET, 0, 0);

    /* Nothing more to do if the window is hidden */
    if (!GuiData->IsWindowVisible) return;

    /* Repaint the view instead of copying its pixels in the writer's thread */
    if (0 != ScrolledLines)
        GuiData->DirtyView = TRUE;

    DrawRegion(GuiData, Region);

    if (CursorStartX < Region->Left || Region->Right < CursorStartX
            || CursorStartY < Region->Top || Region->Bottom < CursorStartY)
    {
        InvalidateCell(GuiData, CursorStartX, CursorStartY);
    }

    CursorEndX = Buff->CursorPosition.X;
    CursorEndY = Buff->CursorPosition.Y;
    if ((CursorEndX < Region->Left || Region->Right < CursorEndX
            || CursorEndY < Region->Top || Region->Bottom < CursorEndY)
            && (CursorEndX != CursorStartX || CursorEndY != CursorStartY))
    {
        InvalidateCell(GuiData, CursorEndX, CursorEndY);
    }

    /* Show the caret at once and restart its blink (see GuiProcessWork) */
    Buff->CursorBlinkOn = TRUE;
    GuiData->ShowCaret = TRUE;
    GuiRequestWork(GuiData, GUI_WORK_UPDATE);
}

/* static */ VOID NTAPI
GuiRingBell(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* Emit an error beep sound */
    GuiRequestWork(GuiData, GUI_WORK_BEEP);
}

static BOOL NTAPI
GuiSetCursorInfo(IN OUT PFRONTEND This,
                 PCONSOLE_SCREEN_BUFFER Buff)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return TRUE;

    if (GuiData->ActiveBuffer == Buff)
    {
        InvalidateCell(GuiData, Buff->CursorPosition.X, Buff->CursorPosition.Y);
    }

    return TRUE;
}

static BOOL NTAPI
GuiSetScreenInfo(IN OUT PFRONTEND This,
                 PCONSOLE_SCREEN_BUFFER Buff,
                 SHORT OldCursorX,
                 SHORT OldCursorY)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* The view follows the cursor even if the window is hidden */
    if (GuiData->ActiveBuffer == Buff && GetType(Buff) == TEXTMODE_BUFFER)
    {
        GuiShowCursorInView(GuiData, Buff);

        /* SetConsoleCursorPosition reports the caret even when it stays where it is (measured on Windows) */
        if (GuiWinEventsOn(GuiData))
            GuiQueueWinEvent(GuiData, EVENT_CONSOLE_CARET, 0, 0);
    }

    /* Nothing more to do if the window is hidden */
    if (!GuiData->IsWindowVisible) return TRUE;

    if (GuiData->ActiveBuffer == Buff)
    {
        /* Redraw char at old position (remove cursor) */
        InvalidateCell(GuiData, OldCursorX, OldCursorY);
        /* Redraw char at new position (show cursor) */
        InvalidateCell(GuiData, Buff->CursorPosition.X, Buff->CursorPosition.Y);
    }

    return TRUE;
}

static VOID NTAPI
GuiResizeTerminal(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    PCONSOLE_SCREEN_BUFFER Buff = GuiData->ActiveBuffer;

    /*
     * A new buffer size (SetConsoleScreenBufferSize, or a window resized so that the text reflows) reports the
     * whole buffer as updated, then the layout change; a change of the window or the view alone, the layout only.
     */
    if (Buff && GetType(Buff) == TEXTMODE_BUFFER)
    {
        COORD Size = Buff->ScreenBufferSize;
        BOOLEAN Changed = (GuiData->EvBufSize.X != 0 &&
                           (Size.X != GuiData->EvBufSize.X || Size.Y != GuiData->EvBufSize.Y));

        GuiData->EvBufSize = Size;
        if (GuiWinEventsOn(GuiData))
        {
            if (Changed)
                GuiQueueWinEvent(GuiData, EVENT_CONSOLE_UPDATE_REGION, 0, MAKELONG(Size.X - 1, Size.Y - 1));
            GuiQueueWinEvent(GuiData, EVENT_CONSOLE_LAYOUT, 0, 0);
        }
    }

    /* Resize the window to the user's values */
    GuiRequestWork(GuiData, GUI_WORK_RESIZE);
}

/* Called with the console locked */
static VOID NTAPI
GuiSetActiveScreenBuffer(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;
    HPALETTE hPalette;

    EnterCriticalSection(&GuiData->Lock);
    ActiveBuffer = ConDrvGetActiveScreenBuffer((PCONSOLE)GuiData->Console);
    InterlockedExchangePointer((PVOID*)&GuiData->ActiveBuffer, ActiveBuffer);
    LeaveCriticalSection(&GuiData->Lock);

    if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
        GuiData->EvBufSize = ((PCONSOLE_SCREEN_BUFFER)ActiveBuffer)->ScreenBufferSize;

    /* A buffer activated in full screen is fitted to the screen like the one that was active at the switch */
    if (GuiData->GuiInfo.FullScreen)
        FullScreenFit(GuiData, ActiveBuffer);

    /* Change the current palette */
    if (ActiveBuffer->PaletteHandle == NULL)
        hPalette = GuiData->hSysPalette;
    else
        hPalette = ActiveBuffer->PaletteHandle;

    DPRINT("GuiSetActiveScreenBuffer using palette 0x%p\n", hPalette);

    /* Set the new palette for the framebuffer */
    SelectPalette(GuiData->hMemDC, hPalette, FALSE);

    /* Specify the use of the system palette for the framebuffer */
    SetSystemPaletteUse(GuiData->hMemDC, ActiveBuffer->PaletteUsage);

    /* Realize the (logical) palette */
    RealizePalette(GuiData->hMemDC);

    /*
     * Output and cursor moves in a buffer that was not active did not move
     * its view (only the active buffer's view follows its cursor): bring its
     * cursor into the view now that it is shown.
     */
    if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
        GuiShowCursorInView(GuiData, ActiveBuffer);

    /* Show the whole new buffer, not only what changes next */
    GuiData->DirtyView = TRUE;
    GuiRequestWork(GuiData, GUI_WORK_RESIZE | GUI_WORK_UPDATE);
}

static VOID NTAPI
GuiReleaseScreenBuffer(IN OUT PFRONTEND This,
                       IN PCONSOLE_SCREEN_BUFFER ScreenBuffer)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /*
     * If we were notified to release a screen buffer that is not actually
     * ours, then just ignore the notification...
     */
    if (ScreenBuffer != GuiData->ActiveBuffer) return;

    /*
     * ... else, we must release our active buffer. Two cases are present:
     * - If ScreenBuffer (== GuiData->ActiveBuffer) IS NOT the console
     *   active screen buffer, then we can safely switch to it.
     * - If ScreenBuffer IS the console active screen buffer, we must release
     *   it ONLY.
     */

    /* Release the old active palette and set the default one */
    if (GetCurrentObject(GuiData->hMemDC, OBJ_PAL) == ScreenBuffer->PaletteHandle)
    {
        /* Set the new palette */
        SelectPalette(GuiData->hMemDC, GuiData->hSysPalette, FALSE);
    }

    /* Set the adequate active screen buffer */
    if (ScreenBuffer != GuiData->Console->ActiveBuffer)
    {
        GuiSetActiveScreenBuffer(This);
    }
    else
    {
        EnterCriticalSection(&GuiData->Lock);
        InterlockedExchangePointer((PVOID*)&GuiData->ActiveBuffer, NULL);
        LeaveCriticalSection(&GuiData->Lock);
    }
}

static BOOL NTAPI
GuiSetMouseCursor(IN OUT PFRONTEND This,
                  HCURSOR CursorHandle);

static VOID NTAPI
GuiRefreshInternalInfo(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* Update the console leader information held by the window */
    GuiRequestWork(GuiData, GUI_WORK_LEADER);

    /*
     * HACK:
     * We reset the cursor here so that, when a console app quits, we reset
     * the cursor to the default one. It's quite a hack since it doesn't proceed
     * per - console process... This must be fixed.
     *
     * See GuiInitConsole(...) for more information.
     */

    /* Mouse is shown by default with its default cursor shape */
    GuiData->MouseCursorRefCount = 0; // Reinitialize the reference counter
    GuiSetMouseCursor(This, NULL);
}

static VOID NTAPI
GuiChangeTitle(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    GuiRequestWork(GuiData, GUI_WORK_TITLE);
}

static BOOL NTAPI
GuiChangeIcon(IN OUT PFRONTEND This,
              HICON IconHandle)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    HICON hIcon, hIconSm;

    if (IconHandle == NULL)
    {
        hIcon   = ghDefaultIcon;
        hIconSm = ghDefaultIconSm;
    }
    else
    {
        hIcon   = CopyIcon(IconHandle);
        hIconSm = CopyIcon(IconHandle);
    }

    if (hIcon == NULL)
        return FALSE;

    if (hIcon != GuiData->hIcon)
    {
        if (GuiData->hIcon != NULL && GuiData->hIcon != ghDefaultIcon)
        {
            DestroyIcon(GuiData->hIcon);
        }
        if (GuiData->hIconSm != NULL && GuiData->hIconSm != ghDefaultIconSm)
        {
            DestroyIcon(GuiData->hIconSm);
        }

        GuiData->hIcon   = hIcon;
        GuiData->hIconSm = hIconSm;

        DPRINT("Set icons in GuiChangeIcon\n");
        PostMessageW(GuiData->hWindow, WM_SETICON, ICON_BIG  , (LPARAM)GuiData->hIcon  );
        PostMessageW(GuiData->hWindow, WM_SETICON, ICON_SMALL, (LPARAM)GuiData->hIconSm);
    }

    return TRUE;
}

static HDESK NTAPI
GuiGetThreadConsoleDesktop(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    return GuiData->Desktop;
}

static HWND NTAPI
GuiGetConsoleWindowHandle(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    return GuiData->hWindow;
}

static VOID NTAPI
GuiGetLargestConsoleWindowSize(IN OUT PFRONTEND This,
                               PCOORD pSize)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;
    HMONITOR hMonitor;
    MONITORINFO MonitorInfo;
    LONG Width, Height;
    UINT WidthUnit, HeightUnit;

    if (!pSize) return;

    /*
     * A console without a visible window (CREATE_NO_WINDOW, as the headless
     * host of a pseudoconsole) has no monitor to fit on: do not derive a limit
     * from the display or the font, the caller (ConDrv) still bounds the window
     * by the screen buffer size. Visible consoles keep the monitor-derived limit.
     */
    if (!GuiData->IsWindowVisible)
    {
        pSize->X = pSize->Y = 0x7FFF;
        return;
    }

    /*
     * Retrieve the monitor that is mostly covered by the current console window;
     * default to primary monitor otherwise.
     */
    MonitorInfo.cbSize = sizeof(MonitorInfo);
    hMonitor = MonitorFromWindow(GuiData->hWindow, MONITOR_DEFAULTTOPRIMARY);
    if (hMonitor && GetMonitorInfoW(hMonitor, &MonitorInfo))
    {
        /* Retrieve the width and height of the client area of this monitor */
        Width  = MonitorInfo.rcWork.right - MonitorInfo.rcWork.left;
        Height = MonitorInfo.rcWork.bottom - MonitorInfo.rcWork.top;
    }
    else
    {
        /*
         * Retrieve the width and height of the client area for a full-screen
         * window on the primary display monitor.
         */
        Width  = GetSystemMetrics(SM_CXFULLSCREEN);
        Height = GetSystemMetrics(SM_CYFULLSCREEN);

        // RECT WorkArea;
        // SystemParametersInfoW(SPI_GETWORKAREA, 0, &WorkArea, 0);
        // Width  = WorkArea.right;
        // Height = WorkArea.bottom;
    }

    ActiveBuffer = GuiData->ActiveBuffer;
#if 0
    // NOTE: This would be surprising if we wouldn't have an associated buffer...
    if (ActiveBuffer)
#endif
        GetScreenBufferSizeUnits(ActiveBuffer, GuiData, &WidthUnit, &HeightUnit);
#if 0
    else
        /* Default: graphics mode */
        WidthUnit = HeightUnit = 1;
#endif

    if (GuiData->GuiInfo.FullScreen)
    {
        /* The window covers the screen, without a frame, a caption or a task bar */
        pSize->X = (SHORT)(GetSystemMetrics(SM_CXSCREEN) / (int)WidthUnit);
        pSize->Y = (SHORT)(GetSystemMetrics(SM_CYSCREEN) / (int)HeightUnit);
        return;
    }

    Width  -= (2 * (GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXEDGE)));
    Height -= (2 * (GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYEDGE)) + GetSystemMetrics(SM_CYCAPTION));

    if (Width  < 0) Width  = 0;
    if (Height < 0) Height = 0;

    pSize->X = (SHORT)(Width  / (int)WidthUnit ) /* HACK */ + 2;
    pSize->Y = (SHORT)(Height / (int)HeightUnit) /* HACK */ + 1;
}

static BOOL NTAPI
GuiGetSelectionInfo(IN OUT PFRONTEND This,
                    PCONSOLE_SELECTION_INFO pSelectionInfo)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    if (pSelectionInfo == NULL) return FALSE;

    ZeroMemory(pSelectionInfo, sizeof(*pSelectionInfo));
    if (GuiData->Selection.dwFlags != CONSOLE_NO_SELECTION)
        RtlCopyMemory(pSelectionInfo, &GuiData->Selection, sizeof(*pSelectionInfo));

    return TRUE;
}

static BOOL NTAPI
GuiSetPalette(IN OUT PFRONTEND This,
              HPALETTE PaletteHandle,
              UINT PaletteUsage)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    HPALETTE OldPalette;

    // if (GetType(GuiData->ActiveBuffer) != GRAPHICS_BUFFER) return FALSE;
    if (PaletteHandle == NULL) return FALSE;

    /* Set the new palette for the framebuffer */
    OldPalette = SelectPalette(GuiData->hMemDC, PaletteHandle, FALSE);
    if (OldPalette == NULL) return FALSE;

    /* Specify the use of the system palette for the framebuffer */
    SetSystemPaletteUse(GuiData->hMemDC, PaletteUsage);

    /* Realize the (logical) palette */
    RealizePalette(GuiData->hMemDC);

    /* Save the original system palette handle */
    if (GuiData->hSysPalette == NULL) GuiData->hSysPalette = OldPalette;

    return TRUE;
}

static BOOL NTAPI
GuiSetCodePage(IN OUT PFRONTEND This,
               UINT CodePage)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /*
     * Attempt to reinitialize the current font for the new code page,
     * trying to keep the current font with the same characteristics.
     * If the current font does not support the new code page, switch
     * to a different font supporting the code page but having similar
     * characteristics.
     * If no font can be found for this code page, stay using the
     * original font and refuse changing the code page.
     */
    if (!InitFonts(GuiData,
                   GuiData->GuiInfo.FaceName,
                   GuiData->GuiInfo.FontWeight,
                   GuiData->GuiInfo.FontFamily,
                   GuiData->GuiInfo.FontSize,
                   CodePage, FALSE))
    {
        DPRINT1("Failed to initialize font '%S' for code page %d - Refuse CP change\n",
                GuiData->GuiInfo.FaceName, CodePage);
        return FALSE;
    }

    return TRUE;
}

static ULONG NTAPI
GuiGetDisplayMode(IN OUT PFRONTEND This)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    ULONG DisplayMode = 0;

    if (GuiData->GuiInfo.FullScreen)
        DisplayMode |= CONSOLE_FULLSCREEN;
    else
        DisplayMode |= CONSOLE_WINDOWED;

    return DisplayMode;
}

static BOOL NTAPI
GuiSetDisplayMode(IN OUT PFRONTEND This,
                  ULONG NewMode)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    PCONSRV_CONSOLE Console = GuiData->Console;
    LARGE_INTEGER Timeout;
    BOOL FullScreen;
    LONG Request, LockCount, i;

    if (NewMode & ~(CONSOLE_FULLSCREEN_MODE | CONSOLE_WINDOWED_MODE))
        return FALSE;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return TRUE;

    FullScreen = ((NewMode & CONSOLE_FULLSCREEN_MODE) != 0);

    /*
     * The switch sends messages to the window: let its thread do it,
     * because that thread may be waiting for the console lock we hold.
     */
    GuiData->RequestedFullScreen = FullScreen;
    Request = InterlockedIncrement(&GuiData->DisplayModeRequest);
    GuiRequestWork(GuiData, GUI_WORK_DISPLAY_MODE);

    /*
     * Return only once the mode is set, waiting with the console unlocked
     * (the caller holds it, maybe twice), as GuiInitFrontEnd waits for the
     * window. The caller holds a console reference, which keeps GuiData.
     */
    /* Not done when it cannot wait or the wait ends first: the caller fails */
    if (!GuiData->hDisplayModeEvent ||
        Console->Lock.OwningThread != NtCurrentTeb()->ClientId.UniqueThread)
    {
        return FALSE;
    }
    Timeout.QuadPart = -5000000LL; /* 500 ms */
    LockCount = Console->Lock.RecursionCount;
    for (i = 0; i < LockCount; i++) LeaveCriticalSection(&Console->Lock);
    /* The blink timer runs the work even in a modal loop, so this ends */
    for (i = 0; i < 20 && (LONG)(GuiData->DisplayModeDone - Request) < 0; i++)
        NtWaitForSingleObject(GuiData->hDisplayModeEvent, FALSE, &Timeout);
    for (i = 0; i < LockCount; i++) EnterCriticalSection(&Console->Lock);

    return ((LONG)(GuiData->DisplayModeDone - Request) >= 0);
}

/* The font the window draws with; nothing to report when the window is not shown */
static BOOL NTAPI
GuiGetFont(IN OUT PFRONTEND This,
           OUT PTERMINAL_FONT Font)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    INT Dpi;

    if (!GuiData->IsWindowVisible) return FALSE;

    /* The height is the one asked for, the width the one the window measured: it follows from the face.
     * Both are for 96 DPI. */
    Dpi = GuiData->FontDpi > 0 ? GuiData->FontDpi : USER_DEFAULT_SCREEN_DPI;
    Font->Size.X = (SHORT)MulDiv(GuiData->CharWidth, USER_DEFAULT_SCREEN_DPI, Dpi);
    Font->Size.Y = GuiData->GuiInfo.FontSize.Y;
    if (Font->Size.Y == 0) Font->Size.Y = (SHORT)MulDiv(GuiData->CharHeight, USER_DEFAULT_SCREEN_DPI, Dpi);
    Font->Family = GuiData->FontFamily;
    Font->Weight = GuiData->GuiInfo.FontWeight;
    StringCchCopyNW(Font->FaceName, ARRAYSIZE(Font->FaceName),
                    GuiData->GuiInfo.FaceName, ARRAYSIZE(GuiData->GuiInfo.FaceName));
    return TRUE;
}

/*
 * The window draws with another font from now on. A face that is not installed is
 * replaced by one that is, as consoles do for the faces of their properties; a console
 * whose window is not shown has no font to change and accepts the call.
 * No size or weight is refused: without a height the font is 12 pixels high, and it is
 * normal or bold. The weights below 100 and those between the limits are taken as they are.
 */
#define DEFAULT_SET_FONT_HEIGHT 12
#define MIN_NORMAL_FONT_WEIGHT  100
#define MAX_NORMAL_FONT_WEIGHT  550
#define MIN_BOLD_FONT_WEIGHT    600

static BOOL NTAPI
GuiSetFont(IN OUT PFRONTEND This,
           IN PTERMINAL_FONT Font)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;
    WCHAR FaceName[LF_FACESIZE];
    COORD Size = Font->Size;
    ULONG Weight = Font->Weight;

    if (!GuiData->IsWindowVisible || !GuiData->hWindow) return TRUE;

    if (Size.Y == 0)
    {
        Size.X = 0;
        Size.Y = DEFAULT_SET_FONT_HEIGHT;
    }
    if (Weight == FW_DONTCARE || (Weight >= MIN_NORMAL_FONT_WEIGHT && Weight <= MAX_NORMAL_FONT_WEIGHT))
        Weight = FW_NORMAL;
    else if (Weight >= MIN_BOLD_FONT_WEIGHT)
        Weight = FW_BOLD;

    StringCchCopyNW(FaceName, ARRAYSIZE(FaceName), Font->FaceName, ARRAYSIZE(Font->FaceName));
    return InitFonts(GuiData, FaceName, Weight, Font->Family, Size, 0, TRUE);
}

static INT NTAPI
GuiShowMouseCursor(IN OUT PFRONTEND This,
                   BOOL Show)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    if (GuiData->IsWindowVisible)
    {
        /* Set the reference count */
        if (Show) ++GuiData->MouseCursorRefCount;
        else      --GuiData->MouseCursorRefCount;

        /* Effectively show (or hide) the cursor */
        GuiRequestWork(GuiData, GUI_WORK_CURSOR);
    }

    return GuiData->MouseCursorRefCount;
}

static BOOL NTAPI
GuiSetMouseCursor(IN OUT PFRONTEND This,
                  HCURSOR CursorHandle)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return TRUE;

    /*
     * Set the cursor's handle. If the given handle is NULL,
     * then restore the default cursor.
     */
    GuiData->hCursor = (CursorHandle ? CursorHandle : ghDefaultCursor);

    /* Effectively modify the shape of the cursor */
    GuiRequestWork(GuiData, GUI_WORK_CURSOR);

    return TRUE;
}

static HMENU NTAPI
GuiMenuControl(IN OUT PFRONTEND This,
               UINT CmdIdLow,
               UINT CmdIdHigh)
{
    PGUI_CONSOLE_DATA GuiData = This->Context;

    GuiData->CmdIdLow  = CmdIdLow ;
    GuiData->CmdIdHigh = CmdIdHigh;

    return GuiData->hSysMenu;
}

static BOOL NTAPI
GuiSetMenuClose(IN OUT PFRONTEND This,
                BOOL Enable)
{
    /*
     * NOTE: See http://www.mail-archive.com/harbour@harbour-project.org/msg27509.html
     * or http://harbour-devel.1590103.n2.nabble.com/Question-about-hb-gt-win-CtrlHandler-usage-td4670862i20.html (DEAD_LINK)
     * for more information.
     */

    PGUI_CONSOLE_DATA GuiData = This->Context;

    if (GuiData->hSysMenu == NULL) return FALSE;

    /* EnableMenuItem can redraw the caption, a send to the window thread */
    GuiData->IsCloseButtonEnabled = Enable;
    GuiRequestWork(GuiData, GUI_WORK_CLOSE_MENU);

    return TRUE;
}

static FRONTEND_VTBL GuiVtbl =
{
    GuiInitFrontEnd,
    GuiDeinitFrontEnd,
    GuiDrawRegion,
    GuiWriteStream,
    GuiRingBell,
    GuiSetCursorInfo,
    GuiSetScreenInfo,
    GuiResizeTerminal,
    GuiSetActiveScreenBuffer,
    GuiReleaseScreenBuffer,
    GuiRefreshInternalInfo,
    GuiChangeTitle,
    GuiChangeIcon,
    GuiGetThreadConsoleDesktop,
    GuiGetConsoleWindowHandle,
    GuiGetLargestConsoleWindowSize,
    GuiGetSelectionInfo,
    GuiSetPalette,
    GuiSetCodePage,
    GuiGetDisplayMode,
    GuiSetDisplayMode,
    GuiShowMouseCursor,
    GuiSetMouseCursor,
    GuiMenuControl,
    GuiSetMenuClose,
    GuiWinEventsWanted,
    GuiWinEvent,
    GuiGetFont,
    GuiSetFont,
};


NTSTATUS NTAPI
GuiLoadFrontEnd(IN OUT PFRONTEND FrontEnd,
                IN OUT PCONSOLE_STATE_INFO ConsoleInfo,
                IN OUT PCONSOLE_INIT_INFO ConsoleInitInfo,
                IN HANDLE ConsoleLeaderProcessHandle)
{
    PCONSOLE_START_INFO ConsoleStartInfo;
    NTSTATUS Status;
    PGUI_INIT_INFO GuiInitInfo;
    USEROBJECTFLAGS UserObjectFlags;

    if (FrontEnd == NULL || ConsoleInfo == NULL || ConsoleInitInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    ConsoleStartInfo = ConsoleInitInfo->ConsoleStartInfo;

    /*
     * Initialize a private initialization info structure for later use.
     * It must be freed by a call to GuiUnloadFrontEnd or GuiInitFrontEnd.
     */
    GuiInitInfo = ConsoleAllocHeap(HEAP_ZERO_MEMORY, sizeof(*GuiInitInfo));
    if (GuiInitInfo == NULL) return STATUS_NO_MEMORY;

    /* Initialize GUI terminal emulator common functionalities */
    Status = GuiInit(ConsoleInitInfo, ConsoleLeaderProcessHandle, GuiInitInfo);
    if (!NT_SUCCESS(Status))
    {
        ConsoleFreeHeap(GuiInitInfo);
        return Status;
    }

    GuiInitInfo->LeaderId = ConsoleInitInfo->LeaderId;
    GuiInitInfo->IsWindowVisible = ConsoleInitInfo->IsWindowVisible;
    if (GuiInitInfo->IsWindowVisible)
    {
        /* Don't show the console if the window station is not interactive */
        if (GetUserObjectInformationW(GuiInitInfo->WinSta,
                                      UOI_FLAGS,
                                      &UserObjectFlags,
                                      sizeof(UserObjectFlags),
                                      NULL))
        {
            if (!(UserObjectFlags.dwFlags & WSF_VISIBLE))
                GuiInitInfo->IsWindowVisible = FALSE;
        }
    }

    /*
     * Load terminal settings
     */
#if 0
    /* Impersonate the caller in order to retrieve settings in its context */
    // if (!CsrImpersonateClient(NULL))
        // return STATUS_UNSUCCESSFUL;
    CsrImpersonateClient(NULL);

    /* 1. Load the default settings */
    GuiConsoleGetDefaultSettings(&GuiInitInfo->TermInfo);
#endif

    GuiInitInfo->TermInfo.ShowWindow = SW_SHOWNORMAL;

    if (GuiInitInfo->IsWindowVisible)
    {
        /* 2. Load the remaining console settings via the registry */
        if ((ConsoleStartInfo->dwStartupFlags & STARTF_TITLEISLINKNAME) == 0)
        {
#if 0
            /* Load the terminal information from the registry */
            GuiConsoleReadUserSettings(&GuiInitInfo->TermInfo);
#endif

            /*
             * Now, update them with the properties the user might gave to us
             * via the STARTUPINFO structure before calling CreateProcess
             * (and which was transmitted via the ConsoleStartInfo structure).
             * We therefore overwrite the values read in the registry.
             */
            if (ConsoleStartInfo->dwStartupFlags & STARTF_USESHOWWINDOW)
            {
                GuiInitInfo->TermInfo.ShowWindow = ConsoleStartInfo->wShowWindow;
            }
            if (ConsoleStartInfo->dwStartupFlags & STARTF_USEPOSITION)
            {
                ConsoleInfo->AutoPosition = FALSE;
                ConsoleInfo->WindowPosition.x = ConsoleStartInfo->dwWindowOrigin.X;
                ConsoleInfo->WindowPosition.y = ConsoleStartInfo->dwWindowOrigin.Y;
            }
            if (ConsoleStartInfo->dwStartupFlags & STARTF_RUNFULLSCREEN)
            {
                ConsoleInfo->FullScreen = TRUE;
            }
        }
    }

#if 0
    /* Revert impersonation */
    CsrRevertToSelf();
#endif

    // Font data
    StringCchCopyNW(GuiInitInfo->TermInfo.FaceName, ARRAYSIZE(GuiInitInfo->TermInfo.FaceName),
                    ConsoleInfo->FaceName, ARRAYSIZE(ConsoleInfo->FaceName));
    GuiInitInfo->TermInfo.FontFamily = ConsoleInfo->FontFamily;
    GuiInitInfo->TermInfo.FontSize   = ConsoleInfo->FontSize;
    GuiInitInfo->TermInfo.FontWeight = ConsoleInfo->FontWeight;

    // Display
    GuiInitInfo->TermInfo.FullScreen   = ConsoleInfo->FullScreen;
    GuiInitInfo->TermInfo.AutoPosition = ConsoleInfo->AutoPosition;
    GuiInitInfo->TermInfo.WindowOrigin = ConsoleInfo->WindowPosition;

    /* Initialize the icon handles */
    // if (ConsoleStartInfo->hIcon != NULL)
        GuiInitInfo->hIcon = ConsoleStartInfo->hIcon;
    // else
        // GuiInitInfo->hIcon = ghDefaultIcon;

    // if (ConsoleStartInfo->hIconSm != NULL)
        GuiInitInfo->hIconSm = ConsoleStartInfo->hIconSm;
    // else
        // GuiInitInfo->hIconSm = ghDefaultIconSm;

    // ASSERT(GuiInitInfo->hIcon && GuiInitInfo->hIconSm);

    /* Finally, initialize the frontend structure */
    FrontEnd->Vtbl     = &GuiVtbl;
    FrontEnd->Context  = NULL;
    FrontEnd->Context2 = GuiInitInfo;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
GuiUnloadFrontEnd(IN OUT PFRONTEND FrontEnd)
{
    if (FrontEnd == NULL) return STATUS_INVALID_PARAMETER;

    if (FrontEnd->Context ) GuiDeinitFrontEnd(FrontEnd);
    if (FrontEnd->Context2)
    {
        /*
         * The frontend was loaded but never (or not successfully) initialised:
         * the window station and desktop handles GuiInit opened are still
         * owned by the initialisation structure.
         */
        PGUI_INIT_INFO GuiInitInfo = FrontEnd->Context2;
        GuiReleaseInputThread(GuiInitInfo->InputThread);
        if (GuiInitInfo->Desktop) CloseDesktop(GuiInitInfo->Desktop); // NtUserCloseDesktop
        if (GuiInitInfo->WinSta)  CloseWindowStation(GuiInitInfo->WinSta); // NtUserCloseWindowStation
        ConsoleFreeHeap(FrontEnd->Context2);
    }

    return STATUS_SUCCESS;
}

/* EOF */

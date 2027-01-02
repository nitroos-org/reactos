/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/conwnd.h
 * PURPOSE:         GUI Console Window Class
 * PROGRAMMERS:     Gé van Geldorp
 *                  Johannes Anderwald
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

/* GUI Console Window Class name */
#define GUI_CONWND_CLASS L"ConsoleWindowClass"

#ifndef WM_APP
    #define WM_APP 0x8000
#endif
#define PM_RESIZE_TERMINAL      (WM_APP + 3)
#define PM_CONSOLE_BEEP         (WM_APP + 4)
#define PM_CONSOLE_SET_TITLE    (WM_APP + 5)

/* GUI_CONSOLE_DATA.PendingWork */
#define GUI_WORK_UPDATE         0x0001  /* Dirty cells, view or caret */
#define GUI_WORK_RESIZE         0x0002  /* Rebuild the framebuffer and resize the window */
#define GUI_WORK_TITLE          0x0004
#define GUI_WORK_CURSOR         0x0008  /* Mouse cursor shape or visibility */
#define GUI_WORK_BEEP           0x0010
#define GUI_WORK_LEADER         0x0020  /* Console leader process changed */
#define GUI_WORK_DISPLAY_MODE   0x0040  /* Switch to RequestedFullScreen */
#define GUI_WORK_CLOSE_MENU     0x0080  /* Enable or gray the Close menu item */
#define GUI_WORK_EVENTS         0x0100  /* Console window events (EVENT_CONSOLE_*) to raise */

/* Console window events recorded by the writers, raised by the window thread */
#define GUI_EVENT_QUEUE_MAX     256

/* Blocks with the first dropped name the window made for drops onto it and not taken by a drop yet */
#define GUI_DROP_BLOCKS_MAX     8
typedef struct _GUI_WINEVENT
{
    DWORD Event;
    LONG idObject;
    LONG idChild;
} GUI_WINEVENT, *PGUI_WINEVENT;

/* Flags for GetKeyState */
#define KEY_TOGGLED 0x0001
#define KEY_PRESSED 0x8000

/*
typedef struct _CONSOLE_FONT
{
    HFONT Font;
    ULONG Flag;
} CONSOLE_FONT, *PCONSOLE_FONT;
*/
#define FONT_NORMAL     0x00
#define FONT_BOLD       0x01
#define FONT_UNDERLINE  0x02
#define FONT_MAXNO      0x04

typedef struct _GUI_CONSOLE_DATA
{
    CRITICAL_SECTION Lock;
    BOOL WindowSizeLock;
    HANDLE hGuiInitEvent;
    HANDLE hGuiTermEvent;

    // HANDLE InputThreadHandle;
    ULONG_PTR InputThreadId;
    HWINSTA WinSta;
    HDESK   Desktop;

    BOOLEAN IsWindowVisible;
    BOOLEAN IsWindowActive;

    /*
     * Work for the window thread (see "Locking" in guiterm.c). Writers and the
     * frontend callbacks record it here and set hWakeEvent; they never call
     * USER. The dirty state, ShowCaret and RequestedFullScreen are protected
     * by the console lock; PendingWork is updated with interlocked operations.
     */
    SMALL_RECT DirtyRegion;     /* In screen buffer coordinates, valid if DirtyCells */
    BOOLEAN DirtyCells;
    BOOLEAN DirtyView;          /* The whole view needs repainting */
    BOOLEAN ShowCaret;          /* Output moved the caret: show it, restart the blink */
    BOOLEAN ViewMoved;          /* The view followed the cursor: move the scroll bars */
    BOOLEAN InitEventSet;       /* hGuiInitEvent was set (window thread only) */
    LONG PendingWork;           /* GUI_WORK_* */
    BOOL RequestedFullScreen;   /* For GUI_WORK_DISPLAY_MODE */
    LONG DisplayModeRequest;    /* Number of the last display mode request */
    LONG DisplayModeDone;       /* Number of the last one the window thread handled */
    HANDLE hDisplayModeEvent;   /* Set when DisplayModeDone changes */
    HANDLE hWakeEvent;          /* The input thread's wake event, set by PM_CREATE_CONSOLE */
    CLIENT_ID InitialLeader;    /* The process and thread that created the console: written to the window as it is created */
    LIST_ENTRY InputThreadLink; /* In the input thread's window list (that thread only) */
    BOOLEAN WindowDestroying;   /* The input thread is destroying the window itself (that thread only) */
    /*
     * The record of this window data in csrss's own list (guiterm.c, under its lock): csrss has posted the creation
     * or the end of its window to the input thread, or that thread is creating the window. The input thread takes
     * the window data of PM_CREATE_CONSOLE, PM_DESTROY_CONSOLE and WM_NCCREATE only with such a record.
     */
    LIST_ENTRY OwnLink;
    UINT OwnState;              /* 0 (not listed) or GUI_OWN_* */
    ULONG_PTR OwnThread;        /* The input thread the record is for */
    HWND hNotify;               /* The input thread's notification window: PM_CREATE_CONSOLE and PM_DESTROY_CONSOLE */
    LONG InputThreadUse;        /* Calls of the input thread that use this data: the window ends at zero (that thread only) */
    BOOLEAN Abandoned;          /* The input thread did not create or end the window in time: this data is never freed (list lock) */
    DWORD BlinkRestartTick;     /* When the blink timer was last (re)started (window thread only) */
    DWORD PaintCost;            /* Milliseconds the last paint took (window thread only) */
    DWORD PaintEndTick;         /* When it ended (window thread only) */
    DWORD DeferredSince;        /* When the pending repaint was first deferred, if WorkDeferred (window thread only) */
    BOOLEAN WorkDeferred;

    /*
     * Console window events (EVENT_CONSOLE_*), recorded only while a WinEvent hook is installed. Protected by the
     * console lock, except EvCaret and EvCaretDue, which the window thread also reads as a hint.
     * The caret and layout events are coalesced: only the position at the time of delivery is reported.
     */
    GUI_WINEVENT EvQueue[GUI_EVENT_QUEUE_MAX];
    UINT EvCount;
    BOOLEAN EvLayout;           /* A layout event is due */
    volatile BOOLEAN EvCaret;   /* A caret event is waiting for EvCaretDue */
    volatile DWORD EvCaretDue;
    COORD EvBufSize;            /* Size of the active buffer when the last layout was recorded */

    LONG_PTR WndStyle;
    LONG_PTR WndStyleEx;
    BOOL IsWndMax;
    WINDOWPLACEMENT WndPl;
    HWND hBackdrop;             /* Black window behind the console while it is full screen (window thread only) */

    HWND hWindow;               /* Handle to the console's window            */
    HDC  hMemDC;                /* Memory DC holding the console framebuffer */
    HBITMAP  hBitmap;           /* Console framebuffer: the view, not the whole screen buffer */
    int FrameWidth, FrameHeight; /* Size of hBitmap in pixels (window thread only) */
    HPALETTE hSysPalette;       /* Handle to the original system palette     */

    HICON hIcon;                /* Handle to the console's icon (big)   */
    HICON hIconSm;              /* Handle to the console's icon (small) */

/*** The following may be put per-screen-buffer !! ***/
    HCURSOR hCursor;            /* Handle to the mouse cursor */
    INT  MouseCursorRefCount;   /* The reference counter associated with the mouse cursor. >= 0 and the cursor is shown; < 0 and the cursor is hidden. */
    BOOL IgnoreNextMouseEvent;  /* Used when we need to not process a mouse event */

    BOOL HackCORE8394IgnoreNextMove; /* HACK FOR CORE-8394. See conwnd.c!OnMouse for more details. */

    HMENU hSysMenu;             /* Handle to the console window system menu */
    BOOL IsCloseButtonEnabled;  /* TRUE if the Close button and the corresponding system menu item are enabled (default), FALSE otherwise */
    UINT CmdIdLow ;             /* Lowest menu id of the user-reserved menu id range */
    UINT CmdIdHigh;             /* Highest menu id of the user-reserved menu id range */

    /*
     * The blocks the window made with the first name of a drop onto it (WM_COPYGLOBALDATA) that no WM_DROPFILES has
     * taken yet, oldest first (window thread only). A drop is taken only with one of these.
     */
    HGLOBAL DropBlocks[GUI_DROP_BLOCKS_MAX];
    UINT DropBlockCount;

//  COLORREF Colors[16];

//  PVOID   ScreenBuffer;       /* Hardware screen buffer */

    HFONT Font[FONT_MAXNO];
    UINT CharWidth;     /* The character width and height should be the same for */
    UINT CharHeight;    /* both normal and bold/underlined fonts...              */
    ULONG FontFamily;   /* Pitch and family of the font the window draws with */
    INT FontDpi;        /* DPI that font was made for */
/*****************************************************/

    PCONSRV_CONSOLE Console;           /* Pointer to the owned console */
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;    /* Pointer to the active screen buffer (then maybe the previous Console member is redundant?? Or not...) */
    CONSOLE_SELECTION_INFO Selection;       /* Contains information about the selection */
    COORD dwSelectionCursor;                /* Selection cursor position, most of the time different from Selection.dwSelectionAnchor */
    SHORT PendingNarrowChars;               /* Window width in characters the buffer is to be narrowed to when the user lets go of the window frame (0: none) */
    SHORT PendingNarrowFrom;                /* Width of the buffer the pending narrow was recorded for: another width cancels it */
    PCONSOLE_SCREEN_BUFFER PendingNarrowBuffer; /* The buffer the pending narrow was recorded for */
    SHORT LastWindowChars;                  /* Width in characters the window had at the previous size message (0: not known, e.g. after a full screen switch) */
    BOOL  InSizeMove;                       /* The user is in the size loop of the window frame */
    BOOL  NarrowReady;                      /* The window has been shown: its size messages are the user's from now on */
    BOOL  ShownSizeSeen;                    /* The first size message of the shown window was handled (it is the window's own) */
    SHORT WindowViewWidth;                  /* Width of the view in characters the console last set the window to (windowed; 0: not known) */
    SHORT SelectionBufferWidth;             /* Width of the screen buffer the selection was made in (0: not known); a change of it clears the selection */
    BOOL  LineSelection;                    /* TRUE if line-oriented selection (a la *nix terminals), FALSE if block-oriented selection (default on Windows) */
    BOOL  CopyNoTrim;                       /* The copy being made (Ctrl+Shift+C) keeps the blanks that end the lines */
    WORD  SwallowKey;                       /* Virtual key whose WM_CHAR and key-up belong to a shortcut the window took (Ctrl+C, Ctrl+V...) and must not reach the program; 0 if none */

    GUI_CONSOLE_INFO GuiInfo;   /* GUI terminal settings */
} GUI_CONSOLE_DATA, *PGUI_CONSOLE_DATA;

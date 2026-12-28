/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/include/conio_winsrv.h
 * PURPOSE:         Public Console I/O Interface - Offers wrap-up structures
 *                  over the console objects exposed by the console driver.
 * PROGRAMMERS:     Gé van Geldorp
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

// #include "rect.h"

#define CSR_DEFAULT_CURSOR_SIZE 25

/* VGA character cell */
typedef struct _CHAR_CELL
{
    CHAR Char;
    BYTE Attributes;
} CHAR_CELL, *PCHAR_CELL;
C_ASSERT(sizeof(CHAR_CELL) == 2);

// #include "conio.h"

typedef struct _FRONTEND FRONTEND, *PFRONTEND;

struct _CONSRV_CONSOLE;

typedef struct _FRONTEND_VTBL
{
    // NTSTATUS (NTAPI *UnloadFrontEnd)(IN OUT PFRONTEND This);

    /*
     * Internal interface (functions called by the console server only)
     */
    NTSTATUS (NTAPI *InitFrontEnd)(IN OUT PFRONTEND This,
                                   IN struct _CONSRV_CONSOLE* Console);
    VOID (NTAPI *DeinitFrontEnd)(IN OUT PFRONTEND This);

    /* Interface used for both text-mode and graphics screen buffers */
    VOID (NTAPI *DrawRegion)(IN OUT PFRONTEND This,
                             SMALL_RECT* Region);
    /* Interface used only for text-mode screen buffers */
    VOID (NTAPI *WriteStream)(IN OUT PFRONTEND This,
                              SMALL_RECT* Region,
                              SHORT CursorStartX,
                              SHORT CursorStartY,
                              UINT ScrolledLines,
                              PWCHAR Buffer,
                              UINT Length);
    VOID (NTAPI *RingBell)(IN OUT PFRONTEND This);
    BOOL (NTAPI *SetCursorInfo)(IN OUT PFRONTEND This,
                                PCONSOLE_SCREEN_BUFFER ScreenBuffer);
    BOOL (NTAPI *SetScreenInfo)(IN OUT PFRONTEND This,
                                PCONSOLE_SCREEN_BUFFER ScreenBuffer,
                                SHORT OldCursorX,
                                SHORT OldCursorY);
    VOID (NTAPI *ResizeTerminal)(IN OUT PFRONTEND This);
    VOID (NTAPI *SetActiveScreenBuffer)(IN OUT PFRONTEND This);
    VOID (NTAPI *ReleaseScreenBuffer)(IN OUT PFRONTEND This,
                                      IN PCONSOLE_SCREEN_BUFFER ScreenBuffer);
    VOID (NTAPI *RefreshInternalInfo)(IN OUT PFRONTEND This);

    /*
     * External interface (functions corresponding to the Console API)
     */
    VOID (NTAPI *ChangeTitle)(IN OUT PFRONTEND This);
    BOOL (NTAPI *ChangeIcon)(IN OUT PFRONTEND This,
                             HICON IconHandle);
    HDESK (NTAPI *GetThreadConsoleDesktop)(IN OUT PFRONTEND This);
    HWND (NTAPI *GetConsoleWindowHandle)(IN OUT PFRONTEND This);
    VOID (NTAPI *GetLargestConsoleWindowSize)(IN OUT PFRONTEND This,
                                              PCOORD pSize);
    BOOL (NTAPI *GetSelectionInfo)(IN OUT PFRONTEND This,
                                   PCONSOLE_SELECTION_INFO pSelectionInfo);
    BOOL (NTAPI *SetPalette)(IN OUT PFRONTEND This,
                             HPALETTE PaletteHandle,
                             UINT PaletteUsage);
    BOOL (NTAPI *SetCodePage)(IN OUT PFRONTEND This,
                              UINT CodePage);
    ULONG (NTAPI *GetDisplayMode)(IN OUT PFRONTEND This);
    BOOL  (NTAPI *SetDisplayMode)(IN OUT PFRONTEND This,
                                  ULONG NewMode);
    INT   (NTAPI *ShowMouseCursor)(IN OUT PFRONTEND This,
                                   BOOL Show);
    BOOL  (NTAPI *SetMouseCursor)(IN OUT PFRONTEND This,
                                  HCURSOR CursorHandle);
    HMENU (NTAPI *MenuControl)(IN OUT PFRONTEND This,
                               UINT CmdIdLow,
                               UINT CmdIdHigh);
    BOOL  (NTAPI *SetMenuClose)(IN OUT PFRONTEND This,
                                BOOL Enable);

    /* Console window events, see TERMINAL_VTBL; optional (NULL: none) */
    BOOL  (NTAPI *WinEventsWanted)(IN OUT PFRONTEND This);
    VOID  (NTAPI *WinEvent)(IN OUT PFRONTEND This,
                            DWORD Event,
                            LONG idObject,
                            LONG idChild);

    /* The font the window draws with and a new one for it, see TERMINAL_VTBL; optional (NULL: none) */
    BOOL  (NTAPI *GetFont)(IN OUT PFRONTEND This,
                           OUT PTERMINAL_FONT Font);
    BOOL  (NTAPI *SetFont)(IN OUT PFRONTEND This,
                           IN PTERMINAL_FONT Font);
} FRONTEND_VTBL, *PFRONTEND_VTBL;

struct _FRONTEND
{
    PFRONTEND_VTBL Vtbl;        /* Virtual table */
    NTSTATUS (NTAPI *UnloadFrontEnd)(IN OUT PFRONTEND This);

    struct _CONSRV_CONSOLE* Console;   /* Console to which the frontend is attached to */
    PVOID Context;              /* Private context */
    PVOID Context2;             /* Private context */
};

/* PauseFlags values (internal only) */
#define PAUSED_FROM_KEYBOARD  0x1
#define PAUSED_FROM_SCROLLBAR 0x2
#define PAUSED_FROM_SELECTION 0x4

/* The title of a console: a string of any length a request can carry, so not a UNICODE_STRING (its lengths are USHORT) */
typedef struct _CONSOLE_TITLE
{
    PWSTR Buffer;               /* Always NULL-terminated */
    ULONG Length;               /* In bytes, without the terminator */
    ULONG MaximumLength;        /* In bytes, with the terminator */
} CONSOLE_TITLE, *PCONSOLE_TITLE;

typedef struct _CONSRV_CONSOLE
{
/******************************* Console Set-up *******************************/
    /* This **MUST** be FIRST!! */
    CONSOLE;
    // CONSOLE Console;
    // // PCONSOLE Console;

    // LONG ReferenceCount;                    /* Is incremented each time a handle to something in the console (a screen-buffer or the input buffer of this console) gets referenced */
    // CRITICAL_SECTION Lock;
    // CONSOLE_STATE State;                    /* State of the console */

    // ULONG ConsoleID;                        /* The ID of the console */
    // LIST_ENTRY ListEntry;                   /* Entry in the list of consoles */

    HANDLE InitEvents[MAX_INIT_EVENTS];         /* Initialization events */

    FRONTEND FrontEndIFace;                     /* Frontend-specific interface */

/******************************* Process support ******************************/
    LIST_ENTRY ProcessList;         /* List of processes owning the console. The first one is the so-called "Console Leader Process" */
    PCONSOLE_PROCESS_DATA NotifiedLastCloseProcess; /* Pointer to the unique process that needs to be notified when the console leader process is killed */
    BOOLEAN NotifyLastClose;        /* TRUE if the console should send a control event when the console leader process is killed */
    BOOLEAN HasFocus;               /* TRUE if the console has focus (is in the foreground) */
    PSECURITY_DESCRIPTOR Security;  /* Who can use the console, NULL: only its programs */

/******************************* Pausing support ******************************/
    UCHAR PauseFlags;
    LIST_ENTRY  ReadWaitQueue;      /* List head for the queue of unique input buffer read wait blocks */
    LIST_ENTRY WriteWaitQueue;      /* List head for the queue of current screen-buffer write wait blocks */

/**************************** Aliases and Histories ***************************/
    struct _ALIAS_HEADER *Aliases;
    LIST_ENTRY HistoryBuffers;
    ULONG NumberOfHistoryBuffers;           /* Number of history buffers */
    ULONG MaxNumberOfHistoryBuffers;        /* Maximum number of history buffers allowed */
    ULONG HistoryBufferSize;                /* Size for newly created history buffers */
    BOOLEAN HistoryNoDup;                   /* Remove old duplicate history entries */
    ULONG HistoryFlagsExtra;                /* Flags of the last refused SetConsoleHistoryInfo call since the last taken one; only reported (OR-ed with the no-duplicates state), do nothing */

/**************************** Input Line Discipline ***************************/
    PWCHAR  LineBuffer;                     /* Current line being input, in line buffered mode */
    ULONG   LineMaxSize;                    /* Maximum size of line in characters (including CR+LF) */
    ULONG   LineSize;                       /* Current size of line */
    ULONG   LinePos;                        /* Current position within line */
    BOOLEAN LineComplete;                   /* User pressed enter, ready to send back to client */
    BOOLEAN LineUpPressed;
    BOOLEAN LineInsertToggle;               /* Replace character over cursor instead of inserting */
    ULONG   LineWakeupMask;                 /* Bitmap of which control characters will end line input */

    BOOLEAN InsertMode;
    BOOLEAN QuickEdit;
    BOOLEAN AutoPosition;                   /* ENABLE_AUTO_POSITION: kept and reported with the other control modes (no other effect) */
    BOOLEAN CtrlKeyShortcutsDisabled;       /* HKCU\Console CtrlKeyShortcutsDisabled: no Ctrl+C/V/A, Shift+arrow selection of the console window */
    BOOLEAN LineSelection;                  /* HKCU\Console LineSelection: selections follow the line wraps (Alt = block) */
    BOOLEAN FilterOnPaste;                  /* HKCU\Console FilterOnPaste: pasted text has tabs removed and smart quotes, dashes, nbsp replaced */
    BOOLEAN ExtendedFlags;                  /* The last input mode had ENABLE_EXTENDED_FLAGS: GetConsoleMode reports it */
    UINT    LastVirtualKey;                 /* Virtual key of this console's last key message, given to the characters after it */

/************************ Virtual DOS Machine support *************************/
    COORD   VDMBufferSize;             /* Real size of the VDM buffer, in units of ??? */
    HANDLE  VDMBufferSection;          /* Handle to the memory shared section for the VDM buffer */
    PVOID   VDMBuffer;                 /* Our VDM buffer */
    PVOID   ClientVDMBuffer;           /* A copy of the client view of our VDM buffer */
    HANDLE  VDMClientProcess;          /* Handle to the client process who opened the buffer, to unmap the view */

    HANDLE StartHardwareEvent;
    HANDLE EndHardwareEvent;
    HANDLE ErrorHardwareEvent;

/****************************** Other properties ******************************/
    LIST_ENTRY PopupWindows;                /* List of popup windows */
    BOOLEAN TitlePending;                   /* TRUE in a pseudoconsole until its first program connects: that one gives the title */
    UNICODE_STRING OriginalTitle;           /* Original title of console, the one defined when the console leader is launched; it never changes. Always NULL-terminated */
    CONSOLE_TITLE Title;                    /* Title of console. Always NULL-terminated */
    COLORREF   Colors[16];                  /* Colour palette */

/************************ Lifetime of the allocation **************************/
    /* Number of threads that looked this console up in the console list and have
     * not finished validating it yet (low bits), and CONSRV_CONSOLE_DELETED once
     * the console was deleted. The memory is freed when the console is deleted and
     * no such thread is left: whoever completes that condition frees it. */
    volatile LONG LookupState;

} CONSRV_CONSOLE, *PCONSRV_CONSOLE;

#define CONSRV_CONSOLE_DELETED  0x40000000

/* console.c */
VOID ConSrvSetFirstTitle(PCONSOLE_PROCESS_DATA ProcessData, PCWCH Title, ULONG Length);
VOID ConioPause(PCONSRV_CONSOLE Console, UCHAR Flags);
VOID ConioUnpause(PCONSRV_CONSOLE Console, UCHAR Flags);

PCONSOLE_PROCESS_DATA NTAPI
ConSrvGetConsoleLeaderProcess(IN PCONSRV_CONSOLE Console);
NTSTATUS
ConSrvConsoleCtrlEvent(IN ULONG CtrlEvent,
                       IN PCONSOLE_PROCESS_DATA ProcessData);

NTSTATUS NTAPI
ConSrvConsoleProcessCtrlEvent(IN PCONSRV_CONSOLE Console,
                              IN ULONG ProcessGroupId,
                              IN ULONG CtrlEvent);
VOID
ConSrvSetProcessFocus(IN PCSR_PROCESS CsrProcess,
                      IN BOOLEAN SetForeground);
NTSTATUS NTAPI
ConSrvSetConsoleProcessFocus(IN PCONSRV_CONSOLE Console,
                             IN BOOLEAN SetForeground);

/* conoutput.c */
BOOL
ConSrvIsPseudoConsoleHost(IN PCONSRV_CONSOLE Console,
                          IN PCONSOLE_PROCESS_DATA ProcessData);

/* coninput.c */
VOID NTAPI ConioProcessKey(PCONSRV_CONSOLE Console, MSG* msg);
DWORD ConioEffectiveCursorSize(PCONSRV_CONSOLE Console,
                               DWORD Scale);

NTSTATUS
ConioProcessInputEvent(PCONSRV_CONSOLE Console,
                       PINPUT_RECORD InputEvent);

/* vtinput.c */
PINPUT_RECORD
ConSrvVtInputTranslate(PCONSRV_CONSOLE Console,
                       PINPUT_RECORD In,
                       ULONG Count,
                       PULONG OutCount);
ULONG
ConSrvVtInputSourceCount(PCONSRV_CONSOLE Console,
                         PINPUT_RECORD In,
                         ULONG Count,
                         ULONG Written);

/* conoutput.c */
PCHAR_INFO ConioCoordToPointer(PTEXTMODE_SCREEN_BUFFER Buff, ULONG X, ULONG Y);

/* terminal.c */
VOID ConioDrawConsole(PCONSRV_CONSOLE Console);
NTSTATUS
ConioWriteText(PFRONTEND FrontEnd,
               PTEXTMODE_SCREEN_BUFFER Buff,
               PWCHAR Buffer,
               DWORD Length,
               BOOL Attrib,
               BOOLEAN Vt);

/* subsysreg.c */
VOID ConSrvReleaseVDM(IN PCONSRV_CONSOLE Console);

/* vt.c */
NTSTATUS
ConioVtWriteConsole(PFRONTEND FrontEnd,
                    PTEXTMODE_SCREEN_BUFFER Buff,
                    PWCHAR Buffer,
                    DWORD Length,
                    BOOL Attrib);
WCHAR ConioVtTranslateChar(PTEXTMODE_SCREEN_BUFFER Buff, WCHAR Char);
BOOLEAN ConioVtLineFeedInRegion(PTEXTMODE_SCREEN_BUFFER Buff, PSMALL_RECT UpdateRect);
VOID ConioVtFollowCursor(PTEXTMODE_SCREEN_BUFFER Buff);

/* EOF */

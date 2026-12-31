/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/include/conio.h
 * PURPOSE:         Public Console I/O Interface
 * PROGRAMMERS:     Gé van Geldorp
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

#include "rect.h"

/* Default attributes */
#define DEFAULT_SCREEN_ATTRIB   (FOREGROUND_BLUE | FOREGROUND_GREEN | FOREGROUND_RED)
#define DEFAULT_POPUP_ATTRIB    (FOREGROUND_BLUE | FOREGROUND_RED   | \
                                 BACKGROUND_BLUE | BACKGROUND_GREEN | BACKGROUND_RED | BACKGROUND_INTENSITY)


/* Object type magic numbers */
typedef enum _CONSOLE_IO_OBJECT_TYPE
{
    UNKNOWN         = 0x00, // --> Unknown object
    TEXTMODE_BUFFER = 0x01, // --> Output-type object for text SBs
    GRAPHICS_BUFFER = 0x02, // --> Output-type object for graphics SBs
    SCREEN_BUFFER   = 0x03, // --> Any SB type
    INPUT_BUFFER    = 0x04, // --> Input-type object
    ANY_TYPE_BUFFER = 0x07, // --> Any IO object
} CONSOLE_IO_OBJECT_TYPE;

typedef struct _CONSOLE_IO_OBJECT
{
    CONSOLE_IO_OBJECT_TYPE Type;

    struct _CONSOLE* /* PCONSOLE */ Console;
    LONG ReferenceCount;    /* Is incremented each time a console object gets referenced */

    LONG AccessRead, AccessWrite;
    LONG ExclusiveRead, ExclusiveWrite;
} CONSOLE_IO_OBJECT, *PCONSOLE_IO_OBJECT;


/******************************************************************************\
|*                                                                            *|
|*     Abstract "class" for screen-buffers, be they text-mode or graphics     *|
|*                                                                            *|
\******************************************************************************/

/*
 * See conoutput.c for the implementation
 */

#define GetType(This)   (((PCONSOLE_SCREEN_BUFFER)(This))->Header.Type)

typedef struct _CONSOLE_SCREEN_BUFFER
{
    CONSOLE_IO_OBJECT Header;           /* Object header - MUST BE IN FIRST PLACE */

    LIST_ENTRY ListEntry;               /* Entry in console's list of buffers */

    COORD   ScreenBufferSize;           /* Size of this screen buffer. (Rows, Columns) for text-mode and (Width, Height) for graphics-mode */
    COORD   ViewSize;                   /* Associated "view" (i.e. console) size */
    COORD   ReportedView;               /* The size of the window that programs are told while it is larger than the
                                         * buffer (a pseudoconsole only, see ConDrvSetConsoleScreenBufferSize), else 0.
                                         * Never used for an access to the buffer: ViewSize always fits in it. */

    COORD   OldScreenBufferSize;        /* Old size of this screen buffer */
    COORD   OldViewSize;                /* Old associated view size */

    /* The console is full screen and this buffer was fitted to the screen (see frontends/gui/fullscreen.c) */
    BOOLEAN FullScreenFitted;
    COORD   FullScreenSavedSize;        /* Screen buffer size before it was fitted */
    COORD   FullScreenSavedView;        /* View size before it was fitted */

    COORD   ViewOrigin;                 /* Beginning offset for the actual display area */

/***** Put that VV in TEXTMODE_SCREEN_BUFFER ?? *****/
    COORD   CursorPosition;             /* Current cursor position */
    BOOLEAN CursorBlinkOn;
    BOOLEAN ForceCursorOff;
//  ULONG   CursorSize;
    CONSOLE_CURSOR_INFO CursorInfo; // FIXME: Keep this member or not ??
/*********************************************/

    HPALETTE PaletteHandle;             /* Handle to the color palette associated to this buffer */
    UINT     PaletteUsage;              /* The new use of the system palette. See SetSystemPaletteUse 'uUsage' parameter */

//  USHORT   ScreenDefaultAttrib;       /* Default screen char attribute */
//  USHORT   PopupDefaultAttrib;        /* Default popup char attribute */
    USHORT Mode;                        /* Output buffer modes */
} CONSOLE_SCREEN_BUFFER, *PCONSOLE_SCREEN_BUFFER;



/******************************************************************************\
|*                                                                            *|
|*           Text-mode and graphics-mode screen-buffer "classes"              *|
|*                                                                            *|
\******************************************************************************/

/*
 * See text.c for the implementation
 */

/************************************************************************
 * Screen buffer structure represents the win32 screen buffer object.   *
 * Internally, the portion of the buffer being shown CAN loop past the  *
 * bottom of the virtual buffer and wrap around to the top.  Win32 does *
 * not do this.  I decided to do this because it eliminates the need to *
 * do a massive memcpy() to scroll the contents of the buffer up to     *
 * scroll the screen on output, instead I just shift down the position  *
 * to be displayed, and let it wrap around to the top again.            *
 * The VirtualY member keeps track of the top Y coord that win32        *
 * clients THINK is currently being displayed, because they think that  *
 * when the display reaches the bottom of the buffer and another line   *
 * being printed causes another line to scroll down, that the buffer IS *
 * memcpy()'s up, and the bottom of the buffer is still displayed, but  *
 * internally, I just wrap back to the top of the buffer.               *
 ************************************************************************/

/* The most memory the cells of one text-mode screen buffer take (a resize and a new buffer alike) */
#define CONIO_BUFFER_MAX_BYTES      (256ULL * 1024 * 1024)

typedef struct _TEXTMODE_BUFFER_INFO
{
    COORD   ScreenBufferSize;
    COORD   ViewSize;
    USHORT  ScreenAttrib;
    USHORT  PopupAttrib;
    ULONG   CursorSize;
    BOOLEAN IsCursorVisible;
} TEXTMODE_BUFFER_INFO, *PTEXTMODE_BUFFER_INFO;

/* Windows 10 output modes (the SDK defines them only for NTDDI_WIN10_RS1) */
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT       0x0200
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING  0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN         0x0008
#endif
#ifndef ENABLE_LVB_GRID_WORLDWIDE
#define ENABLE_LVB_GRID_WORLDWIDE           0x0010
#endif

/* Output written to the buffer is interpreted for virtual terminal sequences */
#define CONSOLE_VT_ACTIVE(Buff) \
    (((Buff)->Mode & (ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) == \
                     (ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING))

#define CONSOLE_VT_MAX_PARAMS   16
#define CONSOLE_VT_MAX_OSC      255

/*
 * Virtual terminal state of a text-mode screen buffer (see frontends/vt.c).
 * It belongs to the buffer, so that a sequence split over several writes
 * continues where the previous write stopped.
 */
typedef struct _CONSOLE_VT_STATE
{
    UCHAR   State;                  /* Parser state */
    UCHAR   Private;                /* CSI private marker or 0 */
    UCHAR   Intermediate;           /* Last intermediate character or 0 */
    UCHAR   NumParams;              /* Number of parameters seen so far */
    USHORT  Params[CONSOLE_VT_MAX_PARAMS];
    USHORT  OscCommand;             /* OSC command number */
    USHORT  OscLength;              /* Characters in OscString */
    BOOLEAN OscHasCommand;          /* The separator after the OSC command number was seen */
    WCHAR   OscString[CONSOLE_VT_MAX_OSC];

    USHORT  DefaultAttrib;          /* Attribute restored by SGR 0, 39 and 49 */
    ULONG   ExtFore;                /* Extended (256 / 24-bit) colors set by SGR, CONSOLE_EXTCOLOR_MAKE or 0 */
    ULONG   ExtBack;
    BOOLEAN Bold;                   /* SGR 1 */
    BOOLEAN BoldBright;             /* The foreground intensity bit comes from Bold */
    BOOLEAN DecGraphics;            /* G0 is the DEC special graphics character set */
    BOOLEAN DelayedWrap;            /* A character was written in the last column, the wrap is pending */
    COORD   DelayedWrapPos;         /* Cursor position the pending wrap belongs to */
    WCHAR   LastChar;               /* Last printed character, for REP */
    BOOLEAN Echo;                   /* Line input echo: written as plain text, not interpreted */

    BOOLEAN SavedCursorValid;
    COORD   SavedCursor;            /* DECSC and CSI s, relative to the view */

    BOOLEAN MarginsSet;             /* DECSTBM scrolling region, relative to the view */
    SHORT   MarginTop;
    SHORT   MarginBottom;

    BOOLEAN InAltBuffer;            /* DECSET 1049: the main buffer is saved below */
    PCHAR_INFO AltMainBuffer;
    COORD   AltMainSize;
    USHORT  AltMainVirtualY;
    COORD   AltMainCursor;
    COORD   AltMainViewOrigin;
    PCONSOLE_EXT_CELL AltMainExt;   /* Extended colors of the saved main buffer, or NULL */
    ULONG   AltMainExtCount;
    PUCHAR  AltMainRowFlags;        /* The row flags of the saved main buffer */
} CONSOLE_VT_STATE, *PCONSOLE_VT_STATE;

typedef struct _TEXTMODE_SCREEN_BUFFER
{
    CONSOLE_SCREEN_BUFFER;      /* Screen buffer base class - MUST BE IN FIRST PLACE */

    USHORT     VirtualY;        /* Top row of buffer being displayed, reported to callers */
    PCHAR_INFO Buffer;          /* Pointer to UNICODE screen buffer (Buffer->Char.UnicodeChar only is valid, not Char.AsciiChar) */

    USHORT ScreenDefaultAttrib; /* Default screen char attribute */
    USHORT PopupDefaultAttrib;  /* Default popup char attribute */

    CONSOLE_VT_STATE Vt;        /* Virtual terminal output state */

    /* Rows scrolled off the top, kept for a pseudoconsole host (see ConsolepGetScrollback) */
    PCHAR_INFO ScrollRows;      /* CONSOLE_SCROLLBACK_ROWS rows of ScrollWidth cells (a ring), or NULL */
    ULONG      ScrollWidth;
    ULONGLONG  ScrollTotal;     /* Rows scrolled off the top since the buffer exists */
    ULONGLONG  ScrollFirst;     /* The number of the first row that was kept */
    ULONGLONG  ScrollMoved;     /* How many of the rows were moved off by a change of the size */

    /*
     * Extended colors (see ConsolepGetExtColors): one entry per cell of Buffer, same index, only
     * allocated once a virtual terminal sequence sets a 256-color or 24-bit color. ScrollExt is
     * the same for the rows of ScrollRows. ExtraBytes is what the buffer holds of these (and of
     * ScrollRows), which counts against the limits of the console and of the server.
     */
    PCONSOLE_EXT_CELL ExtCells;
    ULONG      ExtCount;        /* entries of ExtCells (must be the number of cells of Buffer to be used) */

    /*
     * One byte per PHYSICAL row of Buffer (the same index as the ring of Buffer, so a row keeps its flags when
     * VirtualY rotates): CONIO_ROW_WRAP and CONIO_ROW_PAD, see ConioRowFlagsUpdate. They let the text be
     * re-wrapped when the width of the buffer changes (ConioReflowBuffer).
     */
    PUCHAR     RowFlags;
    ULONG      ReflowSkipped;   /* width changes that were too big to re-wrap (counted, see CONIO_REFLOW_MAX_CELLS) */
    PCONSOLE_EXT_CELL ScrollExt;
    SIZE_T     ExtraBytes;
} TEXTMODE_SCREEN_BUFFER, *PTEXTMODE_SCREEN_BUFFER;


/*
 * See graphics.c for the implementation
 */

typedef struct _GRAPHICS_BUFFER_INFO
{
    CONSOLE_GRAPHICS_BUFFER_INFO Info;
} GRAPHICS_BUFFER_INFO, *PGRAPHICS_BUFFER_INFO;

typedef struct _GRAPHICS_SCREEN_BUFFER
{
    CONSOLE_SCREEN_BUFFER;          /* Screen buffer base class - MUST BE IN FIRST PLACE */

    ULONG   BitMapInfoLength;       /* Real size of the structure pointed by BitMapInfo */
    LPBITMAPINFO BitMapInfo;        /* Information on the bitmap buffer */
    ULONG   BitMapUsage;            /* See the uUsage parameter of GetDIBits */
    HANDLE  hSection;               /* Handle to the memory shared section for the bitmap buffer */
    PVOID   BitMap;                 /* Our bitmap buffer */

    PVOID   ClientBitMap;           /* A copy of the client view of our bitmap buffer */
    HANDLE  Mutex;                  /* Our mutex, used to synchronize read / writes to the bitmap buffer */
    HANDLE  ClientMutex;            /* A copy of the client handle to our mutex */
    HANDLE  ClientProcess;          /* Handle to the client process who opened the buffer, to unmap the view */
} GRAPHICS_SCREEN_BUFFER, *PGRAPHICS_SCREEN_BUFFER;



typedef struct _CONSOLE_INPUT_BUFFER
{
    CONSOLE_IO_OBJECT Header;       /* Object header - MUST BE IN FIRST PLACE */

    ULONG       InputBufferSize;    /* Size of this input buffer (maximum number of events) -- UNUSED!! */
    ULONG       NumberOfEvents;     /* Current number of events in the queue */
    LIST_ENTRY  InputEvents;        /* Input events queue list head */
    HANDLE      ActiveEvent;        /* Event set when an input event is added to the queue */

    USHORT      Mode;               /* Input buffer modes */
    BOOLEAN     VtCursorKeysApp;    /* DECCKM (ESC [ ? 1 h) as set by the output; cursor keys are ESC O x with ENABLE_VIRTUAL_TERMINAL_INPUT */
} CONSOLE_INPUT_BUFFER, *PCONSOLE_INPUT_BUFFER;


/*
 * Structure used to hold console information
 */
typedef struct _CONSOLE_INFO
{
    ULONG   InputBufferSize;
    COORD   ScreenBufferSize;
    COORD   ConsoleSize;    /* The size of the console */

    ULONG   CursorSize;
    BOOLEAN CursorBlinkOn;
    BOOLEAN ForceCursorOff;

    USHORT  ScreenAttrib; // CHAR_INFO ScreenFillAttrib
    USHORT  PopupAttrib;

    ULONG   CodePage;

} CONSOLE_INFO, *PCONSOLE_INFO;

typedef struct _TERMINAL TERMINAL, *PTERMINAL;

/* A console font as the Console API reports it: the cell size in pixels, family, weight and face name */
#define TERMINAL_FACESIZE 32
typedef struct _TERMINAL_FONT
{
    COORD Size;
    ULONG Family;
    ULONG Weight;
    WCHAR FaceName[TERMINAL_FACESIZE];
} TERMINAL_FONT, *PTERMINAL_FONT;

typedef struct _TERMINAL_VTBL
{
    /*
     * Internal interface (functions called by the console server only)
     */
    NTSTATUS (NTAPI *InitTerminal)(IN OUT PTERMINAL This,
                                   IN struct _CONSOLE* Console);
    VOID (NTAPI *DeinitTerminal)(IN OUT PTERMINAL This);



/************ Line discipline ***************/

    /* Interface used only for text-mode screen buffers */

    NTSTATUS (NTAPI *ReadStream)(IN OUT PTERMINAL This,
                                 IN BOOLEAN Unicode,
                                 /**PWCHAR Buffer,**/
                                 OUT PVOID Buffer,
                                 IN OUT PCONSOLE_READCONSOLE_CONTROL ReadControl,
                                 IN PVOID Parameter OPTIONAL,
                                 IN ULONG NumCharsToRead,
                                 OUT PULONG NumCharsRead OPTIONAL);
    NTSTATUS (NTAPI *WriteStream)(IN OUT PTERMINAL This,
                                  PTEXTMODE_SCREEN_BUFFER Buff,
                                  PWCHAR Buffer,
                                  DWORD Length,
                                  BOOL Attrib);

/************ Line discipline ***************/



    /* Interface used for both text-mode and graphics screen buffers */
    VOID (NTAPI *DrawRegion)(IN OUT PTERMINAL This,
                             SMALL_RECT* Region);
    BOOL (NTAPI *SetCursorInfo)(IN OUT PTERMINAL This,
                                PCONSOLE_SCREEN_BUFFER ScreenBuffer);
    BOOL (NTAPI *SetScreenInfo)(IN OUT PTERMINAL This,
                                PCONSOLE_SCREEN_BUFFER ScreenBuffer,
                                SHORT OldCursorX,
                                SHORT OldCursorY);
    VOID (NTAPI *ResizeTerminal)(IN OUT PTERMINAL This);
    VOID (NTAPI *SetActiveScreenBuffer)(IN OUT PTERMINAL This);
    VOID (NTAPI *ReleaseScreenBuffer)(IN OUT PTERMINAL This,
                                      IN PCONSOLE_SCREEN_BUFFER ScreenBuffer);

    /*
     * External interface (functions corresponding to the Console API)
     */
    VOID (NTAPI *GetLargestConsoleWindowSize)(IN OUT PTERMINAL This,
                                              PCOORD pSize);
    BOOL (NTAPI *SetPalette)(IN OUT PTERMINAL This,
                             HPALETTE PaletteHandle,
                             UINT PaletteUsage);
    BOOL (NTAPI *SetCodePage)(IN OUT PTERMINAL This,
                              UINT CodePage);
    INT  (NTAPI *ShowMouseCursor)(IN OUT PTERMINAL This,
                                  BOOL Show);

    /*
     * Console window events (EVENT_CONSOLE_*, raised to the WinEvent hooks): optional, NULL in a terminal
     * that has no window. WinEventsWanted tells whether a hook is installed; WinEvent records an event.
     * Both are called with the console locked, from any thread.
     */
    BOOL (NTAPI *WinEventsWanted)(IN OUT PTERMINAL This);
    VOID (NTAPI *WinEvent)(IN OUT PTERMINAL This,
                           DWORD Event,
                           LONG idObject,
                           LONG idChild);

    /*
     * The font the terminal draws with, and a new one for it. Optional: NULL in a terminal
     * that has no window, and FALSE returned by a front end whose window is not shown.
     * Called with the console locked.
     */
    BOOL (NTAPI *GetFont)(IN OUT PTERMINAL This,
                          OUT PTERMINAL_FONT Font);
    BOOL (NTAPI *SetFont)(IN OUT PTERMINAL This,
                          IN PTERMINAL_FONT Font);

#if 0 // Possible future terminal interface
    BOOL (NTAPI *GetTerminalProperty)(IN OUT PTERMINAL This,
                                      ULONG Flag,
                                      PVOID Info,
                                      ULONG Size);
    BOOL (NTAPI *SetTerminalProperty)(IN OUT PTERMINAL This,
                                      ULONG Flag,
                                      PVOID Info /*,
                                      ULONG Size */);
#endif
} TERMINAL_VTBL, *PTERMINAL_VTBL;

struct _TERMINAL
{
    PTERMINAL_VTBL Vtbl;        /* Virtual table */
    struct _CONSOLE* Console;   /* Console to which the terminal is attached to */
    PVOID Context;              /* Private context */
};

/*
 * WARNING: Change the state of the console ONLY when the console is locked !
 */
typedef enum _CONSOLE_STATE
{
    CONSOLE_INITIALIZING,   /* Console is initializing */
    CONSOLE_RUNNING     ,   /* Console running */
    CONSOLE_TERMINATING ,   /* Console about to be destroyed (but still not) */
    CONSOLE_IN_DESTRUCTION  /* Console in destruction */
} CONSOLE_STATE, *PCONSOLE_STATE;

typedef struct _CONSOLE
{
/******************************* Console Set-up *******************************/
    LONG ReferenceCount;                    /* Is incremented each time a handle to something in the console (a screen-buffer or the input buffer of this console) gets referenced */
    CRITICAL_SECTION Lock;

    CONSOLE_STATE State;                    /* State of the console */
    TERMINAL TermIFace;                     /* Terminal-specific interface */
    BOOLEAN TerminalLeft;                   /* The terminal could not be ended and can still use the console: it is never freed */

    BOOLEAN ConsolePaused;                  /* If TRUE, the console is paused */

/******************************** Input buffer ********************************/
    CONSOLE_INPUT_BUFFER InputBuffer;       /* Input buffer of the console */
    UINT InputCodePage;

/******************************* Screen buffers *******************************/
    LIST_ENTRY BufferList;                  /* List of all screen buffers for this console */
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;    /* Pointer to currently active screen buffer */
    UINT OutputCodePage;

/****************************** Other properties ******************************/
    COORD   ConsoleSize;                    /* The current size of the console, for text-mode only */
    BOOLEAN FixedSize;                      /* TRUE if the console is of fixed size */
    BOOLEAN Hosted;                         /* TRUE for the console of a pseudoconsole */
    BOOLEAN IsCJK;                          /* TRUE if Chinese, Japanese or Korean (CJK) */
    BOOLEAN OutputVtMode;                   /* ENABLE_VIRTUAL_TERMINAL_PROCESSING as last set on a screen buffer, given to new ones */

/*********************** Palettes this console made public ********************/
    HPALETTE* PublicPalettes;               /* Palette handles that this console made public (never shrinks until the console ends) */
    ULONG PublicPaletteCount;
    ULONG PublicPaletteMax;
} CONSOLE, *PCONSOLE;

/* console.c */
VOID NTAPI
ConDrvPause(PCONSOLE Console);
VOID NTAPI
ConDrvUnpause(PCONSOLE Console);

#define GetConsoleInputBufferMode(Console)  \
    (Console)->InputBuffer.Mode

#define CON_SET_OUTPUT_CP(Console, CodePage)\
do { \
    (Console)->OutputCodePage = (CodePage); \
    (Console)->IsCJK = IsCJKCodePage((Console)->OutputCodePage); \
} while (0)


/* conoutput.c */
BOOLEAN ConioIsOwnPublicPalette(PCONSOLE Console, HPALETTE Palette);
BOOLEAN ConioRecordPublicPalette(PCONSOLE Console, HPALETTE Palette);
VOID ConioFreePublicPalettes(PCONSOLE Console);
PCHAR_INFO ConioCoordToPointer(PTEXTMODE_SCREEN_BUFFER Buff, ULONG X, ULONG Y);
VOID ConioRecordScrolledRows(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Rows);
VOID ConioDropScrollback(PTEXTMODE_SCREEN_BUFFER Buff);
ULONGLONG ConioOldestScrolledRow(PTEXTMODE_SCREEN_BUFFER Buff);
BOOLEAN ConioEnableScrollback(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Width);
PVOID ConioAllocExtra(PTEXTMODE_SCREEN_BUFFER Buff, SIZE_T Size);
VOID ConioFreeExtra(PTEXTMODE_SCREEN_BUFFER Buff, PVOID Memory, SIZE_T Size);
VOID ConioStampExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Ptr);
VOID ConioClearExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Ptr, ULONG Count);
VOID ConioMoveExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Dst, PCHAR_INFO Src, ULONG Count);
BOOLEAN ConioExtIsUsable(PTEXTMODE_SCREEN_BUFFER Buff);
/*
 * Row flags. WRAP: a write reached the last column of the row, the text goes on in the next row (also when that row
 * is empty: the line break after a full row). PAD: the row ends with a blank that only pads it because a
 * two-cell character did not fit. Both are measured on Windows 10 (see ConsoleReflow.c).
 */
#define CONIO_ROW_WRAP  0x01
#define CONIO_ROW_PAD   0x02
VOID ConioRowFlagsUpdate(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Y, UCHAR Set, UCHAR Clear);
VOID ConioRowFlagsCopy(PTEXTMODE_SCREEN_BUFFER Buff, ULONG DstY, ULONG SrcY);
NTSTATUS ConioResizeBuffer(PCONSOLE Console,
                           PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
                           COORD Size);
VOID ConioNotifyBufferSize(PCONSOLE Console, PTEXTMODE_SCREEN_BUFFER ScreenBuffer);

/* wcwidth.c */
int mk_wcwidth(wchar_t ucs);
int mk_wcwidth_cjk(wchar_t ucs);

// NOTE: The check against 0x80 is to avoid calling the helper function
// for characters that we already know are not full-width.
#define IS_FULL_WIDTH(wch)  \
    (((USHORT)(wch) >= 0x0080) && (mk_wcwidth_cjk(wch) == 2))

/* A wide character takes two cells (leading and trailing byte) in every code page, as on Windows;
 * only the East Asian Ambiguous characters are narrow outside the CJK code pages. */
#define CON_IS_FULL_WIDTH(Console, wch) \
    (((USHORT)(wch) >= 0x0080) && (((Console)->IsCJK ? mk_wcwidth_cjk(wch) : mk_wcwidth(wch)) == 2))

/* EOF */

/*
 * PROJECT:     NitroOS Win32 subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console API messages sent to a console server through \Device\ConDrv
 *
 * The API numbers and message layouts are the interface spoken by console
 * servers such as OpenConsole.exe. They are interface facts, written here from
 * the public microsoft/terminal repository (MIT), dep/Console/conmsgl1.h,
 * conmsgl2.h, conmsgl3.h and ntcon.h at commit
 * 74da6b602c25b333e24261e39fc39a3820ddd0d0. Only the messages kernel32 sends
 * are listed.
 */

#ifndef _CONMSGNT_H_
#define _CONMSGNT_H_

#define CDNT_API_NUMBER(Layer, Index) (((ULONG)(Layer) << 24) + (Index))

/* Layer 1 */
#define CdntGetCP                   CDNT_API_NUMBER(1, 0)
#define CdntGetMode                 CDNT_API_NUMBER(1, 1)
#define CdntSetMode                 CDNT_API_NUMBER(1, 2)
#define CdntGetNumberOfInputEvents  CDNT_API_NUMBER(1, 3)
#define CdntGetConsoleInput         CDNT_API_NUMBER(1, 4)
#define CdntReadConsole             CDNT_API_NUMBER(1, 5)
#define CdntWriteConsole            CDNT_API_NUMBER(1, 6)
#define CdntNotifyLastClose         CDNT_API_NUMBER(1, 7)
#define CdntGetLangId               CDNT_API_NUMBER(1, 8)
#define CdntMapBitmap               CDNT_API_NUMBER(1, 9)

/* Layer 2 */
#define CdntFillConsoleOutput       CDNT_API_NUMBER(2, 0)
#define CdntGenerateCtrlEvent       CDNT_API_NUMBER(2, 1)
#define CdntSetActiveScreenBuffer   CDNT_API_NUMBER(2, 2)
#define CdntFlushInputBuffer        CDNT_API_NUMBER(2, 3)
#define CdntSetCP                   CDNT_API_NUMBER(2, 4)
#define CdntGetCursorInfo           CDNT_API_NUMBER(2, 5)
#define CdntSetCursorInfo           CDNT_API_NUMBER(2, 6)
#define CdntGetScreenBufferInfo     CDNT_API_NUMBER(2, 7)
#define CdntSetScreenBufferInfo     CDNT_API_NUMBER(2, 8)
#define CdntSetScreenBufferSize     CDNT_API_NUMBER(2, 9)
#define CdntSetCursorPosition       CDNT_API_NUMBER(2, 10)
#define CdntGetLargestWindowSize    CDNT_API_NUMBER(2, 11)
#define CdntScrollScreenBuffer      CDNT_API_NUMBER(2, 12)
#define CdntSetTextAttribute        CDNT_API_NUMBER(2, 13)
#define CdntSetWindowInfo           CDNT_API_NUMBER(2, 14)
#define CdntReadConsoleOutputString CDNT_API_NUMBER(2, 15)
#define CdntWriteConsoleInput       CDNT_API_NUMBER(2, 16)
#define CdntWriteConsoleOutput      CDNT_API_NUMBER(2, 17)
#define CdntWriteConsoleOutputString CDNT_API_NUMBER(2, 18)
#define CdntReadConsoleOutput       CDNT_API_NUMBER(2, 19)
#define CdntGetTitle                CDNT_API_NUMBER(2, 20)
#define CdntSetTitle                CDNT_API_NUMBER(2, 21)

/* Layer 3 (the ones kernel32 sends) */
#define CdntGetNumberOfFonts        CDNT_API_NUMBER(3, 0)
#define CdntGetMouseInfo            CDNT_API_NUMBER(3, 1)
#define CdntGetCurrentFont          CDNT_API_NUMBER(3, 4)
#define CdntGetDisplayMode          CDNT_API_NUMBER(3, 17)
#define CdntGetAliasesLength        CDNT_API_NUMBER(3, 20)
#define CdntGetAliasExesLength      CDNT_API_NUMBER(3, 21)
#define CdntGetKeyboardLayoutName   CDNT_API_NUMBER(3, 30)
#define CdntGetConsoleWindow        CDNT_API_NUMBER(3, 31)
#define CdntGetSelectionInfo        CDNT_API_NUMBER(3, 40)
#define CdntGetConsoleProcessList   CDNT_API_NUMBER(3, 41)

/* CDNT_GETCONSOLEINPUT.Flags */
#define CDNT_READ_NOREMOVE 0x0001
#define CDNT_READ_NOWAIT   0x0002

/* Element types of fill / read / write output string */
#define CDNT_ASCII         0x1
#define CDNT_REAL_UNICODE  0x2
#define CDNT_ATTRIBUTE     0x3
#define CDNT_FALSE_UNICODE 0x4

typedef struct _CDNT_MSG_HEADER
{
    ULONG ApiNumber;
    ULONG ApiDescriptorSize;
} CDNT_MSG_HEADER, *PCDNT_MSG_HEADER;

/* What a client sends with \Connect (extended attribute "server") */
typedef struct _CDNT_SERVER_MSG
{
    ULONG IconId;
    ULONG HotKey;
    ULONG StartupFlags;
    USHORT FillAttribute;
    USHORT ShowWindow;
    COORD ScreenBufferSize;
    COORD WindowSize;
    COORD WindowOrigin;
    ULONG ProcessGroupId;
    BOOLEAN ConsoleApp;
    BOOLEAN WindowVisible;
    USHORT TitleLength;
    WCHAR Title[MAX_PATH + 1];
    USHORT ApplicationNameLength;
    WCHAR ApplicationName[128];
    USHORT CurrentDirectoryLength;
    WCHAR CurrentDirectory[MAX_PATH + 1];
} CDNT_SERVER_MSG, *PCDNT_SERVER_MSG;

/* Layer 1 bodies */
typedef struct _CDNT_GETCP { ULONG CodePage; BOOLEAN Output; } CDNT_GETCP;
typedef struct _CDNT_MODE { ULONG Mode; } CDNT_MODE;
typedef struct _CDNT_GETNUMBEROFINPUTEVENTS { ULONG ReadyEvents; } CDNT_GETNUMBEROFINPUTEVENTS;
typedef struct _CDNT_GETCONSOLEINPUT { ULONG NumRecords; USHORT Flags; BOOLEAN Unicode; } CDNT_GETCONSOLEINPUT;
typedef struct _CDNT_READCONSOLE
{
    BOOLEAN Unicode;
    BOOLEAN ProcessControlZ;
    USHORT ExeNameLength;
    ULONG InitialNumBytes;
    ULONG CtrlWakeupMask;
    ULONG ControlKeyState;
    ULONG NumBytes;
} CDNT_READCONSOLE;
typedef struct _CDNT_WRITECONSOLE { ULONG NumBytes; BOOLEAN Unicode; } CDNT_WRITECONSOLE;
typedef struct _CDNT_LANGID { LANGID LangId; } CDNT_LANGID;

/* Layer 2 bodies */
typedef struct _CDNT_FILLCONSOLEOUTPUT
{
    COORD WriteCoord;
    ULONG ElementType;
    USHORT Element;
    ULONG Length;
} CDNT_FILLCONSOLEOUTPUT;
typedef struct _CDNT_CTRLEVENT { ULONG CtrlEvent; ULONG ProcessGroupId; } CDNT_CTRLEVENT;
typedef struct _CDNT_SETCP { ULONG CodePage; BOOLEAN Output; } CDNT_SETCP;
typedef struct _CDNT_CURSORINFO { ULONG CursorSize; BOOLEAN Visible; } CDNT_CURSORINFO;
typedef struct _CDNT_SCREENBUFFERINFO
{
    COORD Size;
    COORD CursorPosition;
    COORD ScrollPosition;
    USHORT Attributes;
    COORD CurrentWindowSize;
    COORD MaximumWindowSize;
    USHORT PopupAttributes;
    BOOLEAN FullscreenSupported;
    COLORREF ColorTable[16];
} CDNT_SCREENBUFFERINFO;
typedef struct _CDNT_COORD { COORD Coord; } CDNT_COORD;
typedef struct _CDNT_SCROLLSCREENBUFFER
{
    SMALL_RECT ScrollRectangle;
    SMALL_RECT ClipRectangle;
    BOOLEAN Clip;
    BOOLEAN Unicode;
    COORD DestinationOrigin;
    CHAR_INFO Fill;
} CDNT_SCROLLSCREENBUFFER;
typedef struct _CDNT_SETTEXTATTRIBUTE { USHORT Attributes; } CDNT_SETTEXTATTRIBUTE;
typedef struct _CDNT_SETWINDOWINFO { BOOLEAN Absolute; SMALL_RECT Window; } CDNT_SETWINDOWINFO;
typedef struct _CDNT_OUTPUTSTRING { COORD Coord; ULONG StringType; ULONG NumRecords; } CDNT_OUTPUTSTRING;
typedef struct _CDNT_WRITECONSOLEINPUT { ULONG NumRecords; BOOLEAN Unicode; BOOLEAN Append; } CDNT_WRITECONSOLEINPUT;
typedef struct _CDNT_CONSOLEOUTPUT { SMALL_RECT CharRegion; BOOLEAN Unicode; } CDNT_CONSOLEOUTPUT;
typedef struct _CDNT_GETTITLE { ULONG TitleLength; BOOLEAN Unicode; BOOLEAN Original; } CDNT_GETTITLE;
typedef struct _CDNT_SETTITLE { BOOLEAN Unicode; } CDNT_SETTITLE;

/* Layer 3 bodies */
typedef struct _CDNT_ULONG { ULONG Value; } CDNT_ULONG;
typedef struct _CDNT_GETALIASESLENGTH { ULONG Length; BOOLEAN Unicode; } CDNT_GETALIASESLENGTH;
typedef struct _CDNT_GETCONSOLEWINDOW { ULONG64 Window; } CDNT_GETCONSOLEWINDOW64;
typedef struct _CDNT_GETCONSOLEWINDOW_NATIVE { HWND Window; } CDNT_GETCONSOLEWINDOW;
typedef struct _CDNT_GETSELECTIONINFO { CONSOLE_SELECTION_INFO Info; } CDNT_GETSELECTIONINFO;
typedef struct _CDNT_GETKEYBOARDLAYOUTNAME
{
    union
    {
        WCHAR Wide[9];
        CHAR Ansi[9];
    };
    BOOLEAN IsAnsi;
} CDNT_GETKEYBOARDLAYOUTNAME;

#endif /* _CONMSGNT_H_ */

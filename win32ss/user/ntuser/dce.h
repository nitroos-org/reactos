#pragma once

/* DC hook codes */
#define DCHC_INVALIDVISRGN      0x0001
#define DCHC_DELETEDC           0x0002

#define DCHF_INVALIDATEVISRGN   0x0001
#define DCHF_VALIDATEVISRGN     0x0002

typedef enum
{
    DCE_CACHE_DC,   /* This is a cached DC (allocated by USER) */
    DCE_CLASS_DC,   /* This is a class DC (style CS_CLASSDC) */
    DCE_WINDOW_DC   /* This is a window DC (style CS_OWNDC) */
} DCE_TYPE, *PDCE_TYPE;

typedef struct tagDCE
{
    LIST_ENTRY   List;
    HDC          hDC;
    HWND         hwndCurrent;
    PWND         pwndOrg;
    PWND         pwndClip;
    PWND         pwndRedirect;
    HRGN         hrgnClip;
    HRGN         hrgnClipPublic;
    HRGN         hrgnSavedVis;
    DWORD        DCXFlags;
    PTHREADINFO  ptiOwner;
    PPROCESSINFO ppiOwner;
    struct _MONITOR* pMonitor;
    BOOL         bGlass;     /* the DC was last set up for a glass window (glassblt.c) */
    PVOID        pRedir;     /* redirection record the DC is bound to (redir.c), or NULL */
    PVOID        pRedirLow;  /* record the DC mirrors into (a screen DC of a thread of a lower level; the DC holds the reference), or NULL */
    ULONG        RedirFlags; /* DCE_REDIR_* */
    struct _CLS *pclsClassDC; /* the class whose class DC (pdce) this is, or NULL: DceFreeDCE clears that pointer */
} DCE, *PDCE;

/* RedirFlags: the binding could not be changed yet (try again); the visible region is not for the current binding */
#define DCE_REDIR_RETRY     0x0001
#define DCE_REDIR_VISSTALE  0x0002
#define DCE_REDIR_TRIED     0x0004  /* tried by the frame timer in this round (DceRedirRetryAll) */
#define DCE_REDIR_SCROLLED  0x0008  /* scrolled (ScrollDC, ScrollWindowEx) since it was got: its release is a scroll (redir.c) */
#define DCE_REDIR_LOWER     0x0010  /* got by a thread of a lower integrity level than its window's process: mirrors into the window's surface when it has one */
#define DCE_REDIR_ATTACH    0x0020  /* held when its window's top-level window got a record, and could not be bound to it then: bound when it can (DceRedirAttachHeld) */
#define DCE_REDIR_NOTHING   0x0040  /* its visible region is empty because its window's content is UpdateLayeredWindow's (DceUpdateVisRgn) */

/* internal DCX flags, see psdk/winuser.h for the rest */
#define DCX_DCEEMPTY        0x00000800
#define DCX_DCEBUSY         0x00001000
#define DCX_DCEDIRTY        0x00002000
#define DCX_LAYEREDWIN      0x00004000
#define DCX_DCPOWNED        0x00008000
#define DCX_NOCLIPCHILDREN  0x00080000
#define DCX_NORECOMPUTE     0x00100000
#define DCX_INDESTROY       0x00400000
#define DCX_CLIPFRAME       0x00800000  /* a window DC of the program: it draws nothing on a frame that stays on top (UserFrameStaysOnTop) */

CODE_SEG("INIT") NTSTATUS NTAPI InitDCEImpl(VOID);
PDCE FASTCALL DceAllocDCE(PWND Window, DCE_TYPE Type);
HWND FASTCALL IntWindowFromDC(HDC hDc);
void FASTCALL DceFreeDCE(PDCE dce, BOOLEAN Force);
void FASTCALL DceEmptyCache(void);
VOID FASTCALL DceResetActiveDCEs(PWND Window);
UINT FASTCALL UserNcPaintRgnSum(PWND Window, HRGN hRgn);
VOID FASTCALL UserSetSystemFrame(PWND Window, BOOL SystemFrame);
VOID FASTCALL UserNoteSystemFrame(PWND Window, HRGN hRgn);
void FASTCALL DceFreeClassDCE(PDCE);
PDCE FASTCALL DceGetClassDC(struct _CLS *Class);
HWND FASTCALL UserGethWnd(HDC,PWNDOBJ*);
void FASTCALL DceFreeWindowDCE(PWND);
void FASTCALL DceFreeThreadDCE(PTHREADINFO);
VOID FASTCALL DceUpdateVisRgn(DCE *Dce, PWND Window, ULONG Flags);
VOID FASTCALL UserScreenDcOfCaller(HDC hdc, PWND Wnd);
DCE* FASTCALL DceGetDceFromDC(HDC hdc);

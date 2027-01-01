#pragma once

typedef struct _CVR // Tag Ussw
{
  WINDOWPOS   pos;
  LONG        xClientNew;
  LONG        yClientNew;
  LONG        cxClientNew;
  LONG        cyClientNew;
  RECT        rcBlt;
  LONG        dxBlt;
  LONG        dyBlt;
  UINT        fsRE;
  HRGN        hrgnVisOld;
  PTHREADINFO pti;
  HRGN        hrgnClip;
  HRGN        hrgnInterMonitor;
} CVR, *PCVR;

typedef struct _SMWP
{
  PROCMARKHEAD head; /* belongs to the process that began it */
  UINT bShellNotify:1;
  UINT bHandle:1;
  UINT bEnding:1;
  INT  ccvr;
  INT  ccvrAlloc;
  PCVR acvr;
  PPROCESSINFO ppiEnding; /* while bEnding: the process whose call walks the list. Only compared */
} SMWP, *PSMWP;

BOOLEAN UserDestroyDeferWindowPos(PVOID Object);

FORCEINLINE BOOL IntPtInWindow(PWND pwnd, INT x, INT y)
{
    if(!RECTL_bPointInRect(&pwnd->rcWindow, x, y))
    {
        return FALSE;
    }

    if(!pwnd->hrgnClip || pwnd->style & WS_MINIMIZE)
    {
        return TRUE;
    }

    return NtGdiPtInRegion(pwnd->hrgnClip, 
                           x - pwnd->rcWindow.left,
                           y - pwnd->rcWindow.top);
}

FORCEINLINE BOOL
IntEqualRect(RECTL *lprc1, RECTL *lprc2)
{
   if (lprc1 == NULL || lprc2 == NULL)
       return FALSE;

   return (lprc1->left  == lprc2->left)  && (lprc1->top    == lprc2->top) &&
          (lprc1->right == lprc2->right) && (lprc1->bottom == lprc2->bottom);
}

BOOL FASTCALL ActivateOtherWindowMin(PWND);
BOOL FASTCALL IntIsShellBarOrDesktop(_In_ PWND Wnd);
UINT FASTCALL co_WinPosArrangeIconicWindows(PWND parent);
BOOL FASTCALL IntGetClientOrigin(PWND Window, LPPOINT Point);
VOID FASTCALL WinPosInternalMoveWindow(PWND Window, INT MoveX, INT MoveY);

/* A window coordinate computed in 64 bits: one beyond the range of a LONG stays at that end of the range */
FORCEINLINE LONG
IntWindowCoord(LONGLONG Coord)
{
   return (LONG)max(min(Coord, (LONGLONG)MAXLONG), (LONGLONG)(LONG)MINLONG);
}
LRESULT FASTCALL co_WinPosGetNonClientSize(PWND Window, RECTL* WindowRect, RECTL* ClientRect);
UINT FASTCALL co_WinPosGetMinMaxInfo(PWND Window, POINT* MaxSize, POINT* MaxPos, POINT* MinTrack, POINT* MaxTrack);
UINT FASTCALL co_WinPosMinMaximize(PWND WindowObject, UINT ShowFlag, RECTL* NewPos);
/* What co_WinPosMinMaximize returns besides SetWindowPos flags, which end at the low word */
#define MINMAX_REFUSED        0x00010000 /* a minimized window answered FALSE to WM_QUERYOPEN */
#define MINMAX_OPENED_INSIDE  0x00020000 /* a minimized window was opened from inside one of the messages */
VOID FASTCALL co_WinPosRefitMaximized(PDESKTOP pdesk);
VOID FASTCALL co_WinPosRefitMaximizedWindow(PWND pwnd);
VOID FASTCALL co_WinPosRefitNormal(PDESKTOP pdesk, LONG OldCx, LONG OldCy, LONG NewCx, LONG NewCy);
VOID FASTCALL co_WinPosRefitNormalWindow(PWND pwnd);
BOOLEAN FASTCALL co_WinPosSetWindowPos(PWND Wnd, HWND WndInsertAfter, INT x, INT y, INT cx, INT cy, UINT flags);
BOOLEAN FASTCALL co_WinPosSetWindowPosEx(PWND Wnd, HWND WndInsertAfter, INT x, INT y, INT cx, INT cy, UINT flags, BOOL NoMessages);
VOID FASTCALL co_WinPosNoMessagesNotify(PWND Window, BOOL PointerCrossed);
BOOLEAN FASTCALL co_WinPosShowWindow(PWND Window, INT Cmd);
void FASTCALL co_WinPosSendSizeMove(PWND Window);
void FASTCALL co_WinPosSendSizeMoveEx(PWND Window, BOOL bCreate);
void FASTCALL co_WinPosSendNcCalcSizeStateChanged(PWND Window);
PWND APIENTRY co_WinPosWindowFromPoint(IN PWND ScopeWin, IN POINT *WinPoint, IN OUT USHORT* HitTest, IN BOOL Ignore, IN BOOL Routing);
VOID FASTCALL co_WinPosActivateOtherWindow(PWND);
PWND FASTCALL IntRealChildWindowFromPoint(PWND,LONG,LONG);
BOOL FASTCALL IntScreenToClient(PWND,LPPOINT);
BOOL FASTCALL IntClientToScreen(PWND,LPPOINT);
BOOL FASTCALL IntGetWindowRect(PWND,RECTL*);
BOOL UserHasWindowEdge(DWORD,DWORD);
VOID UserGetWindowBorders(DWORD,DWORD,SIZE*,BOOL);

UINT FASTCALL IntGetWindowSnapEdge(PWND Wnd);
VOID FASTCALL co_IntCalculateSnapPosition(PWND Wnd, UINT Edge, OUT RECT *Pos);
VOID FASTCALL co_IntSnapWindow(PWND Wnd, UINT Edge);
VOID FASTCALL co_IntWinArrowSnap(PWND Wnd, UINT vk, BOOL fShift);
VOID FASTCALL IntSetSnapEdge(PWND Wnd, UINT Edge);
VOID FASTCALL IntSetSnapInfo(PWND Wnd, UINT Edge, IN const RECT *Pos OPTIONAL);
#define GetSnapSetting(gspvmember) (IsSnapEnabled() ? (gspv.gspvmember) : 0)

FORCEINLINE BOOL
IsSnapEnabled(VOID)
{
    return g_bWindowSnapEnabled;
}

FORCEINLINE VOID
co_IntUnsnapWindow(PWND Wnd)
{
    co_IntSnapWindow(Wnd, HTNOWHERE);
}

FORCEINLINE BOOLEAN
IntIsWindowSnapped(PWND Wnd)
{
    return (Wnd->ExStyle2 & (WS_EX2_VERTICALLYMAXIMIZEDLEFT | WS_EX2_VERTICALLYMAXIMIZEDRIGHT)) != 0;
}

FORCEINLINE BOOLEAN
IntIsSnapAllowedForWindow(PWND Wnd)
{
    /* We want to forbid snapping operations on the TaskBar and on child windows.
     * We use a heuristic for detecting the TaskBar by its typical Style & ExStyle. */
    const UINT style = Wnd->style;
    const UINT tbws = WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    const UINT tbes = WS_EX_TOOLWINDOW;
    BOOLEAN istb = (style & tbws) == tbws && (Wnd->ExStyle & (tbes | WS_EX_APPWINDOW)) == tbes;
    BOOLEAN thickframe = (style & WS_THICKFRAME) && (style & (WS_DLGFRAME | WS_BORDER)) != WS_DLGFRAME;
    return thickframe && !(style & WS_CHILD) && !istb;
}

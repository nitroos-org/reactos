/*
 * PROJECT:         ReactOS Win32k subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/user/ntuser/windc.c
 * PURPOSE:         Window DC management
 * COPYRIGHT:       Copyright 2007 ReactOS Team
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserDce);

/* GLOBALS *******************************************************************/

/* NOTE: I think we should store this per window station (including GDI objects) */
/* Answer: No, use the DCE pMonitor to compare with! */

static LIST_ENTRY LEDce;
static INT DCECount = 0; // Count of DCE in system.

#define DCX_CACHECOMPAREMASK (DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN | \
                              DCX_NORESETATTRS | DCX_LOCKWINDOWUPDATE | \
                              DCX_LAYEREDWIN | DCX_CACHE | DCX_WINDOW | \
                              DCX_PARENTCLIP)

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDCEImpl(VOID)
{
    InitializeListHead(&LEDce);
    return STATUS_SUCCESS;
}

//
// This should be moved to dc.c or dcutil.c.
//
HDC FASTCALL
DceCreateDisplayDC(VOID)
{
  UNICODE_STRING DriverName = RTL_CONSTANT_STRING(L"DISPLAY");

  if (!co_IntGraphicsCheck(TRUE))
    KeBugCheckEx(VIDEO_DRIVER_INIT_FAILURE, 0, 0, 0, USER_VERSION);

  return IntGdiCreateDC(&DriverName, NULL, NULL, NULL, FALSE);
}

/* Returns the DCE pointer from the HDC handle */
DCE*
FASTCALL
DceGetDceFromDC(HDC hdc)
{
    PLIST_ENTRY ListEntry;
    DCE* dce;

    ListEntry = LEDce.Flink;
    while (ListEntry != &LEDce)
    {
        dce = CONTAINING_RECORD(ListEntry, DCE, List);
        ListEntry = ListEntry->Flink;
        if (dce->hDC == hdc)
            return dce;
    }

    return NULL;
}

static
PREGION FASTCALL
DceGetVisRgn(PWND Window, ULONG Flags, HWND hWndChild, ULONG CFlags, PWND Root)
{
    PREGION Rgn;

    if (Root)
        Rgn = VIS_ComputeVisibleRegionEx( Window,
                                          0 == (Flags & DCX_WINDOW),
                                          0 != (Flags & DCX_CLIPCHILDREN),
                                          0 != (Flags & DCX_CLIPSIBLINGS),
                                          Root);
    else
        Rgn = VIS_ComputeScreenDrawRegion( Window,
                                           0 == (Flags & DCX_WINDOW),
                                           0 != (Flags & DCX_CLIPCHILDREN),
                                           0 != (Flags & DCX_CLIPSIBLINGS));
    /* Caller expects a non-null region */
    if (!Rgn)
        Rgn = IntSysCreateRectpRgn(0, 0, 0, 0);
    return Rgn;
}

/* Of a WM_NCPAINT region: 0 for the whole window, else a checksum of its rectangles that is not 0 */
UINT
FASTCALL
UserNcPaintRgnSum(PWND Window, HRGN hRgn)
{
   PREGION Rgn;
   UINT Sum = 0;
   ULONG i;

   if (hRgn == NULL || hRgn == HRGN_WINDOW)
      return 0;

   Rgn = REGION_LockRgn(hRgn);
   if (!Rgn)
      return 1;

   if (Rgn->rdh.nCount != 1 ||
       Rgn->rdh.rcBound.left > Window->rcWindow.left || Rgn->rdh.rcBound.top > Window->rcWindow.top ||
       Rgn->rdh.rcBound.right < Window->rcWindow.right || Rgn->rdh.rcBound.bottom < Window->rcWindow.bottom)
   {
      for (i = 0; i < Rgn->rdh.nCount; i++)
      {
         Sum = Sum * 31 + Rgn->Buffer[i].left;
         Sum = Sum * 31 + Rgn->Buffer[i].top;
         Sum = Sum * 31 + Rgn->Buffer[i].right;
         Sum = Sum * 31 + Rgn->Buffer[i].bottom;
      }
      /* (WND keeps 16 bits) */
      Sum = ((Sum ^ (Sum >> 16)) & 0xFFFF) | 2;
   }
   REGION_UnlockRgn(Rgn);
   return Sum;
}

/*
 * DefWindowProc handles WM_NCPAINT: it draws the frame of Window in hRgn. It is the frame of the system when that is the
 * answer of the program to WM_NCPAINT, for all of the region that was sent. A program that leaves a part out, or that
 * takes WS_VISIBLE off for the call, draws a frame of its own.
 */
VOID
FASTCALL
UserNoteSystemFrame(PWND Window, HRGN hRgn)
{
   UINT Sum;

   if (!Window->InNcPaint || !(Window->style & WS_VISIBLE) ||
       Window->head.pti->ppi != PsGetCurrentProcessWin32Process())
   {
      return;
   }
   Window->NcPaintDefault = TRUE;

   Sum = UserNcPaintRgnSum(Window, hRgn);
   if (Sum == 0 || (Sum != 1 && Sum == Window->NcPaintRgnSum))
      UserSetSystemFrame(Window, TRUE);
}

/*
 * On Windows 10 the frame of a top-level window with a caption lies above what the program draws there through a window
 * DC, unless the program answers WM_NCPAINT without DefWindowProc or turned the non-client rendering off with
 * DwmSetWindowAttribute. SystemFrame is also not set for a window that the program gave a region: DefWindowProc does not
 * note its frame, and NtUserSetWindowRgn takes the bit off when it does not redraw. (A visual style gives windows a region
 * too, so hrgnClip does not tell.)
 * This is asked when the visible region of a DC is computed. A DC that the program holds follows a new SystemFrame at
 * once (UserSetSystemFrame), and other changes, such as a style from SetWindowLong, when its region is computed again.
 */
static BOOL
UserFrameStaysOnTop(PWND Window)
{
   return Window->SystemFrame &&
          (Window->style & (WS_CAPTION | WS_CHILD | WS_MINIMIZE)) == WS_CAPTION &&
          Window->spwndParent && UserIsDesktopWindow(Window->spwndParent) &&
          ((ULONG_PTR)UserGetProp(Window, AtomDwmNc, TRUE) & 3) != 1;
}

/* The window without its caption and its borders, in screen coordinates. A client area that lies there is in it. */
static PREGION
DceGetInsideOfFrame(PWND Window)
{
   RECTL rcInside = Window->rcWindow;
   PREGION Inside, Client;
   SIZE Borders;

   UserGetWindowBorders(Window->style, Window->ExStyle, &Borders, FALSE);
   RECTL_vInflateRect(&rcInside, -Borders.cx, -Borders.cy);
   rcInside.top += UserGetSystemMetrics((Window->ExStyle & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION);
   if (RECTL_bIsEmptyRect(&rcInside))
      RECTL_vSetEmptyRect(&rcInside);

   Inside = IntSysCreateRectpRgnIndirect(&rcInside);
   Client = IntSysCreateRectpRgnIndirect(&Window->rcClient);
   if (Inside && (!Client || IntGdiCombineRgn(Inside, Inside, Client, RGN_OR) == ERROR))
   {
      REGION_Delete(Inside);
      Inside = NULL;
   }
   if (Client)
      REGION_Delete(Client);
   return Inside;
}

/*
 * A mirror DC of Window, its visible region computed by DceGetVisRgn(Window, Flags): the bounds on the screen of the
 * top-level windows over Window's top-level window that the region leaves in, as VIS_ComputeScreenDrawRegion does
 * (see-through ones where they were not drawn, composed ones with WS_EX_TRANSPARENT; all, without sibling clipping).
 * Their pixels lie on the screen inside the region and are not the window's (the windows inside its top-level window
 * draw into the same surface). Empty when there are none.
 */
static VOID
DceMirrorForeign(PWND Window, ULONG Flags, RECTL *prcl)
{
   PWND Top, Sibling;
   PREGION Cover, Rest;
   RECTL rcLeft;
   BOOL ClipSiblings;

   RECTL_vSetEmptyRect(prcl);
   if (!Window || !Window->spwndParent)
      return;

   Top = Window;
   while (Top->spwndParent->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
      Top = Top->spwndParent;
   ClipSiblings = (Top->style & WS_CLIPSIBLINGS) || (Top == Window && (Flags & DCX_CLIPSIBLINGS));
   for (Sibling = Top->spwndParent->spwndChild; Sibling && Sibling != Top; Sibling = Sibling->spwndNext)
   {
      if (!(Sibling->style & WS_VISIBLE) || UserIsLayeredUnset(Sibling))
         continue;
      if (ClipSiblings && !UserRedirIsSeeThrough(Sibling) && !UserRedirScreenDrawsBelow(Sibling))
         continue;
      rcLeft = Sibling->rcWindow;
      if (ClipSiblings && !UserRedirScreenDrawsBelow(Sibling) && (Cover = UserRedirCoverRgn(Sibling)) != NULL)
      {
         Rest =IntSysCreateRectpRgnIndirect(&Sibling->rcWindow);
         if (Rest)
         {
            INT Kind = IntGdiCombineRgn(Rest, Rest, Cover, RGN_DIFF);

            if (Kind == NULLREGION)
               RECTL_vSetEmptyRect(&rcLeft);
            else if (Kind != ERROR)
               REGION_GetRgnBox(Rest, &rcLeft);
            REGION_Delete(Rest);
         }
         REGION_Delete(Cover);
      }
      RECTL_bUnionRect(prcl, prcl, &rcLeft);
   }

   if (!RECTL_bIntersectRect(prcl, prcl, (const RECTL *)&Window->rcWindow))
      RECTL_vSetEmptyRect(prcl);
}

PDCE FASTCALL
DceAllocDCE(PWND Window OPTIONAL, DCE_TYPE Type)
{
  PDCE pDce;

  pDce = ExAllocatePoolWithTag(PagedPool, sizeof(DCE), USERTAG_DCE);
  if(!pDce)
        return NULL;

  pDce->hDC = DceCreateDisplayDC();
  if (!pDce->hDC)
  {
      ExFreePoolWithTag(pDce, USERTAG_DCE);
      return NULL;
  }
  DCECount++;
  TRACE("Alloc DCE's! %d\n",DCECount);
  pDce->hwndCurrent = (Window ? UserHMGetHandle(Window) : NULL);
  pDce->pwndOrg  = Window;
  pDce->pwndClip = Window;
  pDce->hrgnClip = NULL;
  pDce->hrgnClipPublic = NULL;
  pDce->hrgnSavedVis = NULL;
  pDce->ppiOwner = NULL;
  pDce->bGlass = FALSE;
  pDce->pRedir = NULL;
  pDce->pRedirLow = NULL;
  pDce->RedirFlags = 0;
  pDce->pclsClassDC = NULL;

  InsertTailList(&LEDce, &pDce->List);

  DCU_SetDcUndeletable(pDce->hDC);

  if (Type == DCE_WINDOW_DC || Type == DCE_CLASS_DC) // Window DCE have ownership.
  {
     pDce->ptiOwner = GetW32ThreadInfo();
  }
  else
  {
     TRACE("FREE DCATTR!!!! NOT DCE_WINDOW_DC!!!!! hDC-> %p\n", pDce->hDC);
     GreSetDCOwner(pDce->hDC, GDI_OBJ_HMGR_NONE);
     pDce->ptiOwner = NULL;
  }

  if (Type == DCE_CACHE_DC)
  {
     pDce->DCXFlags = DCX_CACHE | DCX_DCEEMPTY;
  }
  else
  {
     pDce->DCXFlags = DCX_DCEBUSY;
     if (Window)
     {
        if (Type == DCE_WINDOW_DC)
        {
          if (Window->style & WS_CLIPCHILDREN) pDce->DCXFlags |= DCX_CLIPCHILDREN;
          if (Window->style & WS_CLIPSIBLINGS) pDce->DCXFlags |= DCX_CLIPSIBLINGS;
        }
     }
  }
  return(pDce);
}

static VOID APIENTRY
DceSetDrawable( PWND Window OPTIONAL,
                HDC hDC,
                ULONG Flags,
                BOOL SetClipOrigin,
                PWND Root OPTIONAL)
{
  RECTL rect = {0,0,0,0};

  if (Window)
  {
      if (Flags & DCX_WINDOW)
      {
         rect = Window->rcWindow;
      }
      else
      {
         rect = Window->rcClient;
      }
  }

  /* A redirected window draws into its top-level window's surface, in window coordinates */
  if (Root)
      RECTL_vOffsetRect(&rect, -Root->rcWindow.left, -Root->rcWindow.top);

  /* Set DC Origin and Window Rectangle; and the desktop the DC is got for (the window's, for the desktop DC the thread's) */
  GreSetDCOrg( hDC, rect.left, rect.top, &rect,
               UserDesktopScreenId(Window ? Window->head.rpdesk : GetW32ThreadInfo()->rpdesk));

  /* And where that surface is on the screen (GetRandomRgn SYSRGN) */
  if (Root)
      GreRedirSetScreenOrg(hDC, Root->rcWindow.left, Root->rcWindow.top);
}


static VOID FASTCALL
DceDeleteClipRgn(DCE* Dce)
{
   Dce->DCXFlags &= ~(DCX_EXCLUDERGN | DCX_INTERSECTRGN);

   if (Dce->DCXFlags & DCX_KEEPCLIPRGN )
   {
      Dce->DCXFlags &= ~DCX_KEEPCLIPRGN;
   }
   else if (Dce->hrgnClip != NULL)
   {
      GreDeleteObject(Dce->hrgnClip);
   }

   Dce->hrgnClip = NULL;

   /* Make it dirty so that the vis rgn gets recomputed next time */
   Dce->DCXFlags |= DCX_DCEDIRTY;
   IntGdiSetHookFlags(Dce->hDC, DCHF_INVALIDATEVISRGN);
}

/* The region that clips a DC, to make its visible region. The DC of a paint in progress
 * holds the update region of its window, which belongs to the process that paints, and
 * REGION_LockRgn cannot reach it from the process of a window that moved. Such a region is
 * read as it is in the kernel: its attributes are in the other process, and are not touched.
 * The update region is not changed by the application. */
static PREGION
DceLockClipRgn(HRGN hrgn, PBOOL pbForeign)
{
   PREGION prgn = REGION_LockRgn(hrgn);

   *pbForeign = FALSE;
   if (prgn == NULL)
   {
      prgn = (PREGION)GDIOBJ_LockObjectEx(hrgn, GDIObjType_RGN_TYPE, GDIOBJFLAG_IGNOREPID);
      *pbForeign = (prgn != NULL);
   }
   return prgn;
}

static VOID
DceUnlockClipRgn(PREGION prgn, BOOL bForeign)
{
   if (bForeign)
      GDIOBJ_vUnlockObject(&prgn->BaseObject);
   else
      REGION_UnlockRgn(prgn);
}

/*
 * Level 2: the content of an UpdateLayeredWindow window is what it gave. GDI drawing through a DC that is bound to its
 * surface or mirrors into it shows nothing. The DCE holds no reference to the record it mirrors into: that one is looked
 * at only when it is the record the window has.
 */
static BOOL
DceDrawsNothing(PDCE Dce, PWND Window)
{
   PWND Top = Window;

   if (UserRedirIsUlw(Dce->pRedir))
      return TRUE;
   if (!Dce->pRedirLow || !Window)
      return FALSE;
   while (Top->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
      Top = Top->spwndParent;
   return UserRedirFind(Top) == Dce->pRedirLow && UserRedirIsUlw(Dce->pRedirLow);
}

VOID
FASTCALL
DceUpdateVisRgn(DCE *Dce, PWND Window, ULONG Flags)
{
   PREGION RgnVisible = NULL;
   ULONG DcxFlags;
   PWND DesktopWindow = NULL;
   PWND Root = Dce->pRedir ? UserRedirWindow(Dce->pRedir) : NULL;
   PWND VisWindow = NULL;
   ULONG VisFlags = 0;
   RECTL rclForeign;

   if (Flags & DCX_PARENTCLIP)
   {
      PWND Parent;

      Parent = Window->spwndParent;
      if (!Parent)
      {
         RgnVisible = NULL;
         goto noparent;
      }

      /* A window hidden through SetWindowPos/ShowWindow: its parent-clip DC draws nothing */
      if (!(Window->style & WS_VISIBLE) && (Window->state2 & WNDS2_HIDDENBYSWP))
      {
         RgnVisible = IntSysCreateRectpRgn(0, 0, 0, 0);
         goto noparent;
      }

      if (Parent->style & WS_CLIPSIBLINGS)
      {
         DcxFlags = DCX_CLIPSIBLINGS |
                    (Flags & ~(DCX_CLIPCHILDREN | DCX_WINDOW));
      }
      else
      {
         DcxFlags = Flags & ~(DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN | DCX_WINDOW);
      }
      RgnVisible = DceGetVisRgn(Parent, DcxFlags, UserHMGetHandle(Window), Flags, Root);
      VisWindow = Parent;
      VisFlags = DcxFlags;
   }
   else if (Window == NULL)
   {
      DesktopWindow = UserGetWindowObject(IntGetDesktopWindow());
      if (NULL != DesktopWindow)
      {
         RgnVisible = IntSysCreateRectpRgnIndirect(&DesktopWindow->rcWindow);
      }
      else
      {
         RgnVisible = NULL;
      }
   }
   else
   {
      RgnVisible = DceGetVisRgn(Window, Flags, 0, 0, Root);
      VisWindow = Window;
      VisFlags = Flags;
   }

noparent:
   if (Flags & DCX_INTERSECTRGN)
   {
      PREGION RgnClip = NULL;
      BOOL bForeign = FALSE;

      if (Dce->hrgnClip != NULL)
          RgnClip = DceLockClipRgn(Dce->hrgnClip, &bForeign);

      if (RgnClip)
      {
         IntGdiCombineRgn(RgnVisible, RgnVisible, RgnClip, RGN_AND);
         DceUnlockClipRgn(RgnClip, bForeign);
      }
      else
      {
         if (RgnVisible != NULL)
         {
            REGION_Delete(RgnVisible);
         }
         RgnVisible = IntSysCreateRectpRgn(0, 0, 0, 0);
      }
   }
   else if ((Flags & DCX_EXCLUDERGN) && Dce->hrgnClip != NULL)
   {
       BOOL bForeign;
       PREGION RgnClip = DceLockClipRgn(Dce->hrgnClip, &bForeign);
       if (RgnClip)
       {
           IntGdiCombineRgn(RgnVisible, RgnVisible, RgnClip, RGN_DIFF);
           DceUnlockClipRgn(RgnClip, bForeign);
       }
   }

   /* Clip regions are in screen coordinates; the DC of a redirected window draws in its surface's */
   if (Root && RgnVisible)
      REGION_bOffsetRgn(RgnVisible, -Root->rcWindow.left, -Root->rcWindow.top);

   Dce->RedirFlags &= ~DCE_REDIR_NOTHING;
   if (DceDrawsNothing(Dce, Window))
   {
      if (RgnVisible)
         REGION_Delete(RgnVisible);
      RgnVisible = IntSysCreateRectpRgn(0, 0, 0, 0);
      Dce->RedirFlags |= DCE_REDIR_NOTHING;
   }

   /* A failed allocation must not select the whole surface: select the empty default region */
   if (!RgnVisible && (Window || DesktopWindow))
      RgnVisible = prgnDefault;

   Dce->DCXFlags &= ~DCX_DCEDIRTY;
   GdiSelectVisRgn(Dce->hDC, RgnVisible);
   if ((Flags & DCX_CLIPFRAME) && Window && UserFrameStaysOnTop(Window))
   {
      PREGION RgnInside = DceGetInsideOfFrame(Window);

      if (RgnInside)
      {
         if (Root)
            REGION_bOffsetRgn(RgnInside, -Root->rcWindow.left, -Root->rcWindow.top);
         GdiSelectDrawRgn(Dce->hDC, RgnInside);
         REGION_Delete(RgnInside);
      }
   }
   /* A DC that mirrors into its window's surface: what of the region shows other top-level windows (GreRedirMirrorDrawn) */
   if (Dce->pRedirLow)
   {
      DceMirrorForeign(VisWindow, VisFlags, &rclForeign);
      GreRedirSetMirrorForeign(Dce->hDC, &rclForeign);
   }
   /* Tell GDI driver */
   if (Window)
       IntEngWindowChanged(Window, WOC_RGN_CLIENT);

   if (RgnVisible != NULL)
   {
      REGION_Delete(RgnVisible);
   }
}

/* Whether the frame of Window is the system's. The window DCs that the program holds follow the change at once. */
VOID
FASTCALL
UserSetSystemFrame(PWND Window, BOOL SystemFrame)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;

   if (Window->SystemFrame == !!SystemFrame)
      return;
   Window->SystemFrame = !!SystemFrame;

   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; ListEntry = ListEntry->Flink)
   {
      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      if (Dce->pwndOrg != Window ||
          (Dce->DCXFlags & (DCX_CLIPFRAME | DCX_DCEBUSY | DCX_DCEEMPTY | DCX_INDESTROY)) != (DCX_CLIPFRAME | DCX_DCEBUSY))
      {
         continue;
      }
      /* One that waits for its surface gets its region together with it, or draws nothing */
      if (Dce->RedirFlags & (DCE_REDIR_VISSTALE | DCE_REDIR_RETRY))
         continue;
      DceUpdateVisRgn(Dce, Window, Dce->DCXFlags);
   }
}

/*
 * Binds the DCE's DC to a redirection record (its window's surface) or, with NULL, back to the screen.
 * FALSE: the DC is held by another process for now; the DCE keeps its binding and its reference to the
 * record (DCE_REDIR_RETRY), and is bound again at its next GetDC, release or move. A record is never
 * released while a DC may still draw into it.
 */
static VOID
DceRedirSetRetry(PDCE Dce, BOOL bRetry)
{
   if (bRetry && !(Dce->RedirFlags & DCE_REDIR_RETRY))
   {
      Dce->RedirFlags |= DCE_REDIR_RETRY;
      UserRedirRetryCount(1);
   }
   else if (!bRetry && (Dce->RedirFlags & DCE_REDIR_RETRY))
   {
      Dce->RedirFlags &= ~(DCE_REDIR_RETRY | DCE_REDIR_TRIED);
      UserRedirRetryCount(-1);
   }
}

/* A DC in use that draws on the screen again: its screen origin, also when another process owns it */
static VOID
DceRedirSetScreenDrawable(PDCE Dce)
{
   RECTL rect = (Dce->DCXFlags & DCX_WINDOW) ? Dce->pwndOrg->rcWindow : Dce->pwndOrg->rcClient;

   GreRedirSetDCOrg(Dce->hDC, rect.left, rect.top, &rect);
}

static BOOL
DceRedirBind(PDCE Dce, PVOID pRedir)
{
   PVOID pvOld;
   ULONG Status;

   if (Dce->pRedir == pRedir && !(Dce->RedirFlags & DCE_REDIR_RETRY))
      return TRUE;
   Status = GreRedirBindDC(Dce->hDC, pRedir, pRedir ? UserRedirSurface(pRedir) : NULL, &pvOld);
   /* A DC that is gone draws nothing: unbinding it is done */
   if (Status == REDIRBIND_GONE && !pRedir)
      Status = REDIRBIND_OK;
   if (Status != REDIRBIND_OK)
   {
      /* Tried again at its next GetDC, release or move, and from the frame timer */
      DceRedirSetRetry(Dce, TRUE);
      return FALSE;
   }
   DceRedirSetRetry(Dce, FALSE);
   /* A DC bound to a surface does not mirror (GreRedirBindDC ended that binding) */
   if (pRedir)
      Dce->pRedirLow = NULL;
   if (Dce->pRedir != pRedir)
   {
      if (pRedir)
         UserRedirAddRef(pRedir);
      if (Dce->pRedir)
         UserRedirRelease(Dce->pRedir);
      Dce->pRedir = pRedir;
      /* Its visible region and origin were for the other binding */
      Dce->RedirFlags |= DCE_REDIR_VISSTALE;
   }
   return TRUE;
}

/*
 * The DC of a thread of a lower integrity level than its window's process stays a screen DC; bound to the window's
 * record (pRedir, NULL to end it) it copies what its primitives draw into the window's surface (redirgdi.c
 * GreRedirMirrorDrawn). The DC holds the reference to the record, the DCE only remembers which one it is. FALSE: the DC
 * is held by another process for now (or is bound to a surface): nothing changed.
 */
static BOOL
DceRedirBindLow(PDCE Dce, PVOID pRedir)
{
   LONG x = 0, y = 0;
   ULONG Status;

   if (!pRedir && !Dce->pRedirLow)
      return TRUE;
   if (pRedir)
   {
      PWND Root = UserRedirWindow(pRedir);

      if (!Root)
         return FALSE;
      x = Root->rcWindow.left;
      y = Root->rcWindow.top;
   }
   Status = GreRedirBindLowDC(Dce->hDC, pRedir, x, y);
   /* A DC that is gone mirrors nothing */
   if (Status == REDIRBIND_GONE && !pRedir)
      Status = REDIRBIND_OK;
   if (Status != REDIRBIND_OK)
      return FALSE;
   Dce->pRedirLow = pRedir;
   /* Its visible region was empty for the record it mirrored into */
   if (Dce->RedirFlags & DCE_REDIR_NOTHING)
      Dce->RedirFlags |= DCE_REDIR_VISSTALE;
   return TRUE;
}

/*
 * A record was made for the top-level window Root: the DCs that threads of a lower level hold of it or of its children
 * (taken while it had no surface: hidden, not painted yet) mirror into it from now on. FALSE: one could not be bound.
 */
BOOL
FASTCALL
DceRedirAttachLow(PVOID pRedir, PWND Root)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;
   BOOL bRet = TRUE;

   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; ListEntry = ListEntry->Flink)
   {
      PWND Top;

      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      if (!(Dce->RedirFlags & DCE_REDIR_LOWER) || Dce->pRedirLow || Dce->pRedir ||
          (Dce->DCXFlags & (DCX_DCEEMPTY | DCX_INDESTROY)) || !Dce->pwndOrg)
      {
         continue;
      }
      Top = Dce->pwndOrg;
      while (Top->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
         Top = Top->spwndParent;
      if (Top != Root)
         continue;
      if (!DceRedirBindLow(Dce, pRedir))
         bRet = FALSE;
   }
   return bRet;
}

/*
 * The record a DC that is held (an own DC, or a cache or window DC got and not released yet) draws into when it is not
 * bound: the record its window's top-level window has, when UserGetDCEx would bind the DC to it for the thread that holds
 * it (UserRedirRootFor, UserRedirMayReachFrom). NULL for a DC not in use, a class DC (set up for the window of its last
 * GetDC, which the DCE does not keep: bound at its next GetDC), a DC that mirrors or that a thread of a lower level holds,
 * and a DC of a window being destroyed.
 */
static PVOID
DceRedirHeldRecord(PDCE Dce)
{
   PWND Root;
   PVOID pRedir;

   if ((Dce->DCXFlags & (DCX_DCEBUSY | DCX_DCEEMPTY | DCX_INDESTROY)) != DCX_DCEBUSY || !Dce->pwndOrg ||
       !Dce->ptiOwner || Dce->pclsClassDC || Dce->pRedirLow || (Dce->RedirFlags & DCE_REDIR_LOWER) ||
       (Dce->pwndOrg->state & WNDS_DESTROYED) || (Dce->pwndOrg->state2 & WNDS2_INDESTROY))
   {
      return NULL;
   }
   Root = UserRedirRootFor(Dce->pwndOrg);
   pRedir = UserRedirFind(Root);
   if (!pRedir || !UserRedirMayReachFrom(Dce->ptiOwner, Root))
      return NULL;
   return pRedir;
}

/*
 * Binds a held DC to pRedir, the record of its window's top-level window, and sets it up as UserGetDCEx does: its origin
 * in the surface, where the surface is on the screen, its visible region. The holder may be another process, drawing:
 * the DC stays locked for all of it, so nothing is drawn into the surface with the screen's origin or region. When it
 * cannot be locked now it is tried again (DCE_REDIR_ATTACH: the frame timer, a move of a window).
 */
static VOID
DceRedirAttachOne(PDCE Dce, PVOID pRedir)
{
   PWND Root = UserRedirWindow(pRedir);
   PWND Wnd = Dce->pwndOrg;
   RECTL rect;
   PDC dc;

   dc = DC_LockDcAnyOwner(Dce->hDC);
   if (!dc)
   {
      if (GreIsHandleValidAnyOwner(Dce->hDC))
      {
         Dce->RedirFlags |= DCE_REDIR_ATTACH;
         DceRedirSetRetry(Dce, TRUE);
      }
      return;
   }
   Dce->RedirFlags &= ~DCE_REDIR_ATTACH;
   /* Locked here, it fails only for a DC that is gone (DceRedirBind leaves that to the frame timer) */
   if (DceRedirBind(Dce, pRedir))
   {
      rect = (Dce->DCXFlags & DCX_WINDOW) ? Wnd->rcWindow : Wnd->rcClient;
      RECTL_vOffsetRect(&rect, -Root->rcWindow.left, -Root->rcWindow.top);
      GreRedirSetDCOrg(Dce->hDC, rect.left, rect.top, &rect);
      GreRedirSetScreenOrg(Dce->hDC, Root->rcWindow.left, Root->rcWindow.top);
      DceUpdateVisRgn(Dce, Wnd, Dce->DCXFlags);
      Dce->RedirFlags &= ~DCE_REDIR_VISSTALE;
   }
   DC_UnlockDc(dc);
}

/* A held DC that could not be bound when its window's top-level window got its record: bound now, if it still should be */
static VOID
DceRedirAttachPending(PDCE Dce)
{
   PVOID pRedir = Dce->pRedir ? NULL : DceRedirHeldRecord(Dce);

   if (pRedir)
   {
      DceRedirAttachOne(Dce, pRedir);
      return;
   }
   /* Released, bound by a GetDC, or the window let go of its surface meanwhile */
   Dce->RedirFlags &= ~DCE_REDIR_ATTACH;
   if (!Dce->pRedir)
      DceRedirSetRetry(Dce, FALSE);
}

/*
 * A record was made for a top-level window: the DCs that are held of it and of its windows from before (an own DC
 * taken while it was hidden, which its program keeps drawing with and never gets again) draw into its surface from now
 * on, as if got now. A DC that is not in use is bound at its next GetDC.
 */
VOID
FASTCALL
DceRedirAttachHeld(PVOID pRedir)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;

   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; ListEntry = ListEntry->Flink)
   {
      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      if (Dce->pRedir || !Dce->pwndOrg || DceRedirHeldRecord(Dce) != pRedir)
         continue;
      DceRedirAttachOne(Dce, pRedir);
   }
}

/* The record's window lets go of its surface: every DC on it draws on the screen again */
VOID
FASTCALL
DceRedirUnbindAll(PVOID pRedir)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;

   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; )
   {
      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      ListEntry = ListEntry->Flink;
      /* A DC that mirrors into it stops (one that cannot be changed now keeps the record alive and is changed at its next GetDC) */
      if (Dce->pRedirLow == pRedir && DceRedirBindLow(Dce, NULL) && (Dce->RedirFlags & DCE_REDIR_VISSTALE) &&
          (Dce->DCXFlags & DCX_DCEBUSY) && Dce->pwndOrg)
      {
         DceUpdateVisRgn(Dce, Dce->pwndOrg, Dce->DCXFlags);
         Dce->RedirFlags &= ~DCE_REDIR_VISSTALE;
      }
      if (Dce->pRedir != pRedir)
         continue;
      if (!DceRedirBind(Dce, NULL))
         continue;
      /* A DC in use keeps drawing: its screen origin and visible region now (the others at their next GetDC) */
      if ((Dce->DCXFlags & DCX_DCEBUSY) && Dce->pwndOrg)
      {
         DceRedirSetScreenDrawable(Dce);
         DceUpdateVisRgn(Dce, Dce->pwndOrg, Dce->DCXFlags);
         Dce->RedirFlags &= ~DCE_REDIR_VISSTALE;
      }
   }
}

/* The record has a new surface (the window was resized): every DC on it moves there, or keeps the old one until it can */
VOID
FASTCALL
DceRedirRebindAll(PVOID pRedir, PSURFACE psurf)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;
   PVOID pvOld;

   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; )
   {
      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      ListEntry = ListEntry->Flink;
      if (Dce->pRedir != pRedir)
         continue;
      DceRedirSetRetry(Dce, GreRedirBindDC(Dce->hDC, pRedir, psurf, &pvOld) != REDIRBIND_OK);
   }
}

/*
 * The frame timer: DCs whose binding could not be changed are tried again. Each try of a DC that is still
 * busy waits a little (GDIOBJ_LockObjectEx) with the USER lock held, so a pass tries at most *plBudget of
 * them, round robin (DCE_REDIR_TRIED): the others get their turn at the next tick.
 */
VOID
FASTCALL
DceRedirRetryAll(_Inout_ PLONG plBudget)
{
   PLIST_ENTRY ListEntry;
   PDCE Dce;
   PVOID Target;
   ULONG Round;

   for (Round = 0; Round < 2; Round++)
   {
      if (Round)
      {
         /* Every DC waiting had its turn in this round: a new round with what is left of the budget */
         for (ListEntry = LEDce.Flink; ListEntry != &LEDce; ListEntry = ListEntry->Flink)
            CONTAINING_RECORD(ListEntry, DCE, List)->RedirFlags &= ~DCE_REDIR_TRIED;
      }
      for (ListEntry = LEDce.Flink; ListEntry != &LEDce; )
      {
         Dce = CONTAINING_RECORD(ListEntry, DCE, List);
         ListEntry = ListEntry->Flink;
         if (!(Dce->RedirFlags & DCE_REDIR_RETRY) || (Dce->RedirFlags & DCE_REDIR_TRIED))
            continue;
         if (*plBudget <= 0)
            return;
         (*plBudget)--;
         Dce->RedirFlags |= DCE_REDIR_TRIED;
         /* A held DC to be bound to the record its window's top-level window got */
         if (Dce->RedirFlags & DCE_REDIR_ATTACH)
         {
            DceRedirAttachPending(Dce);
            continue;
         }
         /* Its record if the window still has it (a new surface after a resize), else the screen */
         Target = (Dce->pRedir && UserRedirWindow(Dce->pRedir)) ? Dce->pRedir : NULL;
         if (DceRedirBind(Dce, Target) && !Dce->pRedir && (Dce->DCXFlags & DCX_DCEBUSY) && Dce->pwndOrg)
         {
            DceRedirSetScreenDrawable(Dce);
            DceUpdateVisRgn(Dce, Dce->pwndOrg, Dce->DCXFlags);
            Dce->RedirFlags &= ~DCE_REDIR_VISSTALE;
         }
      }
   }
}

static INT FASTCALL
DceReleaseDC(DCE* dce, BOOL EndPaint)
{
   if (DCX_DCEBUSY != (dce->DCXFlags & (DCX_INDESTROY | DCX_DCEEMPTY | DCX_DCEBUSY)))
   {
      return 0;
   }

   /* What a redirected window drew goes to the screen now; a cache DC lets go of its surface */
   if (dce->pRedir)
   {
      UserRedirReleased(dce->pRedir, (dce->RedirFlags & DCE_REDIR_SCROLLED) != 0);
      if (dce->DCXFlags & DCX_CACHE)
         DceRedirBind(dce, NULL);
   }
   dce->RedirFlags &= ~DCE_REDIR_SCROLLED;
   /* A cache DC that mirrored lets go of its window's surface too, and is a plain DC the next time */
   if (dce->DCXFlags & DCX_CACHE)
   {
      if (dce->pRedirLow)
         DceRedirBindLow(dce, NULL);
      dce->RedirFlags &= ~(DCE_REDIR_LOWER | DCE_REDIR_ATTACH);
   }

   /* The clip region (the update region of a paint) goes first: the visible region restored below must not keep
    * it, or what the owner draws through a held CS_OWNDC / CS_CLASSDC DC after a paint reaches only the part
    * that was invalid (a window that grew, a part that was painted) */
   if ((dce->DCXFlags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN)) &&
         ((dce->DCXFlags & DCX_CACHE) || EndPaint))
   {
      DceDeleteClipRgn(dce);
   }

   /* Restore previous visible region. A cache DC whose window went while another
      process held it (DceFreeWindowDCE) has no window left to take it from, and its
      flags may still ask for the parent's (DCX_PARENTCLIP); the DC is released below. */
   if (EndPaint && dce->pwndOrg)
   {
      DceUpdateVisRgn(dce, dce->pwndOrg, dce->DCXFlags);
   }

   if (dce->DCXFlags & DCX_CACHE)
   {
      if (!(dce->DCXFlags & DCX_NORESETATTRS))
      {
         // Clean the DC
         if (!IntGdiCleanDC(dce->hDC)) return 0;

         if (dce->DCXFlags & DCX_DCEDIRTY)
         {
           /* Don't keep around invalidated entries
            * because SetDCState() disables hVisRgn updates
            * by removing dirty bit. */
           dce->hwndCurrent = 0;
           dce->pwndOrg  = NULL;
           dce->pwndClip = NULL;
           dce->DCXFlags &= DCX_CACHE;
           dce->DCXFlags |= DCX_DCEEMPTY;
         }
      }
      dce->DCXFlags &= ~DCX_DCEBUSY;
      TRACE("Exit!!!!! DCX_CACHE!!!!!!   hDC-> %p \n", dce->hDC);
      if (!GreSetDCOwner(dce->hDC, GDI_OBJ_HMGR_NONE))
         return 0;
      dce->ptiOwner = NULL; // Reset ownership.
      dce->ppiOwner = NULL;

#if 0 // Need to research and fix before this is a "growing" issue.
      if (++DCECache > 32)
      {
         ListEntry = LEDce.Flink;
         while (ListEntry != &LEDce)
         {
            pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
            ListEntry = ListEntry->Flink;
            if (!(pDCE->DCXFlags & DCX_DCEBUSY))
            {  /* Free the unused cache DCEs. */
               DceFreeDCE(pDCE, TRUE);
            }
         }
      }
#endif
   }
   return 1; // Released!
}


/*
 * Window handles are not checked against the caller's desktop: a program can ask for the DC of a window of the desktop that
 * has the input. The screen such a DC reaches is the screen of the caller's own desktop, not of the window's (user-mode
 * entry points only: the system itself paints windows of other desktops, e.g. when it switches to them).
 */
VOID FASTCALL
UserScreenDcOfCaller(HDC hdc, PWND Wnd)
{
    PTHREADINFO pti = GetW32ThreadInfo();

    if (hdc && Wnd && Wnd->head.rpdesk != pti->rpdesk)
        GreSetDCScreenDesk(hdc, UserDesktopScreenId(pti->rpdesk));
}

/*
 * A window marked as glass (HWNDPARAM_ROUTINE_ROS_SETGLASS): its DC blends 32 bpp DIB copies with alpha, or the strip
 * of it that is glass. pdc is the locked DC of Dce, or NULL when it is not locked yet. Called when the DC is taken and
 * when the window or its top-level window moved or changed its size, so that the rectangle of the strip is current.
 */
static VOID
DceUpdateGlass(PDCE Dce, PWND Wnd OPTIONAL, PDC pdc OPTIONAL)
{
   PWND GlassWnd = Wnd;
   HANDLE hGlass = Wnd ? UserGetProp(Wnd, gpsi->atomFrostedWindowProp, TRUE) : NULL;
   BOOL bGlass;

   /*
    * A child window that draws over the strip of its top-level window's frame (the ribbon of a program that
    * extends the frame into the client area): the strip is glass for it too, it is one surface.
    */
   if (!hGlass && Wnd && (Wnd->style & WS_CHILD))
   {
      PWND Top = Wnd;

      while (Top->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
         Top = Top->spwndParent;
      if (Top != Wnd && Top->head.pti->ppi == Wnd->head.pti->ppi)
      {
         HANDLE hTop = UserGetProp(Top, gpsi->atomFrostedWindowProp, TRUE);

         if (hTop != NULL && hTop != (HANDLE)1)
         {
            hGlass = hTop;
            GlassWnd = Top;
         }
      }
   }
   bGlass = hGlass != NULL;

   if (bGlass || Dce->bGlass)
   {
      PDC pdcGlass = pdc ? pdc : DC_LockDc(Dce->hDC);

      if (pdcGlass)
      {
         pdcGlass->hwndGlass = bGlass ? UserHMGetHandle(GlassWnd) : NULL;
         pdcGlass->bGlassStrip = FALSE;
         if (bGlass)
         {
            pdcGlass->rclGlass = *(PRECTL)&GlassWnd->rcWindow;
            if (hGlass != (HANDLE)1)
            {
               /* The top strip of the client area, over a backdrop of one colour (glassblt.c) */
               LONG cy = (LONG)min((ULONG_PTR)hGlass - 1, (ULONG_PTR)0x7FFF);

               pdcGlass->bGlassStrip = TRUE;
               pdcGlass->rclGlass.left = max(GlassWnd->rcClient.left, GlassWnd->rcWindow.left);
               pdcGlass->rclGlass.right = min(GlassWnd->rcClient.right, GlassWnd->rcWindow.right);
               pdcGlass->rclGlass.top = max(GlassWnd->rcClient.top, GlassWnd->rcWindow.top);
               /* cy is at most 0x7FFF (simplecall.c): the sum cannot overflow unless the window is at the very edge */
               pdcGlass->rclGlass.bottom = (GlassWnd->rcClient.top > MAXLONG - cy) ? GlassWnd->rcClient.bottom :
                                           min(GlassWnd->rcClient.top + cy, GlassWnd->rcClient.bottom);
               if (pdcGlass->rclGlass.right <= pdcGlass->rclGlass.left ||
                   pdcGlass->rclGlass.bottom <= pdcGlass->rclGlass.top ||
                   (GlassWnd != Wnd &&
                    (Wnd->rcWindow.bottom <= pdcGlass->rclGlass.top || Wnd->rcWindow.top >= pdcGlass->rclGlass.bottom)))
                  pdcGlass->hwndGlass = NULL;
            }
         }
         if (!pdc)
            DC_UnlockDc(pdcGlass);
      }
      Dce->bGlass = bGlass;
   }
}

HDC FASTCALL
UserGetDCEx(PWND Wnd OPTIONAL, HANDLE ClipRegion, ULONG Flags)
{
   PWND Parent;
   ULONG DcxFlags;
   DCE* Dce = NULL;
   BOOL UpdateClipOrigin = FALSE;
   BOOL bUpdateVisRgn = TRUE;
   BOOL bRedirLost = FALSE;
   HDC hDC = NULL;
   PPROCESSINFO ppi;
   PLIST_ENTRY ListEntry;

   /* Saved bits of popups (spb.c): the desktop DC reaches the screen without the clipping of the popup */
   if (gSpbCount != 0 && Wnd == NULL)
      UserSpbNoteDC(Wnd);

   if (NULL == Wnd)
   {
      Flags &= ~DCX_USESTYLE;
      Flags |= DCX_CACHE;
   }

   if (Flags & DCX_PARENTCLIP) Flags |= DCX_CACHE;

   // When GetDC is called with hWnd nz, DCX_CACHE & _WINDOW are clear w _USESTYLE set.
   if (Flags & DCX_USESTYLE)
   {
      Flags &= ~(DCX_CLIPCHILDREN | DCX_CLIPSIBLINGS | DCX_PARENTCLIP);
      if (!(Flags & DCX_WINDOW)) // Not window rectangle
      {
         if (Wnd->pcls->style & CS_PARENTDC)
         {
            Flags |= DCX_PARENTCLIP;
         }

         if (!(Flags & DCX_CACHE) && // Not on the cheap wine list.
             !(Wnd->pcls->style & CS_OWNDC) )
         {
            if (!(Wnd->pcls->style & CS_CLASSDC))
            // The window is not POWNED or has any CLASS, so we are looking for cheap wine.
               Flags |= DCX_CACHE;
            else
            {
               /*
                * The class DC went to the DC cache when its window was destroyed (DceFreeWindowDCE): it is a cache DC
                * now, which the lookup below skips, and it may go with a thread that takes it from the cache. The
                * class lets go of it. When the class has no DC (that, or the DC was freed: DceFreeDCE), the window's
                * thread makes one, as a new window of the class does.
                */
               PDCE pdceClass = DceGetClassDC(Wnd->pcls);

               if (pdceClass && (pdceClass->DCXFlags & DCX_CACHE) && Wnd->head.pti == GetW32ThreadInfo())
               {
                  pdceClass->pclsClassDC = NULL;
                  Wnd->pcls->pdce = pdceClass = NULL;
               }
               if (!pdceClass && Wnd->head.pti == GetW32ThreadInfo())
               {
                  pdceClass = DceAllocDCE(Wnd, DCE_CLASS_DC);
                  Wnd->pcls->pdce = pdceClass;
                  if (pdceClass)
                     pdceClass->pclsClassDC = Wnd->pcls;
               }
               if (pdceClass) hDC = pdceClass->hDC;
               TRACE("We have CLASS!!\n");
            }
         }

         if (Wnd->style & WS_CLIPSIBLINGS)
         {
            Flags |= DCX_CLIPSIBLINGS;
         }

         if (Wnd->style & WS_CLIPCHILDREN &&
             !(Wnd->style & WS_MINIMIZE))
         {
            Flags |= DCX_CLIPCHILDREN;
         }
         /* If minized with icon in the set, we are forced to be cheap! */
         if (Wnd->style & WS_MINIMIZE && Wnd->pcls->spicn)
         {
            Flags |= DCX_CACHE;
         }
      }
      else
      {
         if (Wnd->style & WS_CLIPSIBLINGS) Flags |= DCX_CLIPSIBLINGS;
         Flags |= DCX_CACHE;
      }
   }

   if (Flags & DCX_WINDOW) Flags &= ~DCX_CLIPCHILDREN;

   if (Flags & DCX_NOCLIPCHILDREN)
   {
      Flags |= DCX_CACHE;
      Flags &= ~(DCX_PARENTCLIP | DCX_CLIPCHILDREN);
   }

   Parent = (Wnd ? Wnd->spwndParent : NULL);

   if (NULL == Wnd || !(Wnd->style & WS_CHILD) || NULL == Parent)
   {
      Flags &= ~DCX_PARENTCLIP;
      Flags |= DCX_CLIPSIBLINGS;
   }

   /* It seems parent clip is ignored when clipping siblings or children */
   if (Flags & (DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN)) Flags &= ~DCX_PARENTCLIP;

   if (Flags & DCX_PARENTCLIP)
   {
      if ((Wnd->style & WS_VISIBLE) &&
          (Parent->style & WS_VISIBLE))
      {
         Flags &= ~DCX_CLIPCHILDREN;
         if (Parent->style & WS_CLIPSIBLINGS)
         {
            Flags |= DCX_CLIPSIBLINGS;
         }
      }
   }

   // Window nz, check to see if we still own this or it is just cheap wine tonight.
   if (!(Flags & DCX_CACHE))
   {
      if ( Wnd->head.pti != GetW32ThreadInfo())
         Flags |= DCX_CACHE; // Ah~ Not Powned! Forced to be cheap~
   }

   DcxFlags = Flags & DCX_CACHECOMPAREMASK;

   if (Flags & DCX_CACHE)
   { // Scan the cheap wine list for our match.
      DCE* DceEmpty = NULL;
      DCE* DceUnused = NULL;
      KeEnterCriticalRegion();
      ListEntry = LEDce.Flink;
      while (ListEntry != &LEDce)
      {
         Dce = CONTAINING_RECORD(ListEntry, DCE, List);
         ListEntry = ListEntry->Flink;
//
// The way I understand this, you can have more than one DC per window.
// Only one Owned if one was requested and saved and one Cached.
//
         if ((Dce->DCXFlags & (DCX_CACHE | DCX_DCEBUSY)) == DCX_CACHE)
         {
            DceUnused = Dce;
            if (Dce->DCXFlags & DCX_DCEEMPTY)
            {
               DceEmpty = Dce;
            }
            else if (Dce->hwndCurrent == (Wnd ? UserHMGetHandle(Wnd) : NULL) &&
                     ((Dce->DCXFlags & DCX_CACHECOMPAREMASK) == DcxFlags))
            {
               UpdateClipOrigin = TRUE;
               break;
            }
         }
         Dce = NULL; // Loop issue?
      }
      KeLeaveCriticalRegion();

      Dce = (DceEmpty == NULL) ? DceUnused : DceEmpty;

      if (Dce == NULL)
      {
         Dce = DceAllocDCE(NULL, DCE_CACHE_DC);
      }
      if (Dce == NULL) return NULL;

      Dce->hwndCurrent = (Wnd ? UserHMGetHandle(Wnd) : NULL);
      Dce->pwndOrg = Dce->pwndClip = Wnd;
   }
   else // If we are here, we are POWNED or having CLASS.
   {
      KeEnterCriticalRegion();
      ListEntry = LEDce.Flink;
      while (ListEntry != &LEDce)
      {
          Dce = CONTAINING_RECORD(ListEntry, DCE, List);
          ListEntry = ListEntry->Flink;

          // Skip Cache DCE entries.
          if (!(Dce->DCXFlags & DCX_CACHE))
          {
             // Check for Window handle than HDC match for CLASS.
             if (Dce->hwndCurrent == UserHMGetHandle(Wnd))
             {
                bUpdateVisRgn = FALSE;
                break;
             }
             else if (Dce->hDC == hDC) break;
          }
          Dce = NULL; // Loop issue?
      }
      KeLeaveCriticalRegion();

      if (Dce == NULL)
      {
         return(NULL);
      }

      if ( (Flags & (DCX_INTERSECTRGN|DCX_EXCLUDERGN)) &&
           (Dce->DCXFlags & (DCX_INTERSECTRGN|DCX_EXCLUDERGN)) )
      {
         DceDeleteClipRgn(Dce);
      }
   }
// First time use hax, need to use DceAllocDCE during window display init.
   if (NULL == Dce)
   {
      return(NULL);
   }

   if (!GreIsHandleValid(Dce->hDC))
   {
      ERR("FIXME: Got DCE with invalid hDC! %p\n", Dce->hDC);
      Dce->hDC = DceCreateDisplayDC();
      /* FIXME: Handle error */
   }

   /* An own DC goes from the client area to the window or back: its region with the frame is for the other origin */
   if ((Dce->DCXFlags ^ Flags) & DCX_CLIPFRAME) bUpdateVisRgn = TRUE;

   Dce->DCXFlags = Flags | DCX_DCEBUSY;

   /*
    * Bump it up! This prevents the random errors in wine dce tests and with
    * proper bits set in DCX_CACHECOMPAREMASK.
    * Reference:
    *   https://reactos.org/archives/public/ros-dev/2008-July/010498.html
    *   https://reactos.org/archives/public/ros-dev/2008-July/010499.html
    */
   RemoveEntryList(&Dce->List);
   InsertHeadList(&LEDce, &Dce->List);

   /* Introduced in rev 6691 and modified later. */
   if ( (Flags & DCX_INTERSECTUPDATE) && !ClipRegion )
   {
      Flags |= DCX_INTERSECTRGN | DCX_KEEPCLIPRGN;
      Dce->DCXFlags |= DCX_INTERSECTRGN | DCX_KEEPCLIPRGN;
      ClipRegion = Wnd->hrgnUpdate;
      bUpdateVisRgn = TRUE;
   }

   if (ClipRegion == HRGN_WINDOW)
   {
      if (!(Flags & DCX_WINDOW))
      {
         Dce->hrgnClip = NtGdiCreateRectRgn(
             Wnd->rcClient.left,
             Wnd->rcClient.top,
             Wnd->rcClient.right,
             Wnd->rcClient.bottom);
      }
      else
      {
          Dce->hrgnClip = NtGdiCreateRectRgn(
              Wnd->rcWindow.left,
              Wnd->rcWindow.top,
              Wnd->rcWindow.right,
              Wnd->rcWindow.bottom);
      }
      Dce->DCXFlags &= ~DCX_KEEPCLIPRGN;
      bUpdateVisRgn = TRUE;
   }
   else if (ClipRegion != NULL)
   {
      if (Dce->hrgnClip != NULL)
      {
         ERR("Should not be called!!\n");
         GreDeleteObject(Dce->hrgnClip);
         Dce->hrgnClip = NULL;
      }
      Dce->hrgnClip = ClipRegion;
      bUpdateVisRgn = TRUE;
   }

   if (IntGdiSetHookFlags(Dce->hDC, DCHF_VALIDATEVISRGN)) bUpdateVisRgn = TRUE;

   /* A DC of a redirected window draws into its top-level window's surface (redir.c) */
   if (gRedirOn || Dce->pRedir || Dce->pRedirLow)
   {
      PWND RedirRoot = UserRedirRootFor(Wnd);
      PWND LowRoot = NULL;
      PVOID pRedir = NULL, pLow = NULL;

      /* The top-level window of Wnd, when a thread of a lower integrity level than its process (same desktop) takes the DC */
      if (gRedirOn && Wnd)
      {
         PWND Top = Wnd;
         while (Top->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
            Top = Top->spwndParent;
         if (Top->spwndParent && !UserIsDesktopWindow(Top) && !UserIsMessageWindow(Top) &&
             UserRedirSameDesktop(Top) && !UserRedirMayReach(Top))
         {
            LowRoot = Top;
         }
      }

      if (LowRoot)
      {
         /*
          * Such a thread never reaches the surface: its DC is a screen DC, it draws and reads what the screen shows. The
          * window keeps its surface, and the DC copies what it draws into it (DceRedirBindLow, redirgdi.c).
          */
         if (RedirRoot == LowRoot)
            pLow = UserRedirGet(RedirRoot);
      }
      else
      {
         /* A thread of another desktop draws and reads as without redirection: never through the window's surface */
         pRedir = (RedirRoot && UserRedirMayReach(RedirRoot)) ? UserRedirGet(RedirRoot) : NULL;
      }

      /* Not eligible now (hidden, layered, glass): a surface it had no longer holds what it shows */
      if (!RedirRoot && Wnd)
      {
         PWND Top = Wnd;
         while (Top->spwndParent && !UserIsDesktopWindow(Top->spwndParent))
            Top = Top->spwndParent;
         UserRedirDetachWindow(Top);
      }

      /* A DC is bound to a surface or mirrors into one, not both */
      if (Dce->pRedirLow && Dce->pRedirLow != pLow)
         DceRedirBindLow(Dce, NULL);
      if (LowRoot)
         Dce->RedirFlags |= DCE_REDIR_LOWER;
      else
         Dce->RedirFlags &= ~DCE_REDIR_LOWER;

      /* Bound and set up for this GetDC below: an attach still pending from DceRedirAttachHeld is done */
      Dce->RedirFlags &= ~DCE_REDIR_ATTACH;
      /* Still bound to another surface (its DC is held elsewhere): it draws nothing this time, not at a wrong place */
      if ((Dce->pRedir != pRedir || (Dce->RedirFlags & DCE_REDIR_RETRY)) &&
          !DceRedirBind(Dce, pRedir) && Dce->pRedir != pRedir)
      {
         bRedirLost = TRUE;
      }

      /* Mirrors into the surface of its window, or (the DC cannot be bound now) the window gives up its surface for good */
      if (pLow && Dce->pRedirLow != pLow)
      {
         if (!DceRedirBindLow(Dce, pLow))
            UserRedirLowerDraw(LowRoot);
         /* Newly mirroring: which windows over it the region leaves in is computed with the region */
         if (Dce->pRedirLow == pLow)
            bUpdateVisRgn = TRUE;
      }
      else if (pLow && !DceRedirBindLow(Dce, pLow))
      {
         UserRedirLowerDraw(LowRoot);
      }
      /* Bound otherwise since its region was computed (here or when its window let go of its surface) */
      if (Dce->RedirFlags & DCE_REDIR_VISSTALE)
      {
         Dce->RedirFlags &= ~DCE_REDIR_VISSTALE;
         bUpdateVisRgn = TRUE;
      }
   }

   DceSetDrawable(Wnd, Dce->hDC, Flags, UpdateClipOrigin, Dce->pRedir ? UserRedirWindow(Dce->pRedir) : NULL);

   /* The region of a DC that was not in use when its window became one of UpdateLayeredWindow is from before that */
   if (!(Dce->RedirFlags & DCE_REDIR_NOTHING) && DceDrawsNothing(Dce, Wnd))
      bUpdateVisRgn = TRUE;

   if (bUpdateVisRgn) DceUpdateVisRgn(Dce, Wnd, Flags);

   if (bRedirLost)
   {
      PREGION RgnEmpty = IntSysCreateRectpRgn(0, 0, 0, 0);
      if (RgnEmpty)
      {
         GdiSelectVisRgn(Dce->hDC, RgnEmpty);
         REGION_Delete(RgnEmpty);
      }
      Dce->RedirFlags |= DCE_REDIR_VISSTALE;
   }

   DceUpdateGlass(Dce, Wnd, NULL);

   if (Dce->DCXFlags & DCX_CACHE)
   {
      TRACE("ENTER!!!!!! DCX_CACHE!!!!!!   hDC-> %p\n", Dce->hDC);
      // Need to set ownership so Sync dcattr will work.
      GreSetDCOwner(Dce->hDC, GDI_OBJ_HMGR_POWNED);
      Dce->ptiOwner = GetW32ThreadInfo(); // Set the temp owning
   }

   if ( Wnd &&
        Wnd->ExStyle & WS_EX_LAYOUTRTL &&
       !(Flags & DCX_KEEPLAYOUT) )
   {
      NtGdiSetLayout(Dce->hDC, -1, LAYOUT_RTL);
   }

   if (Dce->DCXFlags & DCX_PROCESSOWNED)
   {
      ppi = PsGetCurrentProcessWin32Process();
      ppi->W32PF_flags |= W32PF_OWNDCCLEANUP;
      Dce->ptiOwner = NULL;
      Dce->ppiOwner = ppi;
   }

   return(Dce->hDC);
}

/***********************************************************************
 *           DceFreeDCE
 */
void FASTCALL
DceFreeDCE(PDCE pdce, BOOLEAN Force)
{
  BOOL Hit = FALSE;

  ASSERT(pdce != NULL);
  if (NULL == pdce) return;

  /*
   * A class DC that went to the cache when its window was destroyed (DceFreeWindowDCE) is freed with the
   * thread that owns it (DceFreeThreadDCE), while its class lives on: the class must not keep pointing at it.
   * Its next window gets a class DC of its own (co_UserCreateWindowEx).
   */
  if (pdce->pclsClassDC)
  {
     if (pdce->pclsClassDC->pdce == pdce)
        pdce->pclsClassDC->pdce = NULL;
     pdce->pclsClassDC = NULL;
  }

  pdce->DCXFlags |= DCX_INDESTROY;

  if (Force &&
      GreGetObjectOwner(pdce->hDC) != GDI_OBJ_HMGR_POWNED)
  {
     TRACE("Change ownership for DCE! -> %p\n" , pdce);
     // NOTE: Windows sets W32PF_OWNDCCLEANUP and moves on.
     if (GreIsHandleValid(pdce->hDC))
     {
         GreSetDCOwner(pdce->hDC, GDI_OBJ_HMGR_POWNED);
     }
     else
     {
         ERR("Attempted to change ownership of an DCEhDC %p currently being destroyed!!!\n",
             pdce->hDC);
         Hit = TRUE;
     }
  }
  else
  {
     if (GreGetObjectOwner(pdce->hDC) == GDI_OBJ_HMGR_PUBLIC)
        GreSetDCOwner(pdce->hDC, GDI_OBJ_HMGR_POWNED);
  }

  if (pdce->pRedir)
  {
     if (Hit || !DceRedirBind(pdce, NULL))
     {
        /* The DC may still draw (and mark the record) while it goes: it holds a reference of its own until it is freed */
        UserRedirRelease(pdce->pRedir);
        pdce->pRedir = NULL;
     }
  }
  DceRedirSetRetry(pdce, FALSE);

  if (!Hit) IntGdiDeleteDC(pdce->hDC, TRUE);

  if (pdce->hrgnClip && !(pdce->DCXFlags & DCX_KEEPCLIPRGN))
  {
      GreDeleteObject(pdce->hrgnClip);
      pdce->hrgnClip = NULL;
  }

  RemoveEntryList(&pdce->List);

  ExFreePoolWithTag(pdce, USERTAG_DCE);

  DCECount--;
  TRACE("Freed DCE's! %d \n", DCECount);
}

/***********************************************************************
 *           DceFreeWindowDCE
 *
 * Remove owned DCE and reset unreleased cache DCEs.
 */
void FASTCALL
DceFreeWindowDCE(PWND Window)
{
  PDCE pDCE;
  PLIST_ENTRY ListEntry;

  if (DCECount <= 0)
  {
     ERR("FreeWindowDCE No Entry! %d\n",DCECount);
     return;
  }

  ListEntry = LEDce.Flink;
  while (ListEntry != &LEDce)
  {
     pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
     ListEntry = ListEntry->Flink;
     if ( pDCE->hwndCurrent == UserHMGetHandle(Window) &&
          !(pDCE->DCXFlags & DCX_DCEEMPTY) )
     {
        if (!(pDCE->DCXFlags & DCX_CACHE)) /* Owned or Class DCE */
        {
           if (Window->pcls->style & CS_CLASSDC) /* Test Class first */
           {
              if (pDCE->DCXFlags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN)) /* Class DCE */
                 DceDeleteClipRgn(pDCE);
              // Update and reset Vis Rgn and clear the dirty bit.
              // Should release VisRgn than reset it to default.
              DceUpdateVisRgn(pDCE, Window, pDCE->DCXFlags);
              pDCE->DCXFlags = DCX_DCEEMPTY|DCX_CACHE;
              pDCE->hwndCurrent = 0;
              pDCE->pwndOrg = pDCE->pwndClip = NULL;

              TRACE("POWNED DCE going Cheap!! DCX_CACHE!! hDC-> %p \n",
                    pDCE->hDC);
              if (!GreSetDCOwner( pDCE->hDC, GDI_OBJ_HMGR_NONE))
              {
                  ERR("Fail Owner Switch hDC-> %p \n", pDCE->hDC);
                  break;
              }
              /* Do not change owner so thread can clean up! */
           }
           else if (Window->pcls->style & CS_OWNDC) /* Owned DCE */
           {
              DceFreeDCE(pDCE, FALSE);
              continue;
           }
           else
           {
              ERR("Not POWNED or CLASSDC hwndCurrent -> %p \n",
                  pDCE->hwndCurrent);
              // ASSERT(FALSE); /* bug 5320 */
           }
        }
        else
        {
           if (pDCE->DCXFlags & DCX_DCEBUSY) /* Shared cache DCE */
           {
              /* FIXME: AFAICS we are doing the right thing here so
               * this should be a TRACE. But this is best left as an ERR
               * because the 'application error' is likely to come from
               * another part of Wine (i.e. it's our fault after all).
               * We should change this to TRACE when ReactOS is more stable
               * (for 1.0?).
               */
              ERR("[%p] GetDC() without ReleaseDC()!\n", UserHMGetHandle(Window));

              /* A DC that another process holds can only be cleaned and released by
                 that process: its user attribute and the region it gave GetDCEx are
                 that process's. DceReleaseDC failed here and left the entry busy and
                 empty, so the holder's own ReleaseDC was refused as well: the DC and
                 its region stayed with the holder until its thread ended, one more
                 on every round. The entry leaves the window, draws nothing, and stays
                 checked out until the holder releases it (or DceFreeThreadDCE). */
              if (GreGetObjectOwner(pDCE->hDC) == GDI_OBJ_HMGR_RESTRICTED)
              {
                 GdiSelectVisRgn(pDCE->hDC, prgnDefault);
                 pDCE->DCXFlags |= DCX_DCEDIRTY;
                 pDCE->hwndCurrent = 0;
                 pDCE->pwndOrg = pDCE->pwndClip = NULL;
                 continue;
              }

              DceReleaseDC(pDCE, FALSE);
           }
           pDCE->DCXFlags |= DCX_DCEEMPTY;
           pDCE->hwndCurrent = 0;
           pDCE->pwndOrg = pDCE->pwndClip = NULL;
        }
     }
  }
}

/*
 * The class DC of Class, or NULL: Class->pdce only when that DCE is still in the DCE list and is this class object's
 * (pclsClassDC). A class object can hold a pointer to a DCE that was freed, or that another class object owns; such a
 * pointer is cleared here and not followed.
 */
PDCE FASTCALL
DceGetClassDC(struct _CLS *Class)
{
   PLIST_ENTRY ListEntry;
   PDCE pdce = Class->pdce;

   if (!pdce)
      return NULL;
   for (ListEntry = LEDce.Flink; ListEntry != &LEDce; ListEntry = ListEntry->Flink)
   {
      if (CONTAINING_RECORD(ListEntry, DCE, List) == pdce)
      {
         if (pdce->pclsClassDC == Class)
            return pdce;
         break;
      }
   }
   Class->pdce = NULL;
   return NULL;
}

void FASTCALL
DceFreeClassDCE(PDCE pdceClass)
{
   PDCE pDCE;
   PLIST_ENTRY ListEntry;

   ListEntry = LEDce.Flink;
   while (ListEntry != &LEDce)
   {
       pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
       ListEntry = ListEntry->Flink;
       if (pDCE == pdceClass)
       {
          DceFreeDCE(pDCE, TRUE); // Might have gone cheap!
       }
   }
}

void FASTCALL
DceFreeThreadDCE(PTHREADINFO pti)
{
   PDCE pDCE;
   PLIST_ENTRY ListEntry;

   ListEntry = LEDce.Flink;
   while (ListEntry != &LEDce)
   {
       pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
       ListEntry = ListEntry->Flink;
       if (pDCE->ptiOwner == pti)
       {
          if (pDCE->DCXFlags & DCX_CACHE)
          {
             DceFreeDCE(pDCE, TRUE);
          }
       }
   }
}

VOID FASTCALL
DceEmptyCache(VOID)
{
   PDCE pDCE;
   PLIST_ENTRY ListEntry;

   ListEntry = LEDce.Flink;
   while (ListEntry != &LEDce)
   {
      pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
      ListEntry = ListEntry->Flink;
      DceFreeDCE(pDCE, TRUE);
   }
}

VOID FASTCALL
DceResetActiveDCEs(PWND Window)
{
   DCE *pDCE;
   PDC dc;
   PWND CurrentWindow;
   INT DeltaX;
   INT DeltaY;
   PLIST_ENTRY ListEntry;
   PWND Root;
   LONG RootX, RootY;

   if (NULL == Window)
   {
      return;
   }

   ListEntry = LEDce.Flink;
   while (ListEntry != &LEDce)
   {
      pDCE = CONTAINING_RECORD(ListEntry, DCE, List);
      ListEntry = ListEntry->Flink;
      if (0 == (pDCE->DCXFlags & (DCX_DCEEMPTY|DCX_INDESTROY)))
      {
         if (UserHMGetHandle(Window) == pDCE->hwndCurrent)
         {
            CurrentWindow = Window;
         }
         else
         {
            if (!pDCE->hwndCurrent)
               CurrentWindow = NULL;
            else
               CurrentWindow = UserGetWindowObject(pDCE->hwndCurrent);
            if (NULL == CurrentWindow)
            {
               continue;
            }
         }

         /* A record whose window let go of its surface: this DC draws on the screen again; a pending binding is tried again */
         if (pDCE->pRedir && !UserRedirWindow(pDCE->pRedir))
            DceRedirBind(pDCE, NULL);
         else if (pDCE->RedirFlags & DCE_REDIR_ATTACH)
            DceRedirAttachPending(pDCE);
         else if (pDCE->RedirFlags & DCE_REDIR_RETRY)
            DceRedirBind(pDCE, pDCE->pRedir);
         Root = pDCE->pRedir ? UserRedirWindow(pDCE->pRedir) : NULL;
         RootX = Root ? Root->rcWindow.left : 0;
         RootY = Root ? Root->rcWindow.top : 0;

         /* A DC that another process is using right now is owned by that process.
          * Its visible region must follow this window as well, or the process paints
          * over the window that moved over it. DC_LockDcAnyOwner also tells a handle
          * that is gone, which GreIsHandleValid would not for a foreign DC. */
         if ((dc = DC_LockDcAnyOwner(pDCE->hDC)) == NULL)
         {
            continue;
         }
         if (Window == CurrentWindow || IntIsChildWindow(Window, CurrentWindow))
         {
            if (pDCE->DCXFlags & DCX_WINDOW)
            {
               DeltaX = CurrentWindow->rcWindow.left - RootX - dc->ptlDCOrig.x;
               DeltaY = CurrentWindow->rcWindow.top - RootY - dc->ptlDCOrig.y;
               dc->ptlDCOrig.x = CurrentWindow->rcWindow.left - RootX;
               dc->ptlDCOrig.y = CurrentWindow->rcWindow.top - RootY;
            }
            else
            {
               DeltaX = CurrentWindow->rcClient.left - RootX - dc->ptlDCOrig.x;
               DeltaY = CurrentWindow->rcClient.top - RootY - dc->ptlDCOrig.y;
               dc->ptlDCOrig.x = CurrentWindow->rcClient.left - RootX;
               dc->ptlDCOrig.y = CurrentWindow->rcClient.top - RootY;
            }

            /* The clip region of the application is kept in the coordinates of the DC, as the visible region is:
             * it stays where it was when the origin moves (measured on Windows 10 for an own DC and a held DC after
             * a resize and after a move of the window). Only the combined region has to be calculated again. */
            if (NULL != dc->dclevel.prgnClip)
            {
               dc->fs |= DC_DIRTY_RAO;
            }
            if (NULL != pDCE->hrgnClip)
            {
               NtGdiOffsetRgn(pDCE->hrgnClip, DeltaX, DeltaY);
            }
            /* The strip of a glass frame is where the window is now, for a DC that is held across the move */
            if (pDCE->bGlass)
               DceUpdateGlass(pDCE, CurrentWindow, dc);
         }
         /* Where the surface of a redirected DC is on the screen now (GetRandomRgn SYSRGN) */
         dc->ptlRedirScreen.x = RootX;
         dc->ptlRedirScreen.y = RootY;
         /* A DC that mirrors into the window's surface stays a screen DC: only where the surface is, for the copy */
         if (pDCE->pRedirLow)
         {
            PWND MirrorRoot = UserRedirWindow(pDCE->pRedirLow);

            if (MirrorRoot)
            {
               dc->ptlRedirScreen.x = MirrorRoot->rcWindow.left;
               dc->ptlRedirScreen.y = MirrorRoot->rcWindow.top;
            }
         }
         DC_UnlockDc(dc);

         DceUpdateVisRgn(pDCE, CurrentWindow, pDCE->DCXFlags);
         IntGdiSetHookFlags(pDCE->hDC, DCHF_VALIDATEVISRGN);
      }
   }
}

HWND FASTCALL
IntWindowFromDC(HDC hDc)
{
  DCE *Dce;
  PLIST_ENTRY ListEntry;
  HWND Ret = NULL;

  ListEntry = LEDce.Flink;
  while (ListEntry != &LEDce)
  {
      Dce = CONTAINING_RECORD(ListEntry, DCE, List);
      ListEntry = ListEntry->Flink;
      if (Dce->hDC == hDc)
      {
         if (Dce->DCXFlags & DCX_INDESTROY)
            Ret = NULL;
         else
         {
            /* GetDC(NULL) returns the cached, windowless screen DC (hwndCurrent == NULL).
             * On Windows that DC belongs to the desktop window, so WindowFromDC() returns
             * it. Report the desktop window here too: ANGLE (Chromium/Electron) validates
             * an HDC native-display via WindowFromDC() and rejects it when NULL, which was
             * failing EGL/GL display bring-up under the compositor. Window DCs are
             * unaffected; memory DCs are not in this list and still yield NULL. */
            /* (GetDesktopWindow() of the caller: the desktop window of its own desktop) */
            if (Dce->hwndCurrent)
               Ret = Dce->hwndCurrent;
            else
            {
               PWND pwndDesk = UserGetThreadDesktopWindow();
               Ret = pwndDesk ? UserHMGetHandle(pwndDesk) : NULL;
            }
         }
         break;
      }
  }
  return Ret;
}

INT FASTCALL
UserReleaseDC(PWND Window, HDC hDc, BOOL EndPaint)
{
  PDCE dce;
  PLIST_ENTRY ListEntry;
  INT nRet = 0;
  BOOL Hit = FALSE;

  TRACE("%p %p\n", Window, hDc);
  ListEntry = LEDce.Flink;
  while (ListEntry != &LEDce)
  {
     dce = CONTAINING_RECORD(ListEntry, DCE, List);
     ListEntry = ListEntry->Flink;
     if (dce->hDC == hDc)
     {
        Hit = TRUE;
        break;
     }
  }

  if ( Hit && (dce->DCXFlags & DCX_DCEBUSY))
  {
     /* A cache DC is released by the process that holds it, which owns its
        user attribute and the region it gave GetDCEx. A late ReleaseDC of a
        handle whose window went (and whose DC is now some other process's)
        released that process's DC from here, and its region was lost. */
     /* The same for EndPaint on a CS_OWNDC / CS_CLASSDC DC: it deletes the clip
        region of the owner's paint, which this process cannot delete, so the
        handle was dropped (one region of the owner lost per call). */
     if (((dce->DCXFlags & DCX_CACHE) || EndPaint) && GreGetObjectOwner(hDc) == GDI_OBJ_HMGR_RESTRICTED)
        return 0;

     nRet = DceReleaseDC(dce, EndPaint);
  }

  return nRet;
}

HDC FASTCALL
UserGetWindowDC(PWND Wnd)
{
  return UserGetDCEx(Wnd, 0, DCX_USESTYLE | DCX_WINDOW);
}

HWND FASTCALL
UserGethWnd( HDC hdc, PWNDOBJ *pwndo)
{
  EWNDOBJ* Clip;
  PWND Wnd;
  HWND hWnd;

  hWnd = IntWindowFromDC(hdc);

  if (hWnd && (Wnd = UserGetWindowObject(hWnd)))
  {
     Clip = (EWNDOBJ*)UserGetProp(Wnd, AtomWndObj, TRUE);

     if ( Clip && Clip->Hwnd == hWnd )
     {
        if (pwndo) *pwndo = (PWNDOBJ)Clip;
     }
  }
  return hWnd;
}

/*
 * The body of NtUserGetDCEx and of NtUserGetDC. With KeepDesktopUnclipped the desktop window does not clip its children:
 * what GetDC of the desktop window draws reaches the screen under the windows on it, as GetDC(NULL) does. The desktop
 * window still clips its children where the system paints it (BeginPaint).
 */
static HDC
UserGetDCOfHandle(HWND hWnd OPTIONAL, HANDLE ClipRegion, ULONG Flags, BOOL KeepDesktopUnclipped)
{
  PWND Wnd = NULL;
  HDC Ret = NULL;

  TRACE("Enter NtUserGetDCEx: hWnd %p, ClipRegion %p, Flags %x.\n",
      hWnd, ClipRegion, Flags);
  UserEnterExclusive();

  if (hWnd && !(Wnd = UserGetWindowObject(hWnd)))
  {
      goto Exit; // Return NULL
  }

  if (KeepDesktopUnclipped && Wnd && UserIsDesktopWindow(Wnd))
      Flags |= DCX_NOCLIPCHILDREN;

  /* What the program draws does not reach the frame that the system drew; what the system draws in the program does */
  Flags &= ~DCX_CLIPFRAME;
  if (Wnd && (Flags & DCX_WINDOW))
  {
      if (Flags & DCX_NCPAINT)
          UserNoteSystemFrame(Wnd, ClipRegion);
      if (!(Flags & DCX_DRAWFRAME) && Wnd->head.pti->ppi == PsGetCurrentProcessWin32Process())
          Flags |= DCX_CLIPFRAME;
  }
  Flags &= ~(DCX_DRAWFRAME | DCX_NCPAINT);

  Ret = UserGetDCEx(Wnd, ClipRegion, Flags);
  UserScreenDcOfCaller(Ret, Wnd);

Exit:
  TRACE("Leave NtUserGetDCEx, ret=%p\n", Ret);
  UserLeave();
  return Ret;
}

HDC APIENTRY
NtUserGetDCEx(HWND hWnd OPTIONAL, HANDLE ClipRegion, ULONG Flags)
{
  return UserGetDCOfHandle(hWnd, ClipRegion, Flags, FALSE);
}

/*
 * NtUserGetWindowDC
 *
 * The NtUserGetWindowDC function retrieves the device context (DC) for the
 * entire window, including title bar, menus, and scroll bars. A window device
 * context permits painting anywhere in a window, because the origin of the
 * device context is the upper-left corner of the window instead of the client
 * area.
 *
 * Status
 *    @implemented
 */
HDC APIENTRY
NtUserGetWindowDC(HWND hWnd)
{
  return NtUserGetDCEx(hWnd, 0, DCX_USESTYLE | DCX_WINDOW);
}

HDC APIENTRY
NtUserGetDC(HWND hWnd)
{
  return UserGetDCOfHandle(hWnd, NULL, NULL == hWnd ? DCX_CACHE | DCX_WINDOW : DCX_USESTYLE, TRUE);
}

/*!
 * Select logical palette into device context.
 * \param	hDC 				handle to the device context
 * \param	hpal				handle to the palette
 * \param	ForceBackground 	If this value is FALSE the logical palette will be copied to the device palette only when the application
 * 								is in the foreground. If this value is TRUE then map the colors in the logical palette to the device
 * 								palette colors in the best way.
 * \return	old palette
 *
 * \todo	implement ForceBackground == TRUE
*/
HPALETTE
APIENTRY
NtUserSelectPalette(HDC  hDC,
              HPALETTE  hpal,
       BOOL  ForceBackground)
{
    HPALETTE oldPal;
    UserEnterExclusive();
    // Implement window checks
    oldPal = GdiSelectPalette( hDC, hpal, ForceBackground);
    UserLeave();
    return oldPal;
}

/* EOF */

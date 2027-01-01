/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS kernel
 * PURPOSE:     Windows
 * PROGRAMER:   Casper S. Hornstrup (chorns@users.sourceforge.net)
 *              Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include <win32k.h>
#include <immdev.h>
DBG_DEFAULT_CHANNEL(UserWinpos);

/* GLOBALS *******************************************************************/

#define MINMAX_NOSWP  (0x00010000)

#define SWP_EX_NOCOPY 0x0001
#define SWP_EX_PAINTSELF 0x0002

#define  SWP_AGG_NOGEOMETRYCHANGE \
    (SWP_NOSIZE | SWP_NOCLIENTSIZE | SWP_NOZORDER)
#define  SWP_AGG_NOPOSCHANGE \
    (SWP_NOSIZE | SWP_NOMOVE | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOZORDER)
#define  SWP_AGG_STATUSFLAGS \
    (SWP_AGG_NOPOSCHANGE | SWP_FRAMECHANGED | SWP_HIDEWINDOW | SWP_SHOWWINDOW)
#define SWP_AGG_NOCLIENTCHANGE \
    (SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE)

#define EMPTYPOINT(pt) ((pt).x == -1 && (pt).y == -1)
#define PLACE_MIN               0x0001
#define PLACE_MAX               0x0002
#define PLACE_RECT              0x0004

/* FUNCTIONS *****************************************************************/

#if DBG
/***********************************************************************
 *           dump_winpos_flags
 */
static void dump_winpos_flags(UINT flags)
{
    static const DWORD dumped_flags = (SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOREDRAW |
                                       SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW |
                                       SWP_HIDEWINDOW | SWP_NOCOPYBITS | SWP_NOOWNERZORDER |
                                       SWP_NOSENDCHANGING | SWP_DEFERERASE | SWP_ASYNCWINDOWPOS |
                                       SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_STATECHANGED);
    TRACE("flags:");
    if(flags & SWP_NOSIZE) TRACE(" SWP_NOSIZE");
    if(flags & SWP_NOMOVE) TRACE(" SWP_NOMOVE");
    if(flags & SWP_NOZORDER) TRACE(" SWP_NOZORDER");
    if(flags & SWP_NOREDRAW) TRACE(" SWP_NOREDRAW");
    if(flags & SWP_NOACTIVATE) TRACE(" SWP_NOACTIVATE");
    if(flags & SWP_FRAMECHANGED) TRACE(" SWP_FRAMECHANGED");
    if(flags & SWP_SHOWWINDOW) TRACE(" SWP_SHOWWINDOW");
    if(flags & SWP_HIDEWINDOW) TRACE(" SWP_HIDEWINDOW");
    if(flags & SWP_NOCOPYBITS) TRACE(" SWP_NOCOPYBITS");
    if(flags & SWP_NOOWNERZORDER) TRACE(" SWP_NOOWNERZORDER");
    if(flags & SWP_NOSENDCHANGING) TRACE(" SWP_NOSENDCHANGING");
    if(flags & SWP_DEFERERASE) TRACE(" SWP_DEFERERASE");
    if(flags & SWP_ASYNCWINDOWPOS) TRACE(" SWP_ASYNCWINDOWPOS");
    if(flags & SWP_NOCLIENTSIZE) TRACE(" SWP_NOCLIENTSIZE");
    if(flags & SWP_NOCLIENTMOVE) TRACE(" SWP_NOCLIENTMOVE");
    if(flags & SWP_STATECHANGED) TRACE(" SWP_STATECHANGED");

    if(flags & ~dumped_flags) TRACE(" %08x", flags & ~dumped_flags);
    TRACE("\n");
}
#endif

BOOL FASTCALL
IntGetClientOrigin(PWND Window OPTIONAL, LPPOINT Point)
{
   /* NULL: a desktop window; every desktop window has its client origin at 0,0 */
   Window = Window ? Window : UserGetThreadDesktopWindow();
   if (Window == NULL)
   {
      Point->x = Point->y = 0;
      return FALSE;
   }
   Point->x = Window->rcClient.left;
   Point->y = Window->rcClient.top;

   return TRUE;
}

/*!
 * Internal function.
 * Returns client window rectangle relative to the upper-left corner of client area.
 *
 * \note Does not check the validity of the parameters
*/
VOID FASTCALL
IntGetClientRect(PWND Wnd, RECTL *Rect)
{
   ASSERT( Wnd );
   ASSERT( Rect );
   if (Wnd->style & WS_MINIMIZED)
   {
      Rect->left = Rect->top = 0;
      Rect->right = UserGetSystemMetrics(SM_CXMINIMIZED);
      Rect->bottom = UserGetSystemMetrics(SM_CYMINIMIZED);
      return;
   }
   if (!UserIsDesktopWindow(Wnd))
   {
      *Rect = Wnd->rcClient;
      RECTL_vOffsetRect(Rect, -Wnd->rcClient.left, -Wnd->rcClient.top);
   }
   else
   {
      Rect->left = Rect->top = 0;
      Rect->right  = Wnd->rcClient.right;
      Rect->bottom = Wnd->rcClient.bottom;
   /* Do this until Init bug is fixed. This sets 640x480, see InitMetrics.
      Rect->right  = UserGetSystemMetrics(SM_CXSCREEN);
      Rect->bottom = UserGetSystemMetrics(SM_CYSCREEN);
   */
   }
}

BOOL FASTCALL
IntGetWindowRect(PWND Wnd, RECTL *Rect)
{
   ASSERT( Wnd );
   ASSERT( Rect );
   if (!Wnd) return FALSE;
   if (!UserIsDesktopWindow(Wnd))
   {
       *Rect = Wnd->rcWindow;
   }
   else
   {
       Rect->left = Rect->top = 0;
       Rect->right = Wnd->rcWindow.right;
       Rect->bottom = Wnd->rcWindow.bottom;
/* Do this until Init bug is fixed. This sets 640x480, see InitMetrics.
       Rect->right = GetSystemMetrics(SM_CXSCREEN);
       Rect->bottom = GetSystemMetrics(SM_CYSCREEN);
*/   }
   return TRUE;
}


INT FASTCALL
IntMapWindowPoints(PWND FromWnd, PWND ToWnd, LPPOINT lpPoints, UINT cPoints)
{
    BOOL mirror_from, mirror_to;
    POINT Delta;
    UINT i;
    int Change = 1;

    /* Note: Desktop Top and Left is always 0! */
    Delta.x = Delta.y = 0;
    mirror_from = mirror_to = FALSE;

    if (FromWnd && !UserIsDesktopWindow(FromWnd))
    {
       if (FromWnd->ExStyle & WS_EX_LAYOUTRTL)
       {
          mirror_from = TRUE;
          Change = -Change;
          Delta.x = -FromWnd->rcClient.right;
       }
       else
          Delta.x = FromWnd->rcClient.left;
       Delta.y = FromWnd->rcClient.top;
    }

    if (ToWnd && !UserIsDesktopWindow(ToWnd))
    {
       if (ToWnd->ExStyle & WS_EX_LAYOUTRTL)
       {
          mirror_to = TRUE;
          Change = -Change;
          Delta.x += Change * ToWnd->rcClient.right;
       }
       else
          Delta.x -= Change * ToWnd->rcClient.left;
       Delta.y -= ToWnd->rcClient.top;
    }

    for (i = 0; i != cPoints; i++)
    {
        lpPoints[i].x += Delta.x;
        lpPoints[i].x *= Change;
        lpPoints[i].y += Delta.y;
    }

    if ((mirror_from || mirror_to) && cPoints == 2)  /* special case for rectangle */
    {
       int tmp = min(lpPoints[0].x, lpPoints[1].x);
       lpPoints[1].x = max(lpPoints[0].x, lpPoints[1].x);
       lpPoints[0].x = tmp;
    }

    return MAKELONG(LOWORD(Delta.x), LOWORD(Delta.y));
}

BOOL FASTCALL
IntClientToScreen(PWND Wnd, LPPOINT lpPoint)
{
   if (Wnd && Wnd->fnid != FNID_DESKTOP )
   {
      if (Wnd->ExStyle & WS_EX_LAYOUTRTL)
         lpPoint->x = Wnd->rcClient.right - lpPoint->x;
      else
         lpPoint->x += Wnd->rcClient.left;
      lpPoint->y += Wnd->rcClient.top;
   }
   return TRUE;
}

BOOL FASTCALL
IntScreenToClient(PWND Wnd, LPPOINT lpPoint)
{
    if (Wnd && Wnd->fnid != FNID_DESKTOP )
    {
       if (Wnd->ExStyle & WS_EX_LAYOUTRTL)
          lpPoint->x = Wnd->rcClient.right - lpPoint->x;
       else
          lpPoint->x -= Wnd->rcClient.left;
       lpPoint->y -= Wnd->rcClient.top;
    }
    return TRUE;
}

BOOL FASTCALL IsChildVisible(PWND pWnd)
{
    do
    {
        if ( (pWnd->style & (WS_POPUP|WS_CHILD)) != WS_CHILD ||
            !(pWnd = pWnd->spwndParent) )
           return TRUE;
    }
    while (pWnd->style & WS_VISIBLE);
    return FALSE;
}

PWND FASTCALL IntGetLastTopMostWindow(VOID)
{
    PWND pWnd;
    PDESKTOP rpdesk = gptiCurrent->rpdesk;

    if ( rpdesk && rpdesk->pDeskInfo && rpdesk->pDeskInfo->spwnd &&
        (pWnd = rpdesk->pDeskInfo->spwnd->spwndChild) &&
         pWnd->ExStyle & WS_EX_TOPMOST)
    {
        for (;;)
        {
           if (!pWnd->spwndNext) break;
           if (!(pWnd->spwndNext->ExStyle & WS_EX_TOPMOST)) break;
           pWnd = pWnd->spwndNext;
        }
        return pWnd;
    }
    return NULL;
}

VOID
SelectWindowRgn(PWND Window, HRGN hRgnClip)
{
    if (Window->hrgnClip)
    {
        /* Delete no longer needed region handle */
        IntGdiSetRegionOwner(Window->hrgnClip, GDI_OBJ_HMGR_POWNED);
        GreDeleteObject(Window->hrgnClip);
        Window->hrgnClip = NULL;       
    }

    if (hRgnClip > HRGN_WINDOW)
    {
        /*if (!UserIsDesktopWindow(Window))
        {
            NtGdiOffsetRgn(hRgnClip, Window->rcWindow.left, Window->rcWindow.top);
        }*/
        /* Set public ownership */
        IntGdiSetRegionOwner(hRgnClip, GDI_OBJ_HMGR_PUBLIC);

        Window->hrgnClip = hRgnClip;
    }
}

//
// This helps with CORE-6129 forcing modal dialog active when another app is minimized or closed.
//
BOOL FASTCALL ActivateOtherWindowMin(PWND Wnd)
{
    BOOL ActivePrev, FindTopWnd;
    PWND pWndTopMost, pWndChild, pWndSetActive, pWndTemp, pWndDesk;
    USER_REFERENCE_ENTRY Ref;
    PTHREADINFO pti = gptiCurrent;

    //ERR("AOWM 1 %p\n", UserHMGetHandle(Wnd));
    ActivePrev = (pti->MessageQueue->spwndActivePrev != NULL);
    FindTopWnd = TRUE;

    if ((pWndTopMost = IntGetLastTopMostWindow()))
       pWndChild = pWndTopMost->spwndNext;
    else
       pWndChild = Wnd->spwndParent->spwndChild;

    for (;;)
    {
       if ( ActivePrev )
          pWndSetActive = pti->MessageQueue->spwndActivePrev;
       else
          pWndSetActive = pWndChild;

       pWndTemp = NULL;

       while(pWndSetActive)
       {
          if ( VerifyWnd(pWndSetActive) &&
              !(pWndSetActive->ExStyle & WS_EX_NOACTIVATE) &&
               (pWndSetActive->style & (WS_VISIBLE|WS_DISABLED)) == WS_VISIBLE &&
               (!(pWndSetActive->style & WS_ICONIC) /* FIXME MinMax pos? */ ) )
          {
             if (!(pWndSetActive->ExStyle & WS_EX_TOOLWINDOW) )
             {
                UserRefObjectCo(pWndSetActive, &Ref);
                //ERR("ActivateOtherWindowMin Set FG 1\n");
                co_IntSetForegroundWindow(pWndSetActive);
                UserDerefObjectCo(pWndSetActive);
                //ERR("AOWM 2 Exit Good %p\n", UserHMGetHandle(pWndSetActive));
                return TRUE;
             }
             if (!pWndTemp ) pWndTemp = pWndSetActive;
          }
          if ( ActivePrev )
          {
             ActivePrev = FALSE;
             pWndSetActive = pWndChild;
          }
          else
             pWndSetActive = pWndSetActive->spwndNext;
       }

       if ( !FindTopWnd ) break;
       FindTopWnd = FALSE;

       if ( pWndChild )
       {
          pWndChild = pWndChild->spwndParent->spwndChild;
          continue;
       }

       if (!(pWndDesk = IntGetThreadDesktopWindow(pti)))
       {
          pWndChild = NULL;
          continue;
       }
       pWndChild = pWndDesk->spwndChild;
    }

    if ((pWndSetActive = pWndTemp))
    {
       UserRefObjectCo(pWndSetActive, &Ref);
       //ERR("ActivateOtherWindowMin Set FG 2\n");
       co_IntSetForegroundWindow(pWndSetActive);
       UserDerefObjectCo(pWndSetActive);
       //ERR("AOWM 3 Exit Good %p\n", UserHMGetHandle(pWndSetActive));
       return TRUE;
    }
    //ERR("AOWM 4 Bad\n");
    return FALSE;
}

/* The taskbar, which is a topmost tool window of the process of the shell window, or the window of the desktop icons: activated in place
   of a window that goes away only when there is no other window */
BOOL FASTCALL IntIsShellBarOrDesktop(_In_ PWND Wnd)
{
    PWND WndShell;

    if (Wnd->state2 & WNDS2_BOTTOMMOST)
        return TRUE;
    if ((Wnd->ExStyle & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) != (WS_EX_TOPMOST | WS_EX_TOOLWINDOW))
        return FALSE;
    WndShell = Wnd->head.rpdesk ? ValidateHwndNoJob(Wnd->head.rpdesk->rpwinstaParent->ShellWindow) : NULL;
    return WndShell && WndShell->head.pti->ppi == Wnd->head.pti->ppi;
}

/*******************************************************************
 *         can_activate_window
 *
 * Check if we can activate the specified window.
 */
static
BOOL FASTCALL can_activate_window( PWND Wnd OPTIONAL)
{
    LONG style;

    if (!Wnd) return FALSE;

    style = Wnd->style;
    if (!(style & WS_VISIBLE)) return FALSE;
    if (style & WS_MINIMIZE) return FALSE;
    if ((style & (WS_POPUP|WS_CHILD)) == WS_CHILD) return FALSE;
    if (Wnd->ExStyle & WS_EX_NOACTIVATE) return FALSE;
    return TRUE;
    /* FIXME: This window could be disable because the child that closed
              was a popup. */
    //return !(style & WS_DISABLED);
}


/*******************************************************************
 *         WinPosActivateOtherWindow
 *
 *  Activates window other than pWnd.
 */
VOID FASTCALL
co_WinPosActivateOtherWindow(PWND Wnd)
{
   PWND WndTo = NULL, WndShell = NULL;
   USER_REFERENCE_ENTRY Ref;

   ASSERT_REFS_CO(Wnd);

   if (IntIsDesktopWindow(Wnd))
   {
      //ERR("WinPosActivateOtherWindow Set Focus Msg Q No window!\n");
      /* Only the foreground of the desktop that has the input, if it is this window's desktop */
      if (Wnd->head.rpdesk == IntGetActiveDesktop())
         IntSetFocusMessageQueue(NULL);
      return;
   }

   /* If this is popup window, try to activate the owner first. */
   if ((Wnd->style & WS_POPUP) && (WndTo = Wnd->spwndOwner))
   {
      TRACE("WPAOW Popup with Owner\n");
      WndTo = UserGetAncestor( WndTo, GA_ROOT );
      if (can_activate_window(WndTo)) goto done;
   }

   /* A window without an owner gives the foreground back to the window that had it before */
   if (!Wnd->spwndOwner && (WndTo = IntGetForegroundBefore(Wnd))) goto done;

   /* Pick a next top-level window. */
   WndTo = Wnd;
   for (;;)
   {
      if (!(WndTo = WndTo->spwndNext))  break;
      if (can_activate_window( WndTo ))
      {
         if (!IntIsShellBarOrDesktop(WndTo)) goto done;
         if (!WndShell) WndShell = WndTo;
      }
   }
   if ((WndTo = WndShell)) goto done;

   /*
      Fixes wine win.c:test_SetParent last ShowWindow test after popup dies.
      Check for previous active window to bring to top.
   */
   if (Wnd)
   {
      WndTo = Wnd->head.pti->MessageQueue->spwndActivePrev;
      if (can_activate_window( WndTo )) goto done;
   }

   // Find any window to bring to top. Works Okay for wine since it does not see X11 windows.
   /* Among the top-level windows of Wnd's own desktop, not of the input desktop */
   WndTo = co_GetDesktopWindow(Wnd);
   if ((WndTo == NULL) || (WndTo->spwndChild == NULL))
   {
      //ERR("WinPosActivateOtherWindow No window!\n");
      return;
   }
   WndTo = WndTo->spwndChild;
   for (;;)
   {
      if (WndTo == Wnd)
      {
         WndTo = NULL;
         break;
      }
      if (can_activate_window( WndTo )) goto done;
      if (!(WndTo = WndTo->spwndNext))  break;
   }

done:
   if (WndTo) UserRefObjectCo(WndTo, &Ref);

   /* The foreground is handed on only on the desktop that has the input: a window of another desktop
      that goes away while the foreground queue there has no active window (a dialog of the lock screen
      being replaced) must not take the foreground away from it */
   if (gpqForeground && (!gpqForeground->spwndActive || Wnd == gpqForeground->spwndActive) &&
       (!Wnd || Wnd->head.rpdesk == IntGetActiveDesktop()))
   {
      /* ReactOS can pass WndTo = NULL to co_IntSetForegroundWindow and returns FALSE. */
      //ERR("WinPosActivateOtherWindow Set FG 0x%p hWnd %p\n", WndTo, WndTo ? UserHMGetHandle(WndTo) : NULL);
      if (co_IntSetForegroundWindow(WndTo))
      {
         if (WndTo) UserDerefObjectCo(WndTo);
         return;
      }
      /* The messages of the activation run code of programs, and the window can be gone now. What that code activated stays active */
      if (WndTo && !VerifyWnd(WndTo))
      {
         UserDerefObjectCo(WndTo);
         if (!gpqForeground || !gpqForeground->spwndActive || gpqForeground->spwndActive == Wnd)
            UserSetActiveWindow(NULL);
         return;
      }
   }
   //ERR("WinPosActivateOtherWindow Set Active  0x%p\n",WndTo);
   /* On a desktop without the input the window is only activated in its own queue (as SetWindowPos does) */
   if (WndTo && IntGetActiveDesktop() && WndTo->head.rpdesk != IntGetActiveDesktop())
   {
      TRACE("WPAOW: activate %p in its queue (desktop without the input)\n", UserHMGetHandle(WndTo));
      if (co_IntSetActiveWindow(WndTo, FALSE, TRUE, FALSE))
      {
         UserDerefObjectCo(WndTo);
         return;
      }
   }
   if (!UserSetActiveWindow(WndTo))  /* Ok for WndTo to be NULL here */
   {
      //ERR("WPAOW SA 1\n");
      UserSetActiveWindow(NULL);
   }
   if (WndTo) UserDerefObjectCo(WndTo);
}

DWORD IntGetWindowBorders(DWORD Style, DWORD ExStyle);

/* The rectangle a window fills when it is maximized to the whole of its parent, and how far it reaches
   outside of the parent on each side: the default maximized size and position */
static VOID
IntGetMaximizeRect(PWND Window, LONG style, RECT *prc, INT *pxinc, INT *pyinc)
{
    LONG exstyle = Window->ExStyle;
    LONG adjustedStyle;
    DWORD adjust;
    INT xinc, yinc;
    RECT rc = Window->rcWindow;

    if ((style & WS_CAPTION) == WS_CAPTION)
        adjustedStyle = style & ~WS_BORDER; /* WS_CAPTION = WS_DLGFRAME | WS_BORDER */
    else
        adjustedStyle = style;

    if (Window->spwndParent)
        IntGetClientRect(Window->spwndParent, &rc);

    adjust = IntGetWindowBorders(adjustedStyle, exstyle);

    // Handle special case while maximized. CORE-15893
    if ((adjustedStyle & WS_THICKFRAME) && !(adjustedStyle & WS_CHILD) && !(adjustedStyle & WS_MINIMIZE))
         adjust += 1;

    xinc = yinc = adjust;

    if ((adjustedStyle & WS_THICKFRAME) && (adjustedStyle & WS_CHILD) && !(adjustedStyle & WS_MINIMIZE))
    {
        xinc += UserGetSystemMetrics(SM_CXFRAME) - UserGetSystemMetrics(SM_CXDLGFRAME);
        yinc += UserGetSystemMetrics(SM_CYFRAME) - UserGetSystemMetrics(SM_CYDLGFRAME);
    }

    RECTL_vInflateRect( &rc,
                        xinc * UserGetSystemMetrics(SM_CXBORDER),
                        yinc * UserGetSystemMetrics(SM_CYBORDER) );

    *prc = rc;
    *pxinc = -rc.left;
    *pyinc = -rc.top;
}

/* A window with a caption and a maximize box: it maximizes to the work area */
static BOOL
IntIsCaptionedMaximizable(LONG Style)
{
   return !(Style & WS_CHILD) && (Style & WS_CAPTION) == WS_CAPTION && (Style & WS_MAXIMIZEBOX);
}

/* The windows whose behaviour when moved or hidden while maximized is known: top-level ones with a caption and a
   maximize box, and popups with neither */
static BOOL
IntHasKnownMaximize(PWND Wnd)
{
   LONG Style = Wnd->style;
   BOOL bPopup = (Style & (WS_CHILD | WS_POPUP)) == WS_POPUP && (Style & WS_CAPTION) != WS_CAPTION &&
                 !(Style & WS_MAXIMIZEBOX);

   return (bPopup || IntIsCaptionedMaximizable(Style)) &&
          Wnd->spwndParent && UserIsDesktopWindow(Wnd->spwndParent);
}

/* TRUE when the window covers the work area, as one does that is where maximizing put it */
static BOOL
IntCoversWorkArea(PWND Wnd)
{
   PMONITOR pmonitor = UserGetPrimaryMonitor();

   return pmonitor && Wnd->rcWindow.left <= pmonitor->rcWork.left && Wnd->rcWindow.top <= pmonitor->rcWork.top &&
          Wnd->rcWindow.right >= pmonitor->rcWork.right && Wnd->rcWindow.bottom >= pmonitor->rcWork.bottom;
}

/* TRUE when most of the window is on the primary monitor, or it is on none */
static BOOL
IntOnPrimaryMonitor(PWND Wnd)
{
   return UserMonitorFromRect((PRECTL)&Wnd->rcWindow, MONITOR_DEFAULTTOPRIMARY) == UserGetPrimaryMonitor();
}

/* SetWindowPos or MoveWindow has been called for Wnd, which was at Old and had OldStyle before */
static VOID
IntNoteMaximizedMove(PWND Wnd, const RECT *Old, LONG OldStyle)
{
   LONG Style = Wnd->style;

   if ((Style & (WS_MAXIMIZE | WS_MINIMIZE)) != WS_MAXIMIZE ||
       (OldStyle & (WS_MAXIMIZE | WS_MINIMIZE)) != WS_MAXIMIZE || !IntHasKnownMaximize(Wnd) ||
       RtlEqualMemory(Old, &Wnd->rcWindow, sizeof(*Old)))
   {
      return;
   }

   /* Nothing is kept about a window that was moved to another monitor */
   if (!IntOnPrimaryMonitor(Wnd))
   {
      Wnd->MaxMoved = Wnd->MaxMovedHidden = 0;
      return;
   }

   Wnd->MaxMoved = 1;
   if (!(Style & WS_VISIBLE))
      Wnd->MaxMovedHidden = 1;
}

VOID FASTCALL
WinPosInitInternalPos(PWND Wnd, RECTL *RestoreRect)
{
   POINT Size;
   RECTL Rect = *RestoreRect;

   if (Wnd->spwndParent && !UserIsDesktopWindow(Wnd->spwndParent))
   {
      RECTL_vOffsetRect(&Rect,
                        -Wnd->spwndParent->rcClient.left,
                        -Wnd->spwndParent->rcClient.top);
   }

   Size.x = Rect.left;
   Size.y = Rect.top;

   if (!Wnd->InternalPosInitialized)
   {
      // FIXME: Use check point Atom..
      Wnd->InternalPos.flags = 0;
      Wnd->InternalPos.MaxPos.x  = Wnd->InternalPos.MaxPos.y  = -1;
      Wnd->InternalPos.IconPos.x = Wnd->InternalPos.IconPos.y = -1;
      Wnd->InternalPos.NormalRect = Rect;
      Wnd->InternalPosInitialized = TRUE;
   }

   if (Wnd->style & WS_MINIMIZE)
   {
      Wnd->InternalPos.IconPos = Size;
      Wnd->InternalPos.flags |= WPF_MININIT;
   }
   else if (Wnd->style & WS_MAXIMIZE)
   {
      Wnd->InternalPos.flags |= WPF_MAXINIT;

      if ( Wnd->spwndParent == Wnd->head.rpdesk->pDeskInfo->spwnd )
      {
         /* A window that SetWindowPos or MoveWindow moved away keeps that position, also one that covers its
            monitor */
         if ((Wnd->state & WNDS_MAXIMIZESTOMONITOR) && !Wnd->MaxMoved)
         {
            Wnd->InternalPos.flags &= ~WPF_MAXINIT;
            Wnd->InternalPos.MaxPos.x = Wnd->InternalPos.MaxPos.y = -1;
         }
         else
         {
            RECTL WorkArea;
            PMONITOR pmonitor = UserMonitorFromRect(&Rect, MONITOR_DEFAULTTOPRIMARY );
            // FIXME: support DPI aware, rcWorkDPI/Real etc..
            WorkArea = pmonitor->rcMonitor;

            if (Wnd->style & WS_MAXIMIZEBOX)
            {  // Support (Wnd->state & WNDS_HASCAPTION) || pmonitor->cFullScreen too.
               if ((Wnd->style & WS_CAPTION) == WS_CAPTION || !(Wnd->style & (WS_CHILD | WS_POPUP)))
               {
                  WorkArea = pmonitor->rcWork;
                  //ERR("rcWork\n");
               }
            }

            Wnd->InternalPos.MaxPos.x = Rect.left - WorkArea.left;
            Wnd->InternalPos.MaxPos.y = Rect.top  - WorkArea.top;

            /*ERR("WinPosIP 2 X %d = R.l %d - W.l %d | Y %d = R.t %d - W.t %d\n",
                                         Wnd->InternalPos.MaxPos.x,
                                         Rect.left, WorkArea.left,
                                         Wnd->InternalPos.MaxPos.y,
                                         Rect.top, WorkArea.top);*/
         }
      }
      else
         Wnd->InternalPos.MaxPos = Size;
   }
   else
   {
      /* Lie about the snap; Windows does this so applications don't save their
       * position as a snap but rather the unsnapped "real" position. */
      if (!IntIsWindowSnapped(Wnd) ||
          RECTL_bIsEmptyRect(&Wnd->InternalPos.NormalRect))
      {
         Wnd->InternalPos.NormalRect = Rect;
      }
   }
}

BOOL
FASTCALL
IntGetWindowPlacement(PWND Wnd, WINDOWPLACEMENT *lpwndpl)
{
   if (!Wnd) return FALSE;

   if(lpwndpl->length != sizeof(WINDOWPLACEMENT))
   {
      ERR("length mismatch: %u\n", lpwndpl->length);
      return FALSE;
   }

   lpwndpl->flags = 0;

   WinPosInitInternalPos(Wnd, &Wnd->rcWindow);

   lpwndpl->showCmd = SW_HIDE;

   if ( Wnd->style & WS_MINIMIZE )
      lpwndpl->showCmd = SW_SHOWMINIMIZED;
   else
      lpwndpl->showCmd = ( Wnd->style & WS_MAXIMIZE ) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL ;

   lpwndpl->rcNormalPosition = Wnd->InternalPos.NormalRect;

   if (Wnd->InternalPos.flags & WPF_MININIT) // Return if it was set!
   {
      lpwndpl->ptMinPosition.x = Wnd->InternalPos.IconPos.x;
      lpwndpl->ptMinPosition.y = Wnd->InternalPos.IconPos.y;
   }
   else
      lpwndpl->ptMinPosition.x = lpwndpl->ptMinPosition.y = -1;

   if ( Wnd->InternalPos.flags & WPF_MAXINIT && // Return if set and not maximized to monitor!
        (!(Wnd->state & WNDS_MAXIMIZESTOMONITOR) || Wnd->MaxMoved))
   {
      lpwndpl->ptMaxPosition.x = Wnd->InternalPos.MaxPos.x;
      lpwndpl->ptMaxPosition.y = Wnd->InternalPos.MaxPos.y;

      /* A top-level window maximized to its default position, the one that reaches over the frame, has no
         position of its own to give */
      if (Wnd->spwndParent == Wnd->head.rpdesk->pDeskInfo->spwnd)
      {
         RECT rcMax;
         INT xinc, yinc;

         /* the one of the maximized window, also while it is minimized */
         IntGetMaximizeRect(Wnd, Wnd->style & ~WS_MINIMIZE, &rcMax, &xinc, &yinc);
         if (lpwndpl->ptMaxPosition.x == -xinc && lpwndpl->ptMaxPosition.y == -yinc)
            lpwndpl->ptMaxPosition.x = lpwndpl->ptMaxPosition.y = -1;
      }
   }
   else
      lpwndpl->ptMaxPosition.x = lpwndpl->ptMaxPosition.y = -1;

   if ( Wnd->spwndParent == Wnd->head.rpdesk->pDeskInfo->spwnd &&
       !(Wnd->ExStyle & WS_EX_TOOLWINDOW))
   {
      PMONITOR pmonitor = UserMonitorFromRect(&lpwndpl->rcNormalPosition, MONITOR_DEFAULTTOPRIMARY );

      // FIXME: support DPI aware, rcWorkDPI/Real etc..
      if (Wnd->InternalPos.flags & WPF_MININIT)
      {
         lpwndpl->ptMinPosition.x -= (pmonitor->rcWork.left - pmonitor->rcMonitor.left);
         lpwndpl->ptMinPosition.y -= (pmonitor->rcWork.top - pmonitor->rcMonitor.top);
      }
      RECTL_vOffsetRect(&lpwndpl->rcNormalPosition,
                         pmonitor->rcMonitor.left - pmonitor->rcWork.left,
                         pmonitor->rcMonitor.top  - pmonitor->rcWork.top);
   }

   if ( Wnd->InternalPos.flags & WPF_RESTORETOMAXIMIZED || Wnd->style & WS_MAXIMIZE )
      lpwndpl->flags |= WPF_RESTORETOMAXIMIZED;

   if ( ((Wnd->style & (WS_CHILD|WS_POPUP)) == WS_CHILD) && Wnd->InternalPos.flags & WPF_SETMINPOSITION)
      lpwndpl->flags |= WPF_SETMINPOSITION;

   return TRUE;
}

/* make sure the specified rect is visible on screen */
static void make_rect_onscreen( RECT *rect )
{
    PMONITOR pmonitor = UserMonitorFromRect( rect, MONITOR_DEFAULTTONEAREST ); // Wine uses this.

    //  FIXME: support DPI aware, rcWorkDPI/Real etc..
    if (!pmonitor) return;
    /* FIXME: map coordinates from rcWork to rcMonitor */
    if (rect->right <= pmonitor->rcWork.left)
    {
        rect->right += pmonitor->rcWork.left - rect->left;
        rect->left = pmonitor->rcWork.left;
    }
    else if (rect->left >= pmonitor->rcWork.right)
    {
        rect->left += pmonitor->rcWork.right - rect->right;
        rect->right = pmonitor->rcWork.right;
    }
    if (rect->bottom <= pmonitor->rcWork.top)
    {
        rect->bottom += pmonitor->rcWork.top - rect->top;
        rect->top = pmonitor->rcWork.top;
    }
    else if (rect->top >= pmonitor->rcWork.bottom)
    {
        rect->top += pmonitor->rcWork.bottom - rect->bottom;
        rect->bottom = pmonitor->rcWork.bottom;
    }
}

/* make sure the specified point is visible on screen */
static void make_point_onscreen( POINT *pt )
{
    RECT rect;

    RECTL_vSetRect( &rect, pt->x, pt->y, pt->x + 1, pt->y + 1 );
    make_rect_onscreen( &rect );
    pt->x = rect.left;
    pt->y = rect.top;
}

BOOL FASTCALL
IntSetWindowPlacement(PWND Wnd, WINDOWPLACEMENT *wpl, UINT Flags)
{
   BOOL sAsync;
   BOOL MaxDefault = FALSE;
   UINT SWP_Flags;

   if (!Wnd || Wnd == Wnd->head.rpdesk->pDeskInfo->spwnd) return FALSE;

   /* The icon position and the normal rectangle of a top-level window come relative to the work area, as
      IntGetWindowPlacement gives them: back to screen coordinates, the ones of InternalPos and of the window */
   if ((Flags & (PLACE_MIN | PLACE_RECT)) &&
       Wnd->spwndParent == Wnd->head.rpdesk->pDeskInfo->spwnd && !(Wnd->ExStyle & WS_EX_TOOLWINDOW))
   {
      PMONITOR pmonitor;

      /* The monitor of the normal rectangle, brought up to date as IntGetWindowPlacement does before it picks one */
      WinPosInitInternalPos(Wnd, &Wnd->rcWindow);
      pmonitor = UserMonitorFromRect(&Wnd->InternalPos.NormalRect, MONITOR_DEFAULTTOPRIMARY);

      /* rcNormalPosition is only valid with PLACE_RECT (NtUserSetInternalWindowPos may pass the icon position
         alone). It is relative to the work area of the monitor IntGetWindowPlacement took the offset from: the
         window's own one when it fits, which a placement that GetWindowPlacement gave back always does */
      if (Flags & PLACE_RECT)
         pmonitor = UserMonitorFromWorkAreaRect(&wpl->rcNormalPosition, pmonitor);

      if (pmonitor)
      {
         LONG dx = pmonitor->rcWork.left - pmonitor->rcMonitor.left;
         LONG dy = pmonitor->rcWork.top - pmonitor->rcMonitor.top;

         if (Flags & PLACE_MIN)
         {
            wpl->ptMinPosition.x += dx;
            wpl->ptMinPosition.y += dy;
         }
         if (Flags & PLACE_RECT)
            RECTL_vOffsetRect(&wpl->rcNormalPosition, dx, dy);
      }
   }

   if ( Flags & PLACE_MIN) make_point_onscreen( &wpl->ptMinPosition );
   /* The maximize position of a top-level window that is not set or is 0,0 is the default one: the window
      is maximized over its frame and keeps no position */
   if ((Flags & PLACE_MAX) && Wnd->spwndParent == Wnd->head.rpdesk->pDeskInfo->spwnd &&
       ((wpl->ptMaxPosition.x == -1 && wpl->ptMaxPosition.y == -1) ||
        (wpl->ptMaxPosition.x == 0 && wpl->ptMaxPosition.y == 0)))
   {
      MaxDefault = TRUE;
      wpl->ptMaxPosition.x = wpl->ptMaxPosition.y = -1;
   }
   if ((Flags & PLACE_MAX) && !MaxDefault) make_point_onscreen( &wpl->ptMaxPosition );
   if ( Flags & PLACE_RECT) make_rect_onscreen( &wpl->rcNormalPosition );

   if ( Flags & PLACE_MIN ) Wnd->InternalPos.IconPos = wpl->ptMinPosition;
   if ( Flags & PLACE_MAX )
   {
      Wnd->InternalPos.MaxPos = wpl->ptMaxPosition;
      /* the caller's position now, not the one of an earlier move */
      Wnd->MaxMoved = Wnd->MaxMovedHidden = 0;
   }
   if ( Flags & PLACE_RECT) Wnd->InternalPos.NormalRect = wpl->rcNormalPosition;

   SWP_Flags = SWP_NOZORDER | SWP_NOACTIVATE | ((wpl->flags & WPF_ASYNCWINDOWPLACEMENT) ? SWP_ASYNCWINDOWPOS : 0);

   if (Wnd->style & WS_MINIMIZE )
   {
      if (Flags & PLACE_MIN || Wnd->InternalPos.flags & WPF_SETMINPOSITION)
      {
         co_WinPosSetWindowPos(Wnd, HWND_TOP,
                               wpl->ptMinPosition.x, wpl->ptMinPosition.y, 0, 0,
                               SWP_NOSIZE | SWP_Flags);
         Wnd->InternalPos.flags |= WPF_MININIT;
      }
   }
   else if (Wnd->style & WS_MAXIMIZE )
   {
      if ((Flags & PLACE_MAX) && !MaxDefault)
      {
         co_WinPosSetWindowPos(Wnd, HWND_TOP,
                               wpl->ptMaxPosition.x, wpl->ptMaxPosition.y, 0, 0,
                               SWP_NOSIZE | SWP_Flags);
         Wnd->InternalPos.flags |= WPF_MAXINIT;
      }
   }
   else if (Flags & PLACE_RECT)
   {
      co_WinPosSetWindowPos(Wnd, HWND_TOP,
                            wpl->rcNormalPosition.left, wpl->rcNormalPosition.top,
                            wpl->rcNormalPosition.right - wpl->rcNormalPosition.left,
                            wpl->rcNormalPosition.bottom - wpl->rcNormalPosition.top,
                            SWP_Flags);
   }

   sAsync = (Wnd->head.pti->MessageQueue != gptiCurrent->MessageQueue && wpl->flags & WPF_ASYNCWINDOWPLACEMENT);

   /* The placement replaces what a minimized window remembers of having been maximized: SW_SHOWNORMAL and
      SW_RESTORE give the normal position, as on Windows. WPF_RESTORETOMAXIMIZED is taken over below if the window
      stays minimized. An asynchronous call does not take it over, so it leaves the flag alone */
   if ((Wnd->style & WS_MINIMIZE) && !sAsync)
      Wnd->InternalPos.flags &= ~WPF_RESTORETOMAXIMIZED;

   if ( sAsync )
      co_IntSendMessageNoWait( UserHMGetHandle(Wnd), WM_ASYNC_SHOWWINDOW, wpl->showCmd, 0 );
   else
      co_WinPosShowWindow(Wnd, wpl->showCmd);

   if ( Wnd->style & WS_MINIMIZE && !sAsync )
   {
      if ( wpl->flags & WPF_SETMINPOSITION )
         Wnd->InternalPos.flags |= WPF_SETMINPOSITION;

      if ( wpl->flags & WPF_RESTORETOMAXIMIZED )
         Wnd->InternalPos.flags |= WPF_RESTORETOMAXIMIZED;
   }
   return TRUE;
}

UINT
FASTCALL
co_WinPosArrangeIconicWindows(PWND parent)
{
   RECTL rectParent;
   PWND Child;
   INT x, y, xspacing, yspacing, sx, sy;
   HWND *List, *phWnd;
   USER_HELD_POOL_ENTRY HeldList;

   ASSERT_REFS_CO(parent);

   IntGetClientRect( parent, &rectParent );
   // FIXME: Support Minimize Metrics gspv.mm.iArrange.
   // Default: ARW_BOTTOMLEFT
   x = rectParent.left;
   y = rectParent.bottom;

   xspacing = UserGetSystemMetrics(SM_CXMINIMIZED);
   yspacing = UserGetSystemMetrics(SM_CYMINIMIZED);

   /* co_WinPosSetWindowPos calls out and any child can be destroyed or moved meanwhile: the walk goes over the
      children as they were, by handle, each one found again and tested to be still a child of parent, instead
      of reading spwndNext of a child that may be gone */
   List = IntWinListChildren(parent);
   if (!List)
      return yspacing;
   UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);

   for (phWnd = List; *phWnd; ++phWnd)
   {
      Child = ValidateHwndNoErr(*phWnd);
      if (!Child || Child->spwndParent != parent)
         continue;

      if((Child->style & WS_MINIMIZE) != 0 )
      {
         USER_REFERENCE_ENTRY Ref;
         UserRefObjectCo(Child, &Ref);

         sx = x + UserGetSystemMetrics(SM_CXBORDER);
         sy = y - yspacing - UserGetSystemMetrics(SM_CYBORDER);

         Child->InternalPos.IconPos.x = sx;
         Child->InternalPos.IconPos.y = sy;
         Child->InternalPos.flags |= WPF_MININIT;

         co_WinPosSetWindowPos( Child, 0, sx, sy, xspacing, yspacing, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_ASYNCWINDOWPOS);

         UserDerefObjectCo(Child);

         if (x <= rectParent.right - xspacing)
            x += xspacing;
         else
         {
            x = rectParent.left;
            y -= yspacing;
         }
      }
   }
   UserFreePoolCo(&HeldList);
   return yspacing;
}

static VOID FASTCALL
WinPosFindIconPos(PWND Window, POINT *Pos)
{
   RECT rectParent;
   PWND pwndChild, pwndParent;
   int x, y, xspacing, yspacing;

   pwndParent = Window->spwndParent;
   /* A window that is being destroyed has no parent any more: nothing to place it in */
   if (!pwndParent || UserIsDesktopWindow(pwndParent))
   {
      ERR("FIXME: Parent is Desktop, Min off screen!\n");
      /* FIXME: ReactOS doesn't support iconic minimize to desktop */
      Pos->x = Pos->y = -32000;
      Window->InternalPos.flags |= WPF_MININIT;
      Window->InternalPos.IconPos.x = Pos->x;
      Window->InternalPos.IconPos.y = Pos->y;
      return;
   }

   IntGetClientRect( pwndParent, &rectParent );
   // FIXME: Support Minimize Metrics gspv.mm.iArrange.
   // Default: ARW_BOTTOMLEFT
   x = rectParent.left;
   y = rectParent.bottom;

   xspacing = UserGetSystemMetrics(SM_CXMINIMIZED);
   yspacing = UserGetSystemMetrics(SM_CYMINIMIZED);

   // Set to default position when minimized.
   Pos->x = x + UserGetSystemMetrics(SM_CXBORDER);
   Pos->y = y - yspacing - UserGetSystemMetrics(SM_CYBORDER);

   for (pwndChild = pwndParent->spwndChild; pwndChild; pwndChild = pwndChild->spwndNext)
   {
        if (pwndChild == Window) continue;

        if ((pwndChild->style & (WS_VISIBLE|WS_MINIMIZE)) != (WS_VISIBLE|WS_MINIMIZE) )
        {
            continue;
        }

        if ( pwndChild->InternalPos.IconPos.x != Pos->x && pwndChild->InternalPos.IconPos.y != Pos->y )
        {
           break;
        }
        if (x <= rectParent.right - xspacing)
            x += xspacing;
        else
        {
            x = rectParent.left;
            y -= yspacing;
        }
        Pos->x = x + UserGetSystemMetrics(SM_CXBORDER);
        Pos->y = y - yspacing - UserGetSystemMetrics(SM_CYBORDER);
   }

   Window->InternalPos.IconPos.x = Pos->x;
   Window->InternalPos.IconPos.y = Pos->y;
   Window->InternalPos.flags |= WPF_MININIT;
   TRACE("Position is set! X:%d Y:%d\n",Pos->x,Pos->y);
   return;
}

BOOL
UserHasWindowEdge(DWORD Style, DWORD ExStyle)
{
   if (Style & WS_MINIMIZE)
      return TRUE;
   if (ExStyle & WS_EX_DLGMODALFRAME)
      return TRUE;
   if (ExStyle & WS_EX_STATICEDGE)
      return FALSE;
   if (Style & WS_THICKFRAME)
      return TRUE;
   Style &= WS_CAPTION;
   if (Style == WS_DLGFRAME || Style == WS_CAPTION)
      return TRUE;
   return FALSE;
}

VOID FASTCALL
IntGetWindowBorderMeasures(PWND Wnd, UINT *cx, UINT *cy)
{
   if(HAS_DLGFRAME(Wnd->style, Wnd->ExStyle) && !(Wnd->style & WS_MINIMIZE))
   {
      *cx = UserGetSystemMetrics(SM_CXDLGFRAME);
      *cy = UserGetSystemMetrics(SM_CYDLGFRAME);
   }
   else
   {
      if(HAS_THICKFRAME(Wnd->style, Wnd->ExStyle)&& !(Wnd->style & WS_MINIMIZE))
      {
         *cx = UserGetSystemMetrics(SM_CXFRAME);
         *cy = UserGetSystemMetrics(SM_CYFRAME);
      }
      else if(HAS_THINFRAME(Wnd->style, Wnd->ExStyle))
      {
         *cx = UserGetSystemMetrics(SM_CXBORDER);
         *cy = UserGetSystemMetrics(SM_CYBORDER);
      }
      else
      {
         *cx = *cy = 0;
      }
   }
}

VOID
UserGetWindowBorders(DWORD Style, DWORD ExStyle, SIZE *Size, BOOL WithClient)
{
   DWORD Border = 0;

   if (UserHasWindowEdge(Style, ExStyle))
      Border += 2;
   else if ((ExStyle & (WS_EX_STATICEDGE|WS_EX_DLGMODALFRAME)) == WS_EX_STATICEDGE)
      Border += 1; /* for the outer frame always present */
   if ((ExStyle & WS_EX_CLIENTEDGE) && WithClient)
      Border += 2;
   if (Style & WS_CAPTION || ExStyle & WS_EX_DLGMODALFRAME)
      Border ++; /* The other border */
   Size->cx = Size->cy = Border;
   if ((Style & WS_THICKFRAME) && !(Style & WS_MINIMIZE)) /* The resize border */
   {
      Size->cx += UserGetSystemMetrics(SM_CXFRAME) - UserGetSystemMetrics(SM_CXDLGFRAME);
      Size->cy += UserGetSystemMetrics(SM_CYFRAME) - UserGetSystemMetrics(SM_CYDLGFRAME);
   }
   Size->cx *= UserGetSystemMetrics(SM_CXBORDER);
   Size->cy *= UserGetSystemMetrics(SM_CYBORDER);
}

//
// Fix CORE-5177
// See winetests:user32:win.c:wine_AdjustWindowRectEx, 
// Simplified version.
//
DWORD IntGetWindowBorders(DWORD Style, DWORD ExStyle)
{
    DWORD adjust = 0;

    if ( ExStyle & WS_EX_WINDOWEDGE )      // 1st
        adjust = 2; /* outer */
    else if ( ExStyle & WS_EX_STATICEDGE ) // 2nd
        adjust = 1; /* for the outer frame always present */

    if (ExStyle & WS_EX_CLIENTEDGE)
       adjust += 2;

    if ( Style & WS_CAPTION || ExStyle & WS_EX_DLGMODALFRAME )
        adjust++; /* The other border */

    return adjust;
}

/* SendMsg FALSE: the values the system would give the window, without asking the window (WM_GETMINMAXINFO) */
static UINT FASTCALL
IntWinPosGetMinMaxInfo(PWND Window, POINT* MaxSize, POINT* MaxPos,
                       POINT* MinTrack, POINT* MaxTrack, BOOL SendMsg)
{
    MINMAXINFO MinMax;
    PMONITOR monitor;
    INT xinc, yinc;
    LONG style = Window->style;
    RECT rc;

    ASSERT_REFS_CO(Window);

    /* Compute default values */

    rc = Window->rcWindow;
    MinMax.ptReserved.x = rc.left;
    MinMax.ptReserved.y = rc.top;

    /* The default maximized size is the same while a window is minimized, as on Windows */
    IntGetMaximizeRect(Window, style & ~WS_MINIMIZE, &rc, &xinc, &yinc);

    MinMax.ptMaxSize.x = rc.right - rc.left;
    MinMax.ptMaxSize.y = rc.bottom - rc.top;
    if (style & (WS_DLGFRAME | WS_BORDER))
    {
        MinMax.ptMinTrackSize.x = UserGetSystemMetrics(SM_CXMINTRACK);
        MinMax.ptMinTrackSize.y = UserGetSystemMetrics(SM_CYMINTRACK);
    }
    else
    {
        MinMax.ptMinTrackSize.x = 2 * xinc;
        MinMax.ptMinTrackSize.y = 2 * yinc;
    }
    MinMax.ptMaxTrackSize.x = UserGetSystemMetrics(SM_CXMAXTRACK);
    MinMax.ptMaxTrackSize.y = UserGetSystemMetrics(SM_CYMAXTRACK);
    MinMax.ptMaxPosition.x = -xinc;
    MinMax.ptMaxPosition.y = -yinc;

    if (!EMPTYPOINT(Window->InternalPos.MaxPos)) MinMax.ptMaxPosition = Window->InternalPos.MaxPos;

    if (SendMsg)
        co_IntSendMessage(UserHMGetHandle(Window), WM_GETMINMAXINFO, 0, (LPARAM)&MinMax);

    /* if the app didn't change the values, adapt them for the current monitor */
    if ((monitor = UserGetPrimaryMonitor()))
    {
        RECT rc_work;

        rc_work = monitor->rcMonitor;

        if (style & WS_MAXIMIZEBOX)
        {
            if ((style & WS_CAPTION) == WS_CAPTION || !(style & (WS_CHILD | WS_POPUP)))
               rc_work = monitor->rcWork;
        }

        if (MinMax.ptMaxSize.x == UserGetSystemMetrics(SM_CXSCREEN) + 2 * xinc &&
            MinMax.ptMaxSize.y == UserGetSystemMetrics(SM_CYSCREEN) + 2 * yinc)
        {
            MinMax.ptMaxSize.x = (rc_work.right - rc_work.left) + 2 * xinc;
            MinMax.ptMaxSize.y = (rc_work.bottom - rc_work.top) + 2 * yinc;
        }
        if (MinMax.ptMaxPosition.x == -xinc && MinMax.ptMaxPosition.y == -yinc)
        {
            MinMax.ptMaxPosition.x = rc_work.left - xinc;
            MinMax.ptMaxPosition.y = rc_work.top - yinc;
        }
        if (MinMax.ptMaxSize.x >= (monitor->rcMonitor.right - monitor->rcMonitor.left) &&
            MinMax.ptMaxSize.y >= (monitor->rcMonitor.bottom - monitor->rcMonitor.top) )
        {
            Window->state |= WNDS_MAXIMIZESTOMONITOR;
        }
        else
            Window->state &= ~WNDS_MAXIMIZESTOMONITOR;
    }


    MinMax.ptMaxTrackSize.x = max(MinMax.ptMaxTrackSize.x,
                                  MinMax.ptMinTrackSize.x);
    MinMax.ptMaxTrackSize.y = max(MinMax.ptMaxTrackSize.y,
                                  MinMax.ptMinTrackSize.y);

    if (MaxSize)
       *MaxSize = MinMax.ptMaxSize;
    if (MaxPos)
       *MaxPos = MinMax.ptMaxPosition;
    if (MinTrack)
       *MinTrack = MinMax.ptMinTrackSize;
    if (MaxTrack)
       *MaxTrack = MinMax.ptMaxTrackSize;

    return 0; // FIXME: What does it return? Wine returns MINMAXINFO.
}

UINT FASTCALL
co_WinPosGetMinMaxInfo(PWND Window, POINT* MaxSize, POINT* MaxPos,
                       POINT* MinTrack, POINT* MaxTrack)
{
    return IntWinPosGetMinMaxInfo(Window, MaxSize, MaxPos, MinTrack, MaxTrack, TRUE);
}

/*
 * The refit after a display mode or work area change is queued to the thread that owns each window (also for the windows
 * of the thread that made the change: Windows places those only after the caller reads its queue, with no message inside
 * the call, as measured). The state is kept on the window and on the thread, nothing on a stack is linked from global
 * data:
 * - WNDS2_REFITQUEUED on the window: a refit message is queued and not yet handled; a new request does not queue another
 *   (the handler takes the latest sizes, below);
 * - TIF_REFITRUNNING on the thread: the thread is placing one of its windows. A request made from inside the messages of
 *   that refit for a window of the same thread (a work area or mode change from WM_GETMINMAXINFO) is dropped: the window
 *   is placed once (2 WM_GETMINMAXINFO, depth 1, as measured on Windows 10), there is no second pass and no nesting.
 * The screen sizes of the latest mode change are kept here for the handlers of the windows that are not maximized.
 */
static LONG gRefitOldCx, gRefitOldCy, gRefitNewCx, gRefitNewCy;

static VOID
IntRefitQueue(PWND pwnd, UINT Msg)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    HWND hwnd = UserHMGetHandle(pwnd);
    MSG Post;

    if (pwnd->state2 & WNDS2_REFITQUEUED)
        return;
    if (pti != NULL && pwnd->head.pti == pti && (pti->TIF_flags & TIF_REFITRUNNING))
        return;

    /* An internal event of the thread of the window (the kind that carries an activation): it is taken when that thread
       reads its queue with GetMessage / PeekMessage, not while it waits inside a send. Nothing points into it; it goes
       with the queue of the thread. */
    Post.hwnd = hwnd;
    Post.message = Msg;
    Post.wParam = 0;
    Post.lParam = 0;
    Post.time = 0;
    pwnd->state2 |= WNDS2_REFITQUEUED;
    if (!MsqPostMessage(pwnd->head.pti, &Post, FALSE, QS_EVENT, POSTEVENT_REFIT, 0))
        pwnd->state2 &= ~WNDS2_REFITQUEUED;
}

/* One pass for a maximized window: the order measured on Windows 10 is WM_WINDOWPOSCHANGING (flags NOZORDER | NOACTIVATE,
   the new size) first, then WM_GETMINMAXINFO, then WM_WINDOWPOSCHANGED and WM_SIZE. The size for the first message is the
   one the system would give the window; the window's answer to WM_GETMINMAXINFO decides the final rectangle. The answer
   to the first message is not read back (what Windows does with a changed WINDOWPOS there is not measured). */
static VOID
IntRefitMaximizedPass(PWND pwnd)
{
    POINT Size, Pos;

    IntWinPosGetMinMaxInfo(pwnd, &Size, &Pos, NULL, NULL, FALSE);
    {
        WINDOWPOS WinPos;

        RtlZeroMemory(&WinPos, sizeof(WinPos));
        WinPos.hwnd = UserHMGetHandle(pwnd);
        WinPos.hwndInsertAfter = NULL;
        WinPos.x = Pos.x;
        WinPos.y = Pos.y;
        WinPos.cx = Size.x;
        WinPos.cy = Size.y;
        WinPos.flags = SWP_NOZORDER | SWP_NOACTIVATE;
        co_IntSendMessage(WinPos.hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&WinPos);
    }
    if (!(pwnd->state & WNDS_DESTROYED) && (pwnd->style & WS_MAXIMIZE))
    {
        co_WinPosGetMinMaxInfo(pwnd, &Size, &Pos, NULL, NULL);
        /* the callbacks can have made the window a child (SetParent) or minimized it: it is placed only while it is still
           a maximized top-level window of the desktop */
        if (!(pwnd->state & WNDS_DESTROYED) && (pwnd->style & (WS_MAXIMIZE | WS_MINIMIZE | WS_CHILD)) == WS_MAXIMIZE &&
            pwnd->head.rpdesk != NULL && pwnd->head.rpdesk->pDeskInfo != NULL &&
            pwnd->spwndParent == pwnd->head.rpdesk->pDeskInfo->spwnd &&
            (pwnd->rcWindow.left != Pos.x || pwnd->rcWindow.top != Pos.y ||
             pwnd->rcWindow.right - pwnd->rcWindow.left != Size.x ||
             pwnd->rcWindow.bottom - pwnd->rcWindow.top != Size.y))
        {
            /* WM_WINDOWPOSCHANGING has been sent above */
            co_WinPosSetWindowPos(pwnd, NULL, Pos.x, Pos.y, Size.x, Size.y,
                                  SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
        }
    }
}

/*
 * co_WinPosRefitMaximizedWindow
 *
 * Runs in the thread of pwnd when it reads its queue (WM_ASYNC_REFITMAXIMIZED). One pass.
 */
VOID FASTCALL
co_WinPosRefitMaximizedWindow(PWND pwnd)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    USER_REFERENCE_ENTRY Ref;
    BOOL Was;

    pwnd->state2 &= ~WNDS2_REFITQUEUED;
    if ((pwnd->style & (WS_MAXIMIZE | WS_MINIMIZE | WS_CHILD)) != WS_MAXIMIZE)
        return;

    Was = !!(pti->TIF_flags & TIF_REFITRUNNING);
    pti->TIF_flags |= TIF_REFITRUNNING;
    UserRefObjectCo(pwnd, &Ref);
    IntRefitMaximizedPass(pwnd);
    UserDerefObjectCo(pwnd);
    if (!Was)
        pti->TIF_flags &= ~TIF_REFITRUNNING;
}

/*
 * co_WinPosRefitMaximized
 *
 * The monitor or its work area has changed (a new display mode, SPI_SETWORKAREA): the maximized top-level windows of the
 * desktop are placed again at their maximized position and size for the new area, each in the thread that owns it. The
 * refit of a window goes through WM_GETMINMAXINFO and co_WinPosSetWindowPos (see IntRefitMaximizedPass), so the usual
 * WM_WINDOWPOSCHANGED, WM_SIZE and WM_MOVE follow. This function does not wait for any thread and calls no window: every
 * window gets a queued internal message (the mechanism of SWP_ASYNCWINDOWPOS and ShowWindowAsync, also for the windows
 * of the caller's own thread), so a thread that does not read its queue keeps its window as it was until it does, and
 * does not delay the caller. Windows that are not maximized (and minimized ones, which are placed when they are
 * restored) are not touched.
 */
VOID FASTCALL
co_WinPosRefitMaximized(PDESKTOP pdesk)
{
    PWND pwndDesktop, pwnd;
    HWND *List;
    UINT i;

    if (pdesk == NULL || pdesk->pDeskInfo == NULL)
        return;
    pwndDesktop = pdesk->pDeskInfo->spwnd;
    if (pwndDesktop == NULL)
        return;

    List = IntWinListChildren(pwndDesktop);
    if (List == NULL)
        return;

    for (i = 0; List[i]; i++)
    {
        pwnd = ValidateHwndNoErr(List[i]);
        if (pwnd == NULL || pwnd->spwndParent != pwndDesktop)
            continue;
        if (!(pwnd->style & WS_MAXIMIZE) || (pwnd->style & (WS_MINIMIZE | WS_CHILD)))
            continue;

        IntRefitQueue(pwnd, WM_ASYNC_REFITMAXIMIZED);
    }
    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
}

/*
 * IntRefitScale
 *
 * The position of a window along one axis (p >= 0) after the screen went from Old to New pixels: the screen grew: the
 * position scaled by New/Old and rounded half up; the screen shrank: 0 stays 0, else the same value rounded up
 * (ceil(p*New/Old + 1/2)). Integer arithmetic only.
 */
static LONG
IntRefitScale(LONG p, LONG Old, LONG New)
{
    LONGLONG Num, Den;

    if (Old <= 0 || New <= 0 || Old == New)
        return p;
    Num = 2LL * p * New + Old;
    Den = 2LL * Old;
    if (New >= Old)
        return (LONG)(Num / Den);
    if (p == 0)
        return 0;
    return (LONG)((Num + Den - 1) / Den);
}

/*
 * IntRefitNormalRect
 *
 * Where the rectangle of a window that is not maximized (Maximized FALSE: the window rectangle) or the restore rectangle
 * of a maximized one (Maximized TRUE) goes when the screen changes from OldCx x OldCy to NewCx x NewCy pixels and the
 * work area is Work. These expressions reproduce every point measured on Windows 10 (576 points: four pairs of modes
 * between 800x600, 1024x768, 1280x800 and 1440x900 in both directions, the taskbar shown and auto-hide): the size is
 * kept except for a window that does not fit at all, and
 *  - a window that covers the old screen from its corner becomes (-8,-8,NewCx+8,NewCy+8) (not for a restore rectangle);
 *  - a window larger than the work area by more than 14 on both axes becomes (-6,1,right+6,bottom+6), a restore
 *    rectangle (-7,-7,right+7,bottom+7), of the work area;
 *  - otherwise per axis: a negative start goes to -7 (x) and 0 (y), for a restore rectangle to -8; a start that is not
 *    negative is scaled (IntRefitScale) and then kept so that the far edge is at most 7 beyond the work area (a restore
 *    rectangle: an edge that reaches 7 beyond it ends 8 beyond).
 * Not measured: other mode pairs and a second monitor (the rule is a fit, not an explanation), windows with a negative
 * start on one axis only, a work area that does not start at 0,0.
 */
static VOID
IntRefitNormalRect(BOOL Maximized, const RECTL *In, LONG OldCx, LONG OldCy, LONG NewCx, LONG NewCy,
                   const RECTL *Work, RECTL *Out)
{
    LONG w = In->right - In->left, h = In->bottom - In->top, x, y;

    if (!Maximized && In->left <= 0 && In->top <= 0 && In->right >= OldCx && In->bottom >= OldCy)
    {
        Out->left = Out->top = -8;
        Out->right = NewCx + 8;
        Out->bottom = NewCy + 8;
        return;
    }
    if (w > (Work->right - Work->left) + 14 && h > (Work->bottom - Work->top) + 14)
    {
        if (Maximized)
        {
            Out->left = Out->top = -7;
            Out->right = Work->right + 7;
            Out->bottom = Work->bottom + 7;
        }
        else
        {
            Out->left = -6;
            Out->top = 1;
            Out->right = Work->right + 6;
            Out->bottom = Work->bottom + 6;
        }
        return;
    }

    x = (In->left >= 0) ? IntRefitScale(In->left, OldCx, NewCx) : (Maximized ? -8 : -7);
    y = (In->top >= 0) ? IntRefitScale(In->top, OldCy, NewCy) : (Maximized ? -8 : 0);
    if (!Maximized)
    {
        if (x > Work->right + 7 - w) x = Work->right + 7 - w;
        if (y > Work->bottom + 7 - h) y = Work->bottom + 7 - h;
    }
    else
    {
        if (x + w >= Work->right + 7) x = Work->right + 8 - w;
        if (y + h >= Work->bottom + 7) y = Work->bottom + 8 - h;
    }
    Out->left = x;
    Out->top = y;
    Out->right = x + w;
    Out->bottom = y + h;
}

/*
 * co_WinPosRefitNormal
 *
 * The screen has gone from OldCx x OldCy to NewCx x NewCy pixels: the visible top-level windows with a caption that are
 * not maximized or minimized are placed by IntRefitNormalRect (a window that does not fit the work area at all is resized,
 * every other one keeps its size). Same shape as co_WinPosRefitMaximized: the handles are taken first, every window is
 * referenced around the callbacks and checked again after them. Windows without a caption (the shell's, popups, tool
 * windows) and hidden windows are left to their owners; minimized windows are not measured.
 */
static VOID
IntRefitNormalPass(PWND pwnd, LONG OldCx, LONG OldCy, LONG NewCx, LONG NewCy)
{
    PMONITOR monitor = UserGetPrimaryMonitor();
    RECTL New;

    if (monitor == NULL)
        return;

    /* the work area of now: a window that answers late is placed for the mode that is current when it does */
    IntRefitNormalRect(FALSE, &pwnd->rcWindow, OldCx, OldCy, NewCx, NewCy, &monitor->rcWork, &New);
    if (RtlEqualMemory(&New, &pwnd->rcWindow, sizeof(New)))
        return;

    /* The window is moved after the mode has changed and the desktop has been painted again: the pixels at its old place
       are not its pixels any more, so they are not copied (the window is painted again at the new place) */
    co_WinPosSetWindowPos(pwnd, NULL, New.left, New.top, New.right - New.left, New.bottom - New.top,
                          SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

/*
 * co_WinPosRefitNormalWindow
 *
 * Runs in the thread of pwnd when it reads its queue (WM_ASYNC_REFITNORMAL). One pass, with the screen sizes of the latest
 * mode change (a window that did not read its queue through two changes is placed once, for the latest one).
 */
VOID FASTCALL
co_WinPosRefitNormalWindow(PWND pwnd)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    USER_REFERENCE_ENTRY Ref;
    BOOL Was;

    pwnd->state2 &= ~WNDS2_REFITQUEUED;
    if (!(pwnd->style & WS_VISIBLE) || (pwnd->style & (WS_MINIMIZE | WS_CHILD | WS_MAXIMIZE)) ||
        (pwnd->style & WS_CAPTION) != WS_CAPTION || (gRefitOldCx == gRefitNewCx && gRefitOldCy == gRefitNewCy))
        return;

    Was = !!(pti->TIF_flags & TIF_REFITRUNNING);
    pti->TIF_flags |= TIF_REFITRUNNING;
    UserRefObjectCo(pwnd, &Ref);
    IntRefitNormalPass(pwnd, gRefitOldCx, gRefitOldCy, gRefitNewCx, gRefitNewCy);
    UserDerefObjectCo(pwnd);
    if (!Was)
        pti->TIF_flags &= ~TIF_REFITRUNNING;
}

VOID FASTCALL
co_WinPosRefitNormal(PDESKTOP pdesk, LONG OldCx, LONG OldCy, LONG NewCx, LONG NewCy)
{
    PWND pwndDesktop, pwnd;
    PMONITOR monitor;
    HWND *List;
    UINT i;

    if (pdesk == NULL || pdesk->pDeskInfo == NULL || (OldCx == NewCx && OldCy == NewCy))
        return;
    pwndDesktop = pdesk->pDeskInfo->spwnd;
    monitor = UserGetPrimaryMonitor();
    if (pwndDesktop == NULL || monitor == NULL)
        return;
    if (OldCx <= 0 || OldCy <= 0 || NewCx <= 0 || NewCy <= 0)
        return;
    gRefitOldCx = OldCx;
    gRefitOldCy = OldCy;
    gRefitNewCx = NewCx;
    gRefitNewCy = NewCy;

    List = IntWinListChildren(pwndDesktop);
    if (List == NULL)
        return;

    for (i = 0; List[i]; i++)
    {
        pwnd = ValidateHwndNoErr(List[i]);
        if (pwnd == NULL || pwnd->spwndParent != pwndDesktop)
            continue;
        if (!(pwnd->style & WS_VISIBLE) || (pwnd->style & (WS_MINIMIZE | WS_CHILD)) ||
            (pwnd->style & WS_CAPTION) != WS_CAPTION)
            continue;
        if (pwnd->style & WS_MAXIMIZE)
        {
            /* the rectangle the window returns to follows the mode too (no callback here, so no wait either) */
            if (pwnd->InternalPosInitialized)
            {
                RECTL New;

                IntRefitNormalRect(TRUE, &pwnd->InternalPos.NormalRect, OldCx, OldCy, NewCx, NewCy, &monitor->rcWork, &New);
                pwnd->InternalPos.NormalRect = New;
            }
            continue;
        }

        IntRefitQueue(pwnd, WM_ASYNC_REFITNORMAL);
    }
    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
}

static
BOOL
IntValidateParent(PWND Child, PREGION ValidateRgn)
{
   PWND ParentWnd = Child->spwndParent;

   while (ParentWnd)
   {
      if (ParentWnd->style & WS_CLIPCHILDREN)
         break;

      if (ParentWnd->hrgnUpdate != 0)
      {
         IntInvalidateWindows( ParentWnd,
                               ValidateRgn,
                               RDW_VALIDATE | RDW_NOCHILDREN);
      }

      ParentWnd = ParentWnd->spwndParent;
   }

   return TRUE;
}

static
VOID FASTCALL
FixClientRect(PRECTL ClientRect, PRECTL WindowRect)
{
   if (ClientRect->left < WindowRect->left)
   {
      ClientRect->left = WindowRect->left;
   }
   else if (WindowRect->right < ClientRect->left)
   {
      ClientRect->left = WindowRect->right;
   }
   if (ClientRect->right < WindowRect->left)
   {
      ClientRect->right = WindowRect->left;
   }
   else if (WindowRect->right < ClientRect->right)
   {
      ClientRect->right = WindowRect->right;
   }
   if (ClientRect->top < WindowRect->top)
   {
      ClientRect->top = WindowRect->top;
   }
   else if (WindowRect->bottom < ClientRect->top)
   {
      ClientRect->top = WindowRect->bottom;
   }
   if (ClientRect->bottom < WindowRect->top)
   {
      ClientRect->bottom = WindowRect->top;
   }
   else if (WindowRect->bottom < ClientRect->bottom)
   {
      ClientRect->bottom = WindowRect->bottom;
   }
}
/***********************************************************************
 *           get_valid_rects
 *
 * Compute the valid rects from the old and new client rect and WVR_* flags.
 * Helper for WM_NCCALCSIZE handling.
 */
static
VOID FASTCALL
get_valid_rects( RECTL *old_client, RECTL *new_client, UINT flags, RECTL *valid )
{
    int cx, cy;

    if (flags & WVR_REDRAW)
    {
        RECTL_vSetEmptyRect( &valid[0] );
        RECTL_vSetEmptyRect( &valid[1] );
        return;
    }

    if (flags & WVR_VALIDRECTS)
    {
        if (!RECTL_bIntersectRect( &valid[0], &valid[0], new_client ) ||
            !RECTL_bIntersectRect( &valid[1], &valid[1], old_client ))
        {
            RECTL_vSetEmptyRect( &valid[0] );
            RECTL_vSetEmptyRect( &valid[1] );
            return;
        }
        flags = WVR_ALIGNLEFT | WVR_ALIGNTOP;
    }
    else
    {
        valid[0] = *new_client;
        valid[1] = *old_client;
    }

    /* make sure the rectangles have the same size */
    cx = min( valid[0].right - valid[0].left, valid[1].right - valid[1].left );
    cy = min( valid[0].bottom - valid[0].top, valid[1].bottom - valid[1].top );

    if (flags & WVR_ALIGNBOTTOM)
    {
        valid[0].top = valid[0].bottom - cy;
        valid[1].top = valid[1].bottom - cy;
    }
    else
    {
        valid[0].bottom = valid[0].top + cy;
        valid[1].bottom = valid[1].top + cy;
    }
    if (flags & WVR_ALIGNRIGHT)
    {
        valid[0].left = valid[0].right - cx;
        valid[1].left = valid[1].right - cx;
    }
    else
    {
        valid[0].right = valid[0].left + cx;
        valid[1].right = valid[1].left + cx;
    }
}

static
LONG FASTCALL
co_WinPosDoNCCALCSize(PWND Window, PWINDOWPOS WinPos, RECTL* WindowRect, RECTL* ClientRect, RECTL* validRects)
{
   PWND Parent;
   UINT wvrFlags = 0;
   USER_REFERENCE_ENTRY ParentRef;

   ASSERT_REFS_CO(Window);

   /* Send WM_NCCALCSIZE message to get new client area */
   if ((WinPos->flags & (SWP_FRAMECHANGED | SWP_NOSIZE)) != SWP_NOSIZE)
   {
      NCCALCSIZE_PARAMS params;
      WINDOWPOS winposCopy;

      params.rgrc[0] = *WindowRect;      // new coordinates of a window that has been moved or resized
      params.rgrc[1] = Window->rcWindow; // window before it was moved or resized
      params.rgrc[2] = Window->rcClient; // client area before the window was moved or resized

      Parent = Window->spwndParent;
      if (0 != (Window->style & WS_CHILD) && Parent)
      {
         RECTL_vOffsetRect(&(params.rgrc[0]), - Parent->rcClient.left, - Parent->rcClient.top);
         RECTL_vOffsetRect(&(params.rgrc[1]), - Parent->rcClient.left, - Parent->rcClient.top);
         RECTL_vOffsetRect(&(params.rgrc[2]), - Parent->rcClient.left, - Parent->rcClient.top);
      }

      params.lppos = &winposCopy;
      RtlCopyMemory(&winposCopy, WinPos, sizeof(winposCopy));

      /* The parent is read after the message (its client origin turns the answer into screen coordinates): the
         window's procedure can reparent the window and destroy the parent, so the reference is held until the
         last read and released on every exit */
      if (Parent)
         UserRefObjectCo(Parent, &ParentRef);
      wvrFlags = co_IntSendMessage(UserHMGetHandle(Window), WM_NCCALCSIZE, TRUE, (LPARAM)&params);

      /* The window can have been destroyed there: nothing of it is read (the caller checks the handle) */
      if (!IntIsWindow(WinPos->hwnd))
      {
         if (Parent)
            UserDerefObjectCo(Parent);
         return wvrFlags;
      }

      /* If the application send back garbage, ignore it */
      if (params.rgrc[0].left <= params.rgrc[0].right &&
          params.rgrc[0].top <= params.rgrc[0].bottom)
      {
         *ClientRect = params.rgrc[0]; // First rectangle contains the coordinates of the new client rectangle resulting from the move or resize
         if ((Window->style & WS_CHILD) && Parent)
         {
            RECTL_vOffsetRect(ClientRect, Parent->rcClient.left, Parent->rcClient.top);
         }
         FixClientRect(ClientRect, WindowRect);
      }
      if (Parent)
         UserDerefObjectCo(Parent);

      if (ClientRect->left != Window->rcClient.left ||
          ClientRect->top != Window->rcClient.top)
      {
         WinPos->flags &= ~SWP_NOCLIENTMOVE;
      }

      if (ClientRect->right - ClientRect->left != Window->rcClient.right - Window->rcClient.left)
      {
         WinPos->flags &= ~SWP_NOCLIENTSIZE;
      }
      else
         wvrFlags &= ~WVR_HREDRAW;

      if (ClientRect->bottom - ClientRect->top != Window->rcClient.bottom - Window->rcClient.top)
      {
         WinPos->flags &= ~SWP_NOCLIENTSIZE;
      }
      else
         wvrFlags &= ~WVR_VREDRAW;

      validRects[0] = params.rgrc[1]; // second rectangle contains the valid destination rectangle
      validRects[1] = params.rgrc[2]; // third rectangle contains the valid source rectangle
   }
   else
   {
      if (!(WinPos->flags & SWP_NOMOVE) &&
          (ClientRect->left != Window->rcClient.left ||
           ClientRect->top != Window->rcClient.top))
      {
         WinPos->flags &= ~SWP_NOCLIENTMOVE;
      }
   }

   if (WinPos->flags & (SWP_NOCOPYBITS | SWP_NOREDRAW | SWP_SHOWWINDOW | SWP_HIDEWINDOW))
   {
      RECTL_vSetEmptyRect( &validRects[0] );
      RECTL_vSetEmptyRect( &validRects[1] );
   }
   else get_valid_rects( &Window->rcClient, ClientRect, wvrFlags, validRects );

   return wvrFlags;
}

static
BOOL FASTCALL
co_WinPosDoWinPosChanging(PWND Window,
                          PWINDOWPOS WinPos,
                          PRECTL WindowRect,
                          PRECTL ClientRect,
                          PPOINT ParentOffset,
                          PSIZE Extent)
{
   LONGLONG Right, Bottom;

   ASSERT_REFS_CO(Window);

   /* Send WM_WINDOWPOSCHANGING message */

   if (!(WinPos->flags & SWP_NOSENDCHANGING)
          && !((WinPos->flags & SWP_AGG_NOCLIENTCHANGE) && (WinPos->flags & SWP_SHOWWINDOW)))
   {
      TRACE("Sending WM_WINDOWPOSCHANGING to hwnd %p flags %04x.\n", UserHMGetHandle(Window), WinPos->flags);
      co_IntSendMessage(UserHMGetHandle(Window), WM_WINDOWPOSCHANGING, 0, (LPARAM)WinPos);

      /* The window can have been destroyed there: its position is not read (the caller checks the handle) */
      if (!IntIsWindow(WinPos->hwnd))
         return FALSE;
   }

   /* Calculate new position and size */

   *WindowRect = Window->rcWindow;
   *ClientRect = Window->rcClient;
   /* A window that is becoming minimized has no client area. One that already is minimized keeps the client area
      WM_NCCALCSIZE gave it: activating it or moving it in the z-order must not make one */
   if ((Window->style & WS_MINIMIZE) && (WinPos->flags & SWP_STATECHANGED))
   {
      ClientRect->left = ClientRect->right = Window->rcWindow.left;
      ClientRect->top = ClientRect->bottom = Window->rcWindow.top;
   }

   /* The origin of the coordinates of SetWindowPos: the client area of the parent for a child window, the
      screen for a top-level window. It is read here, after the callbacks of WM_WINDOWPOSCHANGING, which can
      move the parent, and WM_WINDOWPOSCHANGED turns the new window rectangle back into the same coordinates. */
   ParentOffset->x = 0;
   ParentOffset->y = 0;
   if (Window->spwndParent && Window->spwndParent != Window->head.rpdesk->pDeskInfo->spwnd)
   {
      ParentOffset->x = Window->spwndParent->rcClient.left;
      ParentOffset->y = Window->spwndParent->rcClient.top;
   }

   /* The right and bottom edges are summed in 64 bits: the size can be what the window made of it in
      WM_WINDOWPOSCHANGING, any value. A negative one counts as zero */
   Right = WindowRect->right;
   Bottom = WindowRect->bottom;

   if (!(WinPos->flags & SWP_NOSIZE))
   {
      if (Window->style & WS_MINIMIZE)
      {
         Right  = (LONGLONG)WindowRect->left + UserGetSystemMetrics(SM_CXMINIMIZED);
         Bottom = (LONGLONG)WindowRect->top  + UserGetSystemMetrics(SM_CYMINIMIZED);
      }
      else
      {
         Right = (LONGLONG)WindowRect->left + max(WinPos->cx, 0);
         Bottom = (LONGLONG)WindowRect->top + max(WinPos->cy, 0);
      }
   }

   if (!(WinPos->flags & SWP_NOMOVE))
   {
      INT X, Y;
      X = WinPos->x;
      Y = WinPos->y;

      // Parent child position issue is in here. SetParent_W7 test CORE-6651.
      // (A parent that is not the desktop: ParentOffset is its client origin, also for a window that is not a
      // WS_CHILD, which Fixes wine msg test_SetParent: "rects do not match", the last test.)
      TRACE("Not SWP_NOMOVE 1 Parent client offset X %d Y %d\n",X,Y);
      X += ParentOffset->x;
      Y += ParentOffset->y;
      TRACE("Not SWP_NOMOVE 2 Parent client offset X %d Y %d\n",X,Y);

      WindowRect->left    = X;
      WindowRect->top     = Y;
      Right  += (LONGLONG)X - Window->rcWindow.left;
      Bottom += (LONGLONG)Y - Window->rcWindow.top;

      RECTL_vOffsetRect(ClientRect, X - Window->rcWindow.left,
                                    Y - Window->rcWindow.top);
   }

   /* An edge that does not fit in a LONG: the window is empty in that direction (Windows 10, measured). The size that
      was asked for is still the one WM_WINDOWPOSCHANGED reports */
   Extent->cx = (LONG)(Right - WindowRect->left);
   Extent->cy = (LONG)(Bottom - WindowRect->top);
   WindowRect->right = (Right > MAXLONG || Right < (LONG)MINLONG) ? WindowRect->left : (LONG)Right;
   WindowRect->bottom = (Bottom > MAXLONG || Bottom < (LONG)MINLONG) ? WindowRect->top : (LONG)Bottom;
   WinPos->flags |= SWP_NOCLIENTMOVE | SWP_NOCLIENTSIZE;

   TRACE( "hwnd %p, after %p, swp %d,%d %dx%d flags %08x\n",
           WinPos->hwnd, WinPos->hwndInsertAfter, WinPos->x, WinPos->y,
           WinPos->cx, WinPos->cy, WinPos->flags );
   TRACE("WindowRect: %d %d %d %d\n", WindowRect->left,WindowRect->top,WindowRect->right,WindowRect->bottom);
   TRACE("ClientRect: %d %d %d %d\n", ClientRect->left,ClientRect->top,ClientRect->right,ClientRect->bottom);

   return TRUE;
}

/*
 * Fix Z order taking into account owned popups -
 * basically we need to maintain them above the window that owns them
 *
 * FIXME: hide/show owned popups when owner visibility changes.
 *
 * ReactOS: See bug CORE-6129 and CORE-6554.
 *
 */
 ////
 // Pass all the win:test_children/popup_zorder tests except "move hwnd_F and its popups down" which is if'ed out.
 // Side effect, breaks more of the DeferWindowPos api tests, but wine breaks more!!!!
static
HWND FASTCALL
WinPosDoOwnedPopups(PWND Window, HWND hWndInsertAfter)
{
   HWND *List = NULL;
   USER_HELD_POOL_ENTRY HeldList;
   HWND Owner;
   LONG Style;
   PWND DesktopWindow, ChildObject;
   int i;

   TRACE("(%p) hInsertAfter = %p\n", Window, hWndInsertAfter );

   Style = Window->style;

   if (Style & WS_CHILD)
   {
      TRACE("Window is child\n");
      return hWndInsertAfter;
   }

   Owner = (Window->spwndOwner ? UserHMGetHandle(Window->spwndOwner) : NULL);

   if (Owner)
   {
      /* Make sure this popup stays above the owner */

      if (hWndInsertAfter != HWND_TOPMOST)
      {
         /* The siblings of the window, on its own desktop */
         DesktopWindow = co_GetDesktopWindow(Window);
         List = IntWinListChildren(DesktopWindow);

         if (List != NULL)
         {
            for (i = 0; List[i]; i++)
            {
               BOOL topmost = FALSE;

               ChildObject = ValidateHwndNoErr(List[i]);
               if (ChildObject)
               {
                  topmost = (ChildObject->ExStyle & WS_EX_TOPMOST) != 0;
               }

               if (List[i] == Owner)
               {
                  /* We found its Owner, so we must handle it here. */
                  if (i > 0)
                  {
                     if (List[i - 1] != UserHMGetHandle(Window))
                     {
                        /*
                         * If the popup to be inserted is not already just
                         * before the Owner, insert it there. The modified
                         * hWndInsertAfter will be handled below.
                         *
                         * (NOTE: Do not allow hWndInsertAfter to become equal
                         * to the popup's window handle, as this would cause
                         * the popup to link to itself).
                         */
                        hWndInsertAfter = List[i - 1];
                     }
                     else
                     {
                        /* If the popup to be inserted is already
                         * before the Owner, we are done. */
                        ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
                        return hWndInsertAfter;
                     }
                  }
                  else
                  {
                     hWndInsertAfter = topmost ? HWND_TOPMOST : HWND_TOP;
                  }
                  break;
               }

               if (hWndInsertAfter == HWND_TOP || hWndInsertAfter ==  HWND_NOTOPMOST)
               {
                  if (!topmost) break;
               }
               else if (List[i] == hWndInsertAfter) break;
            }
         }
         else
            return hWndInsertAfter;
      }
   }

   if (hWndInsertAfter == HWND_BOTTOM)
   {
      ERR("Window is HWND_BOTTOM hwnd %p\n",hWndInsertAfter);
      if (List) ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
      goto done;
   }

   if (!List)
   {
      DesktopWindow = co_GetDesktopWindow(Window);
      List = IntWinListChildren(DesktopWindow);
   }

   if (List != NULL)
   {
      i = 0;

      if (hWndInsertAfter == HWND_TOP || hWndInsertAfter == HWND_NOTOPMOST)
      {
         if (hWndInsertAfter == HWND_NOTOPMOST || !(Window->ExStyle & WS_EX_TOPMOST))
         {
            TRACE("skip all the topmost windows\n");
            /* skip all the topmost windows */
            while (List[i] &&
                   (ChildObject = ValidateHwndNoErr(List[i])) &&
                   (ChildObject->ExStyle & WS_EX_TOPMOST)) i++;
         }
      }
      else if (hWndInsertAfter != HWND_TOPMOST)
      {
        /* skip windows that are already placed correctly */
        for (i = 0; List[i]; i++)
        {
            if (List[i] == hWndInsertAfter) break;
            if (List[i] == UserHMGetHandle(Window))
            {
               ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
               goto done;  /* nothing to do if window is moving backwards in z-order */
            }
        }
      }

      /* The owned popups' SetWindowPos calls their window procedures: held, the list goes if the thread ends there */
      UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
      for (; List[i]; i++)
      {
         PWND Wnd;
         USER_REFERENCE_ENTRY Ref;

         if (List[i] == UserHMGetHandle(Window))
            break;

         if (!(Wnd = ValidateHwndNoErr(List[i])))
            continue;

         Owner = (Wnd->spwndOwner ? UserHMGetHandle(Wnd->spwndOwner) : NULL);

         if (Owner != UserHMGetHandle(Window)) continue;

         UserRefObjectCo(Wnd, &Ref);
         TRACE( "moving %p owned by %p after %p\n", List[i], UserHMGetHandle(Window), hWndInsertAfter );
         co_WinPosSetWindowPos(Wnd, hWndInsertAfter, 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING| SWP_DEFERERASE);

         UserDerefObjectCo(Wnd);
         hWndInsertAfter = List[i];
      }
      UserFreePoolCo(&HeldList);
   }
done:
   return hWndInsertAfter;
}

/* TRUE if Window owns Wnd, or owns an owner of it */
static
BOOL FASTCALL
WinPosIsOwnedBy(PWND Wnd, PWND Window)
{
   PWND Owner;

   for (Owner = Wnd->spwndOwner; Owner; Owner = Owner->spwndOwner)
   {
      if (Owner == Window) return TRUE;
   }
   return FALSE;
}

/*
 * The place of a window that is to be topmost, behind its popups. Usually this is the last popup that was moved. A popup can have left the
 * topmost windows in its window procedure since: then it is the last one of them that is still there, or the top.
 */
static
HWND FASTCALL
WinPosTopmostPlace(PWND Window, HWND hWndInsertAfter)
{
   PWND Wnd;

   if (hWndInsertAfter == HWND_TOPMOST)
      return hWndInsertAfter;

   /* The popups behind the first one do not have the state yet when no other topmost window is there */
   Wnd = ValidateHwndNoErr(hWndInsertAfter);
   while (Wnd && !(Wnd->ExStyle & WS_EX_TOPMOST) && WinPosIsOwnedBy(Wnd, Window))
      Wnd = Wnd->spwndPrev;
   if (Wnd && (Wnd->ExStyle & WS_EX_TOPMOST))
      return hWndInsertAfter;

   hWndInsertAfter = HWND_TOPMOST;
   for (Wnd = Window->spwndParent->spwndChild; Wnd && (Wnd->ExStyle & WS_EX_TOPMOST); Wnd = Wnd->spwndNext)
   {
      if (WinPosIsOwnedBy(Wnd, Window))
         hWndInsertAfter = UserHMGetHandle(Wnd);
   }
   return hWndInsertAfter;
}

/* A window became topmost after its popups: the windows it owns (or their popups) that stand above it are topmost too, not only the first one */
static
VOID FASTCALL
WinPosPopupsTopmost(PWND Window)
{
   PWND Wnd;

   for (Wnd = Window->spwndPrev; Wnd && !(Wnd->ExStyle & WS_EX_TOPMOST); Wnd = Wnd->spwndPrev)
   {
      if (WinPosIsOwnedBy(Wnd, Window))
         Wnd->ExStyle |= WS_EX_TOPMOST;
   }
}

/*
 * A window is not topmost, or no longer: the popups it owns do not stay topmost either. They go above it, the lowest one first, so that they keep their order.
 * This is done when the window has its new place, since a popup above a topmost owner is topmost.
 */
static
VOID FASTCALL
co_WinPosPopupsNotTopmost(PWND Window)
{
   HWND *List, hWindow = UserHMGetHandle(Window);
   USER_HELD_POOL_ENTRY HeldList;
   int i;

   List = IntWinListChildren(co_GetDesktopWindow(Window));
   if (!List)
      return;

   /* The SetWindowPos calls send messages: held, the list goes if the thread ends there */
   UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
   for (i = 0; List[i]; i++);
   while (i-- > 0)
   {
      PWND Wnd;
      USER_REFERENCE_ENTRY Ref;

      /* The window can be gone, or topmost again */
      if (!IntIsWindow(hWindow) || (Window->ExStyle & WS_EX_TOPMOST))
         break;

      Wnd = ValidateHwndNoErr(List[i]);
      if (!Wnd || Wnd->spwndOwner != Window || !(Wnd->ExStyle & WS_EX_TOPMOST))
         continue;

      UserRefObjectCo(Wnd, &Ref);
      co_WinPosSetWindowPos(Wnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_DEFERERASE);
      UserDerefObjectCo(Wnd);
   }
   UserFreePoolCo(&HeldList);
}

/*
 * co_WinPosNotifyOwnerGroup
 *
 * Windows keeps an owner and the windows it owns together in the z-order and tells every window of such a group,
 * the hidden ones too, when one of them is z-ordered: WM_WINDOWPOSCHANGING with SWP_NOMOVE | SWP_NOSIZE |
 * SWP_NOACTIVATE, a zero position and size, and the window above it as hwndInsertAfter (HWND_TOP for the top
 * one). Measured on Windows 10 22H2 for a popup raised, sent to the bottom and made topmost, for the owner raised
 * and sent to the bottom, with a second popup and with a hidden one; nothing for SWP_NOZORDER,
 * SWP_NOOWNERZORDER, a window without an owner or owned windows, or at the creation of a popup.
 * The caller notifies the others after the window's own WM_WINDOWPOSCHANGING; Windows sends the group in
 * z-order, so the popups of an owner that is raised are told before it.
 */
static
VOID FASTCALL
co_WinPosNotifyOwnerGroup(PWND Window)
{
   PWND Root, Desktop, Wnd;
   HWND *List, hWindow, hRoot;
   USER_HELD_POOL_ENTRY HeldList;
   int i;

   hWindow = UserHMGetHandle(Window);
   Root = Window->spwndOwner ? Window->spwndOwner : Window;
   hRoot = UserHMGetHandle(Root);

   Desktop = co_GetDesktopWindow(Window);
   List = IntWinListChildren(Desktop);
   if (!List)
      return;

   /* Held across the WM_WINDOWPOSCHANGING sends: the list goes if the thread ends in one of them */
   UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
   for (i = 0; List[i]; i++)
   {
      USER_REFERENCE_ENTRY Ref;
      WINDOWPOS WinPos;

      if (List[i] == hWindow)
         continue;

      /* The list holds handles: the callbacks of the earlier windows can destroy later ones */
      Wnd = ValidateHwndNoErr(List[i]);
      if (!Wnd)
         continue;
      if (List[i] != hRoot && Wnd->spwndOwner != Root)
         continue;

      RtlZeroMemory(&WinPos, sizeof(WinPos));
      WinPos.hwnd = List[i];
      WinPos.hwndInsertAfter = (i > 0) ? List[i - 1] : HWND_TOP;
      WinPos.flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;

      UserRefObjectCo(Wnd, &Ref);
      co_IntSendMessage(WinPos.hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&WinPos);
      UserDerefObjectCo(Wnd);
   }
   UserFreePoolCo(&HeldList);
}

////

/***********************************************************************
 *      WinPosInternalMoveWindow
 *
 * Update WindowRect and ClientRect of Window and all of its children
 * We keep both WindowRect and ClientRect in screen coordinates internally
 * The update regions are in screen coordinates too: what a child still has to paint moves along with it.
 * That of Window itself is left to the caller.
 */
VOID FASTCALL
WinPosInternalMoveWindow(PWND Window, INT MoveX, INT MoveY)
{
   PWND Cur;

   ASSERT(Window != Window->spwndChild);
   TRACE("InternalMoveWin  X %d Y %d\n", MoveX, MoveY);

   /*
    * A pre-order walk of the subtree without recursion: the kernel stack does not grow inside a system call,
    * so a recursion per level would be bounded by the depth of the tree and nothing else.
    */
   Cur = Window;
   for (;;)
   {
      Cur->rcWindow.left += MoveX;
      Cur->rcWindow.right += MoveX;
      Cur->rcWindow.top += MoveY;
      Cur->rcWindow.bottom += MoveY;

      Cur->rcClient.left += MoveX;
      Cur->rcClient.right += MoveX;
      Cur->rcClient.top += MoveY;
      Cur->rcClient.bottom += MoveY;

      if (Cur != Window && Cur->hrgnUpdate != NULL && Cur->hrgnUpdate != HRGN_WINDOW)
         NtGdiOffsetRgn(Cur->hrgnUpdate, MoveX, MoveY);

      if (Cur->spwndChild)
      {
         Cur = Cur->spwndChild;
         continue;
      }

      /* Up to the next sibling, never beyond the window that was asked for (its own siblings stay) */
      while (Cur != Window && !Cur->spwndNext)
         Cur = Cur->spwndParent;
      if (Cur == Window)
         break;
      Cur = Cur->spwndNext;
   }
}

/*
 * WinPosFixupSWPFlags
 *
 * Fix redundant flags and values in the WINDOWPOS structure.
 */
static
BOOL FASTCALL
WinPosFixupFlags(WINDOWPOS *WinPos, PWND Wnd)
{
   PWND Parent;
   POINT pt;

   /* Finally make sure that all coordinates are valid */
   if (WinPos->x < -32768) WinPos->x = -32768;
   else if (WinPos->x > 32767) WinPos->x = 32767;
   if (WinPos->y < -32768) WinPos->y = -32768;
   else if (WinPos->y > 32767) WinPos->y = 32767;

   WinPos->cx = max(WinPos->cx, 0);
   WinPos->cy = max(WinPos->cy, 0);

   Parent = UserGetAncestor( Wnd, GA_PARENT );
   if (!IntIsWindowVisible( Parent ) &&
      /* Fix B : wine msg test_SetParent:WmSetParentSeq_2:25 wParam bits! */
       (WinPos->flags & SWP_AGG_STATUSFLAGS) == SWP_AGG_NOPOSCHANGE) WinPos->flags |= SWP_NOREDRAW;

   if (Wnd->style & WS_VISIBLE) WinPos->flags &= ~SWP_SHOWWINDOW;
   else
   {
      WinPos->flags &= ~SWP_HIDEWINDOW;
      if (!(WinPos->flags & SWP_SHOWWINDOW)) WinPos->flags |= SWP_NOREDRAW;
   }

   /* Check for right size */
   if (Wnd->rcWindow.right - Wnd->rcWindow.left == WinPos->cx &&
       Wnd->rcWindow.bottom - Wnd->rcWindow.top == WinPos->cy)
   {
      WinPos->flags |= SWP_NOSIZE;
   }

   pt.x = WinPos->x;
   pt.y = WinPos->y;
   IntClientToScreen( Parent, &pt );
   TRACE("WPFU C2S wpx %d wpy %d ptx %d pty %d\n",WinPos->x,WinPos->y,pt.x,pt.y);
   /* Check for right position */
   if (Wnd->rcWindow.left == pt.x && Wnd->rcWindow.top == pt.y)
   {
      //ERR("In right pos\n");
      WinPos->flags |= SWP_NOMOVE;
   }

   if ( WinPos->hwnd != UserGetForegroundWindow() && (Wnd->style & (WS_POPUP | WS_CHILD)) != WS_CHILD)
   {
      /* Bring to the top when activating */
      if (!(WinPos->flags & (SWP_NOACTIVATE|SWP_HIDEWINDOW)) &&
           (WinPos->flags & SWP_NOZORDER ||
           (WinPos->hwndInsertAfter != HWND_TOPMOST && WinPos->hwndInsertAfter != HWND_NOTOPMOST)))
      {
         WinPos->flags &= ~SWP_NOZORDER;
         WinPos->hwndInsertAfter = (0 != (Wnd->ExStyle & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_TOP);
      }
   }

   /* Check hwndInsertAfter */
   if (!(WinPos->flags & SWP_NOZORDER))
   {
      /* Fix sign extension */
      if (WinPos->hwndInsertAfter == (HWND)0xffff)
      {
         WinPos->hwndInsertAfter = HWND_TOPMOST;
      }
      else if (WinPos->hwndInsertAfter == (HWND)0xfffe)
      {
         WinPos->hwndInsertAfter = HWND_NOTOPMOST;
      }

      if (WinPos->hwndInsertAfter == HWND_TOP)
      {
         /* Keep it topmost when it's already topmost */
         if ((Wnd->ExStyle & WS_EX_TOPMOST) != 0)
            WinPos->hwndInsertAfter = HWND_TOPMOST;

         if (IntGetWindow(WinPos->hwnd, GW_HWNDFIRST) == WinPos->hwnd)
         {
            WinPos->flags |= SWP_NOZORDER;
         }
      }
      else if (WinPos->hwndInsertAfter == HWND_BOTTOM)
      {
         if (!(Wnd->ExStyle & WS_EX_TOPMOST) && IntGetWindow(WinPos->hwnd, GW_HWNDLAST) == WinPos->hwnd)
            WinPos->flags |= SWP_NOZORDER;
      }
      else if (WinPos->hwndInsertAfter == HWND_TOPMOST)
      {
          if ((Wnd->ExStyle & WS_EX_TOPMOST) && IntGetWindow(WinPos->hwnd, GW_HWNDFIRST) == WinPos->hwnd)
             WinPos->flags |= SWP_NOZORDER;
      }
      else if (WinPos->hwndInsertAfter == HWND_NOTOPMOST)
      {
         if (!(Wnd->ExStyle & WS_EX_TOPMOST))
            WinPos->flags |= SWP_NOZORDER;
      }
      else /* hwndInsertAfter must be a sibling of the window */
      {
         PWND InsAfterWnd;

         InsAfterWnd = ValidateHwndNoErr(WinPos->hwndInsertAfter);
         if(!InsAfterWnd)
         {
             return TRUE;
         }

         if (InsAfterWnd->spwndParent != Wnd->spwndParent)
         {
            /* Note from wine User32 Win test_SetWindowPos:
               "Returns TRUE also for windows that are not siblings"
               "Does not seem to do anything even without passing flags, still returns TRUE"
               "Same thing the other way around."
               ".. and with these windows."
             */
            return FALSE;
         }
         else
         {
            /*
             * We don't need to change the Z order of hwnd if it's already
             * inserted after hwndInsertAfter or when inserting hwnd after
             * itself.
             */
            if ((WinPos->hwnd == WinPos->hwndInsertAfter) ||
                ((InsAfterWnd->spwndNext) && (WinPos->hwnd == UserHMGetHandle(InsAfterWnd->spwndNext))))
            {
               WinPos->flags |= SWP_NOZORDER;
            }
         }
      }
   }

   return TRUE;
}

//
// This is a NC HACK fix for forcing painting of non client areas.
// Further troubleshooting in painting.c is required to remove this hack.
// See CORE-7166 & CORE-15934
//
VOID
ForceNCPaintErase(PWND Wnd, HRGN hRgn, PREGION pRgn)
{
   HDC hDC;
   HRGN hRgnErase = NULL, hRgnClip;
   PREGION RgnErase;
   UINT RgnType;

   if (Wnd->hrgnUpdate == NULL)
   {
       /* The window has nothing to paint, and has no update region in the two messages either (Windows 10): what the
          application invalidates in them is its own and stays. The erase has a copy of the region. */
       hRgnErase = NtGdiCreateRectRgn(0, 0, 0, 0);
       RgnErase = hRgnErase ? REGION_LockRgn(hRgnErase) : NULL;
       if (RgnErase)
       {
           RgnType = IntGdiCombineRgn(RgnErase, pRgn, NULL, RGN_COPY);
           REGION_UnlockRgn(RgnErase);
           if (RgnType == NULLREGION || RgnType == ERROR)
           {
               GreDeleteObject(hRgnErase);
               hRgnErase = NULL;
           }
       }
   }
   else if (Wnd->hrgnUpdate != HRGN_WINDOW)
   {
       RgnErase = REGION_LockRgn(Wnd->hrgnUpdate);
       if (RgnErase)
       {
           IntGdiCombineRgn(RgnErase, RgnErase, pRgn, RGN_OR);
           REGION_UnlockRgn(RgnErase);
       }
   }

   IntSendNCPaint( Wnd, hRgn ); // Region can be deleted by the application.

   /* The application can have hidden, painted or destroyed the window */
   if (hRgnErase)
      hRgnClip = (Wnd->style & WS_VISIBLE) ? hRgnErase : NULL;
   else
      hRgnClip = Wnd->hrgnUpdate;

   if (hRgnClip)
   {
       hDC = UserGetDCEx( Wnd,
                          hRgnClip,
                          DCX_CACHE|DCX_USESTYLE|DCX_INTERSECTRGN|DCX_KEEPCLIPRGN);

      Wnd->state &= ~(WNDS_SENDERASEBACKGROUND|WNDS_ERASEBACKGROUND);
      // Kill the loop, so Clear before we send.
      if (!co_IntSendMessage(UserHMGetHandle(Wnd), WM_ERASEBKGND, (WPARAM)hDC, 0))
      {
          Wnd->state |= (WNDS_SENDERASEBACKGROUND|WNDS_ERASEBACKGROUND);
      }
      UserReleaseDC(Wnd, hDC, FALSE);
   }

   if (hRgnErase)
      GreDeleteObject(hRgnErase);
}

static VOID FASTCALL IntImeWindowPosChanged(VOID)
{
    HWND *phwnd;
    /* The IME windows of the current thread are on the thread's desktop */
    PWND pwndNode, pwndDesktop = UserGetThreadDesktopWindow();
    PWINDOWLIST pWL;
    USER_REFERENCE_ENTRY Ref;

    if (!pwndDesktop)
        return;

    /* Enumerate the windows to get the IME windows (of default and non-default) */
    pWL = IntBuildHwndList(pwndDesktop->spwndChild, IACE_LIST, gptiCurrent);
    if (!pWL)
        return;

    for (phwnd = pWL->ahwnd; *phwnd != HWND_TERMINATOR; ++phwnd)
    {
        if (gptiCurrent->TIF_flags & TIF_INCLEANUP)
            break;

        pwndNode = ValidateHwndNoErr(*phwnd);
        if (pwndNode == NULL ||
            pwndNode->head.pti != gptiCurrent ||
            pwndNode->pcls->atomClassName != gpsi->atomSysClass[ICLS_IME])
        {
            continue;
        }

        /* Now hwndNode is an IME window of the current thread */
        UserRefObjectCo(pwndNode, &Ref);
        co_IntSendMessage(*phwnd, WM_IME_SYSTEM, IMS_UPDATEIMEUI, 0);
        UserDerefObjectCo(pwndNode);
    }

    IntFreeHwndList(pWL);
}

/*
 * The redirected top-level window over the child window Wnd into whose surface Wnd draws, or NULL. The surface holds
 * also what other top-level windows cover, so a move of Wnd has to copy or repaint those parts of it as well.
 */
static PWND
WinPosSurfaceRoot(PWND Wnd)
{
   PWND Root = UserRedirRootFor(Wnd);

   if (Root == NULL || Root == Wnd || !UserRedirHasSurface(Root) || !UserRedirMayReach(Root))
      return NULL;
   return Root;
}

/*
 * TRUE when Wnd is a top-level window that is painted into its own surface. The surface holds also what other windows
 * cover and what is off the screen: when such a window moves or changes its size, those parts are kept or painted
 * again as the visible ones are.
 */
static BOOL
WinPosPaintsOwnSurface(PWND Wnd)
{
   return (Wnd->style & WS_VISIBLE) && UserRedirHasSurface(Wnd) && UserRedirMayReach(Wnd) &&
          !UserRedirIsSeeThrough(Wnd) && !UserRedirNoPaint(Wnd);
}

/*
 * What the window shows before its position changes, relative to the window: VisBefore is the whole window, with a
 * change of the size VisBeforeJustClient is the client area. Both are NULL when there is nothing. No message may be
 * sent between this and the change: another window that uncovers this one shows its pixels, and only VisBefore tells
 * to remove them. Returns TRUE when the window is painted into its own surface. WasComposed is set when VisBefore also
 * holds what a composed window over this one blends (level 2).
 */
static BOOL
WinPosHoldVisBefore(PWND Window, UINT Flags,
                    PREGION *VisBefore, PUSER_HELD_POOL_ENTRY HeldVisBefore,
                    PREGION *VisBeforeJustClient, PUSER_HELD_POOL_ENTRY HeldVisBeforeJustClient,
                    BOOL *WasComposed)
{
   BOOL ClipSiblings = (Window->style & WS_CLIPSIBLINGS) ? TRUE : FALSE;
   PWND SurfaceRoot;

   if ((Flags & (SWP_NOREDRAW | SWP_SHOWWINDOW)) ||
       (Flags & (SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW | SWP_FRAMECHANGED)) ==
           (SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER))
   {
      return FALSE;
   }

   SurfaceRoot = WinPosSurfaceRoot(Window);
   *VisBefore = UserHoldRegionCo(VIS_ComputeVisibleRegionEx(Window, FALSE, FALSE, ClipSiblings, SurfaceRoot),
                                 HeldVisBefore);
   *WasComposed = VIS_AddBelowComposed(Window, FALSE, *VisBefore);
   if (*VisBefore != NULL && REGION_Complexity(*VisBefore) == NULLREGION)
   {
      UserFreeRegionCo(VisBefore, HeldVisBefore);
   }
   else if (*VisBefore != NULL)
   {
      REGION_bOffsetRgn(*VisBefore, -Window->rcWindow.left, -Window->rcWindow.top);

      /* The pixels that wait to be painted are taken from the screen when the window moves */
      if (Window->hrgnUpdate != NULL && !(Flags & SWP_NOMOVE))
         UserRedirShowDrawn(Window);
   }

   /* Calculate the non client area for resizes, as this is used in the copy region */
   if ((Flags & (SWP_NOSIZE | SWP_FRAMECHANGED)) != SWP_NOSIZE)
   {
      *VisBeforeJustClient = UserHoldRegionCo(VIS_ComputeVisibleRegionEx(Window, TRUE, FALSE, ClipSiblings, SurfaceRoot),
                                              HeldVisBeforeJustClient);
      VIS_AddBelowComposed(Window, TRUE, *VisBeforeJustClient);
      if (*VisBeforeJustClient != NULL && REGION_Complexity(*VisBeforeJustClient) == NULLREGION)
         UserFreeRegionCo(VisBeforeJustClient, HeldVisBeforeJustClient);
      else if (*VisBeforeJustClient != NULL)
         REGION_bOffsetRgn(*VisBeforeJustClient, -Window->rcWindow.left, -Window->rcWindow.top);
   }
   return WinPosPaintsOwnSurface(Window);
}

/* x and y are always screen relative */
BOOLEAN FASTCALL
co_WinPosSetWindowPos(
   PWND Window,
   HWND WndInsertAfter,
   INT x,
   INT y,
   INT cx,
   INT cy,
   UINT flags
   )
{
   return co_WinPosSetWindowPosEx(Window, WndInsertAfter, x, y, cx, cy, flags, FALSE);
}

/* TRUE when the running thread has used most of the kernel stack it can grow to. IoGetRemainingStackSize
 * only counts the committed part of the stack, which is small until a callback to user mode grows it. */
static BOOLEAN FASTCALL
IntKernelStackNearlyUsed(VOID)
{
    ULONG_PTR Low, High;

    IoGetStackLimits(&Low, &High);
    return (High - (ULONG_PTR)&Low) > (KERNEL_LARGE_STACK_SIZE - 0x8000);
}

/*
 * NoMessages: apply the new geometry with no callback into user mode at all
 * (no window procedure, hook or WinEvent), as UpdateLayeredWindow needs. The
 * client area keeps its offsets from the window edges. The caller passes
 * SWP_NOACTIVATE and SWP_DEFERERASE, and afterwards calls
 * co_WinPosNoMessagesNotify for the notifications that are left out.
 */
BOOLEAN FASTCALL
co_WinPosSetWindowPosEx(
   PWND Window,
   HWND WndInsertAfter,
   INT x,
   INT y,
   INT cx,
   INT cy,
   UINT flags,
   BOOL NoMessages
   )
{
   WINDOWPOS WinPos;
   RECTL NewWindowRect;
   RECTL NewClientRect;
   RECTL valid_rects[2];
   PREGION VisBefore = NULL;
   PREGION VisBeforeJustClient = NULL;
   PREGION VisAfter = NULL;
   BOOL bRedirKeep = FALSE;
   PWND SurfaceRoot = NULL;
   BOOL bOwnSurface = FALSE;
   BOOL bVisAfterCalc;
   PREGION SurfaceAfter = NULL; /* with bOwnSurface: all of the window, also what is covered or off the screen */
   PREGION SurfaceBefore = NULL; /* the same with the old window region, when a new one is set */
   BOOL bNewRgn = FALSE;
   BOOL bWasComposed = FALSE; /* level 2: VisBefore holds what a composed window over it blends */
   BOOL bInSurface = FALSE;
   LONG ClientDx, ClientDy;
   BOOL bHadVisBefore, bHadVisAfter;
   PREGION CopyRgn = NULL;
   PREGION MoveRgn = NULL;
   /* The temporary regions are kept across calls into user mode (WM_NCCALCSIZE, WM_NCPAINT, the parent's
      WM_PAINT, WinEvent procedures and shell hooks): held in the thread, the cleanup of a thread that ends
      inside one of those calls frees them */
   USER_HELD_POOL_ENTRY HeldVisBefore, HeldVisBeforeJustClient, HeldVisAfter, HeldCopyRgn, HeldSurfaceAfter, HeldSurfaceBefore;
   ULONG WvrFlags = 0;
   RECTL OldWindowRect, OldClientRect;
   POINT ParentOffset;
   SIZE Extent;
   BOOL GroupNotice, MakeTopmost = FALSE, MakeNotTopmost = FALSE, WasTopmost = FALSE;
   int RgnType;
   HDC Dc;
   RECTL CopyRect;
   PWND Ancestor;
   BOOL bPointerInWindow, PosChanged = FALSE;
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

   ASSERT_REFS_CO(Window);

   TRACE("pwnd %p, after %p, %d,%d (%dx%d), flags 0x%x\n",
         Window, WndInsertAfter, x, y, cx, cy, flags);

   /* An internal flag, not one for the messages (see SWP_GROUPNOTICE) */
   GroupNotice = (flags & SWP_GROUPNOTICE) != 0;
   flags &= ~SWP_GROUPNOTICE;

   /* A request to activate a top-level window ends the startup of its process. This
      must see the flags as given: WinPosFixupFlags drops SWP_SHOWWINDOW for a visible window. */
   if (!(flags & (SWP_NOACTIVATE | SWP_HIDEWINDOW)) && !(Window->style & WS_CHILD))
      UserEndAppStarting(Window);
#if DBG
   dump_winpos_flags(flags);
#endif

   /* FIXME: Get current active window from active queue. Why? since r2915. */

   bPointerInWindow = IntPtInWindow(Window, gpsi->ptCursor.x, gpsi->ptCursor.y);

   RtlZeroMemory(&WinPos, sizeof(WinPos));
   WinPos.hwnd = UserHMGetHandle(Window);
   WinPos.hwndInsertAfter = WndInsertAfter;
   WinPos.x = x;
   WinPos.y = y;
   WinPos.cx = cx;
   WinPos.cy = cy;
   WinPos.flags = flags;

   if ( flags & SWP_ASYNCWINDOWPOS )
   {
      LRESULT lRes;
      PWINDOWPOS ppos = ExAllocatePoolWithTag(PagedPool, sizeof(WINDOWPOS), USERTAG_SWP);
      if ( ppos )
      {
         WinPos.flags &= ~SWP_ASYNCWINDOWPOS; // Clear flag.
         *ppos = WinPos;
         /* Yes it's a pointer inside Win32k! */
         lRes = co_IntSendMessageNoWait( WinPos.hwnd, WM_ASYNC_SETWINDOWPOS, 0, (LPARAM)ppos);
         /* We handle this the same way as Event Hooks and Hooks. */
         if ( !lRes )
         {
            ExFreePoolWithTag(ppos, USERTAG_SWP);
            return FALSE;
         }
         return TRUE;
      }
      return FALSE;
   }

   if (NoMessages)
   {
      ASSERT((flags & (SWP_NOACTIVATE | SWP_DEFERERASE)) == (SWP_NOACTIVATE | SWP_DEFERERASE));
      WinPos.flags |= SWP_NOSENDCHANGING;
   }

   co_WinPosDoWinPosChanging(Window, &WinPos, &NewWindowRect, &NewClientRect, &ParentOffset, &Extent);

   /* Does the window still exist? */
   if (!IntIsWindow(WinPos.hwnd))
   {
      TRACE("WinPosSetWindowPos: Invalid handle 0x%p!\n",WinPos.hwnd);
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return FALSE;
   }

   /* Read before the flags are fixed up: a window that is not topmost keeps its place then, but its popups can be topmost */
   Ancestor = UserGetAncestor(Window, GA_PARENT);
   if (!(WinPos.flags & (SWP_NOZORDER | SWP_NOOWNERZORDER)) && UserIsDesktopWindow(Ancestor))
   {
      MakeNotTopmost = WinPos.hwndInsertAfter == HWND_NOTOPMOST || WinPos.hwndInsertAfter == (HWND)0xfffe;
      WasTopmost = (Window->ExStyle & WS_EX_TOPMOST) != 0;
   }

   /* Fix up the flags. */
   if (!WinPosFixupFlags(&WinPos, Window))
   {
      // See Note.
      return TRUE;
   }

   if ( (WinPos.flags & (SWP_NOZORDER | SWP_HIDEWINDOW | SWP_SHOWWINDOW)) != SWP_NOZORDER &&
         UserIsDesktopWindow(Ancestor) ) /* top-level on its own desktop */
   {
      /* SWP_NOOWNERZORDER leaves the relation between a window and its owned popups alone */
      if (!(WinPos.flags & SWP_NOOWNERZORDER))
      {
         /* The others of the owner group are told that the z-order of the group changes. Not when
            the caller asked to send nothing, which is also what the nested calls of
            WinPosDoOwnedPopups do, and only for the z-order requests of an application. The input method window the system keeps for an application is left
            out: Windows was not measured to tell the application about it, and the CloseWindow
            apitest counts the messages of a window. */
         if (!(WinPos.flags & (SWP_NOZORDER | SWP_NOSENDCHANGING)) && GroupNotice && Window->fnid != FNID_IME)
         {
            co_WinPosNotifyOwnerGroup(Window);
            if (!IntIsWindow(WinPos.hwnd))
            {
               EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
               return FALSE;
            }
         }
         MakeTopmost = !(WinPos.flags & SWP_NOZORDER) && WinPos.hwndInsertAfter == HWND_TOPMOST;
         WinPos.hwndInsertAfter = WinPosDoOwnedPopups(Window, WinPos.hwndInsertAfter);
         /* The owned popups were moved with messages to their threads, and this thread answers the
            messages sent to it while it waits: the window can be gone */
         if (!IntIsWindow(WinPos.hwnd))
         {
            EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
            return FALSE;
         }
      }
   }

   /* WM_NCCALCSIZE below goes to the window's procedure: what covers the window can change until it returns */
   bVisAfterCalc = !NoMessages && !Window->hrgnNewFrame &&
                   (WinPos.flags & (SWP_FRAMECHANGED | SWP_NOSIZE)) != SWP_NOSIZE;
   if (!bVisAfterCalc)
   {
      bOwnSurface = WinPosHoldVisBefore(Window, WinPos.flags, &VisBefore, &HeldVisBefore,
                                        &VisBeforeJustClient, &HeldVisBeforeJustClient, &bWasComposed);
   }

   /* Only what was in the old window region is in the surface */
   if (Window->hrgnNewFrame && bOwnSurface)
   {
      SurfaceBefore = UserHoldRegionCo(VIS_ComputeVisibleRegionEx(Window, FALSE, FALSE, FALSE, Window),
                                       &HeldSurfaceBefore);
      if (SurfaceBefore != NULL)
         REGION_bOffsetRgn(SurfaceBefore, -Window->rcWindow.left, -Window->rcWindow.top);
      else
         bOwnSurface = FALSE;
   }

   //// HACK 3
   if (Window->hrgnNewFrame)
   {
       bNewRgn = !(WinPos.flags & SWP_NOREDRAW);
       if (bNewRgn)
          UserRedirWindowRgnChanging(Window);
       SelectWindowRgn( Window, Window->hrgnNewFrame ); // Should be PSMWP->acvr->hrgnClip
       Window->hrgnNewFrame = NULL;
   }

   if (NoMessages)
   {
      /* NewClientRect already moved with the window; follow a resize too */
      NewClientRect.right  += (NewWindowRect.right - NewWindowRect.left) - (Window->rcWindow.right - Window->rcWindow.left);
      NewClientRect.bottom += (NewWindowRect.bottom - NewWindowRect.top) - (Window->rcWindow.bottom - Window->rcWindow.top);
      FixClientRect(&NewClientRect, &NewWindowRect);
      if (NewClientRect.left != Window->rcClient.left || NewClientRect.top != Window->rcClient.top)
         WinPos.flags &= ~SWP_NOCLIENTMOVE;
      if (NewClientRect.right - NewClientRect.left != Window->rcClient.right - Window->rcClient.left ||
          NewClientRect.bottom - NewClientRect.top != Window->rcClient.bottom - Window->rcClient.top)
         WinPos.flags &= ~SWP_NOCLIENTSIZE;
      RECTL_vSetEmptyRect(&valid_rects[0]);
      RECTL_vSetEmptyRect(&valid_rects[1]);
   }
   else
      WvrFlags = co_WinPosDoNCCALCSize(Window, &WinPos, &NewWindowRect, &NewClientRect, valid_rects);

   /* WM_NCCALCSIZE went to the window's procedure, which can destroy the window (the caller holds it):
      its storage and links are gone, it must not be linked into the z-order again */
   if (!IntIsWindow(WinPos.hwnd))
   {
      UserFreeRegionCo(&VisBefore, &HeldVisBefore);
      UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
      UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return FALSE;
   }

   if (bVisAfterCalc)
   {
      bOwnSurface = WinPosHoldVisBefore(Window, WinPos.flags, &VisBefore, &HeldVisBefore,
                                        &VisBeforeJustClient, &HeldVisBeforeJustClient, &bWasComposed);
   }

//   ERR("co_WinPosDoNCCALCSize returned 0x%x\n valid dest: %d %d %d %d\n valid src : %d %d %d %d\n", WvrFlags,
//      valid_rects[0].left,valid_rects[0].top,valid_rects[0].right,valid_rects[0].bottom,
//      valid_rects[1].left,valid_rects[1].top,valid_rects[1].right,valid_rects[1].bottom);

   /* Validate link windows. (also take into account shell window in hwndShellWindow) */
   if (!(WinPos.flags & SWP_NOZORDER) && WinPos.hwnd != UserGetShellWindow())
   {
      if (MakeTopmost)
         WinPos.hwndInsertAfter = WinPosTopmostPlace(Window, WinPos.hwndInsertAfter);
      IntLinkHwnd(Window, WinPos.hwndInsertAfter);
      /* The window was linked behind its popups, but it is asked to be topmost, or not to be, all the same */
      if (MakeTopmost)
      {
         Window->ExStyle |= WS_EX_TOPMOST;
         WinPosPopupsTopmost(Window);
      }
      /* Above a topmost owner it stays topmost */
      else if (MakeNotTopmost && !(Window->spwndNext && (Window->spwndNext->ExStyle & WS_EX_TOPMOST)))
      {
         Window->ExStyle &= ~WS_EX_TOPMOST;
      }
   }

   OldWindowRect = Window->rcWindow;
   OldClientRect = Window->rcClient;

   /* How far the client area moved inside the window (a menu bar that wraps or unwraps, a caption, a frame or a
      tool window style that comes or goes): what the client area shows moves with it */
   ClientDx = (NewClientRect.left - NewWindowRect.left) - (OldClientRect.left - OldWindowRect.left);
   ClientDy = (NewClientRect.top - NewWindowRect.top) - (OldClientRect.top - OldWindowRect.top);

   if (NewClientRect.left != OldClientRect.left ||
       NewClientRect.top  != OldClientRect.top)
   {
      // Move child window if their parent is moved. Keep Child window relative to Parent...
      WinPosInternalMoveWindow(Window,
                               NewClientRect.left - OldClientRect.left,
                               NewClientRect.top - OldClientRect.top);
      PosChanged = TRUE;
   }

   Window->rcWindow = NewWindowRect;
   Window->rcClient = NewClientRect;

   /* What was saved under a window that moved or was resized is not what is under it now */
   if (!RtlEqualMemory(&OldWindowRect, &NewWindowRect, sizeof(RECTL)))
      UserSpbDrop(Window);
   /* A window moved, shown or hidden changes the screen at both rectangles (older records under it are not used there) */
   if (gSpbCount != 0 &&
       (!RtlEqualMemory(&OldWindowRect, &NewWindowRect, sizeof(RECTL)) || (WinPos.flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW))))
   {
      UserSpbNoteRect(Window, &OldWindowRect);
      UserSpbNoteRect(Window, &NewWindowRect);
   }

   /* A visible glass window (or one that is composed with what is below it) that moves or grows: its snapshot is made
      for the new rectangle before the bits are copied */
   if (!(WinPos.flags & (SWP_HIDEWINDOW | SWP_SHOWWINDOW)) && (Window->style & WS_VISIBLE) &&
       !(Window->style & WS_CHILD) && !RtlEqualMemory(&OldWindowRect, &NewWindowRect, sizeof(RECTL)) &&
       Window->head.rpdesk == gpdeskInputDesktop &&
       (UserGetProp(Window, gpsi->atomFrostedWindowProp, TRUE) == (HANDLE)1 || UserRedirNeedsSnapshot(Window)))
   {
      GlassBackdropMove(UserHMGetHandle(Window), (PRECTL)&NewWindowRect);
   }

   /* erase parent when hiding or resizing child */
   if (WinPos.flags & (SWP_HIDEWINDOW | SWP_SHOWWINDOW))
   {
      GlassBackdropDrop(UserHMGetHandle(Window));
      /*
       * A glass window that is shown takes its snapshot of the screen now, before it is visible: what the screen
       * shows at its first paint is not always what was behind it (a popup shown again has its old content
       * cleared there), and that would become the backdrop of every blend.
       * Only on the desktop that has the input: the screen shows another desktop otherwise (the logon or the
       * elevation prompt), which a program of this one must not read (dclife.c, blind DCs).
       * The same for a window that has its UpdateLayeredWindow content or a colour key already: it is composed when it is shown.
       */
      if ((WinPos.flags & SWP_SHOWWINDOW) && !(WinPos.flags & SWP_HIDEWINDOW) && !(Window->style & WS_CHILD) &&
          Window->head.rpdesk == gpdeskInputDesktop &&
          (UserGetProp(Window, gpsi->atomFrostedWindowProp, TRUE) == (HANDLE)1 || UserRedirNeedsSnapshot(Window)))
      {
         GlassBackdropPrepare(UserHMGetHandle(Window), (PRECTL)&Window->rcWindow);
      }
      /* A glass window that is hidden takes no snapshot until it is shown */
      else if ((WinPos.flags & SWP_HIDEWINDOW) && !(WinPos.flags & SWP_SHOWWINDOW) &&
               UserGetProp(Window, gpsi->atomFrostedWindowProp, TRUE) == (HANDLE)1)
      {
         GlassBackdropHide(UserHMGetHandle(Window));
      }
   }

   if (WinPos.flags & SWP_HIDEWINDOW)
   {
      /* Clear the update region, also what another thread has invalidated (Windows 10, measured) */
      co_UserRedrawWindow( Window,
                           NULL,
                           0,
                           RDW_VALIDATE | RDW_NOFRAME | RDW_NOERASE | RDW_NOINTERNALPAINT | RDW_ALLCHILDREN | RDW_NOUPDATEDIRTY);

      /* Also a child window the shell was told was created (WS_POPUP with WS_EX_APPWINDOW) */
      if (UserIsDesktopWindow(Window->spwndParent) || Window->ShellCreated)
      {
         Window->ShellCreated = FALSE;
         co_IntShellHookNotify(HSHELL_WINDOWDESTROYED, (WPARAM)UserHMGetHandle(Window), 0);
      }

      /* The shell hook was called synchronously and can destroy the window: no state of it is changed then */
      if (!IntIsWindow(WinPos.hwnd))
      {
         UserFreeRegionCo(&VisBefore, &HeldVisBefore);
         UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
         UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
         EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
         return FALSE;
      }

      /* Counted only if the window is still visible: a callback since the flags were fixed may have hidden it */
      if (Window->style & WS_VISIBLE)
      {
         Window->head.pti->cVisWindows--;
         Window->style &= ~WS_VISIBLE; //IntSetStyle( Window, 0, WS_VISIBLE );
         IntRecountDirtyWindow(Window);
      }
      Window->Painted = FALSE;
      /* A parent-clip DC of the window has an empty visible region until the window is shown again */
      Window->state2 |= WNDS2_HIDDENBYSWP;
      /* A hidden window keeps no surface (shown again, it is painted again); level 2: UpdateLayeredWindow's content stays */
      if (!UserRedirKeepOnHide(Window))
         UserRedirDetachWindow(Window);
      IntNotifyWinEvent(EVENT_OBJECT_HIDE, Window, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);
   }
   else if (WinPos.flags & SWP_SHOWWINDOW)
   {
      if (Window->style & WS_CHILD)
      {
         if ((Window->style & WS_POPUP) && (Window->ExStyle & WS_EX_APPWINDOW))
         {
            Window->ShellCreated = TRUE;
            co_IntShellHookNotify(HSHELL_WINDOWCREATED, (WPARAM)UserHMGetHandle(Window), 0);
            if (!(WinPos.flags & SWP_NOACTIVATE))
               UpdateShellHook(Window);
         }
      }
      else if ((Window->ExStyle & WS_EX_APPWINDOW) ||
          (!(Window->ExStyle & WS_EX_TOOLWINDOW) && !Window->spwndOwner &&
           (!Window->spwndParent || UserIsDesktopWindow(Window->spwndParent))))
      {
         if (!UserIsDesktopWindow(Window))
         {
            Window->ShellCreated = TRUE;
            co_IntShellHookNotify(HSHELL_WINDOWCREATED, (WPARAM)UserHMGetHandle(Window), 0);
            if (!(WinPos.flags & SWP_NOACTIVATE))
               UpdateShellHook(Window);
         }
      }

      /* The shell hook was called synchronously and can destroy the window: no state of it is changed then */
      if (!IntIsWindow(WinPos.hwnd))
      {
         UserFreeRegionCo(&VisBefore, &HeldVisBefore);
         UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
         UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
         EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
         return FALSE;
      }

      /* Counted only if the window is not visible yet: a callback since the flags were fixed may have shown it */
      if (!(Window->style & WS_VISIBLE))
      {
         Window->head.pti->cVisWindows++;
         Window->style |= WS_VISIBLE; //IntSetStyle( Window, WS_VISIBLE, 0 );
         IntRecountDirtyWindow(Window);
      }
      Window->MaxMovedHidden = 0;
      Window->state2 &= ~WNDS2_HIDDENBYSWP;

      /* CS_SAVEBITS: keep what the screen shows under the window until it draws, to put it back when it is hidden */
      UserSpbSave(Window);

      IntNotifyWinEvent(EVENT_OBJECT_SHOW, Window, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);

      /* A captioned top-level window gets WM_DWMNCRENDERINGCHANGED, once, when it first appears */
      if (UserIsDesktopWindow(Window->spwndParent) && (Window->style & WS_CAPTION) == WS_CAPTION)
         IntDwmNcAnnounceFirstShow(Window);
   }
   else if (!NoMessages)
   {
      IntCheckFullscreen(Window);
   }

   /* EVENT_OBJECT_HIDE / EVENT_OBJECT_SHOW (in-context WinEvent procedures run in this thread), the shell
      hook and the redraw above call back: the window can have been destroyed there (the caller holds it, its
      storage is gone). Its new visible region and the repaint are not computed then. */
   if (!IntIsWindow(WinPos.hwnd))
   {
      UserFreeRegionCo(&VisBefore, &HeldVisBefore);
      UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
      UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return FALSE;
   }

   /* Level 2: a minimized window has another size, its surface would keep a corner of UpdateLayeredWindow's content. It
      goes: the window is painted when it is restored and can give its content again */
   if ((Window->style & WS_MINIMIZE) && UserRedirNoPaint(Window) && !UserRedirHasSurface(Window))
      UserRedirDetachWindow(Window);

   if (Window->hrgnUpdate != NULL && Window->hrgnUpdate != HRGN_WINDOW)
   {
      NtGdiOffsetRgn(Window->hrgnUpdate,
                     NewWindowRect.left - OldWindowRect.left,
                     NewWindowRect.top - OldWindowRect.top);
   }

   DceResetActiveDCEs(Window); // For WS_VISIBLE changes.

   // Change or update, set send non-client paint flag.
   if ( Window->style & WS_VISIBLE &&
       (WinPos.flags & SWP_STATECHANGED || (!(Window->state2 & WNDS2_WIN31COMPAT) && WinPos.flags & SWP_NOREDRAW ) ) )
   {
      TRACE("Set WNDS_SENDNCPAINT %p\n",Window);
      Window->state |= WNDS_SENDNCPAINT;
   }

   /*
    * Request a full non-client repaint when the frame geometry changes.
    * Otherwise, copied bits can retain parts of the old frame. CORE-20769.
    */
   if ((Window->style & WS_VISIBLE) &&
       ((WinPos.flags & SWP_FRAMECHANGED) ||
        (OldWindowRect.right - OldWindowRect.left) != (NewWindowRect.right - NewWindowRect.left) ||
        (OldWindowRect.bottom - OldWindowRect.top) != (NewWindowRect.bottom - NewWindowRect.top)))
   {
      Window->state |= WNDS_SENDNCPAINT;
      Window->state2 |= WNDS2_FORCEFULLNCPAINTCLIPRGN;
   }

   if ((!(WinPos.flags & SWP_NOREDRAW) && ((WinPos.flags & SWP_AGG_STATUSFLAGS) != SWP_AGG_NOPOSCHANGE)) ||
       ((WinPos.flags & SWP_NOZORDER) && (WinPos.flags & SWP_NOOWNERZORDER)))
   {
      /* The surface is brought to the new size here, its content stays where it is in the window. A minimized window lies
         off the screen and has nothing to paint there */
      if (bOwnSurface && !(Window->style & WS_MINIMIZE) &&
          UserRedirSizeForMove(Window) && WinPosPaintsOwnSurface(Window))
      {
         SurfaceAfter = UserHoldRegionCo(VIS_ComputeVisibleRegionEx(Window, FALSE, FALSE, FALSE, Window),
                                         &HeldSurfaceAfter);
         if (SurfaceAfter != NULL && REGION_Complexity(SurfaceAfter) == NULLREGION)
            UserFreeRegionCo(&SurfaceAfter, &HeldSurfaceAfter);
      }

      /* Determine the new visible region */
      /* The same kind of region as before the move (asked again: a window that is shown had none) */
      SurfaceRoot = WinPosSurfaceRoot(Window);
      VisAfter = UserHoldRegionCo(VIS_ComputeVisibleRegionEx(Window, FALSE, FALSE,
                                                          (Window->style & WS_CLIPSIBLINGS) ? TRUE : FALSE,
                                                          SurfaceRoot),
                               &HeldVisAfter);

      VIS_AddBelowComposed(Window, FALSE, VisAfter);
      if ( VisAfter != NULL &&
           REGION_Complexity(VisAfter) == NULLREGION )
      {
         UserFreeRegionCo(&VisAfter, &HeldVisAfter);
      }
      else if(VisAfter)
      {
          /* Clip existing update region to new window size */
          if (Window->hrgnUpdate != NULL)
          {
              PREGION RgnUpdate = REGION_LockRgn(Window->hrgnUpdate);
              if (RgnUpdate)
              {
                  RgnType = IntGdiCombineRgn(RgnUpdate, RgnUpdate, SurfaceAfter ? SurfaceAfter : VisAfter, RGN_AND);
                  REGION_UnlockRgn(RgnUpdate);
              }
          }
          REGION_bOffsetRgn(VisAfter, -Window->rcWindow.left, -Window->rcWindow.top);
      }
      if (SurfaceAfter != NULL)
         REGION_bOffsetRgn(SurfaceAfter, -Window->rcWindow.left, -Window->rcWindow.top);

      /*
       * Determine which pixels can be copied from the old window position
       * to the new. Those pixels must be visible in both the old and new
       * position. Also, check the class style to see if the windows of this
       * class need to be completely repainted on (horizontal/vertical) size
       * change.
       */

      /* A redirected window that keeps its size keeps its content in its surface: what it shows now is
         not painted again, also where it was covered or off the screen before (W1, redir.c) */
      bRedirKeep = gRedirOn && VisAfter != NULL &&
                   (WinPos.flags & (SWP_NOSIZE | SWP_NOCLIENTSIZE)) == (SWP_NOSIZE | SWP_NOCLIENTSIZE) &&
                   !(WinPos.flags & (SWP_NOCOPYBITS | SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_HIDEWINDOW)) &&
                   !(WvrFlags & WVR_REDRAW) &&
                   UserRedirHasSurface(Window);

      if ((SurfaceAfter != NULL || (VisBefore != NULL && VisAfter != NULL)) &&
          !(WvrFlags & WVR_REDRAW) &&
          !(WinPos.flags & SWP_NOCOPYBITS) &&
          !(Window->ExStyle & WS_EX_TRANSPARENT) &&
          (CopyRgn = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldCopyRgn)) != NULL)
      {

         /*
          * If this is (also) a window resize, the whole nonclient area
          * needs to be repainted. So we limit the copy to the client area,
          * 'cause there is no use in copying it (would possibly cause
          * "flashing" too). However, if the copy region is already empty,
          * we don't have to crop (can't take anything away from an empty
          * region...)
          */

         /*
          * What is copied is what the window showed in its old visible region: the whole window when nothing
          * moved inside it, else the old client area, taken where it is in the new window (the client area
          * moved by ClientDx, ClientDy inside the window: a frame that changed, VisBeforeJustClient is there).
          * Every source pixel of the copy below lies in this window's old visible region.
          */
         if (SurfaceAfter != NULL)
         {
            /* The surface holds what was covered or off the screen as well: the same rectangle, not cut to what was visible */
            BOOL bWhole = (WinPos.flags & SWP_NOSIZE) && (WinPos.flags & SWP_NOCLIENTSIZE) && ClientDx == 0 && ClientDy == 0;
            RECTL KeptRect = bWhole ? OldWindowRect : OldClientRect;

            if (bWhole || (WinPos.flags & (SWP_NOSIZE | SWP_FRAMECHANGED)) != SWP_NOSIZE)
            {
               RECTL_vOffsetRect(&KeptRect, ClientDx - OldWindowRect.left, ClientDy - OldWindowRect.top);
               REGION_SetRectRgn(CopyRgn, KeptRect.left, KeptRect.top, KeptRect.right, KeptRect.bottom);
               RgnType = IntGdiCombineRgn(CopyRgn, CopyRgn, SurfaceAfter, RGN_AND);
               if (SurfaceBefore != NULL)
               {
                  /* In the same place as KeptRect: a changed client area was moved inside the window */
                  REGION_bOffsetRgn(SurfaceBefore, ClientDx, ClientDy);
                  RgnType = IntGdiCombineRgn(CopyRgn, CopyRgn, SurfaceBefore, RGN_AND);
               }
            }
         }
         else if ((WinPos.flags & SWP_NOSIZE) && (WinPos.flags & SWP_NOCLIENTSIZE) && ClientDx == 0 && ClientDy == 0)
            RgnType = IntGdiCombineRgn(CopyRgn, VisAfter, VisBefore, RGN_AND);
         else if (VisBeforeJustClient != NULL)
         {
            if (ClientDx != 0 || ClientDy != 0)
               REGION_bOffsetRgn(VisBeforeJustClient, ClientDx, ClientDy);
            RgnType = IntGdiCombineRgn(CopyRgn, VisAfter, VisBeforeJustClient, RGN_AND);
         }

         /* Pixels in the update region are copied with a top-level window that only moves, but they stay in the update
            region. In all other cases they are not copied. Until something was drawn into the window the screen does
            not show its pixels there. They come from the screen: only what is visible at both places. */
         if (Window->hrgnUpdate != NULL && Window->hrgnUpdate != HRGN_WINDOW &&
             VisBefore != NULL && VisAfter != NULL &&
             (Window->Painted || UserRedirIsFilled(Window)) &&
             Window->spwndParent != NULL && UserIsDesktopWindow(Window->spwndParent) &&
             (OldWindowRect.left != NewWindowRect.left || OldWindowRect.top != NewWindowRect.top) &&
             (WinPos.flags & SWP_NOSIZE) && (WinPos.flags & SWP_NOCLIENTSIZE) && ClientDx == 0 && ClientDy == 0)
         {
            MoveRgn = IntSysCreateRectpRgn(0, 0, 0, 0);
            if (MoveRgn != NULL && IntGdiCombineRgn(MoveRgn, VisAfter, VisBefore, RGN_AND) <= NULLREGION)
            {
               REGION_Delete(MoveRgn);
               MoveRgn = NULL;
            }
         }

         if (Window->hrgnUpdate == HRGN_WINDOW && (ClientDx != 0 || ClientDy != 0))
         {
            /* The whole window is not painted yet: where the client area moved, nothing it shows can be copied */
            REGION_SetRectRgn(CopyRgn, 0, 0, 0, 0);
         }
         else if (Window->hrgnUpdate != NULL)
         {
            PREGION RgnUpdate = REGION_LockRgn(Window->hrgnUpdate);
            if (RgnUpdate)
            {
                REGION_bOffsetRgn(CopyRgn, NewWindowRect.left, NewWindowRect.top);
                IntGdiCombineRgn(CopyRgn, CopyRgn, RgnUpdate, RGN_DIFF);
                if (ClientDx != 0 || ClientDy != 0)
                {
                   /* The source of a pixel is where the client area was: what is not painted there (the update
                      region moved with the window, not with the client area) must not be copied to a place that
                      then stays valid */
                   PREGION RgnSrc = IntSysCreateRectpRgn(0, 0, 0, 0);
                   if (RgnSrc)
                   {
                      IntGdiCombineRgn(RgnSrc, RgnUpdate, NULL, RGN_COPY);
                      REGION_bOffsetRgn(RgnSrc, ClientDx, ClientDy);
                      IntGdiCombineRgn(CopyRgn, CopyRgn, RgnSrc, RGN_DIFF);
                      REGION_Delete(RgnSrc);
                   }
                   else
                   {
                      REGION_SetRectRgn(CopyRgn, 0, 0, 0, 0);
                   }
                }
                REGION_bOffsetRgn(CopyRgn, -NewWindowRect.left, -NewWindowRect.top);
                REGION_UnlockRgn(RgnUpdate);
            }
         }

         /*
          * Now, get the bounding box of the copy region. If it's empty
          * there's nothing to copy. Also, it's no use copying bits onto
          * themselves.
          */
         if (REGION_GetRgnBox(MoveRgn != NULL ? MoveRgn : CopyRgn, &CopyRect) == NULLREGION)
         {
            /* Nothing to copy, clean up */
            UserFreeRegionCo(&CopyRgn, &HeldCopyRgn);
         }
         else if ( (bInSurface = (gRedirOn &&
                                  (OldWindowRect.left != NewWindowRect.left || OldWindowRect.top != NewWindowRect.top) &&
                                  UserRedirSizeForMove(Window))) &&
                   ClientDx == 0 && ClientDy == 0 )
         {
             /*
              * Redirected: the surface keeps the content where it is in the window, as the copy below does on the
              * screen; nothing to copy, it is presented below. The copy below on a DC of the window would move the
              * content in the surface a second time (an edge dragged at the top or the left, a maximize).
              */
             if (MoveRgn != NULL)
             {
                IntGdiCombineRgn(MoveRgn, MoveRgn, CopyRgn, RGN_DIFF);
                UserRedirMovePending(Window, MoveRgn, NewWindowRect.left - OldWindowRect.left,
                                     NewWindowRect.top - OldWindowRect.top);
             }
             IntValidateParent(Window, CopyRgn);
         }
         else if ( bInSurface ||
                   OldWindowRect.left != NewWindowRect.left ||
                   OldWindowRect.top != NewWindowRect.top ||
                   ClientDx != 0 || ClientDy != 0 ||
                  (WinPos.flags & SWP_FRAMECHANGED) )
         {
             HRGN DcRgn = NtGdiCreateRectRgn(0, 0, 0, 0);
             PREGION DcRgnObj = DcRgn ? REGION_LockRgn(DcRgn) : NULL;

             if (DcRgnObj)
             {
          /*
           * Small trick here: there is no function to bitblt a region. So
           * we set the region as the clipping region, take the bounding box
           * of the region and bitblt that. Since nothing outside the clipping
           * region is copied, this has the effect of bitblt'ing the region.
           *
           * Since NtUserGetDCEx takes ownership of the clip region, we need
           * to create a copy of CopyRgn and pass that. We need CopyRgn later
           */
            IntGdiCombineRgn(DcRgnObj, MoveRgn != NULL ? MoveRgn : CopyRgn, NULL, RGN_COPY);
            REGION_bOffsetRgn(DcRgnObj, NewWindowRect.left, NewWindowRect.top);
            REGION_UnlockRgn(DcRgnObj);
            Dc = UserGetDCEx( Window,
                              DcRgn,
                              DCX_WINDOW|DCX_CACHE|DCX_INTERSECTRGN|DCX_CLIPSIBLINGS|DCX_KEEPCLIPRGN); // DCX_WINDOW will set first, go read WinDC.c.
            {
               /*
                * Where the pixels come from depends on the DC that was obtained, not on what the window has: a DC
                * that draws into the surface of the window reads it, where it is in the window (a surface that was
                * brought to the new size in place) or as it was seeded from the screen; a screen DC reads the
                * screen, where the old window was.
                */
               INT DcKind = Dc ? UserRedirDcKind(Dc) : REDIR_DC_NONE;
               LONG SrcDx = OldWindowRect.left - NewWindowRect.left - ClientDx;
               LONG SrcDy = OldWindowRect.top - NewWindowRect.top - ClientDy;
               BOOL bCopy = TRUE;

               if (bInSurface)
               {
                  /* The surface holds the content where it is in the window: only the client area moved inside it */
                  if (DcKind == REDIR_DC_SURFACE)
                  {
                     SrcDx = -ClientDx;
                     SrcDy = -ClientDy;
                  }
                  else
                  {
                     /* The surface is not what the DC draws into: nothing is known about the source */
                     bCopy = FALSE;
                  }
               }
               else if (DcKind == REDIR_DC_NONE && (SrcDx != 0 || SrcDy != 0))
               {
                  /* A DC that draws nothing copies nothing: what it should have moved is painted again */
                  bCopy = FALSE;
               }
               else if (DcKind == REDIR_DC_SCREEN && bWasComposed)
               {
                  /* Level 2: the screen shows a blend where a composed window is over the old place, not the window */
                  bCopy = FALSE;
               }

               if (bCopy && DcKind == REDIR_DC_SURFACE && UserRedirHasSurface(Window) && (SrcDx != 0 || SrcDy != 0))
               {
                  /* The DC draws into this window's own surface, at its new size: a source outside it cannot be
                     read, so what would come from there stays invalid. (A DC that draws into another window's
                     surface, a child's into its top-level window's, reads where the old window was, like a screen
                     DC.) */
                  RECTL SrcRect = { -SrcDx, -SrcDy, NewWindowRect.right - NewWindowRect.left - SrcDx,
                                    NewWindowRect.bottom - NewWindowRect.top - SrcDy };
                  PREGION SrcRgn = IntSysCreateRectpRgnIndirect(&SrcRect);
                  if (SrcRgn)
                  {
                     /* The clip region of the DC can hold more than CopyRgn (MoveRgn): what is copied is cut as well */
                     RECTL_bIntersectRect(&CopyRect, &CopyRect, &SrcRect);
                     IntGdiCombineRgn(CopyRgn, CopyRgn, SrcRgn, RGN_AND);
                     REGION_Delete(SrcRgn);
                  }
                  else
                  {
                     bCopy = FALSE;
                  }
               }

               /* In a surface, the content that stays where it is needs no copy; one would count as drawn
                  what the window never drew (UserRedirCoverRgn) */
               if (bCopy && (DcKind != REDIR_DC_SURFACE || SrcDx != 0 || SrcDy != 0))
               {
                  NtGdiBitBlt( Dc,
                               CopyRect.left, CopyRect.top,
                               CopyRect.right - CopyRect.left,
                               CopyRect.bottom - CopyRect.top,
                               Dc,
                               CopyRect.left + SrcDx,
                               CopyRect.top + SrcDy,
                               SRCCOPY,
                               CLR_INVALID,
                               0);
               }

               if (Dc)
                  UserReleaseDC(Window, Dc, FALSE);
               if (bCopy)
                  IntValidateParent(Window, CopyRgn);
               else
                  UserFreeRegionCo(&CopyRgn, &HeldCopyRgn);
            }
             }
             else
             {
                /* Nothing was copied: the whole visible region is redrawn */
                UserFreeRegionCo(&CopyRgn, &HeldCopyRgn);
             }
             if (DcRgn)
                GreDeleteObject(DcRgn);
         }

         if (MoveRgn != NULL)
            REGION_Delete(MoveRgn);
      }
      else
      {
         CopyRgn = NULL;
      }

      /* We need to redraw what wasn't visible before or force a redraw */
      if (SurfaceAfter != NULL || VisAfter != NULL)
      {
         USER_HELD_POOL_ENTRY HeldDirtyRgn;
         PREGION DirtyRgn = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldDirtyRgn);
         if (DirtyRgn)
         {
             PREGION AfterRgn = SurfaceAfter ? SurfaceAfter : VisAfter;

             if (CopyRgn != NULL)
             {
                RgnType = IntGdiCombineRgn(DirtyRgn, AfterRgn, CopyRgn, RGN_DIFF);
             }
             else
             {
                RgnType = IntGdiCombineRgn(DirtyRgn, AfterRgn, 0, RGN_COPY);
             }

             if (RgnType != ERROR && RgnType != NULLREGION) // Regions moved.
             {
            /* old code
                NtGdiOffsetRgn(DirtyRgn, Window->rcWindow.left, Window->rcWindow.top);
                IntInvalidateWindows( Window,
                                      DirtyRgn,
                   RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
             }
             GreDeleteObject(DirtyRgn);
             */

                PWND Parent = Window->spwndParent;

                REGION_bOffsetRgn( DirtyRgn, Window->rcWindow.left, Window->rcWindow.top);

                if ( (Window->style & WS_CHILD) && (Parent) && !(Parent->style & WS_CLIPCHILDREN))
                {
                   IntInvalidateWindows( Parent, DirtyRgn, RDW_ERASE | RDW_INVALIDATE);
                   co_IntPaintWindows(Parent, RDW_NOCHILDREN, FALSE);
                   /* The paint messages ran in user mode: the window can be gone */
                   if (!IntIsWindow(WinPos.hwnd))
                   {
                      UserFreeRegionCo(&DirtyRgn, &HeldDirtyRgn);
                      goto WindowGone;
                   }
                }
                /* Level 2: a layered window not set yet, or UpdateLayeredWindow's, is not painted (redir.c, oracle W3). One
                   of UpdateLayeredWindow that changes its size here is: its content does not fill it any more */
                if (!bRedirKeep && (!UserRedirNoPaint(Window) || !(WinPos.flags & SWP_NOSIZE)))
                   IntInvalidateWindows(Window, DirtyRgn, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
             }
             else if (RgnType != ERROR && RgnType == NULLREGION) // Must be the same. See CORE-7166 & CORE-15934, NC HACK fix.
             {
                if ( !PosChanged &&
                     !(WinPos.flags & SWP_DEFERERASE) &&
                      (WinPos.flags & SWP_FRAMECHANGED) )
                {
                    PWND pwnd = Window;
                    PWND Parent = Window->spwndParent;

                    if ( pwnd->style & WS_CHILD ) // Fix ProgMan menu bar drawing.
                    {
                        TRACE("SWP_FRAMECHANGED win child %p Parent %p\n",pwnd,Parent);
                        pwnd = Parent ? Parent : pwnd;
                    }

                    if ( !(pwnd->style & WS_CHILD) )
                    {
                        /*
                         * Check if we have these specific windows style bits set/reset.
                         * FIXME: There may be other combinations of styles that need this handling as well.
                         * This fixes the ReactOS Calculator buttons disappearing in CORE-16827.
                         */
                        if ((Window->style & WS_CLIPSIBLINGS) && !(Window->style & (WS_POPUP | WS_CLIPCHILDREN | WS_SIZEBOX)))
                        {
                            IntSendNCPaint(pwnd, HRGN_WINDOW); // Paint the whole frame.
                        }
                        else  // Use region handling
                        {
                            HRGN DcRgn = NtGdiCreateRectRgn(0, 0, 0, 0);
                            PREGION DcRgnObj = DcRgn ? REGION_LockRgn(DcRgn) : NULL;
                            TRACE("SWP_FRAMECHANGED win %p hRgn %p\n",pwnd, DcRgn);
                            if (DcRgnObj)
                            {
                                BOOL Erase = TRUE;
                                IntGdiCombineRgn(DcRgnObj, SurfaceAfter ? SurfaceAfter : VisBefore, NULL, RGN_COPY);
                                /* VisBefore is window-relative (offset above), but the
                                 * update region, the DC clip region and the WM_NCPAINT
                                 * region are in screen coordinates. The window did not
                                 * move, so its rectangle is the one VisBefore was taken
                                 * from. */
                                REGION_bOffsetRgn(DcRgnObj, Window->rcWindow.left, Window->rcWindow.top);
                                /* A frame that changed in place leaves a client area of
                                 * the same position and size with its bits, as on Windows.
                                 * Erasing it here creates no WM_PAINT: the update region
                                 * made for the erase is dropped again, so the client
                                 * stayed blank until something else invalidated it
                                 * (32-bit Total Commander's Lister after DrawMenuBar). */
                                if (pwnd != Window)
                                {
                                    /* A child redirects the repaint to its parent's frame.
                                     * Its own visible region lies in the parent's client
                                     * area, so it says nothing about that frame: paint the
                                     * whole frame, as above, and erase nothing. */
                                    Erase = FALSE;
                                }
                                else if (RtlEqualMemory(&OldClientRect, &Window->rcClient, sizeof(RECTL)))
                                {
                                    PREGION ClientRgn = IntSysCreateRectpRgnIndirect(&Window->rcClient);
                                    if (ClientRgn)
                                    {
                                        if (IntGdiCombineRgn(DcRgnObj, DcRgnObj, ClientRgn, RGN_DIFF) == ERROR)
                                            Erase = FALSE;
                                        REGION_Delete(ClientRgn);
                                    }
                                    else Erase = FALSE;
                                    /* Without the region, paint the frame alone, as above */
                                }
                                REGION_UnlockRgn(DcRgnObj);
                                if (Erase) ForceNCPaintErase(pwnd, DcRgn, DcRgnObj);
                                else IntSendNCPaint(pwnd, HRGN_WINDOW);
                            }
                            else
                            {
                                IntSendNCPaint(pwnd, HRGN_WINDOW);
                            }
                            if (DcRgn)
                                GreDeleteObject(DcRgn);
                        }
                    }
                }
             }
             UserFreeRegionCo(&DirtyRgn, &HeldDirtyRgn);
         }
      }

      /* WM_NCPAINT and WM_ERASEBKGND of the repaint above went to user mode */
      if (!IntIsWindow(WinPos.hwnd))
         goto WindowGone;

      /* Expose what was covered before but not covered anymore */
      if (VisBefore != NULL)
      {
         USER_HELD_POOL_ENTRY HeldExposedRgn;
         PREGION ExposedRgn = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldExposedRgn);
         PREGION OldCoverRgn = NULL;
         if (ExposedRgn)
         {
             RgnType = IntGdiCombineRgn(ExposedRgn, VisBefore, NULL, RGN_COPY);
             REGION_bOffsetRgn(ExposedRgn,
                               OldWindowRect.left - NewWindowRect.left,
                               OldWindowRect.top  - NewWindowRect.top);

             /* A see-through window covers only where it was drawn. Where the old and the new place overlap, what it
                covered at the old place and does not cover now shows the windows below again */
             if ((OldWindowRect.left != NewWindowRect.left || OldWindowRect.top != NewWindowRect.top) &&
                 UserRedirIsSeeThrough(Window))
             {
                PREGION CoverRgn = UserRedirCoverRgn(Window);

                OldCoverRgn = CoverRgn ? IntSysCreateRectpRgn(0, 0, 0, 0) : NULL;
                if (OldCoverRgn)
                {
                   REGION_bOffsetRgn(CoverRgn, -Window->rcWindow.left, -Window->rcWindow.top);
                   IntGdiCombineRgn(OldCoverRgn, CoverRgn, NULL, RGN_COPY);
                   REGION_bOffsetRgn(OldCoverRgn,
                                     OldWindowRect.left - NewWindowRect.left,
                                     OldWindowRect.top  - NewWindowRect.top);
                   IntGdiCombineRgn(OldCoverRgn, OldCoverRgn, ExposedRgn, RGN_AND);
                   if (VisAfter != NULL)
                   {
                      IntGdiCombineRgn(CoverRgn, CoverRgn, VisAfter, RGN_AND);
                      IntGdiCombineRgn(OldCoverRgn, OldCoverRgn, CoverRgn, RGN_DIFF);
                   }
                }
                if (CoverRgn)
                   REGION_Delete(CoverRgn);
             }

             if (VisAfter != NULL)
                RgnType = IntGdiCombineRgn(ExposedRgn, ExposedRgn, VisAfter, RGN_DIFF);

             if (OldCoverRgn)
             {
                RgnType = IntGdiCombineRgn(ExposedRgn, ExposedRgn, OldCoverRgn, RGN_OR);
                REGION_Delete(OldCoverRgn);
             }

             if (RgnType != ERROR && RgnType != NULLREGION)
             {
                /* CS_SAVEBITS: the pixels that were under the window go back at once; the windows below are
                   still invalidated and paint what changed */
                if (WinPos.flags & SWP_HIDEWINDOW)
                   UserSpbRestore(Window, ExposedRgn);
                co_VIS_WindowLayoutChanged(Window, ExposedRgn);
             }
             UserFreeRegionCo(&ExposedRgn, &HeldExposedRgn);
         }
      }

      if (!IntIsWindow(WinPos.hwnd))
         goto WindowGone;
   }

   /* What follows needs only to know whether there were visible regions. The regions go before the
      activation messages and the paints below: a thread that ends in one of those callbacks would never free
      them (regions belong to no process). */
   bHadVisBefore = (VisBefore != NULL || VisBeforeJustClient != NULL);
   bHadVisAfter = (VisAfter != NULL);
   UserFreeRegionCo(&VisBefore, &HeldVisBefore);
   UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
   UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
   UserFreeRegionCo(&VisAfter, &HeldVisAfter);
   UserFreeRegionCo(&SurfaceAfter, &HeldSurfaceAfter);
   UserFreeRegionCo(&CopyRgn, &HeldCopyRgn);

   if (!(WinPos.flags & (SWP_NOACTIVATE|SWP_HIDEWINDOW)))
   {
      if ((Window->style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
      {
         co_IntSendMessageNoWait(WinPos.hwnd, WM_CHILDACTIVATE, 0, 0);
      }
      else
      {
         //ERR("SetWindowPos Set FG Window!\n");
         if ( pti->MessageQueue->spwndActive != Window ||
              pti->MessageQueue != gpqForeground )
         {
            //ERR("WPSWP : set active window\n");
            if (!(Window->state & WNDS_BEINGACTIVATED)) // Inside SAW?
            {
               // A window on a desktop that is not the input desktop is only activated in its own queue.
               /* (the input desktop is meant here: foreground is per input desktop) */
               if (IntGetActiveDesktop() && Window->head.rpdesk != IntGetActiveDesktop())
                  co_IntSetActiveWindow(Window, FALSE, TRUE, FALSE);
               else if (!IntKernelStackNearlyUsed()) // foreground fights between threads nest here: stop before the kernel stack is gone
                  co_IntSetForegroundWindow(Window); // Fixes SW_HIDE issues. Wine win test_SetActiveWindow & test_SetForegroundWindow.
            }
         }
      }
   }

   /* WM_CHILDACTIVATE and the activation messages went to user mode */
   if (!IntIsWindow(WinPos.hwnd))
      goto WindowGone;

   if ( !PosChanged &&
         (WinPos.flags & SWP_FRAMECHANGED) &&
        !(WinPos.flags & SWP_DEFERERASE) &&    // Prevent sending WM_SYNCPAINT message.
         bHadVisAfter )
   {
       PWND Parent = Window->spwndParent;
       if ( !(Window->style & WS_CHILD) && (Parent) && (Parent->style & WS_CLIPCHILDREN))
       {
           TRACE("SWP_FRAMECHANGED Parent %p WS_CLIPCHILDREN %p\n",Parent,Window);
           UserSyncAndPaintWindows(Parent, RDW_CLIPCHILDREN); // NC should redraw here, see NC HACK fix.
       }
   }

   /* The paints went to user mode */
   if (!IntIsWindow(WinPos.hwnd))
      goto WindowGone;

   // Fix wine msg test_SetFocus, prevents sending WM_WINDOWPOSCHANGED.
   if ( !bHadVisBefore &&
       !(Window->ExStyle & WS_EX_TOPMOST) &&
        (WinPos.flags & SWP_AGG_STATUSFLAGS) == (SWP_AGG_NOPOSCHANGE & ~SWP_NOZORDER))
   {
      TRACE("No drawing, set no Z order and no redraw!\n");
      WinPos.flags |= SWP_NOZORDER|SWP_NOREDRAW;
   }

   if(!(flags & SWP_DEFERERASE))
   {
       /* erase parent when hiding or resizing child */
       if ((flags & SWP_HIDEWINDOW) ||
         (!(flags & SWP_SHOWWINDOW) &&
          (WinPos.flags & SWP_AGG_STATUSFLAGS) != SWP_AGG_NOGEOMETRYCHANGE))
       {
           PWND Parent = Window->spwndParent;
           if (!Parent || UserIsDesktopWindow(Parent)) Parent = Window;
           UserSyncAndPaintWindows( Parent, RDW_ERASENOW);
           if (!IntIsWindow(WinPos.hwnd))
              goto WindowGone;
       }

       /* Give newly shown windows a chance to redraw */
       if(((WinPos.flags & SWP_AGG_STATUSFLAGS) != SWP_AGG_NOPOSCHANGE)
                && !(flags & SWP_AGG_NOCLIENTCHANGE) && (flags & SWP_SHOWWINDOW))
       {
           UserSyncAndPaintWindows( Window, RDW_ERASENOW);
       }
   }

   /* The window was painted with messages sent to it: a window destroyed in one of them gets nothing more
      (its redirection record is gone with it) */
   if (!IntIsWindow(WinPos.hwnd))
      goto WindowGone;

   /* A redirected window that moved or came up in the z-order shows its content (kept in its surface) */
   if (gRedirOn && (bRedirKeep || OldWindowRect.left != NewWindowRect.left || OldWindowRect.top != NewWindowRect.top))
      UserRedirWindowMoved(Window);
   else if (bNewRgn)
      UserRedirWindowRgnChanged(Window);
   /* Level 2: translucent windows over the old and the new place show what is below them now */
   if (gRedirCompose && (WinPos.flags & SWP_AGG_STATUSFLAGS) != SWP_AGG_NOPOSCHANGE)
      UserRedirLayoutChanged(Window, &OldWindowRect);

   /* And last, send the WM_WINDOWPOSCHANGED message */

   TRACE("\tstatus hwnd %p flags = %04x\n", Window ? UserHMGetHandle(Window) : NULL, WinPos.flags & SWP_AGG_STATUSFLAGS);

   if (!NoMessages &&
       ((WinPos.flags & SWP_AGG_STATUSFLAGS) != SWP_AGG_NOPOSCHANGE)
            && !((flags & SWP_AGG_NOCLIENTCHANGE) && (flags & SWP_SHOWWINDOW)))
   {
      /* WM_WINDOWPOSCHANGED is sent even if SWP_NOSENDCHANGING is set
         and always contains final window position.
       */
      WinPos.x = NewWindowRect.left;
      WinPos.y = NewWindowRect.top;
      WinPos.cx = NewWindowRect.right - NewWindowRect.left;
      WinPos.cy = NewWindowRect.bottom - NewWindowRect.top;
      /* Empty although a size was asked for: an edge did not fit (see co_WinPosDoWinPosChanging) */
      if (WinPos.cx == 0 && Extent.cx > 0) WinPos.cx = Extent.cx;
      if (WinPos.cy == 0 && Extent.cy > 0) WinPos.cy = Extent.cy;
      /* The position is in the coordinates SetWindowPos takes, as in WM_WINDOWPOSCHANGING: relative to
         the client area of the parent for a child window. NewWindowRect is in screen coordinates; the
         offset is the one co_WinPosDoWinPosChanging used, whatever the callbacks did to the parent since. */
      WinPos.x -= ParentOffset.x;
      WinPos.y -= ParentOffset.y;
      TRACE("WM_WINDOWPOSCHANGED hwnd %p Flags %04x\n",WinPos.hwnd,WinPos.flags);
      co_IntSendMessageNoWait(WinPos.hwnd, WM_WINDOWPOSCHANGED, 0, (LPARAM) &WinPos);

      if (!((flags | WinPos.flags) & (SWP_NOREDRAW | SWP_HIDEWINDOW)) &&
          (OldWindowRect.right - OldWindowRect.left != NewWindowRect.right - NewWindowRect.left ||
           OldWindowRect.bottom - OldWindowRect.top != NewWindowRect.bottom - NewWindowRect.top) &&
          IntIsWindow(WinPos.hwnd))
      {
         co_UserPaintSizedFrame(Window);
      }
   }

   /* The caller of the NoMessages mode sends the notifications below with
      co_WinPosNoMessagesNotify once its own work is done: each can call back */
   if (NoMessages)
      return TRUE;

   if ( WinPos.flags & SWP_FRAMECHANGED  || WinPos.flags & SWP_STATECHANGED ||
      !(WinPos.flags & SWP_NOCLIENTSIZE) || !(WinPos.flags & SWP_NOCLIENTMOVE) )
   {
      PWND pWnd = ValidateHwndNoErr(WinPos.hwnd);
      if (pWnd)
         IntNotifyWinEvent(EVENT_OBJECT_LOCATIONCHANGE, pWnd, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);
   }

   /* Send WM_IME_SYSTEM:IMS_UPDATEIMEUI to the IME windows if necessary */
   if ((WinPos.flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE))
   {
      if (IS_IMM_MODE())
          IntImeWindowPosChanged();
   }

   if (IntIsWindow(WinPos.hwnd) &&
       bPointerInWindow != IntPtInWindow(Window, gpsi->ptCursor.x, gpsi->ptCursor.y))
   {
      /* Generate mouse move message */
      MSG msg;
      msg.message = WM_MOUSEMOVE;
      msg.wParam = UserGetMouseButtonsState();
      msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
      msg.pt = gpsi->ptCursor;
      /* A move the system makes up: no low-level hook sees it (it is not input) */
      co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);
   }

   if ((MakeNotTopmost || WasTopmost) && IntIsWindow(WinPos.hwnd))
   {
      PWND Owner = NULL;

      /* A popup that an application takes out of the topmost windows takes its topmost owners, and all they own, along */
      if (MakeNotTopmost && GroupNotice)
      {
         for (Owner = Window; Owner->spwndOwner && (Owner->spwndOwner->ExStyle & WS_EX_TOPMOST); Owner = Owner->spwndOwner);
      }
      if (Owner && Owner != Window)
      {
         USER_REFERENCE_ENTRY Ref;

         UserRefObjectCo(Owner, &Ref);
         co_WinPosSetWindowPos(Owner, HWND_NOTOPMOST, 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_DEFERERASE);
         UserDerefObjectCo(Owner);
      }
      else if (!(Window->ExStyle & WS_EX_TOPMOST))
      {
         co_WinPosPopupsNotTopmost(Window);
      }
   }

   return TRUE;

WindowGone:
   /* Destroyed in a message of the repaint: the new position was applied, nothing more is done to it */
   UserFreeRegionCo(&VisBefore, &HeldVisBefore);
   UserFreeRegionCo(&VisBeforeJustClient, &HeldVisBeforeJustClient);
   UserFreeRegionCo(&SurfaceBefore, &HeldSurfaceBefore);
   UserFreeRegionCo(&VisAfter, &HeldVisAfter);
   UserFreeRegionCo(&SurfaceAfter, &HeldSurfaceAfter);
   UserFreeRegionCo(&CopyRgn, &HeldCopyRgn);

   /* The calls of user mode keep the result they had for a window destroyed here (the position was applied).
      The NoMessages mode is for a caller that draws on the window afterwards: it is told the window is gone */
   if (NoMessages)
   {
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return FALSE;
   }
   return TRUE;
}

/* The notifications co_WinPosSetWindowPosEx leaves out in its NoMessages mode.
   Window is referenced by the caller; any of these can call back and destroy it */
VOID FASTCALL
co_WinPosNoMessagesNotify(PWND Window, BOOL PointerCrossed)
{
   ASSERT_REFS_CO(Window);

#define WINDOW_ALIVE(w) (!((w)->state & WNDS_DESTROYED) && !((w)->state2 & WNDS2_INDESTROY))
   if (WINDOW_ALIVE(Window))
      IntCheckFullscreen(Window);

   /* Raised by the calling thread, which did the change (it may not own the window) */
   if (WINDOW_ALIVE(Window))
      IntNotifyWinEvent(EVENT_OBJECT_LOCATIONCHANGE, Window, OBJID_WINDOW, CHILDID_SELF, 0);

   if (IS_IMM_MODE())
      IntImeWindowPosChanged();

   if (PointerCrossed)
   {
      /* Generate mouse move message */
      MSG msg;
      msg.message = WM_MOUSEMOVE;
      msg.wParam = UserGetMouseButtonsState();
      msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
      msg.pt = gpsi->ptCursor;
      /* A move the system makes up: no low-level hook sees it (it is not input) */
      co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);
   }
#undef WINDOW_ALIVE
}

LRESULT FASTCALL
co_WinPosGetNonClientSize(PWND Window, RECT* WindowRect, RECT* ClientRect)
{
   LRESULT Result;

   ASSERT_REFS_CO(Window);

   *ClientRect = *WindowRect;
   Result = co_IntSendMessageNoWait(UserHMGetHandle(Window), WM_NCCALCSIZE, FALSE, (LPARAM)ClientRect);

   FixClientRect(ClientRect, WindowRect);

   return Result;
}

void FASTCALL
co_WinPosSendSizeMoveEx(PWND Wnd, BOOL bCreate)
{
    RECTL Rect;
    LPARAM lParam;
    WPARAM wParam = SIZE_RESTORED;

    IntGetClientRect(Wnd, &Rect);
    lParam = MAKELONG(Rect.right-Rect.left, Rect.bottom-Rect.top);

    Wnd->state &= ~WNDS_SENDSIZEMOVEMSGS;

    /* NT6+: during window creation WM_SIZE always reports SIZE_RESTORED, even for a window created
       WS_MAXIMIZE/WS_MINIMIZE; the state is applied afterwards (see co_UserCreateWindowEx) */
    if (bCreate && SharedUserData->NtMajorVersion >= 6)
    {
        /* SIZE_RESTORED */
    }
    else if (Wnd->style & WS_MAXIMIZE)
    {
        wParam = SIZE_MAXIMIZED;
    }
    else if (Wnd->style & WS_MINIMIZE)
    {
        wParam = SIZE_MINIMIZED;
        lParam = 0;
    }

    co_IntSendMessageNoWait(UserHMGetHandle(Wnd), WM_SIZE, wParam, lParam);

    /* The window procedure can destroy the window in WM_SIZE (the caller holds it): its storage is
       gone, spwndParent with it */
    if ((Wnd->state & WNDS_DESTROYED) || !Wnd->spwndParent)
        return;

    if (UserIsDesktopWindow(Wnd->spwndParent))
       lParam = MAKELONG(Wnd->rcClient.left, Wnd->rcClient.top);
    else
       lParam = MAKELONG(Wnd->rcClient.left-Wnd->spwndParent->rcClient.left, Wnd->rcClient.top-Wnd->spwndParent->rcClient.top);

    co_IntSendMessageNoWait(UserHMGetHandle(Wnd), WM_MOVE, 0, lParam);

    IntEngWindowChanged(Wnd, WOC_RGN_CLIENT);
}

/*
 * Send a WM_NCCALCSIZE (wParam = TRUE) for the current window rectangle, as Win8+ does after the
 * window state (maximized/minimized) changed. The result is only used to keep the client rectangle current.
 */
void FASTCALL
co_WinPosSendNcCalcSizeStateChanged(PWND Wnd)
{
    NCCALCSIZE_PARAMS params;
    WINDOWPOS wp;
    PWND Parent = Wnd->spwndParent;
    RECTL ClientRect;
    USER_REFERENCE_ENTRY ParentRef;
    BOOL bChild = (Wnd->style & WS_CHILD) && Parent;

    params.rgrc[0] = Wnd->rcWindow;
    params.rgrc[1] = Wnd->rcWindow;
    params.rgrc[2] = Wnd->rcClient;
    if (bChild)
    {
        RECTL_vOffsetRect(&params.rgrc[0], -Parent->rcClient.left, -Parent->rcClient.top);
        RECTL_vOffsetRect(&params.rgrc[1], -Parent->rcClient.left, -Parent->rcClient.top);
        RECTL_vOffsetRect(&params.rgrc[2], -Parent->rcClient.left, -Parent->rcClient.top);
    }

    RtlZeroMemory(&wp, sizeof(wp));
    wp.hwnd = UserHMGetHandle(Wnd);
    wp.hwndInsertAfter = NULL;
    wp.x = Wnd->rcWindow.left;
    wp.y = Wnd->rcWindow.top;
    wp.cx = Wnd->rcWindow.right - Wnd->rcWindow.left;
    wp.cy = Wnd->rcWindow.bottom - Wnd->rcWindow.top;
    wp.flags = SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    params.lppos = &wp;

    /* Only the child holds a reference on its parent; the WM_NCCALCSIZE callback can run a
       user-mode window proc that reparents or destroys windows, so keep Parent alive across it. */
    if (bChild)
        UserRefObjectCo(Parent, &ParentRef);

    co_IntSendMessage(wp.hwnd, WM_NCCALCSIZE, TRUE, (LPARAM)&params);

    /* If the window is still alive and the answer is sane, take over the client rectangle */
    if (!(Wnd->state & WNDS_DESTROYED) &&
        params.rgrc[0].left <= params.rgrc[0].right && params.rgrc[0].top <= params.rgrc[0].bottom)
    {
        ClientRect = params.rgrc[0];
        if (bChild)
            RECTL_vOffsetRect(&ClientRect, Parent->rcClient.left, Parent->rcClient.top);
        FixClientRect(&ClientRect, &Wnd->rcWindow);
        Wnd->rcClient = ClientRect;
    }

    if (bChild)
        UserDerefObjectCo(Parent);
}

void FASTCALL
co_WinPosSendSizeMove(PWND Wnd)
{
    co_WinPosSendSizeMoveEx(Wnd, FALSE);
}

UINT FASTCALL
co_WinPosMinMaximize(PWND Wnd, UINT ShowFlag, RECT* NewPos)
{
   POINT Size, ptMaximized = { 0, 0 };
   BOOL bToMaximized = FALSE, bWasMinimized = FALSE;
   WINDOWPLACEMENT wpl;
   LONG old_style;
   UINT SwpFlags = 0;

   ASSERT_REFS_CO(Wnd);

   wpl.length = sizeof(wpl);
   IntGetWindowPlacement( Wnd, &wpl );

   /* IntGetWindowPlacement gives the work area relative values of WINDOWPLACEMENT for a top-level window;
      the rectangles below are screen coordinates */
   wpl.rcNormalPosition = Wnd->InternalPos.NormalRect;
   if (Wnd->InternalPos.flags & WPF_MININIT)
   {
      wpl.ptMinPosition.x = Wnd->InternalPos.IconPos.x;
      wpl.ptMinPosition.y = Wnd->InternalPos.IconPos.y;
   }
   else
      wpl.ptMinPosition.x = wpl.ptMinPosition.y = -1;

   if (co_HOOK_CallHooks(WH_CBT, HCBT_MINMAX, (WPARAM)UserHMGetHandle(Wnd), ShowFlag))
   {
      ERR("WinPosMinMaximize WH_CBT Call Hook return!\n");
      return SWP_NOSIZE | SWP_NOMOVE;
   }
      if (Wnd->style & WS_MINIMIZE)
      {
         switch (ShowFlag)
         {
         case SW_MINIMIZE:
         case SW_SHOWMINNOACTIVE:
         case SW_SHOWMINIMIZED:
         case SW_FORCEMINIMIZE:
             return SWP_NOSIZE | SWP_NOMOVE;
         }
         bWasMinimized = TRUE;

         /* A window that goes from minimized to maximized gets WM_GETMINMAXINFO while it is still minimized, before
            WM_QUERYOPEN, as on Windows. A program that asks for its placement there must not see a window that is
            neither minimized nor maximized at the minimized position: that would become its normal position */
         if (ShowFlag == SW_MAXIMIZE ||
             ((ShowFlag == SW_RESTORE || ShowFlag == SW_SHOWNOACTIVATE) &&
              (Wnd->InternalPos.flags & WPF_RESTORETOMAXIMIZED)))
         {
            bToMaximized = TRUE;
            IntWinPosGetMinMaxInfo(Wnd, &Size, &ptMaximized, NULL, NULL, TRUE);
         }

         /* The window can have changed its state in there. What was decided here is still carried out then, but it
            is only asked whether it may open while it is minimized. Answering FALSE keeps it minimized */
         if (Wnd->style & WS_MINIMIZE)
         {
            /* The answer of a window of another thread is not waited for */
            if (Wnd->head.pti == PsGetCurrentThreadWin32Thread())
            {
               if (!co_IntSendMessage(UserHMGetHandle(Wnd), WM_QUERYOPEN, 0, 0))
                  return(SWP_NOSIZE | SWP_NOMOVE | MINMAX_REFUSED);
            }
            else if (!co_IntSendMessageNoWait(UserHMGetHandle(Wnd), WM_QUERYOPEN, 0, 0))
            {
               return(SWP_NOSIZE | SWP_NOMOVE);
            }
         }
         if (Wnd->state & WNDS_DESTROYED)
         {
            return(SWP_NOSIZE | SWP_NOMOVE);
         }
         SwpFlags |= SWP_NOCOPYBITS;
      }
      switch (ShowFlag)
      {
         case SW_MINIMIZE:
         case SW_SHOWMINNOACTIVE:
         case SW_SHOWMINIMIZED:
         case SW_FORCEMINIMIZE:
            {
               //ERR("MinMaximize Minimize\n");
               if (Wnd->style & WS_MAXIMIZE)
               {
                  Wnd->InternalPos.flags |= WPF_RESTORETOMAXIMIZED;
               }
               else
               {
                  Wnd->InternalPos.flags &= ~WPF_RESTORETOMAXIMIZED;
               }

               old_style = IntSetStyle( Wnd, WS_MINIMIZE, WS_MAXIMIZE );

               co_UserRedrawWindow(Wnd, NULL, 0, RDW_VALIDATE | RDW_NOERASE | RDW_NOINTERNALPAINT);

               if (!(Wnd->InternalPos.flags & WPF_SETMINPOSITION))
                  Wnd->InternalPos.flags &= ~WPF_MININIT;

               WinPosFindIconPos(Wnd, &wpl.ptMinPosition);

               if (!(old_style & WS_MINIMIZE))
               {
                  SwpFlags |= SWP_STATECHANGED;
                  IntShowOwnedPopups(Wnd, FALSE);
               }

               /* NewPos is x, y, width, height, as SetWindowPos takes them */
               RECTL_vSetRect(NewPos, wpl.ptMinPosition.x, wpl.ptMinPosition.y,
                             UserGetSystemMetrics(SM_CXMINIMIZED),
                             UserGetSystemMetrics(SM_CYMINIMIZED));
               SwpFlags |= SWP_NOCOPYBITS;
               break;
            }

         case SW_MAXIMIZE:
            {
               //ERR("MinMaximize Maximize\n");
               IntSetSnapEdge(Wnd, HTNOWHERE); /* Mark as not snapped (for Win+Left,Up,Down) */
               if ((Wnd->style & WS_MAXIMIZE) && (Wnd->style & WS_VISIBLE) && !bWasMinimized)
               {
                  SwpFlags = SWP_NOSIZE | SWP_NOMOVE;
                  break;
               }
               if (bToMaximized)
                  wpl.ptMaxPosition = ptMaximized;
               else
                  co_WinPosGetMinMaxInfo(Wnd, &Size, &wpl.ptMaxPosition, NULL, NULL);

               /* A window with a caption that was moved while hidden goes back to the default position, unless
                  its WM_GETMINMAXINFO asks for another one than the move left */
               if (Wnd->MaxMovedHidden && !(Wnd->style & WS_VISIBLE) && IntIsCaptionedMaximizable(Wnd->style) &&
                   IntHasKnownMaximize(Wnd) && IntOnPrimaryMonitor(Wnd) &&
                   wpl.ptMaxPosition.x == Wnd->InternalPos.MaxPos.x &&
                   wpl.ptMaxPosition.y == Wnd->InternalPos.MaxPos.y)
               {
                  PMONITOR pmonitor = UserGetPrimaryMonitor();
                  RECT rcMax;
                  INT xinc, yinc;

                  if (pmonitor)
                  {
                     IntGetMaximizeRect(Wnd, Wnd->style & ~WS_MINIMIZE, &rcMax, &xinc, &yinc);
                     wpl.ptMaxPosition.x = pmonitor->rcWork.left - xinc;
                     wpl.ptMaxPosition.y = pmonitor->rcWork.top - yinc;
                     Wnd->InternalPos.MaxPos.x = Wnd->InternalPos.MaxPos.y = -1;
                     Wnd->MaxMoved = 0;
                  }
               }
               Wnd->MaxMovedHidden = 0;

               /*ERR("Maximize: %d,%d %dx%d\n",
                      wpl.ptMaxPosition.x, wpl.ptMaxPosition.y, Size.x, Size.y);
                */
               old_style = IntSetStyle( Wnd, WS_MAXIMIZE, WS_MINIMIZE );
               /*if (old_style & WS_MINIMIZE)
               {
                  IntShowOwnedPopups(Wnd, TRUE);
               }*/

               if (!(old_style & WS_MAXIMIZE)) SwpFlags |= SWP_STATECHANGED;
               if (bWasMinimized && !(old_style & WS_MINIMIZE)) SwpFlags |= MINMAX_OPENED_INSIDE;
               RECTL_vSetRect(NewPos, wpl.ptMaxPosition.x, wpl.ptMaxPosition.y,
                              //wpl.ptMaxPosition.x + Size.x, wpl.ptMaxPosition.y + Size.y);
                              Size.x, Size.y);
               break;
            }

         case SW_SHOWNOACTIVATE:
            /* a minimized window that was maximized before comes back maximized */
            if (!bWasMinimized)
               Wnd->InternalPos.flags &= ~WPF_RESTORETOMAXIMIZED;
            /* fall through */
         case SW_SHOWNORMAL:
         case SW_RESTORE:
         case SW_SHOWDEFAULT: /* FIXME: should have its own handler */
            {
               //ERR("MinMaximize Restore\n");
               old_style = IntSetStyle( Wnd, 0, WS_MINIMIZE | WS_MAXIMIZE );
               /* the window can have been opened while it was asked */
               if (bWasMinimized)
               {
                  if (!(old_style & WS_MINIMIZE)) SwpFlags |= MINMAX_OPENED_INSIDE;
                  IntShowOwnedPopups(Wnd, TRUE);

                  /* SW_SHOWNORMAL and SW_SHOWDEFAULT give the normal position, also to a window that was
                     maximized before */
                  if (bToMaximized)
                  {
                     IntSetStyle( Wnd, WS_MAXIMIZE, 0 );
                     SwpFlags |= SWP_STATECHANGED;
                     RECTL_vSetRect(NewPos, ptMaximized.x, ptMaximized.y, Size.x, Size.y);
                     break;
                  }
                  else
                  {
                     SwpFlags |= SWP_STATECHANGED;
                     *NewPos = wpl.rcNormalPosition;
                     if (ShowFlag != SW_SHOWNORMAL && ShowFlag != SW_SHOWDEFAULT)
                     {
                        UINT edge = IntGetWindowSnapEdge(Wnd);
                        if (edge)
                           co_IntCalculateSnapPosition(Wnd, edge, NewPos);
                     }
                     NewPos->right -= NewPos->left;
                     NewPos->bottom -= NewPos->top;
                     break;
                  }
               }
               else
               {
                  if (!(old_style & WS_MAXIMIZE))
                  {
                     break;
                  }
                  SwpFlags |= SWP_STATECHANGED;
                  *NewPos = wpl.rcNormalPosition;
                  NewPos->right -= NewPos->left;
                  NewPos->bottom -= NewPos->top;
                  break;
               }
            }
      }
   return SwpFlags;
}

// SW_FORCEMINIMIZE
void IntForceMinimizeWindow(PWND pWnd)
{
    HRGN hRgn;
    PREGION pRgn;

    if ((pWnd->style & (WS_MINIMIZE | WS_VISIBLE)) != WS_VISIBLE)
        return;

    if (pWnd->state & WNDS_DESTROYED)
        return;

    pWnd->ExStyle &= ~WS_EX_MAKEVISIBLEWHENUNGHOSTED;

    IntSetStyle(pWnd, 0, WS_VISIBLE);

    // Invalidate and redraw the window region
    hRgn = GreCreateRectRgnIndirect(&pWnd->rcWindow);
    pRgn = hRgn ? REGION_LockRgn(hRgn) : NULL;
    if (pRgn)
    {
        /* What was under the window on its own desktop */
        PWND pwndDesktop = co_GetDesktopWindow(pWnd);
        if (pwndDesktop)
            co_UserRedrawWindow(pwndDesktop, NULL, pRgn, RDW_ALLCHILDREN | RDW_ERASE | RDW_INVALIDATE);
        REGION_UnlockRgn(pRgn);
    }
    if (hRgn)
        GreDeleteObject(hRgn);

    // Activate the other window if necessary
    if (pWnd->spwndParent == pWnd->head.rpdesk->pDeskInfo->spwnd)
        co_WinPosActivateOtherWindow(pWnd);
}

/*
   ShowWindow does not set SWP_FRAMECHANGED, except when the minimized, maximized or normal state changes.
   Fix wine msg test_SetParent:WmSetParentSeq_2:23 wParam bits!
 */
BOOLEAN FASTCALL
co_WinPosShowWindow(PWND Wnd, INT Cmd)
{
   BOOLEAN WasVisible;
   UINT Swp = 0, EventMsg = 0;
   RECTL NewPos = {0, 0, 0, 0};
   BOOLEAN ShowFlag;
   LONG style;
   PWND Parent;
   PTHREADINFO pti;
   //HRGN VisibleRgn;
   BOOL ShowOwned = FALSE;
   BOOL FirstTime = FALSE;
   ASSERT_REFS_CO(Wnd);
   //KeRosDumpStackFrames(NULL, 20);
   pti = PsGetCurrentThreadWin32Thread();
   WasVisible = (Wnd->style & WS_VISIBLE) != 0;
   style = Wnd->style;

   TRACE("co_WinPosShowWindow START hwnd %p Cmd %d usicmd %u\n",
         UserHMGetHandle(Wnd), Cmd, pti->ppi->usi.wShowWindow);

   if ( pti->ppi->usi.dwFlags & STARTF_USESHOWWINDOW )
   {
      if ((Wnd->style & (WS_POPUP|WS_CHILD)) != WS_CHILD)
      {
         if ((Wnd->style & WS_CAPTION) == WS_CAPTION)
         {
            if (Wnd->spwndOwner == NULL)
            {
               if ( Cmd == SW_SHOWNORMAL || Cmd == SW_SHOW)
               {
                    Cmd = SW_SHOWDEFAULT;
               }
               FirstTime = TRUE;
               TRACE("co_WPSW FT 1\n");
            }
         }
      }
   }

   if ( Cmd == SW_SHOWDEFAULT )
   {
      if ( pti->ppi->usi.dwFlags & STARTF_USESHOWWINDOW )
      {
         Cmd = pti->ppi->usi.wShowWindow;
         FirstTime = TRUE;
         TRACE("co_WPSW FT 2\n");
      }
   }

   if (FirstTime)
   {
      pti->ppi->usi.dwFlags &= ~(STARTF_USEPOSITION|STARTF_USESIZE|STARTF_USESHOWWINDOW);
   }

   switch (Cmd)
   {
      case SW_HIDE:
         {
            if (!WasVisible)
            {
               //ERR("co_WinPosShowWindow Exit Bad\n");
               return FALSE;
            }
            Swp |= SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE;
            if (Wnd != pti->MessageQueue->spwndActive)
               Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
            break;
         }

      case SW_FORCEMINIMIZE:
         IntForceMinimizeWindow(Wnd);
         return WasVisible;

      case SW_SHOWMINNOACTIVE:
         Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
         /* Fall through. */
      case SW_SHOWMINIMIZED:
      case SW_MINIMIZE: /* CORE-15669: SW_MINIMIZE also shows */
         Swp |= SWP_SHOWWINDOW;
         {
            Swp |= SWP_NOACTIVATE;
            if (!(style & WS_MINIMIZE))
            {
               IntShowOwnedPopups(Wnd, FALSE );
               // Fix wine Win test_SetFocus todo #1 & #2,
               if (Cmd == SW_SHOWMINIMIZED)
               {
                  //ERR("co_WinPosShowWindow Set focus 1\n");
                  if ((style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
                     co_UserSetFocus(Wnd->spwndParent);
                  else
                     co_UserSetFocus(0);
               }

               Swp |= co_WinPosMinMaximize(Wnd, Cmd, &NewPos);

               EventMsg = EVENT_SYSTEM_MINIMIZESTART;
            }
            else
            {
               if (WasVisible)
               {
                  //ERR("co_WinPosShowWindow Exit Good\n");
                  return TRUE;
               }
               Swp |= SWP_NOSIZE | SWP_NOMOVE;
            }
            break;
         }

      case SW_SHOWMAXIMIZED:
         {
            Swp |= SWP_SHOWWINDOW;
            if (!(style & WS_MAXIMIZE))
            {
               ShowOwned = TRUE;

               Swp |= co_WinPosMinMaximize(Wnd, SW_MAXIMIZE, &NewPos);

               EventMsg = EVENT_SYSTEM_MINIMIZEEND;
            }
            else
            {
               if (WasVisible)
               {
                  //ERR("co_WinPosShowWindow Exit Good 1\n");
                  return TRUE;
               }
               /* A hidden maximized window is maximized again, as on Windows: one that still covers the work
                  area, or that SetWindowPos or MoveWindow moved while it was hidden. Others stay where they are */
               if (!(style & WS_MINIMIZE) && IntHasKnownMaximize(Wnd) &&
                   (Wnd->MaxMovedHidden || (!Wnd->MaxMoved && IntCoversWorkArea(Wnd))))
                  Swp |= co_WinPosMinMaximize(Wnd, SW_MAXIMIZE, &NewPos) | SWP_FRAMECHANGED;
               else
                  Swp |= SWP_NOSIZE | SWP_NOMOVE;
            }
            break;
         }

      case SW_SHOWNA:
         Swp |= SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE;
         if (style & WS_CHILD && !(Wnd->ExStyle & WS_EX_MDICHILD)) Swp |= SWP_NOZORDER;
         break;
      case SW_SHOW:
         if (WasVisible) return(TRUE); // Nothing to do!
         Swp |= SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE;
         /* Don't activate the topmost window. */
         if (style & WS_CHILD && !(Wnd->ExStyle & WS_EX_MDICHILD)) Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
         break;

      case SW_SHOWNOACTIVATE:
         Swp |= SWP_NOACTIVATE;
         /* A window that comes back from minimized is raised all the same, as on Windows */
         if (!(style & WS_MINIMIZE)) Swp |= SWP_NOZORDER;
         /* Fall through. */
      case SW_SHOWNORMAL:
      case SW_SHOWDEFAULT:
      case SW_RESTORE:
         if (!WasVisible) Swp |= SWP_SHOWWINDOW;
         if (style & (WS_MINIMIZE | WS_MAXIMIZE))
         {
            Swp |= co_WinPosMinMaximize(Wnd, Cmd, &NewPos);
            if (style & WS_MINIMIZE) EventMsg = EVENT_SYSTEM_MINIMIZEEND;
         }
         else
         {
            if (WasVisible)
            {
               //ERR("co_WinPosShowWindow Exit Good 3\n");
               return TRUE;
            }
            Swp |= SWP_NOSIZE | SWP_NOMOVE;
         }
         if ( style & WS_CHILD &&
             !(Wnd->ExStyle & WS_EX_MDICHILD) &&
             !(Swp & SWP_STATECHANGED))
            Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
         break;

      default:
         //ERR("co_WinPosShowWindow Exit Good 4\n");
         return FALSE;
   }

   /* The commands that activate a top-level window end the startup of its process
      (the ones that return above changed nothing) */
   if (!(style & WS_CHILD) &&
       (Cmd == SW_SHOW || Cmd == SW_SHOWNORMAL || Cmd == SW_SHOWDEFAULT || Cmd == SW_RESTORE ||
        Cmd == SW_SHOWMAXIMIZED || Cmd == SW_SHOWMINIMIZED))
   {
      UserEndAppStarting(Wnd);
   }

   /* A window that refused to open stays as it is, as on Windows: it is not shown, activated or raised, its owned
      popups stay hidden and no WinEvent says that it was restored */
   if (Swp & MINMAX_REFUSED)
      return WasVisible;

   /* Whoever opened it from inside the messages has announced the end of the minimized state */
   if (Swp & MINMAX_OPENED_INSIDE)
      EventMsg = 0;

   /* A change between minimized, maximized and normal changes the frame: applications recalculate it on SWP_FRAMECHANGED */
   if (Swp & SWP_STATECHANGED)
      Swp |= SWP_FRAMECHANGED;

   ShowFlag = (Cmd != SW_HIDE);

   if ((ShowFlag != WasVisible || Cmd == SW_SHOWNA) && Cmd != SW_SHOWMAXIMIZED && !(Swp & SWP_STATECHANGED))
   {
      co_IntSendMessageNoWait(UserHMGetHandle(Wnd), WM_SHOWWINDOW, ShowFlag, 0);
#if 0 // Fix wine msg test_SetParent:WmSetParentSeq_1:2
      if (!(Wnd->state2 & WNDS2_WIN31COMPAT)) // <------------- XP sets this bit!
         co_IntSendMessageNoWait(UserHMGetHandle(Wnd), WM_SETVISIBLE, ShowFlag, 0);
#endif
      if (!VerifyWnd(Wnd)) return WasVisible;
   }

   /* We can't activate a child window */
   if ((Wnd->style & WS_CHILD) &&
       !(Wnd->ExStyle & WS_EX_MDICHILD) &&
       Cmd != SW_SHOWNA)
   {
      //ERR("SWP Child No active and ZOrder\n");
      Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
   }

#if 0 // Explorer issues with common controls? Someone does not know how CS_SAVEBITS works.
      // Breaks startup and shutdown active window...
   if ((Wnd->style & (WS_POPUP|WS_CHILD)) != WS_CHILD &&
        Wnd->pcls->style & CS_SAVEBITS &&
        ((Cmd == SW_SHOW) || (Cmd == SW_NORMAL)))
   {
      ERR("WinPosShowWindow Set active\n");
      //UserSetActiveWindow(Wnd);
      co_IntSetForegroundWindow(Wnd); // HACK
      Swp |= SWP_NOACTIVATE | SWP_NOZORDER;
   }
#endif

   if (IsChildVisible(Wnd) || Swp & SWP_STATECHANGED)
   {
       TRACE("Child is Vis %s or State changed %s. ShowFlag %s Swp %04x\n",
             (IsChildVisible(Wnd) ? "TRUE" : "FALSE"), (Swp & SWP_STATECHANGED ? "TRUE" : "FALSE"),
             (ShowFlag ? "TRUE" : "FALSE"),LOWORD(Swp));
   co_WinPosSetWindowPos( Wnd,
                          0 != (Wnd->ExStyle & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_TOP,
                          NewPos.left,
                          NewPos.top,
                          NewPos.right, // NewPos.right - NewPos.left, when minimized and restore, the window becomes smaller.
                          NewPos.bottom,// NewPos.bottom - NewPos.top,
                          LOWORD(Swp));
   }
   else
   {
      TRACE("Parent Vis?\n");
      /* if parent is not visible simply toggle WS_VISIBLE and return */
      if (ShowFlag) IntSetStyle( Wnd, WS_VISIBLE, 0 );
      else IntSetStyle( Wnd, 0, WS_VISIBLE );
   }

   /* A window with a caption that was moved while maximized forgets that position when it is restored */
   if (WasVisible && (style & (WS_MAXIMIZE | WS_MINIMIZE)) == WS_MAXIMIZE &&
       !(Wnd->style & (WS_MAXIMIZE | WS_MINIMIZE)) && Wnd->MaxMoved && IntIsCaptionedMaximizable(style))
   {
      Wnd->InternalPos.MaxPos.x = Wnd->InternalPos.MaxPos.y = -1;
      Wnd->MaxMoved = 0;
   }

   if ( EventMsg ) IntNotifyWinEvent(EventMsg, Wnd, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);

   if ( ShowOwned ) IntShowOwnedPopups(Wnd, TRUE );

   if ((Cmd == SW_HIDE) || (Cmd == SW_MINIMIZE))
   {
      /* Only on the desktop that has the input: on a desktop without it the hidden window stays the
         active window and only the focus goes (Windows Server 2022, row V2: ShowWindow(SW_HIDE) of the
         active window leaves GetActiveWindow() as it was and GetFocus() NULL) */
      if ( Wnd == pti->MessageQueue->spwndActive && pti->MessageQueue == IntGetFocusMessageQueue() )
      {
          if (UserIsDesktopWindow(Wnd->spwndParent))
          {
              PWND WndBefore = (Cmd == SW_HIDE && !Wnd->spwndOwner) ? IntGetForegroundBefore(Wnd) : NULL;
              BOOL Activated = FALSE;

              if (WndBefore)
              {
                 USER_REFERENCE_ENTRY RefBefore;

                 UserRefObjectCo(WndBefore, &RefBefore);
                 Activated = co_IntSetForegroundWindow(WndBefore);
                 UserDerefObjectCo(WndBefore);

                 /* The messages of the activation run code of programs: the window can be gone, or another one can be active now */
                 if (!VerifyWnd(Wnd))
                    return WasVisible;
                 if (Wnd != pti->MessageQueue->spwndActive || pti->MessageQueue != IntGetFocusMessageQueue())
                    Activated = TRUE;
              }
              if (!Activated && !ActivateOtherWindowMin(Wnd))
              {
                co_WinPosActivateOtherWindow(Wnd);
              }
          }
          else
          {
              co_WinPosActivateOtherWindow(Wnd);
          }
      }

      /* Revert focus to parent */
      if (Wnd == pti->MessageQueue->spwndFocus)
      {
         Parent = Wnd->spwndParent;
         if (UserIsDesktopWindow(Wnd->spwndParent))
             Parent = 0;
         co_UserSetFocus(Parent);
      }
      // Hide, just return.
      if (Cmd == SW_HIDE) return WasVisible;
   }

   /* FIXME: Check for window destruction. */

   if ((Wnd->state & WNDS_SENDSIZEMOVEMSGS) &&
       !(Wnd->state2 & WNDS2_INDESTROY))
   {
        co_WinPosSendSizeMove(Wnd);
   }

   /* if previous state was minimized Windows sets focus to the window, except with SW_SHOWNOACTIVATE */
   if ((style & WS_MINIMIZE) && Cmd != SW_SHOWNOACTIVATE)
   {
      co_UserSetFocus(Wnd);
      // Fix wine Win test_SetFocus todo #3,
      if (!(style & WS_CHILD)) co_IntSendMessage(UserHMGetHandle(Wnd), WM_ACTIVATE, WA_ACTIVE, 0);
   }
   //ERR("co_WinPosShowWindow EXIT\n");
   return WasVisible;
}

static PWND
co_WinPosSearchChildren(
   IN PWND ScopeWin,
   IN POINT *Point,
   IN OUT USHORT *HitTest,
   IN BOOL Ignore,
   IN BOOL Routing
   )
{
    HWND *List, *phWnd;
    PWND pwndChild = NULL;

    /* not visible */
    if (!(ScopeWin->style & WS_VISIBLE))
    {
        return NULL;
    }

    /* not in window or in window region */
    if (!IntPtInWindow(ScopeWin, Point->x, Point->y))
    {
        return NULL;
    }

    /* transparent */
    if ((ScopeWin->ExStyle & (WS_EX_LAYERED|WS_EX_TRANSPARENT)) == (WS_EX_LAYERED|WS_EX_TRANSPARENT))
    {
        return NULL;
    }

    if (!Ignore && (ScopeWin->style & WS_DISABLED))
    {   /* disabled child */
        if ((ScopeWin->style & (WS_POPUP|WS_CHILD)) == WS_CHILD) return NULL;
        /* process the hit error */
        *HitTest = HTERROR;
        return ScopeWin;
    }

    /* not minimized and check if point is inside the window */
    if (!(ScopeWin->style & WS_MINIMIZE) &&
         RECTL_bPointInRect(&ScopeWin->rcClient, Point->x, Point->y) )
    {
        USER_REFERENCE_ENTRY ScopeRef;
        USER_HELD_POOL_ENTRY HeldList;
        BOOL bDestroyed;

        /* The children's WM_NCHITTEST runs window procedures, during which other threads destroy windows: the window
           and the list are held so that the thread cleanup gives them back if the thread ends in one of them. The window
           is held to the end of the walk and is not the window at the point once it is destroyed: it is not returned,
           its thread is not looked at, and the windows after it in the list are not tested */
        UserRefObjectCo(ScopeWin, &ScopeRef);

        List = IntWinListChildren(ScopeWin);
        if (List)
        {
            UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
            for (phWnd = List; *phWnd; ++phWnd)
            {
                if (!(pwndChild = Routing ? ValidateHwndNoJob(*phWnd) : ValidateHwndNoErr(*phWnd)))
                {
                    continue;
                }

                pwndChild = co_WinPosSearchChildren(pwndChild, Point, HitTest, Ignore, Routing);

                if (ScopeWin->state & WNDS_DESTROYED)
                {
                    UserFreePoolCo(&HeldList);
                    UserDerefObjectCo(ScopeWin);
                    *HitTest = HTNOWHERE;
                    return NULL;
                }

                if (pwndChild != NULL)
                {
                    /* We found a window. Don't send any more WM_NCHITTEST messages */
                    UserFreePoolCo(&HeldList);
                    UserDerefObjectCo(ScopeWin);
                    return pwndChild;
                }
            }
            UserFreePoolCo(&HeldList);
        }
        bDestroyed = !!(ScopeWin->state & WNDS_DESTROYED);
        UserDerefObjectCo(ScopeWin);
        if (bDestroyed)
        {
            *HitTest = HTNOWHERE;
            return NULL;
        }
    }

    if (ScopeWin->head.pti == PsGetCurrentThreadWin32Thread())
    {
       USER_REFERENCE_ENTRY Ref;
       BOOL bDestroyed;

       /* The window procedure can destroy the window in WM_NCHITTEST: held across it, and a destroyed window
          is not the window at the point (nothing may get its storage, which is gone) */
       UserRefObjectCo(ScopeWin, &Ref);
       *HitTest = (USHORT)co_IntSendMessage(UserHMGetHandle(ScopeWin), WM_NCHITTEST, 0, MAKELONG(Point->x, Point->y));
       bDestroyed = !!(ScopeWin->state & WNDS_DESTROYED);
       UserDerefObjectCo(ScopeWin);
       if (bDestroyed)
       {
           *HitTest = HTNOWHERE;
           return NULL;
       }

       if ((*HitTest) == (USHORT)HTTRANSPARENT)
       {
           return NULL;
       }
    }
    else
    {
       if (*HitTest == HTNOWHERE && pwndChild == NULL) *HitTest = HTCLIENT;
    }

    return ScopeWin;
}

PWND APIENTRY
co_WinPosWindowFromPoint(
   IN PWND ScopeWin,
   IN POINT *WinPoint,
   IN OUT USHORT* HitTest,
   IN BOOL Ignore,
   IN BOOL Routing)
{
   PWND Window;
   POINT Point = *WinPoint;
   USER_REFERENCE_ENTRY Ref;

   if( ScopeWin == NULL )
   {
       /* The calling thread's desktop (it processes a mouse message of its own queue) */
       ScopeWin = UserGetThreadDesktopWindow();
       if(ScopeWin == NULL)
           return NULL;
   }

   *HitTest = HTNOWHERE;

   ASSERT_REFS_CO(ScopeWin);
   UserRefObjectCo(ScopeWin, &Ref);

   Window = co_WinPosSearchChildren(ScopeWin, &Point, HitTest, Ignore, Routing);

   UserDerefObjectCo(ScopeWin);
   if (Window)
       ASSERT_REFS_CO(Window);
   ASSERT_REFS_CO(ScopeWin);

   return Window;
}

PWND FASTCALL
IntRealChildWindowFromPoint(PWND Parent, LONG x, LONG y)
{
   POINTL Pt;
   HWND *List, *phWnd;
   PWND pwndHit = NULL;

   Pt.x = x;
   Pt.y = y;

   if (!UserIsDesktopWindow(Parent))
   {
      Pt.x += Parent->rcClient.left;
      Pt.y += Parent->rcClient.top;
   }

   if (!IntPtInWindow(Parent, Pt.x, Pt.y)) return NULL;

   if ((List = IntWinListChildren(Parent)))
   {
      for (phWnd = List; *phWnd; phWnd++)
      {
         PWND Child;
         if ((Child = ValidateHwndNoErr(*phWnd)))
         {
            if ( Child->style & WS_VISIBLE && IntPtInWindow(Child, Pt.x, Pt.y) )
            {
               if ( Child->pcls->atomClassName != gpsi->atomSysClass[ICLS_BUTTON] ||
                   (Child->style & BS_TYPEMASK) != BS_GROUPBOX )
               {
                  ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
                  return Child;
               }
               pwndHit = Child;
            }
         }
      }
      ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
   }
   return pwndHit ? pwndHit : Parent;
}

PWND APIENTRY
IntChildWindowFromPointEx(PWND Parent, LONG x, LONG y, UINT uiFlags)
{
   POINTL Pt;
   HWND *List, *phWnd;
   PWND pwndHit = NULL;

   Pt.x = x;
   Pt.y = y;

   if (!UserIsDesktopWindow(Parent))
   {
      if (Parent->ExStyle & WS_EX_LAYOUTRTL)
         Pt.x = Parent->rcClient.right - Pt.x;
      else
         Pt.x += Parent->rcClient.left;
      Pt.y += Parent->rcClient.top;
   }

   if (!IntPtInWindow(Parent, Pt.x, Pt.y)) return NULL;

   if ((List = IntWinListChildren(Parent)))
   {
      for (phWnd = List; *phWnd; phWnd++)
      {
         PWND Child;
         if ((Child = ValidateHwndNoErr(*phWnd)))
         {
            if (uiFlags & (CWP_SKIPINVISIBLE|CWP_SKIPDISABLED))
            {
               if (!(Child->style & WS_VISIBLE) && (uiFlags & CWP_SKIPINVISIBLE)) continue;
               if ((Child->style & WS_DISABLED) && (uiFlags & CWP_SKIPDISABLED)) continue;
            }

            if (uiFlags & CWP_SKIPTRANSPARENT)
            {
               if (Child->ExStyle & WS_EX_TRANSPARENT) continue;
            }

            if (IntPtInWindow(Child, Pt.x, Pt.y))
            {
               pwndHit = Child;
               break;
            }
         }
      }
      ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
   }
   return pwndHit ? pwndHit : Parent;
}

HDWP
FASTCALL
IntDeferWindowPos( HDWP hdwp,
                   HWND hwnd,
                   HWND hwndAfter,
                   INT x,
                   INT y,
                   INT cx,
                   INT cy,
                   UINT flags )
{
    PSMWP pDWP;
    int i;
    HDWP retvalue = hdwp;

    TRACE("hdwp %p, hwnd %p, after %p, %d,%d (%dx%d), flags %08x\n",
          hdwp, hwnd, hwndAfter, x, y, cx, cy, flags);

    if (flags & ~(SWP_NOSIZE | SWP_NOMOVE |
                  SWP_NOZORDER | SWP_NOREDRAW |
                  SWP_NOACTIVATE | SWP_NOCOPYBITS |
                  SWP_NOOWNERZORDER|SWP_SHOWWINDOW |
                  SWP_HIDEWINDOW | SWP_FRAMECHANGED))
    {
       EngSetLastError(ERROR_INVALID_PARAMETER);
       return NULL;
    }

    if (!(pDWP = (PSMWP)UserGetObject(gHandleTable, hdwp, TYPE_SETWINDOWPOS)) || pDWP->bEnding)
    {
       /* not usable while the call that ends it walks the list (window procedures run there) */
       EngSetLastError(ERROR_INVALID_DWP_HANDLE);
       return NULL;
    }

    for (i = 0; i < pDWP->ccvr; i++)
    {
        if (pDWP->acvr[i].pos.hwnd == hwnd)
        {
              /* Merge with the other changes */
            if (!(flags & SWP_NOZORDER))
            {
                pDWP->acvr[i].pos.hwndInsertAfter = hwndAfter;
            }
            if (!(flags & SWP_NOMOVE))
            {
                pDWP->acvr[i].pos.x = x;
                pDWP->acvr[i].pos.y = y;
            }
            if (!(flags & SWP_NOSIZE))
            {
                pDWP->acvr[i].pos.cx = cx;
                pDWP->acvr[i].pos.cy = cy;
            }
            pDWP->acvr[i].pos.flags &= flags | ~(SWP_NOSIZE | SWP_NOMOVE |
                                               SWP_NOZORDER | SWP_NOREDRAW |
                                               SWP_NOACTIVATE | SWP_NOCOPYBITS|
                                               SWP_NOOWNERZORDER);
            pDWP->acvr[i].pos.flags |= flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW |
                                              SWP_FRAMECHANGED);
            goto END;
        }
    }
    if (pDWP->ccvr >= pDWP->ccvrAlloc)
    {
        PCVR newpos;
        SIZE_T cbNew;

        /* Twice the entries: the new count has to stay a count and its size in bytes a size,
           or the list stays as it is and the window is not added */
        if (pDWP->ccvrAlloc <= 0 || pDWP->ccvrAlloc > MAXLONG / 2 ||
            !NT_SUCCESS(RtlSIZETMult((SIZE_T)pDWP->ccvrAlloc * 2, sizeof(CVR), &cbNew)))
        {
            retvalue = NULL;
            goto END;
        }

        newpos = ExAllocatePoolWithTag(PagedPool, cbNew, USERTAG_SWP);
        if (!newpos)
        {
            retvalue = NULL;
            goto END;
        }
        RtlZeroMemory(newpos, cbNew);
        RtlCopyMemory(newpos, pDWP->acvr, (SIZE_T)pDWP->ccvrAlloc * sizeof(CVR));
        ExFreePoolWithTag(pDWP->acvr, USERTAG_SWP);
        pDWP->ccvrAlloc *= 2;
        pDWP->acvr = newpos;
    }
    pDWP->acvr[pDWP->ccvr].pos.hwnd = hwnd;
    pDWP->acvr[pDWP->ccvr].pos.hwndInsertAfter = hwndAfter;
    pDWP->acvr[pDWP->ccvr].pos.x = x;
    pDWP->acvr[pDWP->ccvr].pos.y = y;
    pDWP->acvr[pDWP->ccvr].pos.cx = cx;
    pDWP->acvr[pDWP->ccvr].pos.cy = cy;
    pDWP->acvr[pDWP->ccvr].pos.flags = flags;
    pDWP->acvr[pDWP->ccvr].hrgnClip = NULL;
    pDWP->acvr[pDWP->ccvr].hrgnInterMonitor = NULL;
    pDWP->ccvr++;
END:
    return retvalue;
}

/*
 * A list of deferred window positions that its process did not end: called for every such list
 * when the process goes (UserDestroyObjectsForOwner). The object carries two references from its
 * creation to its end, the one of the handle and the one IntEndDeferWindowPosEx drops with the
 * list; both go here.
 *
 * A list that a call is walking right now is left to that call, which frees it when its walk is
 * over: window procedures run during the walk, so the process that owns the list can end
 * meanwhile if the walk is done by another process. When the walk was done by the owner itself,
 * that thread is gone with the process and nobody comes back to the list: it is freed here.
 */
BOOLEAN UserDestroyDeferWindowPos(PVOID Object)
{
    PSMWP pDWP = Object;

    if (pDWP->bEnding && pDWP->ppiEnding != pDWP->head.ppi)
        return TRUE;

    if (pDWP->acvr != NULL)
    {
        ExFreePoolWithTag(pDWP->acvr, USERTAG_SWP);
        pDWP->acvr = NULL;
    }

    UserDereferenceObject(pDWP);
    UserDeleteObject(UserHMGetHandle(pDWP), TYPE_SETWINDOWPOS);
    return TRUE;
}

BOOL FASTCALL IntEndDeferWindowPosEx(HDWP hdwp, BOOL bAsync)
{
    PSMWP pDWP;
    PCVR winpos;
    BOOL res = TRUE;
    int i;

    TRACE("%p\n", hdwp);

    if (!(pDWP = (PSMWP)UserGetObject(gHandleTable, hdwp, TYPE_SETWINDOWPOS)))
    {
       EngSetLastError(ERROR_INVALID_DWP_HANDLE);
       return FALSE;
    }

    /* Already being ended by a call further up (from a window procedure run by its walk) */
    if (pDWP->bEnding)
    {
       EngSetLastError(ERROR_INVALID_DWP_HANDLE);
       return FALSE;
    }
    pDWP->bEnding = 1;
    pDWP->ppiEnding = PsGetCurrentProcessWin32Process();

    for (i = 0, winpos = pDWP->acvr; res && i < pDWP->ccvr; i++, winpos++)
    {
        PWND pwnd;
        USER_REFERENCE_ENTRY Ref;

        TRACE("hwnd %p, after %p, %d,%d (%dx%d), flags %08x\n",
               winpos->pos.hwnd, winpos->pos.hwndInsertAfter, winpos->pos.x, winpos->pos.y,
               winpos->pos.cx, winpos->pos.cy, winpos->pos.flags);

        pwnd = ValidateHwndNoErr(winpos->pos.hwnd);
        if (!pwnd)
           continue;

        UserRefObjectCo(pwnd, &Ref);

        if (bAsync)
        {
           LRESULT lRes;
           PWINDOWPOS ppos = ExAllocatePoolWithTag(PagedPool, sizeof(WINDOWPOS), USERTAG_SWP);
           if ( ppos )
           {
              *ppos = winpos->pos;
              /* Yes it's a pointer inside Win32k! */
              lRes = co_IntSendMessageNoWait( winpos->pos.hwnd, WM_ASYNC_SETWINDOWPOS, 0, (LPARAM)ppos);
              /* We handle this the same way as Event Hooks and Hooks. */
              if ( !lRes )
              {
                 ExFreePoolWithTag(ppos, USERTAG_SWP);
              }
           }
        }
        else
           res = co_WinPosSetWindowPos( pwnd,
                                        winpos->pos.hwndInsertAfter,
                                        winpos->pos.x,
                                        winpos->pos.y,
                                        winpos->pos.cx,
                                        winpos->pos.cy,
                                        winpos->pos.flags | SWP_GROUPNOTICE);

        // Hack to pass tests.... Must have some work to do so clear the error.
        if (res && (winpos->pos.flags & (SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER)) == SWP_NOZORDER )
           EngSetLastError(ERROR_SUCCESS);

        UserDerefObjectCo(pwnd);
    }

    ExFreePoolWithTag(pDWP->acvr, USERTAG_SWP);
    UserDereferenceObject(pDWP);
    UserDeleteObject(hdwp, TYPE_SETWINDOWPOS);
    return res;
}

/*
 * @implemented
 */
HWND APIENTRY
NtUserChildWindowFromPointEx(HWND hwndParent,
                             LONG x,
                             LONG y,
                             UINT uiFlags)
{
   PWND pwndParent;
   TRACE("Enter NtUserChildWindowFromPointEx\n");
   UserEnterShared();
   if ((pwndParent = UserGetWindowObject(hwndParent)))
   {
      pwndParent = IntChildWindowFromPointEx(pwndParent, x, y, uiFlags);
   }
   UserLeave();
   TRACE("Leave NtUserChildWindowFromPointEx\n");
   return pwndParent ? UserHMGetHandle(pwndParent) : NULL;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserEndDeferWindowPosEx(HDWP WinPosInfo,
                          BOOL bAsync)
{
   BOOL Ret;
   TRACE("Enter NtUserEndDeferWindowPosEx\n");
   UserEnterExclusive();
   Ret = IntEndDeferWindowPosEx(WinPosInfo, bAsync);
   TRACE("Leave NtUserEndDeferWindowPosEx, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
HDWP APIENTRY
NtUserDeferWindowPos(HDWP WinPosInfo,
                     HWND Wnd,
                     HWND WndInsertAfter,
                     int x,
                     int y,
                     int cx,
                     int cy,
                     UINT Flags)
{
   PWND pWnd, pWndIA;
   HDWP Ret = NULL;
   UINT Tmp = ~(SWP_ASYNCWINDOWPOS|SWP_DEFERERASE|SWP_NOSENDCHANGING|SWP_NOREPOSITION|
                SWP_NOCOPYBITS|SWP_HIDEWINDOW|SWP_SHOWWINDOW|SWP_FRAMECHANGED|
                SWP_NOACTIVATE|SWP_NOREDRAW|SWP_NOZORDER|SWP_NOMOVE|SWP_NOSIZE);

   TRACE("Enter NtUserDeferWindowPos\n");
   UserEnterExclusive();

   if ( Flags & Tmp )
   {
      EngSetLastError(ERROR_INVALID_FLAGS);
      goto Exit;
   }

   pWnd = UserGetWindowObject(Wnd);
   if (!pWnd || UserIsDesktopWindow(pWnd) || UserIsMessageWindow(pWnd))
   {
      goto Exit;
   }

   if ( WndInsertAfter &&
        WndInsertAfter != HWND_BOTTOM &&
        WndInsertAfter != HWND_TOPMOST &&
        WndInsertAfter != HWND_NOTOPMOST )
   {
      pWndIA = UserGetWindowObject(WndInsertAfter);
      if (!pWndIA || UserIsDesktopWindow(pWndIA) || UserIsMessageWindow(pWndIA))
      {
         goto Exit;
      }
   }

   Ret = IntDeferWindowPos(WinPosInfo, Wnd, WndInsertAfter, x, y, cx, cy, Flags);

Exit:
   TRACE("Leave NtUserDeferWindowPos, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
DWORD APIENTRY
NtUserGetInternalWindowPos( HWND hWnd,
                            LPRECT rectWnd,
                            LPPOINT ptIcon)
{
   PWND Window;
   DWORD Ret = 0;
   BOOL Hit = FALSE;
   WINDOWPLACEMENT wndpl;

   UserEnterShared();

   if (!(Window = UserGetWindowObject(hWnd)))
   {
      Hit = FALSE;
      goto Exit;
   }

   _SEH2_TRY
   {
       if(rectWnd)
       {
          ProbeForWrite(rectWnd,
                        sizeof(RECT),
                        1);
       }
       if(ptIcon)
       {
          ProbeForWrite(ptIcon,
                        sizeof(POINT),
                        1);
       }

   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       SetLastNtError(_SEH2_GetExceptionCode());
       Hit = TRUE;
   }
   _SEH2_END;

   wndpl.length = sizeof(WINDOWPLACEMENT);

   if (IntGetWindowPlacement(Window, &wndpl) && !Hit)
   {
      _SEH2_TRY
      {
          if (rectWnd)
          {
             RtlCopyMemory(rectWnd, &wndpl.rcNormalPosition , sizeof(RECT));
          }
          if (ptIcon)
          {
             RtlCopyMemory(ptIcon, &wndpl.ptMinPosition, sizeof(POINT));
          }

      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
          SetLastNtError(_SEH2_GetExceptionCode());
          Hit = TRUE;
      }
      _SEH2_END;

      if (!Hit) Ret = wndpl.showCmd;
   }
Exit:
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserGetWindowPlacement(HWND hWnd,
                         WINDOWPLACEMENT *lpwndpl)
{
   PWND Wnd;
   WINDOWPLACEMENT Safepl;
   NTSTATUS Status;
   BOOL Ret = FALSE;

   TRACE("Enter NtUserGetWindowPlacement\n");
   UserEnterShared();

   if (!(Wnd = UserGetWindowObject(hWnd)))
      goto Exit; // Return FALSE

   Status = MmCopyFromCaller(&Safepl, lpwndpl, sizeof(WINDOWPLACEMENT));
   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Exit; // Return FALSE
   }

   // This function doesn't check the length. Just overwrite it
   Safepl.length = sizeof(WINDOWPLACEMENT);

   IntGetWindowPlacement(Wnd, &Safepl);

   Status = MmCopyToCaller(lpwndpl, &Safepl, sizeof(WINDOWPLACEMENT));
   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Exit; // Return FALSE
   }

   Ret = TRUE;

Exit:
   TRACE("Leave NtUserGetWindowPlacement, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

DWORD
APIENTRY
NtUserMinMaximize(
    HWND hWnd,
    UINT cmd, // Wine SW_ commands
    BOOL Hide)
{
  PWND pWnd;
  USER_REFERENCE_ENTRY Ref;

  TRACE("Enter NtUserMinMaximize\n");
  UserEnterExclusive();

  pWnd = UserGetWindowObject(hWnd);
  if (!pWnd || UserIsDesktopWindow(pWnd) || UserIsMessageWindow(pWnd))
  {
     goto Exit;
  }

  if ( cmd > SW_MAX || pWnd->state2 & WNDS2_INDESTROY)
  {
     EngSetLastError(ERROR_INVALID_PARAMETER);
     goto Exit;
  }

  cmd |= Hide ? SW_HIDE : 0;

  /* ShowWindow sends messages to the window's thread, which may destroy it meanwhile */
  UserRefObjectCo(pWnd, &Ref);
  co_WinPosShowWindow(pWnd, cmd);
  UserDerefObjectCo(pWnd);

Exit:
  TRACE("Leave NtUserMinMaximize\n");
  UserLeave();
  return 0; // Always NULL?
}

/*
 * @implemented
 */
static BOOL IntUserSetWindowPos(HWND, HWND, int, int, int, int, UINT, BOOL);

BOOL APIENTRY
NtUserMoveWindow(
   HWND hWnd,
   int X,
   int Y,
   int nWidth,
   int nHeight,
   BOOL bRepaint)
{
   /* MoveWindow works on a window below a destroyed parent, SetWindowPos does not (Windows 10 22H2,
      oracle 2026-11-04) */
   return IntUserSetWindowPos(hWnd, 0, X, Y, nWidth, nHeight,
                              (bRepaint ? SWP_NOZORDER | SWP_NOACTIVATE :
                               SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW), FALSE);
}

/*
 * @implemented
 */
HWND APIENTRY
NtUserRealChildWindowFromPoint(HWND Parent,
                               LONG x,
                               LONG y)
{
   PWND pwndParent;
   TRACE("Enter NtUserRealChildWindowFromPoint\n");
   UserEnterShared();
   if ((pwndParent = UserGetWindowObject(Parent)))
   {
      pwndParent = IntRealChildWindowFromPoint(pwndParent, x, y);
   }
   UserLeave();
   TRACE("Leave NtUserRealChildWindowFromPoint\n");
   return pwndParent ? UserHMGetHandle(pwndParent) : NULL;
}

/*
 * @implemented
 */
static BOOL
IntUserSetWindowPos(
   HWND hWnd,
   HWND hWndInsertAfter,
   int X,
   int Y,
   int cx,
   int cy,
   UINT uFlags,
   BOOL bRefuseOrphan)
{
   PWND Window, pWndIA;
   BOOL ret = FALSE;
   USER_REFERENCE_ENTRY Ref;
   RECT OldRect;
   LONG OldStyle;

   TRACE("Enter NtUserSetWindowPos\n");
   UserEnterExclusive();

   /* Windows 10 refuses the flags only win32k itself uses (SWP_NOCLIENTSIZE, SWP_NOCLIENTMOVE, SWP_STATECHANGED)
      and the top bit: FALSE with ERROR_INVALID_FLAGS, before the window is looked at, so nothing is sent.
      The other bits above SWP_ASYNCWINDOWPOS (0x10000, 0x20000) were measured to pass. */
   if (uFlags & (SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_STATECHANGED | 0x80000000))
   {
      EngSetLastError(ERROR_INVALID_FLAGS);
      goto Exit; // Return FALSE
   }

   if (!(Window = UserGetWindowObject(hWnd)) ||
        UserIsDesktopWindow(Window) || UserIsMessageWindow(Window))
   {
      ERR("NtUserSetWindowPos bad window handle!\n");
      goto Exit; // Return FALSE
   }

   /* A window whose parent of another thread (process) was destroyed: Windows fails with
      ERROR_INVALID_PARAMETER (oracle 2026-11-04; user32 winetest win.c test_thread_exit_destroy) */
   if (bRefuseOrphan && IntIsWindowOrphaned(Window))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      goto Exit; // Return FALSE
   }

   if ( hWndInsertAfter != HWND_TOP &&
        hWndInsertAfter != HWND_BOTTOM &&
        hWndInsertAfter != HWND_TOPMOST &&
        hWndInsertAfter != HWND_NOTOPMOST )
   {
      if (!(pWndIA = UserGetWindowObject(hWndInsertAfter)) ||
            UserIsDesktopWindow(pWndIA) || UserIsMessageWindow(pWndIA))
      {
         ERR("NtUserSetWindowPos bad insert window handle!\n");
         goto Exit; // Return FALSE
      }
   }

   /* First make sure that coordinates are valid for WM_WINDOWPOSCHANGING */
   if (!(uFlags & SWP_NOMOVE))
   {
      if (X < -32768) X = -32768;
      else if (X > 32767) X = 32767;
      if (Y < -32768) Y = -32768;
      else if (Y > 32767) Y = 32767;
   }
   if (!(uFlags & SWP_NOSIZE))
   {
      if (cx < 0) cx = 0;
      else if (cx > 32767) cx = 32767;
      if (cy < 0) cy = 0;
      else if (cy > 32767) cy = 32767;
   }

   UserRefObjectCo(Window, &Ref);
   OldRect = Window->rcWindow;
   OldStyle = Window->style;
   ret = co_WinPosSetWindowPos(Window, hWndInsertAfter, X, Y, cx, cy, (uFlags & ~SWP_GROUPNOTICE) | SWP_GROUPNOTICE);
   /* SetWindowPos and MoveWindow */
   if (ret && !(Window->state & WNDS_DESTROYED))
      IntNoteMaximizedMove(Window, &OldRect, OldStyle);
   UserDerefObjectCo(Window);

Exit:
   TRACE("Leave NtUserSetWindowPos, ret=%i\n", ret);
   UserLeave();
   return ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserSetWindowPos(
   HWND hWnd,
   HWND hWndInsertAfter,
   int X,
   int Y,
   int cx,
   int cy,
   UINT uFlags)
{
   return IntUserSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags, TRUE);
}

/*
 * @implemented
 */
INT APIENTRY
NtUserSetWindowRgn(
   HWND hWnd,
   HRGN hRgn,
   BOOL bRedraw)
{
   HRGN hrgnCopy = NULL;
   PWND Window;
   USER_REFERENCE_ENTRY Ref;
   /* Setting a window region must not change the Z order (Windows passes SWP_NOZORDER);
      without it HWND_TOP raised the window above its siblings on every call. */
   INT flags = (SWP_NOCLIENTSIZE|SWP_NOCLIENTMOVE|SWP_NOACTIVATE|SWP_FRAMECHANGED|SWP_NOSIZE|SWP_NOMOVE|SWP_NOZORDER);
   INT Ret = 0;

   TRACE("Enter NtUserSetWindowRgn\n");
   UserEnterExclusive();

   if (!(Window = UserGetWindowObject(hWnd)) ||
        UserIsDesktopWindow(Window) || UserIsMessageWindow(Window))
   {
      goto Exit; // Return 0
   }

   if (hRgn) // The region will be deleted in user32.
   {
      if (!GreIsHandleValid(hRgn))
         goto Exit; // Return 0

      /* The coordinates of a window's window region are relative to the
         upper-left corner of the window, not the client area of the window.
         A copy that could not be made fails the call: it must not take the
         window's region away instead. */
      hrgnCopy = NtGdiCreateRectRgn(0, 0, 0, 0);
      if (!hrgnCopy)
         goto Exit; // Return 0
      if (NtGdiCombineRgn(hrgnCopy, hRgn, 0, RGN_COPY) == ERROR)
      {
         GreDeleteObject(hrgnCopy);
         goto Exit; // Return 0
      }

      /* The window's region belongs to the system from here on, whichever thread
         (of whichever process) applies, replaces or deletes it: it is made public
         now, while this process still owns it and can give its user attribute
         back. A region left owned by a process went with that process and left
         the window a stale handle. */
      IntGdiSetRegionOwner(hrgnCopy, GDI_OBJ_HMGR_PUBLIC);
   }

   //// HACK 1 : Work around the lack of supporting DeferWindowPos.
   /* A region another thread set is still pending if its SetWindowPos is waiting
      for a message it sent (the USER lock is released meanwhile): this one
      replaces it, and the replaced one goes */
   if (Window->hrgnNewFrame > HRGN_WINDOW)
   {
      IntGdiSetRegionOwner(Window->hrgnNewFrame, GDI_OBJ_HMGR_POWNED);
      GreDeleteObject(Window->hrgnNewFrame);
   }
   Window->hrgnNewFrame = hrgnCopy ? hrgnCopy : HRGN_WINDOW; // Should be PSMWP->acvr->hrgnClip

   //// HACK 2
   /* SetWindowPos sends messages to the window's thread, which may destroy the
      window meanwhile: the window must stay valid until the call returns */
   UserRefObjectCo(Window, &Ref);
   Ret = (INT)co_WinPosSetWindowPos(Window, HWND_TOP, 0, 0, 0, 0, bRedraw ? flags : (flags | SWP_NOREDRAW));
   /* No WM_NCPAINT tells that the frame is not the system's any more (a visual style always redraws) */
   if (hRgn && !bRedraw)
      UserSetSystemFrame(Window, FALSE);
   UserDerefObjectCo(Window);

Exit:
   TRACE("Leave NtUserSetWindowRgn, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
DWORD APIENTRY
NtUserSetInternalWindowPos(
   HWND    hwnd,
   UINT    showCmd,
   LPRECT  lprect,
   LPPOINT lppt)
{
   WINDOWPLACEMENT wndpl;
   UINT flags;
   PWND Wnd;
   RECT rect;
   POINT pt = {0};
   BOOL Ret = FALSE;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserSetWindowPlacement\n");
   UserEnterExclusive();

   if (!(Wnd = UserGetWindowObject(hwnd)) || // FIXME:
        UserIsDesktopWindow(Wnd) || UserIsMessageWindow(Wnd))
   {
      goto Exit; // Return FALSE
   }

   _SEH2_TRY
   {
      if (lppt)
      {
         ProbeForRead(lppt, sizeof(POINT), 1);
         RtlCopyMemory(&pt, lppt, sizeof(POINT));
      }
      if (lprect)
      {
         ProbeForRead(lprect, sizeof(RECT), 1);
         RtlCopyMemory(&rect, lprect, sizeof(RECT));
      }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      SetLastNtError(_SEH2_GetExceptionCode());
      _SEH2_YIELD(goto Exit); // Return FALSE
   }
   _SEH2_END

   wndpl.length  = sizeof(wndpl);
   wndpl.showCmd = showCmd;
   wndpl.flags = flags = 0;

   if ( lppt )
   {
      flags |= PLACE_MIN;
      wndpl.flags |= WPF_SETMINPOSITION;
      wndpl.ptMinPosition = pt;
   }
   if ( lprect )
   {
      flags |= PLACE_RECT;
      wndpl.rcNormalPosition = rect;
   }

   UserRefObjectCo(Wnd, &Ref);
   IntSetWindowPlacement(Wnd, &wndpl, flags);
   UserDerefObjectCo(Wnd);
   Ret = TRUE;

Exit:
   TRACE("Leave NtUserSetWindowPlacement, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserSetWindowPlacement(HWND hWnd,
                         WINDOWPLACEMENT *lpwndpl)
{
   PWND Wnd;
   WINDOWPLACEMENT Safepl;
   UINT Flags;
   BOOL Ret = FALSE;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserSetWindowPlacement\n");
   UserEnterExclusive();

    _SEH2_TRY
    {
        ProbeForRead(lpwndpl, sizeof(*lpwndpl), 1);
        Safepl = *lpwndpl;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit); // Return FALSE
    }
    _SEH2_END

    /* Backwards-compatibility: Win 3.x doesn't check the length */
    if (LOWORD(gptiCurrent->dwExpWinVer) < WINVER_WINNT4)
        Safepl.length = sizeof(Safepl);

    if (Safepl.length != sizeof(Safepl))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Flags = PLACE_MAX | PLACE_RECT;
    if (Safepl.flags & WPF_SETMINPOSITION)
        Flags |= PLACE_MIN;

    Wnd = UserGetWindowObject(hWnd);
    if (!Wnd)
        goto Exit; // Return FALSE

    UserRefObjectCo(Wnd, &Ref);
    if (!UserIsDesktopWindow(Wnd) && !UserIsMessageWindow(Wnd))
        Ret = IntSetWindowPlacement(Wnd, &Safepl, Flags);
    UserDerefObjectCo(Wnd);

    /* A successful SetWindowPlacement reports ERROR_SUCCESS like Windows does.
       Internal repositioning dispatches may send a message to a window that has
       already been destroyed and leave ERROR_INVALID_WINDOW_HANDLE in the thread
       last-error; that internal bookkeeping must not leak to the caller. */
    if (Ret)
        EngSetLastError(ERROR_SUCCESS);

Exit:
   TRACE("Leave NtUserSetWindowPlacement, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserShowWindowAsync(HWND hWnd, LONG nCmdShow)
{
   PWND Window;
   LRESULT Result;
   BOOL ret = FALSE;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserShowWindowAsync\n");
   UserEnterExclusive();

   if (!(Window = UserGetWindowObject(hWnd)) ||
        UserIsDesktopWindow(Window) || UserIsMessageWindow(Window))
   {
      goto Exit; // Return FALSE
   }

   if ( nCmdShow > SW_MAX )
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      goto Exit; // Return FALSE
   }

   UserRefObjectCo(Window, &Ref);
   Result = co_IntSendMessageNoWait( hWnd, WM_ASYNC_SHOWWINDOW, nCmdShow, 0 );
   UserDerefObjectCo(Window);
   if (Result != -1 && Result != 0) ret = TRUE;

Exit:
   TRACE("Leave NtUserShowWindowAsync, ret=%i\n", ret);
   UserLeave();
   return ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserShowWindow(HWND hWnd, LONG nCmdShow)
{
   PWND Window;
   BOOL ret = FALSE;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserShowWindow hWnd %p SW_ %d\n",hWnd, nCmdShow);
   UserEnterExclusive();

   if (!(Window = UserGetWindowObject(hWnd)) ||
        UserIsDesktopWindow(Window) || UserIsMessageWindow(Window))
   {
      goto Exit; // Return FALSE
   }

   /* also a window whose parent of another thread (process) was destroyed (Windows 10 22H2, oracle
      2026-11-04: ShowWindow fails with ERROR_INVALID_PARAMETER) */
   if ( nCmdShow > SW_MAX || Window->state2 & WNDS2_INDESTROY || IntIsWindowOrphaned(Window))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      goto Exit; // Return FALSE
   }

   UserRefObjectCo(Window, &Ref);
   ret = co_WinPosShowWindow(Window, nCmdShow);
   UserDerefObjectCo(Window);

Exit:
   TRACE("Leave NtUserShowWindow, ret=%i\n", ret);
   UserLeave();
   return ret;
}


/*
 *    @implemented
 */
HWND APIENTRY
NtUserWindowFromPoint(LONG X, LONG Y)
{
   POINT pt;
   HWND Ret = NULL;
   PWND DesktopWindow, Window;
   USHORT hittest;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserWindowFromPoint\n");
   UserEnterExclusive();

   /* WindowFromPoint looks at the windows of the calling thread's desktop */
   if ((DesktopWindow = UserGetThreadDesktopWindow()))
   {
      //PTHREADINFO pti;

      pt.x = X;
      pt.y = Y;

      // Hmm... Threads live on desktops thus we have a reference on the desktop and indirectly the desktop window.
      // It is possible this referencing is useless, though it should not hurt...
      UserRefObjectCo(DesktopWindow, &Ref);

      //pti = PsGetCurrentThreadWin32Thread();
      Window = co_WinPosWindowFromPoint(DesktopWindow, &pt, &hittest, FALSE, FALSE);
      if (Window)
      {
         Ret = UserHMGetHandle(Window);
      }

      UserDerefObjectCo(DesktopWindow);
   }

   TRACE("Leave NtUserWindowFromPoint, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

/* Windows 10 (1903?)
BOOL APIENTRY
NtUserIsWindowArranged(HWND hWnd)
{
    PWND pwnd = UserGetWindowObject(hWnd);
    return pwnd && IntIsWindowSnapped(pwnd);
}
*/

UINT FASTCALL
IntGetWindowSnapEdge(PWND Wnd)
{
    if (Wnd->ExStyle2 & WS_EX2_VERTICALLYMAXIMIZEDLEFT) return HTLEFT;
    if (Wnd->ExStyle2 & WS_EX2_VERTICALLYMAXIMIZEDRIGHT) return HTRIGHT;
    return HTNOWHERE;
}

VOID FASTCALL
co_IntCalculateSnapPosition(PWND Wnd, UINT Edge, OUT RECT *Pos)
{
    POINT maxs, mint, maxt;
    UINT width, height;
    UserSystemParametersInfo(SPI_GETWORKAREA, 0, Pos, 0); /* FIXME: MultiMon of PWND */

    co_WinPosGetMinMaxInfo(Wnd, &maxs, NULL, &mint, &maxt);
    width = Pos->right - Pos->left;
    width = min(min(max(width / 2, mint.x), maxt.x), width);
    height = Pos->bottom - Pos->top;
    height = min(max(height, mint.y), maxt.y);

    switch (Edge)
    {
    case HTTOP: /* Maximized (Calculate RECT snap preview for SC_MOVE) */
        height = min(Pos->bottom - Pos->top, maxs.y);
        break; 
    case HTLEFT:
        Pos->right = width;
        break;
    case HTRIGHT:
        Pos->left = Pos->right - width;
        break;
    default:
        ERR("Unexpected snap edge %#x\n", Edge);
    }
    Pos->bottom = Pos->top + height;
}

VOID FASTCALL
co_IntSnapWindow(PWND Wnd, UINT Edge)
{
    RECT newPos;
    BOOLEAN wasSnapped = IntIsWindowSnapped(Wnd);
    UINT normal = !(Wnd->style & (WS_MAXIMIZE | WS_MINIMIZE));
    USER_REFERENCE_ENTRY ref;
    BOOLEAN hasRef = FALSE;

    if (Edge == HTTOP)
    {
        co_IntSendMessage(UserHMGetHandle(Wnd), WM_SYSCOMMAND, SC_MAXIMIZE, 0);
        return;
    }
    else if (Edge != HTNOWHERE)
    {
        UserRefObjectCo(Wnd, &ref);
        hasRef = TRUE;
        co_IntCalculateSnapPosition(Wnd, Edge, &newPos);
        IntSetSnapInfo(Wnd, Edge, (wasSnapped || !normal) ? NULL : &Wnd->rcWindow);
    }
    else if (wasSnapped)
    {
        if (!normal)
        {
            IntSetSnapEdge(Wnd, HTNOWHERE);
            return;
        }
        newPos = Wnd->InternalPos.NormalRect; /* Copy RECT now before it is lost */
        IntSetSnapInfo(Wnd, HTNOWHERE, NULL);
    }
    else
    {
        return; /* Already unsnapped, do nothing */
    }

    TRACE("WindowSnap: %d->%d\n", IntGetWindowSnapEdge(Wnd), Edge);
    co_WinPosSetWindowPos(Wnd, HWND_TOP,
                          newPos.left,
                          newPos.top,
                          newPos.right - newPos.left,
                          newPos.bottom - newPos.top,
                          0);
    if (hasRef)
        UserDerefObjectCo(Wnd);
}

/*
 * Win+Arrow window arrangement for the foreground window.
 *
 * Called from the thread that owns the window (WM_ASYNC_WINARROWSNAP, queued by co_UserProcessHotKeys), so the
 * keyboard input thread never waits for the application and the shortcut works whether or not the application
 * passes keys to DefWindowProc.
 *   Win+Left/Right   snap to that half; Left on the left half (Right on the right half) moves to the other half,
 *                    the opposite key restores the window
 *   Win+Up           maximize (restore when minimized)
 *   Win+Down         restore a maximized or snapped window, otherwise minimize
 *   Win+Shift+Up     maximize vertically, keeping the width
 */
VOID FASTCALL
co_IntWinArrowSnap(PWND Wnd, UINT vk, BOOL fShift)
{
    USER_REFERENCE_ENTRY ref;
    HWND hwnd;
    BOOL allowSnap;
    UINT snapped, style;

    if (!g_bWindowSnapEnabled)
        return;

    allowSnap = IntIsSnapAllowedForWindow(Wnd);
    /* Allow the minimize action if it has a minimize button, even if the window cannot be snapped (e.g. Calc.exe) */
    if (!allowSnap && (Wnd->style & (WS_MINIMIZEBOX | WS_THICKFRAME)) == WS_MINIMIZEBOX)
        allowSnap = (vk == VK_DOWN && !fShift);
    if (!allowSnap)
        return;

    hwnd = UserHMGetHandle(Wnd);
    UserRefObjectCo(Wnd, &ref);

    snapped = IntGetWindowSnapEdge(Wnd);
    style = Wnd->style;

    if (vk == VK_DOWN)
    {
        if (style & WS_MAXIMIZE)
            co_IntSendMessage(hwnd, WM_SYSCOMMAND, SC_RESTORE, MAKELONG(0, 1));
        else if (snapped)
            co_IntUnsnapWindow(Wnd);
        else if (!(style & WS_MINIMIZE))
            co_IntSendMessage(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, MAKELONG(0, 1));
    }
    else if (vk == VK_UP && fShift)
    {
        /* Vertical maximize: normal windows only (a snapped one already has the full height) */
        if (!(style & (WS_MAXIMIZE | WS_MINIMIZE)) && !snapped && (style & WS_MAXIMIZEBOX))
        {
            RECT work;
            UserSystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0); /* FIXME: MultiMon of PWND */
            co_WinPosSetWindowPos(Wnd, HWND_TOP,
                                  Wnd->rcWindow.left, work.top,
                                  Wnd->rcWindow.right - Wnd->rcWindow.left, work.bottom - work.top, 0);
        }
    }
    else if (vk == VK_UP)
    {
        if (style & WS_MINIMIZE)
            co_IntSendMessage(hwnd, WM_SYSCOMMAND, SC_RESTORE, MAKELONG(0, 1));
        else if (style & WS_MAXIMIZEBOX)
            co_IntSendMessage(hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, MAKELONG(0, 1));
    }
    else if ((vk == VK_LEFT || vk == VK_RIGHT) && !fShift && !(style & WS_MINIMIZE))
    {
        /* Shift+Left/Right moves the window to the next monitor: there is only one monitor, nothing to do */
        UINT edge = (vk == VK_LEFT) ? HTLEFT : HTRIGHT;
        UINT otherEdge = (edge == HTLEFT) ? HTRIGHT : HTLEFT;

        if (style & WS_MAXIMIZE)
        {
            /* SC_RESTORE + Snap causes the window to visually move twice, place it manually in the snap position */
            RECT normalRect = Wnd->InternalPos.NormalRect;
            co_IntCalculateSnapPosition(Wnd, edge, &Wnd->InternalPos.NormalRect); /* Calculate edge position */
            IntSetSnapEdge(Wnd, edge); /* Tell everyone the edge we are snapped to */
            co_IntSendMessage(hwnd, WM_SYSCOMMAND, SC_RESTORE, MAKELONG(0, 1));
            IntSetSnapInfo(Wnd, edge, &normalRect); /* Reset the real place to unsnap to */
            snapped = HTNOWHERE; /* Force snap */
        }
        else if (snapped == edge)
        {
            /* Already snapped to this edge, snap to the opposite side (left half -> right half -> restored) */
            edge = otherEdge;
        }

        if (snapped == otherEdge)
            co_IntUnsnapWindow(Wnd);
        else
            co_IntSnapWindow(Wnd, edge);
    }

    UserDerefObjectCo(Wnd);
}

VOID FASTCALL
IntSetSnapEdge(PWND Wnd, UINT Edge)
{
    UINT styleMask = WS_EX2_VERTICALLYMAXIMIZEDLEFT | WS_EX2_VERTICALLYMAXIMIZEDRIGHT;
    UINT style = 0;
    switch (Edge)
    {
    case HTNOWHERE:
        style = 0;
        break;
    case HTTOP: /* Maximize throws away the snap */
        style = 0;
        break;
    case HTLEFT:
        style = WS_EX2_VERTICALLYMAXIMIZEDLEFT;
        break;
    case HTRIGHT:
        style = WS_EX2_VERTICALLYMAXIMIZEDRIGHT;
        break;
    default:
        ERR("Unexpected snap edge %#x\n", Edge);
    }
    Wnd->ExStyle2 = (Wnd->ExStyle2 & ~styleMask) | style;
}

VOID FASTCALL
IntSetSnapInfo(PWND Wnd, UINT Edge, IN const RECT *Pos OPTIONAL)
{
    RECT r;
    IntSetSnapEdge(Wnd, Edge);
    if (Edge == HTNOWHERE)
    {
        RECTL_vSetEmptyRect(&r);
        Pos = (Wnd->style & WS_MINIMIZE) ? NULL : &r;
    }
    if (Pos)
    {
        Wnd->InternalPos.NormalRect = *Pos;
    }
}

/* EOF */

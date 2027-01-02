/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     See COPYING in the top level directory
 * PURPOSE:     Miscellaneous User functions
 * COPYRIGHT:   2008-2020 James Tabor <james.tabor@reactos.org>
 */

#include <win32k.h>
#include <windowsx.h>

DBG_DEFAULT_CHANNEL(UserDefwnd);

INT WINAPI DrawTextExWorker( HDC hdc, LPWSTR str, INT i_count,
                        LPRECT rect, UINT flags, LPDRAWTEXTPARAMS dtp );

INT WINAPI DrawTextW( HDC hdc, LPCWSTR str, INT count, LPRECT rect, UINT flags )
{
    DRAWTEXTPARAMS dtp;

    memset (&dtp, 0, sizeof(dtp));
    dtp.cbSize = sizeof(dtp);
    if (flags & DT_TABSTOP)
    {
        dtp.iTabLength = (flags >> 8) & 0xff;
        flags &= 0xffff00ff;
    }
    return DrawTextExWorker(hdc, (LPWSTR)str, count, rect, flags, &dtp);
}


HBRUSH FASTCALL
DefWndControlColor(HDC hDC, UINT ctlType)
{
  if (ctlType == CTLCOLOR_SCROLLBAR)
  {
      HBRUSH hb = IntGetSysColorBrush(COLOR_SCROLLBAR);
      COLORREF bk = IntGetSysColor(COLOR_3DHILIGHT);
      IntGdiSetTextColor(hDC, IntGetSysColor(COLOR_3DFACE));
      IntGdiSetBkColor(hDC, bk);

      /* if COLOR_WINDOW happens to be the same as COLOR_3DHILIGHT
       * we better use 0x55aa bitmap brush to make scrollbar's background
       * look different from the window background.
       */
      if ( bk == IntGetSysColor(COLOR_WINDOW))
          return gpsi->hbrGray;

      NtGdiUnrealizeObject( hb );
      return hb;
  }

  IntGdiSetTextColor(hDC, IntGetSysColor(COLOR_WINDOWTEXT));

  if ((ctlType == CTLCOLOR_EDIT) || (ctlType == CTLCOLOR_LISTBOX))
  {
      IntGdiSetBkColor(hDC, IntGetSysColor(COLOR_WINDOW));
  }
  else
  {
      IntGdiSetBkColor(hDC, IntGetSysColor(COLOR_3DFACE));
      return IntGetSysColorBrush(COLOR_3DFACE);
  }

  return IntGetSysColorBrush(COLOR_WINDOW);
}

LRESULT FASTCALL
DefWndHandleWindowPosChanging(PWND pWnd, WINDOWPOS* Pos)
{
    POINT maxTrack, minTrack;
    LONG style = pWnd->style;

    if (Pos->flags & SWP_NOSIZE) return 0;
    if ((style & WS_THICKFRAME) || ((style & (WS_POPUP | WS_CHILD)) == 0))
    {
        co_WinPosGetMinMaxInfo(pWnd, NULL, NULL, &minTrack, &maxTrack);
        Pos->cx = min(Pos->cx, maxTrack.x);
        Pos->cy = min(Pos->cy, maxTrack.y);
        if (!(style & WS_MINIMIZE))
        {
            /* A tracking size raises a window to 65535 at most (Windows 10, measured) */
            minTrack.x = min(minTrack.x, MAXUSHORT);
            minTrack.y = min(minTrack.y, MAXUSHORT);
            if (Pos->cx < minTrack.x) Pos->cx = minTrack.x;
            if (Pos->cy < minTrack.y) Pos->cy = minTrack.y;
        }
    }
    else
    {
        Pos->cx = max(Pos->cx, 0);
        Pos->cy = max(Pos->cy, 0);
    }
    return 0;
}

LRESULT FASTCALL
DefWndHandleWindowPosChanged(PWND pWnd, WINDOWPOS* Pos)
{
   RECT Rect;
   LONG style = pWnd->style;

   IntGetClientRect(pWnd, &Rect);
   IntMapWindowPoints(pWnd, (style & WS_CHILD ? IntGetParent(pWnd) : NULL), (LPPOINT) &Rect, 2);

   if (!(Pos->flags & SWP_NOCLIENTMOVE))
   {
      co_IntSendMessage(UserHMGetHandle(pWnd), WM_MOVE, 0, MAKELONG(Rect.left, Rect.top));
   }

   if (!(Pos->flags & SWP_NOCLIENTSIZE) || (Pos->flags & SWP_STATECHANGED))
   {
      if (style & WS_MINIMIZE) co_IntSendMessage(UserHMGetHandle(pWnd), WM_SIZE, SIZE_MINIMIZED, 0 );
      else
      {
         WPARAM wp = (style & WS_MAXIMIZE) ? SIZE_MAXIMIZED : SIZE_RESTORED;
         co_IntSendMessage(UserHMGetHandle(pWnd), WM_SIZE, wp, MAKELONG(Rect.right - Rect.left, Rect.bottom - Rect.top));
      }
   }
   return 0;
}

/*
 * Alt+Tab and Alt+Esc. The switch is the user's: the default window procedure does it in this thread, and neither
 * the window's procedure nor a CBT hook has a say in it. With attached input queues this thread need not be
 * the one that owns the window: the switch is then done by the thread that reads the keys
 */
VOID FASTCALL
co_IntSwitchWindow(HWND hWnd, WPARAM wCommand, WPARAM wKey)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    WNDPROC DefProc = IntGetClientProcW(pti->ppi, FNID_DEFWINDOWPROC);
    HWND hwndSaved = pti->hwndSystemSwitch;
    WPARAM wSaved = pti->wSystemSwitch;

    pti->hwndSystemSwitch = hWnd;
    pti->wSystemSwitch = wCommand;
    if (DefProc && pti != gptiDesktopThread)
        co_IntCallWindowProc(DefProc, FALSE, hWnd, WM_SYSCOMMAND, wCommand, wKey, -1);
    else
        co_IntSendMessage(hWnd, WM_SYSCOMMAND, wCommand, wKey);
    /* The default procedure comes here (and clears the mark) only when it sees a CBT hook */
    pti->hwndSystemSwitch = hwndSaved;
    pti->wSystemSwitch = wSaved;
}

//
// Handle a WM_SYSCOMMAND message. Called from DefWindowProc().
//
LRESULT FASTCALL
DefWndHandleSysCommand(PWND pWnd, WPARAM wParam, LPARAM lParam)
{
   LRESULT lResult = 0;
   BOOL Hook = FALSE;
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

   if (pti->hwndSystemSwitch)
   {
      /* Only the first command after the keys can be the user's switch, and only for its window */
      BOOL bSwitch = pti->hwndSystemSwitch == UserHMGetHandle(pWnd) && pti->wSystemSwitch == wParam;

      pti->hwndSystemSwitch = NULL;
      if (bSwitch)
         return 0; /* The default procedure goes on with it */
   }

   if (ISITHOOKED(WH_CBT) || (pWnd->head.rpdesk->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_CBT)))
   {
      Hook = TRUE;
      lResult = co_HOOK_CallHooks(WH_CBT, HCBT_SYSCOMMAND, wParam, lParam);

      if (lResult) return lResult;
   }

   switch (wParam & 0xfff0)
   {
      case SC_MOVE:
      case SC_SIZE:
        DefWndDoSizeMove(pWnd, wParam);
        break;

      /* Windows ignores SC_MINIMIZE for a window that is already minimized and SC_MAXIMIZE for one
         that is already maximized, even if it is hidden: the window is neither shown nor activated.
         Chrome creates its frame with WS_MAXIMIZE and then sends it SC_MAXIMIZE while it is still
         hidden; showing and activating it there runs BrowserView::OnWidgetActivationChanged before
         the browser window is fully constructed. Otherwise both commands show and activate the
         window (ShowWindow), hidden or not. */
      case SC_MINIMIZE:
        if (pWnd->style & WS_MINIMIZE)
            break;
        if (UserHMGetHandle(pWnd) == UserGetActiveWindow())
            IntShowOwnedPopups(pWnd,FALSE); // This is done in ShowWindow! Need to retest!
        co_WinPosShowWindow( pWnd, SW_MINIMIZE );
        break;

      case SC_MAXIMIZE:
        if (pWnd->style & WS_MAXIMIZE)
            break;
        if (((pWnd->style & WS_MINIMIZE) != 0) && UserHMGetHandle(pWnd) == UserGetActiveWindow())
            IntShowOwnedPopups(pWnd,TRUE);
        co_WinPosShowWindow( pWnd, SW_MAXIMIZE );
        break;

      case SC_RESTORE:
        if (((pWnd->style & WS_MINIMIZE) != 0) && UserHMGetHandle(pWnd) == UserGetActiveWindow())
            IntShowOwnedPopups(pWnd,TRUE);
        co_WinPosShowWindow( pWnd, SW_RESTORE );
        break;

      case SC_CLOSE:
        return co_IntSendMessage(UserHMGetHandle(pWnd), WM_CLOSE, 0, 0);

      case SC_SCREENSAVE:
        ERR("Screensaver Called!\n");
        UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 0); // always lParam 0 == not Secure
        break;

      case SC_HOTKEY:
        {
           USER_REFERENCE_ENTRY Ref;

           pWnd = ValidateHwndNoErr((HWND)lParam);
           if (pWnd)
           {
              if (pWnd->spwndLastActive)
              {
                 pWnd = pWnd->spwndLastActive;
              }
              UserRefObjectCo(pWnd, &Ref);
              co_IntSetForegroundWindow(pWnd);
              /* still referenced: the window is used below, and can have been destroyed meanwhile */
              if (pWnd->style & WS_MINIMIZE)
              {
                 UserPostMessage(UserHMGetHandle(pWnd), WM_SYSCOMMAND, SC_RESTORE, 0);
              }
              UserDerefObjectCo(pWnd);
           }
        }
        break;

//      case SC_DEFAULT:
      case SC_MOUSEMENU:
        {
          POINT Pt;
          Pt.x = (short)LOWORD(lParam);
          Pt.y = (short)HIWORD(lParam);
          MENU_TrackMouseMenuBar(pWnd, wParam & 0x000f, Pt);
        }
        break;

      case SC_KEYMENU:
        MENU_TrackKbdMenuBar(pWnd, wParam, (WCHAR)lParam);
        break;

      default:
        // We do not support anything else here so we should return normal even when sending a hook.
        return 0;
   }

   return(Hook ? 1 : 0); // Don't call us again from user space.
}

PWND FASTCALL
co_IntFindChildWindowToOwner(PWND Root, PWND Owner)
{
   PWND Ret;
   PWND Child, OwnerWnd;

   for(Child = Root->spwndChild; Child; Child = Child->spwndNext)
   {
      OwnerWnd = Child->spwndOwner;
      if(!OwnerWnd)
         continue;

      if (!(Child->style & WS_POPUP) ||
          !(Child->style & WS_VISIBLE) ||
          /* Fixes CMD pop up properties window from having foreground. */
           Owner->head.pti->MessageQueue != Child->head.pti->MessageQueue)
         continue;

      if(OwnerWnd == Owner)
      {
         Ret = Child;
         return Ret;
      }
   }
   return NULL;
}

LRESULT
DefWndHandleSetCursor(PWND pWnd, WPARAM wParam, LPARAM lParam)
{
   PWND pwndPopUP = NULL;
   WORD Msg = HIWORD(lParam);

   /* Not for child windows. */
   if (UserHMGetHandle(pWnd) != (HWND)wParam)
   {
      return FALSE;
   }

   switch((short)LOWORD(lParam))
   {
      case HTERROR:
      {
         //// This is the real fix for CORE-6129! This was a "Code hole".
         USER_REFERENCE_ENTRY Ref;

         if (Msg == WM_LBUTTONDOWN)
         {
            // Find a pop up window to bring active.
            /* The popups owned by pWnd are top-level windows of pWnd's own desktop */
            PWND pwndDesk = co_GetDesktopWindow(pWnd);
            pwndPopUP = pwndDesk ? co_IntFindChildWindowToOwner(pwndDesk, pWnd) : NULL;
            if (pwndPopUP)
            {
               // Not a child pop up from desktop.
               if ( pwndPopUP != pwndDesk->spwndChild )
               {
                  // The pop up and the active window are kept as handles: the calls below run
                  // window procedures that can destroy windows or change the foreground queue.
                  HWND hwndPopUP = UserHMGetHandle(pwndPopUP);
                  // Get original active window.
                  HWND hwndOrigActive = (gpqForeground && gpqForeground->spwndActive) ?
                                        UserHMGetHandle(gpqForeground->spwndActive) : NULL;
                  HWND hwndNewActive;

                  co_WinPosSetWindowPos(pWnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

                  pwndPopUP = ValidateHwndNoErr(hwndPopUP);
                  if (pwndPopUP)
                  {
                     UserRefObjectCo(pwndPopUP, &Ref);
                     //UserSetActiveWindow(pwndPopUP);
                     co_IntSetForegroundWindow(pwndPopUP); // HACK
                     UserDerefObjectCo(pwndPopUP);
                     pwndPopUP = ValidateHwndNoErr(hwndPopUP);
                  }

                  // If the change was made, break out.
                  hwndNewActive = (gpqForeground && gpqForeground->spwndActive) ?
                                  UserHMGetHandle(gpqForeground->spwndActive) : NULL;
                  if (hwndOrigActive != hwndNewActive)
                     break;
               }
            }
         }
         ////
         if (Msg == WM_LBUTTONDOWN || Msg == WM_MBUTTONDOWN ||
             Msg == WM_RBUTTONDOWN || Msg == WM_XBUTTONDOWN)
         {
             if (pwndPopUP)
             {
                 FLASHWINFO fwi =
                    {sizeof(FLASHWINFO),
                     UserHMGetHandle(pwndPopUP),
                     FLASHW_ALL,
                     gspv.dwForegroundFlashCount,
                     (gpsi->dtCaretBlink >> 3)};

                 // Now shake that window!
                 IntFlashWindowEx(pwndPopUP, &fwi);
             }
             UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_MESSAGE_BEEP, 0);
         }
         break;
      }

      case HTCLIENT:
      {
         if (pWnd->pcls->spcur)
         {
            IntSystemSetCursor(pWnd->pcls->spcur);
         }
         return FALSE;
      }

      case HTLEFT:
      case HTRIGHT:
      {
         if (pWnd->style & WS_MAXIMIZE)
         {
            break;
         }
         IntSystemSetCursor(SYSTEMCUR(SIZEWE));
         return TRUE;
      }

      case HTTOP:
      case HTBOTTOM:
      {
         if (pWnd->style & WS_MAXIMIZE)
         {
            break;
         }
         IntSystemSetCursor(SYSTEMCUR(SIZENS));
         return TRUE;
       }

       case HTTOPLEFT:
       case HTBOTTOMRIGHT:
       {
         if (pWnd->style & WS_MAXIMIZE)
         {
            break;
         }
         IntSystemSetCursor(SYSTEMCUR(SIZENWSE));
         return TRUE;
       }

       case HTBOTTOMLEFT:
       case HTTOPRIGHT:
       {
         if (pWnd->style & WS_MAXIMIZE)
         {
            break;
         }
         IntSystemSetCursor(SYSTEMCUR(SIZENESW));
         return TRUE;
       }
   }
   IntSystemSetCursor(SYSTEMCUR(ARROW));
   return FALSE;
}

typedef struct _PRINTSTATE
{
    POINTL ptlWindowOrg;
    POINTL ptlViewportOrg;
    HRGN hrgnClip;
    BOOL bHasClip;
} PRINTSTATE, *PPRINTSTATE;

static BOOL
DefWndPrintSaveState(HDC hdc, PPRINTSTATE pState)
{
    if (!GreGetDCPoint(hdc, GdiGetWindowOrg, &pState->ptlWindowOrg) ||
        !GreGetDCPoint(hdc, GdiGetViewPortOrg, &pState->ptlViewportOrg))
    {
        return FALSE;
    }

    pState->hrgnClip = NtGdiCreateRectRgn(0, 0, 0, 0);
    if (!pState->hrgnClip)
        return FALSE;

    pState->bHasClip = (NtGdiGetRandomRgn(hdc, pState->hrgnClip, CLIPRGN) == 1);
    return TRUE;
}

/* Back to the caller's state: the window procedures may have changed it too */
static VOID
DefWndPrintRestoreState(HDC hdc, PPRINTSTATE pState)
{
    NtGdiSetWindowOrgEx(hdc, pState->ptlWindowOrg.x, pState->ptlWindowOrg.y, NULL);
    GreSetViewportOrgEx(hdc, pState->ptlViewportOrg.x, pState->ptlViewportOrg.y, NULL);
    NtGdiExtSelectClipRgn(hdc, pState->bHasClip ? pState->hrgnClip : NULL, RGN_COPY);
}

/* Print one window at its offset from the printing window; clip to its window rectangle when bClip. */
static VOID
DefWndPrintRelated(HDC hdc, PPRINTSTATE pState, PWND pwndFrom, HWND hwnd, ULONG uFlags, BOOL bClip)
{
    PWND pwnd;
    INT x, y;

    pwnd = ValidateHwndNoErr(hwnd);
    if (!pwnd || !(pwnd->style & WS_VISIBLE))
        return;

    x = pwnd->rcWindow.left - pwndFrom->rcWindow.left;
    y = pwnd->rcWindow.top - pwndFrom->rcWindow.top;

    NtGdiOffsetWindowOrgEx(hdc, -x, -y, NULL);
    if (bClip)
    {
        NtGdiIntersectClipRect(hdc, 0, 0,
                               pwnd->rcWindow.right - pwnd->rcWindow.left,
                               pwnd->rcWindow.bottom - pwnd->rcWindow.top);
    }
    co_IntSendMessage(hwnd, WM_PRINT, (WPARAM)hdc, uFlags);
    DefWndPrintRestoreState(hdc, pState);
}

LRESULT FASTCALL
DefWndPrint(PWND pwnd, HDC hdc, ULONG uFlags)
{
    HWND hwnd = UserHMGetHandle(pwnd);
    PWINDOWLIST pwl;
    HWND *phwnd;
    PWND pwndDesktop, pwndOwned;
    PRINTSTATE State;
    PRINT_TEMPS Temps = { 0 };
    BOOL bState;

    if ((uFlags & PRF_CHECKVISIBLE) && !IntIsWindowVisible(pwnd))
        return 0;

    /* Not a DC we can transform: the window still draws, without placing or clipping */
    bState = DefWndPrintSaveState(hdc, &State);
    if (bState)
    {
        Temps.hrgn = State.hrgnClip;
        IntPushPrintTemps(&Temps);
    }

    /*
     * The frame is drawn at the window origin, also for a hidden window (see the WM_NCUAHDRAWFRAME
     * handler). Windows 10 sends WM_NCUAHDRAWFRAME; Windows 7 draws the frame without a message.
     */
    if (uFlags & PRF_NONCLIENT)
    {
        co_IntSendMessage(hwnd, WM_NCUAHDRAWFRAME, (WPARAM)hdc,
                          (pwnd->state & WNDS_ACTIVEFRAME) ? DC_ACTIVE : 0);
        if (bState)
            DefWndPrintRestoreState(hdc, &State);
    }

    /* Without PRF_CLIENT, Windows draws neither the background nor the children nor the owned windows */
    if (uFlags & PRF_CLIENT)
    {
        /* The client area sits at its offset in the window only when the frame is printed too */
        if (bState && (uFlags & PRF_NONCLIENT))
        {
            NtGdiOffsetWindowOrgEx(hdc,
                                   pwnd->rcWindow.left - pwnd->rcClient.left,
                                   pwnd->rcWindow.top - pwnd->rcClient.top,
                                   NULL);
        }
        if (bState)
        {
            NtGdiIntersectClipRect(hdc, 0, 0,
                                   pwnd->rcClient.right - pwnd->rcClient.left,
                                   pwnd->rcClient.bottom - pwnd->rcClient.top);
        }

        if (uFlags & PRF_ERASEBKGND)
            co_IntSendMessage(hwnd, WM_ERASEBKGND, (WPARAM)hdc, 0);

        co_IntSendMessage(hwnd, WM_PRINTCLIENT, (WPARAM)hdc, uFlags);

        if (bState)
        {
            DefWndPrintRestoreState(hdc, &State);

            /*
             * Children are placed by their offset from the window origin, even without PRF_NONCLIENT,
             * are clipped only to their own window rectangle, and go from the top of the Z order down,
             * as on Windows.
             */
            if ((uFlags & PRF_CHILDREN) && pwnd->spwndChild &&
                (pwl = IntBuildHwndList(pwnd->spwndChild, IACE_LIST, NULL)))
            {
                for (phwnd = pwl->ahwnd; *phwnd != HWND_TERMINATOR; phwnd++)
                {
                    DefWndPrintRelated(hdc, &State, pwnd, *phwnd,
                                       (uFlags | PRF_NONCLIENT | PRF_ERASEBKGND) & ~PRF_CHECKVISIBLE, TRUE);
                }
                IntFreeHwndList(pwl);
            }

            /* Owned windows get the same flags and no clipping of their own */
            pwndDesktop = co_GetDesktopWindow(pwnd);
            if ((uFlags & PRF_OWNED) && pwndDesktop && pwndDesktop->spwndChild &&
                (pwl = IntBuildHwndList(pwndDesktop->spwndChild, IACE_LIST, NULL)))
            {
                for (phwnd = pwl->ahwnd; *phwnd != HWND_TERMINATOR; phwnd++)
                {
                    pwndOwned = ValidateHwndNoErr(*phwnd);
                    if (pwndOwned && pwndOwned->spwndOwner == pwnd)
                        DefWndPrintRelated(hdc, &State, pwnd, *phwnd, uFlags, FALSE);
                }
                IntFreeHwndList(pwl);
            }
        }
    }

    if (bState)
        IntPopPrintTemps(&Temps);
    return 1;
}

BOOL
UserPaintCaption(PWND pWnd, INT Flags)
{
  BOOL Ret = FALSE;

  if ( (pWnd->style & WS_VISIBLE) && ((pWnd->style & WS_CAPTION) == WS_CAPTION) )
  {
      if (pWnd->state & WNDS_HASCAPTION && pWnd->head.pti->MessageQueue == gpqForeground)
         Flags |= DC_ACTIVE;
    /*
     * When themes are not enabled we can go on and paint the non client area.
     * However if we do that with themes enabled we will draw a classic frame.
     * This is solved by sending a themes specific message to notify the themes
     * engine that the caption needs to be redrawn.
     */
      if (gpsi->dwSRVIFlags & SRVINFO_APIHOOK)
      {
        /*
         * This will cause uxtheme to either paint the themed caption or call
         * RealUserDrawCaption in order to draw the classic caption when themes
         * are disabled but the themes service is enabled.
         */
         TRACE("UDCB Flags %08x\n", Flags);
         co_IntSendMessage(UserHMGetHandle(pWnd), WM_NCUAHDRAWCAPTION, Flags, 0);
      }
      else
      {
         USER_REFERENCE_ENTRY Ref;
         HDC hDC = UserGetDCEx(pWnd, NULL, DCX_WINDOW|DCX_USESTYLE);
         UserRefObjectCo(pWnd, &Ref);
         UserDrawCaptionBar(pWnd, hDC, Flags | DC_FRAME); // DCFRAME added as fix for CORE-10855.
         UserReleaseDC(pWnd, hDC, FALSE);
         UserDerefObjectCo(pWnd);
      }
      Ret = TRUE;
   }
   // Support window tray
   return Ret;
}

// WM_SETICON
LRESULT FASTCALL
DefWndSetIcon(PWND pWnd, WPARAM wParam, LPARAM lParam)
{
    HICON hIcon, hIconSmall, hIconOld;

    if ( wParam > ICON_SMALL2 )
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    hIconSmall = UserGetProp(pWnd, gpsi->atomIconSmProp, TRUE);
    hIcon      = UserGetProp(pWnd, gpsi->atomIconProp, TRUE);

    hIconOld = wParam == ICON_BIG ? hIcon : hIconSmall;

    switch(wParam)
    {
        case ICON_BIG:
            hIcon = (HICON)lParam;
            break;
        case ICON_SMALL:
            hIconSmall = (HICON)lParam;
            break;
        case ICON_SMALL2:
            ERR("FIXME: Set ICON_SMALL2 support!\n");
        default:
            break;
    }

    UserSetProp(pWnd, gpsi->atomIconProp, hIcon, TRUE);
    UserSetProp(pWnd, gpsi->atomIconSmProp, hIconSmall, TRUE);

    if ((pWnd->style & WS_CAPTION ) == WS_CAPTION)
       UserPaintCaption(pWnd, DC_ICON);

    return (LRESULT)hIconOld;
}

LRESULT FASTCALL
DefWndGetIcon(PWND pWnd, WPARAM wParam, LPARAM lParam)
{
    HICON hIconRet;
    if ( wParam > ICON_SMALL2 )
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    switch(wParam)
    {
        case ICON_BIG:
            hIconRet = UserGetProp(pWnd, gpsi->atomIconProp, TRUE);
            break;
        case ICON_SMALL:
        case ICON_SMALL2:
            hIconRet = UserGetProp(pWnd, gpsi->atomIconSmProp, TRUE);
            break;
        DEFAULT_UNREACHABLE;
    }
    return (LRESULT)hIconRet;
}

PWND FASTCALL
DWP_GetEnabledPopup(PWND pWnd)
{
    PWND pwndNode1;
    PTHREADINFO pti = pWnd->head.pti, ptiNode;
    BOOL bFoundNullNode = FALSE;

    for (pwndNode1 = pWnd->spwndNext; pwndNode1 != pWnd; )
    {
        if (!pwndNode1) /* NULL detected? */
        {
            if (bFoundNullNode)
                return NULL;
            bFoundNullNode = TRUE;
            /* Retry with parent's first child (once only) */
            pwndNode1 = pWnd->spwndParent->spwndChild;
            continue;
        }

        /*
         * 1. We want to detect the window that owns the same input target of pWnd.
         * 2. For non-16-bit apps, we need to check the two threads' input queues to
         *    see whether they are the same, while for 16-bit apps it's sufficient to
         *    only check the thread info pointers themselves (ptiNode and pti).
         * See also:
         *    https://devblogs.microsoft.com/oldnewthing/20060221-09/?p=32203
         *    https://github.com/reactos/reactos/pull/7700#discussion_r1939435931
         */
        ptiNode = pwndNode1->head.pti;
        if ((!(pti->TIF_flags & TIF_16BIT) && ptiNode->MessageQueue == pti->MessageQueue) ||
            ((pti->TIF_flags & TIF_16BIT) && ptiNode == pti))
        {
            DWORD style = pwndNode1->style;
            if ((style & WS_VISIBLE) && !(style & WS_DISABLED)) /* Visible and enabled? */
            {
                /* Does pwndNode1 have a pWnd as an ancestor? */
                PWND pwndNode2;
                for (pwndNode2 = pwndNode1->spwndOwner; pwndNode2;
                     pwndNode2 = pwndNode2->spwndOwner)
                {
                    if (pwndNode2 == pWnd)
                        return pwndNode1;
                }
            }
        }

        pwndNode1 = pwndNode1->spwndNext;
    }

    return NULL;
}

VOID FASTCALL
DefWndScreenshot(PWND pWnd)
{
    RECT rect;
    HDC hdc;
    INT w;
    INT h;
    HBITMAP hbitmap;
    HDC hdc2;
    /* A clipboard change like an application's SetClipboardData */
    SETCLIPBDATA scd = {FALSE, TRUE};

    UserOpenClipboard(UserHMGetHandle(pWnd));
    UserEmptyClipboard();

    hdc = UserGetWindowDC(pWnd);
    IntGetWindowRect(pWnd, &rect);
    w = rect.right - rect.left;
    h = rect.bottom - rect.top;

    hbitmap = NtGdiCreateCompatibleBitmap(hdc, w, h);
    hdc2 = NtGdiCreateCompatibleDC(hdc);
    NtGdiSelectBitmap(hdc2, hbitmap);

    NtGdiBitBlt(hdc2, 0, 0, w, h, hdc, 0, 0, SRCCOPY, CLR_INVALID, 0);

    UserSetClipboardData(CF_BITMAP, hbitmap, &scd);

    UserReleaseDC(pWnd, hdc, FALSE);
    UserReleaseDC(pWnd, hdc2, FALSE);

    UserCloseClipboard();
}

// WM_POPUPSYSTEMMENU
static BOOL
co_UserTrackSystemMenu(_In_ PWND pWnd, _In_ LONG nClickPos, _In_opt_ PUINT puCmdType)
{
    USER_REFERENCE_ENTRY MenuRef, WndRef;
    PMENU pMenu;
    UINT uDefaultCmd;

    FIXME("co_UserTrackSystemMenu() called\n"); // Useful trace, while working on CORE-3247

    UserRefObjectCo(pWnd, &WndRef);

    // Check style and make window foreground
    if ((pWnd->style & WS_DISABLED) ||
        (pWnd->state2 & WNDS2_INDESTROY) ||
        (pWnd->head.pti->MessageQueue != gpqForeground && !co_IntSetForegroundWindow(pWnd)))
    {
        UserDerefObjectCo(pWnd);
        return FALSE;
    }

    // Get the window's system menu
    pMenu = IntGetSystemMenu(pWnd, FALSE);
    if (!pMenu)
    {
        UserDerefObjectCo(pWnd);
        return FALSE;
    }
    UserRefObjectCo(pMenu, &MenuRef);

    // Set default menu item
    if (puCmdType)
        uDefaultCmd = *puCmdType;
    else if (pWnd->style & (WS_MINIMIZE | WS_MAXIMIZE))
        uDefaultCmd = SC_RESTORE;
    else
        uDefaultCmd = SC_MAXIMIZE;
    UserSetMenuDefaultItem(pMenu, uDefaultCmd, FALSE);

    if (nClickPos == -1) // Input from keyboard?
        FIXME("Use WM_KLUDGEMINRECT and TPM_VERTICAL\n");

    // Show the menu and wait for menu tracking ending
    IntTrackPopupMenuEx(pMenu, TPM_LEFTBUTTON | TPM_RIGHTBUTTON | TPM_SYSTEM_MENU,
                        LOWORD(nClickPos), HIWORD(nClickPos), pWnd, NULL);

    MENU_LetGoOfMenu(pMenu, TRUE);
    UserDerefObjectCo(pWnd);
    return TRUE;
}

/*
   Win32k counterpart of User DefWindowProc
 */
LRESULT FASTCALL
IntDefWindowProc(
   PWND Wnd,
   UINT Msg,
   WPARAM wParam,
   LPARAM lParam,
   BOOL Ansi)
{
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
   LRESULT lResult = 0;
   USER_REFERENCE_ENTRY Ref;

   if (Msg > WM_USER) return 0;

   /* Every handler below works on the window. Without one the result is 0, as the default window procedure of a
      NULL window gives (Windows 10, measured) */
   if (Wnd == NULL) return 0;

   switch (Msg)
   {
      case WM_DEVICECHANGE:
            return TRUE;

      case WM_GETTEXTLENGTH:
      {
            PWSTR buf;
            ULONG len;

            if (Wnd != NULL && Wnd->strName.Length != 0)
            {
                buf = Wnd->strName.Buffer;
                if (buf != NULL &&
                    NT_SUCCESS(RtlUnicodeToMultiByteSize(&len,
                                                         buf,
                                                         Wnd->strName.Length)))
                {
                    lResult = (LRESULT) (Wnd->strName.Length / sizeof(WCHAR));
                }
            }

            break;
      }

      case WM_GETTEXT: // FIXME: Handle Ansi
      {
            PWSTR buf = NULL;
            PWSTR outbuf = (PWSTR)lParam;

            /* outbuf is the kernel copy of the caller's buffer, or NULL when the caller gave none: then nothing is
               written and the result is 0 (Windows 10, measured) */
            if (Wnd != NULL && wParam != 0 && outbuf != NULL)
            {
                if (Wnd->strName.Buffer != NULL)
                    buf = Wnd->strName.Buffer;
                else
                    outbuf[0] = L'\0';

                if (buf != NULL)
                {
                    if (Wnd->strName.Length != 0)
                    {
                        lResult = min(Wnd->strName.Length / sizeof(WCHAR), wParam - 1);
                        RtlCopyMemory(outbuf,
                                      buf,
                                      lResult * sizeof(WCHAR));
                        outbuf[lResult] = L'\0';
                    }
                    else
                        outbuf[0] = L'\0';
                }
            }
            break;
      }

      case WM_SETTEXT: // FIXME: Handle Ansi
      {
            /* lParam is a buffer of the kernel: the caller's text was copied before the call */
            lResult = DefSetText(Wnd, (PCWSTR)lParam);

            if ((Wnd->style & WS_CAPTION) == WS_CAPTION)
                UserPaintCaption(Wnd, DC_TEXT);
            IntNotifyWinEvent(EVENT_OBJECT_NAMECHANGE, Wnd, OBJID_WINDOW, CHILDID_SELF, 0);
            break;
      }

      case WM_SYSCOMMAND:
      {
         TRACE("hwnd %p WM_SYSCOMMAND %lx %lx\n", UserHMGetHandle(Wnd), wParam, lParam );
         lResult = DefWndHandleSysCommand(Wnd, wParam, lParam);
         break;
      }

      case WM_SHOWWINDOW:
      {
         if ((Wnd->style & WS_VISIBLE) && wParam) break;
         if (!(Wnd->style & WS_VISIBLE) && !wParam) break;
         if (!Wnd->spwndOwner) break;
         if (LOWORD(lParam))
         {
            co_WinPosShowWindow(Wnd, wParam ? SW_SHOWNOACTIVATE : SW_HIDE);
         }
         break;
      }

      case WM_CLIENTSHUTDOWN:
         return IntClientShutdown(Wnd, wParam, lParam);

      case WM_APPCOMMAND:
      {
         PWND Parent;
         if ( (Wnd->style & (WS_POPUP|WS_CHILD)) != WS_CHILD &&
               Wnd != co_GetDesktopWindow(Wnd) )
         {
            if (!co_HOOK_CallHooks(WH_SHELL, HSHELL_APPCOMMAND, wParam, lParam))
               co_IntShellHookNotify(HSHELL_APPCOMMAND, wParam, lParam);
            break;
         }
         Parent = Wnd->spwndParent;
         UserRefObjectCo(Parent, &Ref);
         lResult = co_IntSendMessage(UserHMGetHandle(Parent), WM_APPCOMMAND, wParam, lParam);
         UserDerefObjectCo(Parent);
         break;
      }

      case WM_POPUPSYSTEMMENU:
         /* This is an undocumented message used by the windows taskbar to
            display the system menu of windows that belong to other processes. */
         co_UserTrackSystemMenu(Wnd, (LONG)lParam, NULL);
         break;

      case WM_KEYF1:
      {
         HELPINFO hi;
         HMENU hMenu = UlongToHandle(Wnd->IDMenu);
         PWND pwndActive = MENU_IsMenuActive();
         RtlZeroMemory(&hi, sizeof(hi));
         hi.cbSize = sizeof(HELPINFO);
         hi.MousePos = gpsi->ptCursor;
         hi.iContextType = HELPINFO_MENUITEM;
         hi.hItemHandle = pwndActive ? UserHMGetHandle(pwndActive) : UserHMGetHandle(Wnd);
         hi.iCtrlId = (Wnd->style & (WS_POPUP|WS_CHILD)) == WS_CHILD ? IntMenuItemFromPoint(Wnd, hMenu, hi.MousePos) : 0;
         hi.dwContextId = IntGetWindowContextHelpId(Wnd);

         co_IntSendMessage( UserHMGetHandle(Wnd), WM_HELP, 0, (LPARAM)&hi );
         break;
      }

      case WM_SETICON:
      {
         return DefWndSetIcon(Wnd, wParam, lParam);
      }

      case WM_GETICON:
      {
         return DefWndGetIcon(Wnd, wParam, lParam);
      }

      case WM_HELP:
      {
         PWND Parent = IntGetParent(Wnd);
         if (Parent && !(Parent->state & WNDS_DESTROYED))
            co_IntSendMessage(UserHMGetHandle(Parent), Msg, wParam, lParam);
         break;
      }

      case WM_LBUTTONDOWN:
      case WM_RBUTTONDOWN:
      case WM_MBUTTONDOWN:
          pti->MessageQueue->QF_flags &= ~(QF_FMENUSTATUS|QF_FMENUSTATUSBREAK);
          break;

      case WM_NCLBUTTONDOWN:
          return NC_HandleNCLButtonDown(Wnd, wParam, lParam);

      case WM_NCRBUTTONDOWN:
          return NC_HandleNCRButtonDown(Wnd, wParam, lParam);

      case WM_LBUTTONDBLCLK:
          return NC_HandleNCLButtonDblClk(Wnd, HTCLIENT, lParam);

      case WM_NCLBUTTONDBLCLK:
          return NC_HandleNCLButtonDblClk(Wnd, wParam, lParam);

      case WM_RBUTTONUP:
      {
            POINT Pt;

            Pt.x = GET_X_LPARAM(lParam);
            Pt.y = GET_Y_LPARAM(lParam);
            IntClientToScreen(Wnd, &Pt);
            lParam = MAKELPARAM(Pt.x, Pt.y);
            co_IntSendMessage(UserHMGetHandle(Wnd), WM_CONTEXTMENU, (WPARAM)UserHMGetHandle(Wnd), lParam);
            break;
      }

      case WM_NCRBUTTONUP:
          /*
           * FIXME : we must NOT send WM_CONTEXTMENU on a WM_NCRBUTTONUP (checked
           * in Windows), but what _should_ we do? According to MSDN :
           * "If it is appropriate to do so, the system sends the WM_SYSCOMMAND
           * message to the window". When is it appropriate?
           */
          ERR("WM_NCRBUTTONUP\n");
          break;

      case WM_XBUTTONUP:
      case WM_NCXBUTTONUP:
          if (HIWORD(wParam) == XBUTTON1 || HIWORD(wParam) == XBUTTON2)
          {
              co_IntSendMessage(UserHMGetHandle(Wnd), WM_APPCOMMAND, (WPARAM)UserHMGetHandle(Wnd),
                                MAKELPARAM(LOWORD(wParam), FAPPCOMMAND_MOUSE | HIWORD(wParam)));
          }
          break;


      case WM_CONTEXTMENU:
      {
            if (Wnd->style & WS_CHILD)
            {
                co_IntSendMessage(UserHMGetHandle(IntGetParent(Wnd)), Msg, (WPARAM)UserHMGetHandle(Wnd), lParam);
            }
            else
            {
                POINT Pt;
                LONG_PTR Style;
                LONG HitCode;

                Style = Wnd->style;

                Pt.x = GET_X_LPARAM(lParam);
                Pt.y = GET_Y_LPARAM(lParam);
                if (Style & WS_CHILD)
                {
                    IntScreenToClient(IntGetParent(Wnd), &Pt);
                }

                HitCode = GetNCHitEx(Wnd, Pt);

                if (HitCode == HTCAPTION || HitCode == HTSYSMENU)
                {
                    PMENU SystemMenu;
                    UINT Flags;
                    USER_REFERENCE_ENTRY MenuRef, WndRef;

                    UserRefObjectCo(Wnd, &WndRef);
                    if((SystemMenu = IntGetSystemMenu(Wnd, FALSE)))
                    {
                      UserRefObjectCo(SystemMenu, &MenuRef);

                      if(HitCode == HTCAPTION)
                        Flags = TPM_LEFTBUTTON | TPM_RIGHTBUTTON;
                      else
                        Flags = TPM_LEFTBUTTON;

                      if (MENU_InitSysMenuPopup(SystemMenu, Wnd, HitCode))
                        IntTrackPopupMenuEx(SystemMenu, Flags|TPM_SYSTEM_MENU, Pt.x, Pt.y, Wnd, NULL);
                      MENU_LetGoOfMenu(SystemMenu, TRUE);
                    }
                    UserDerefObjectCo(Wnd);
                }
                if (HitCode == HTHSCROLL || HitCode == HTVSCROLL)
                {
                   WARN("Scroll Menu Not Supported\n");
                }
            }
            break;
      }

      case WM_KEYDOWN:
         if (wParam == VK_F10)
         {
            pti->MessageQueue->QF_flags |= QF_FF10STATUS;

            if (UserGetKeyState(VK_SHIFT) & 0x8000)
            {
               co_IntSendMessage(UserHMGetHandle(Wnd), WM_CONTEXTMENU, (WPARAM)UserHMGetHandle(Wnd), MAKELPARAM(-1, -1));
            }
         }
         /* Win+Arrow window arrangement is done by the Win+Arrow hotkeys (hotkey.c, co_IntWinArrowSnap) */
         break;

      case WM_SYSKEYDOWN:
      {
            if (HIWORD(lParam) & KF_ALTDOWN)
            {   /* Previous state, if the key was down before this message,
                   this is a cheap way to ignore autorepeat keys. */
                if ( !(HIWORD(lParam) & KF_REPEAT) )
                {
                   if ( ( wParam == VK_MENU  ||
                          wParam == VK_LMENU ||
                          wParam == VK_RMENU ) && !(pti->MessageQueue->QF_flags & QF_FMENUSTATUS)) //iMenuSysKey )
                       pti->MessageQueue->QF_flags |= QF_FMENUSTATUS; //iMenuSysKey = 1;
                   else
                       pti->MessageQueue->QF_flags &= ~QF_FMENUSTATUS; //iMenuSysKey = 0;
                }

                pti->MessageQueue->QF_flags &= ~QF_FF10STATUS; //iF10Key = 0;

                if (wParam == VK_F4) /* Try to close the window */
                {
                   PWND top = UserGetAncestor(Wnd, GA_ROOT);
                   /* the root of a child of another process can be a destroyed window (no class) */
                   if (top && top->pcls && !(top->state & WNDS_DESTROYED) &&
                       !(top->pcls->style & CS_NOCLOSE))
                      UserPostMessage(UserHMGetHandle(top), WM_SYSCOMMAND, SC_CLOSE, 0);
                }
                else if (wParam == VK_SNAPSHOT) // Alt-VK_SNAPSHOT?
                {
                   PWND pwnd = Wnd;
                   /* stop below a destroyed parent (a child of another process that outlived it) */
                   while (IntGetParent(pwnd) != NULL && !(IntGetParent(pwnd)->state & WNDS_DESTROYED))
                   {
                       pwnd = IntGetParent(pwnd);
                   }
                   ERR("DefWndScreenshot\n");
                   DefWndScreenshot(pwnd);
                }
            }
            else if( wParam == VK_F10 )
            {
                if (UserGetKeyState(VK_SHIFT) & 0x8000)
                    co_IntSendMessage( UserHMGetHandle(Wnd), WM_CONTEXTMENU, (WPARAM)UserHMGetHandle(Wnd), MAKELPARAM(-1, -1) );
                pti->MessageQueue->QF_flags |= QF_FF10STATUS; //iF10Key = 1;
            }
            else if( wParam == VK_ESCAPE && (UserGetKeyState(VK_SHIFT) & 0x8000))
                  co_IntSendMessage( UserHMGetHandle(Wnd), WM_SYSCOMMAND, SC_KEYMENU, ' ' );
            break;
      }

      case WM_KEYUP:
      case WM_SYSKEYUP:
      {
           /* Press and release F10 or ALT */
            if (((wParam == VK_MENU || wParam == VK_LMENU || wParam == VK_RMENU)
                 && (pti->MessageQueue->QF_flags & (QF_FMENUSTATUS|QF_FMENUSTATUSBREAK)) == QF_FMENUSTATUS /*iMenuSysKey*/) ||
                 ((wParam == VK_F10) && pti->MessageQueue->QF_flags & QF_FF10STATUS /*iF10Key*/))
                co_IntSendMessage( UserHMGetHandle(UserGetAncestor( Wnd, GA_ROOT )), WM_SYSCOMMAND, SC_KEYMENU, 0L );
            pti->MessageQueue->QF_flags &= ~(QF_FMENUSTATUS|QF_FMENUSTATUSBREAK|QF_FF10STATUS); //iMenuSysKey = iF10Key = 0;
            break;
      }

      case WM_SYSCHAR:
      {
            pti->MessageQueue->QF_flags &= ~(QF_FMENUSTATUS|QF_FMENUSTATUSBREAK); //iMenuSysKey = 0;
            if (wParam == VK_RETURN && (Wnd->style & WS_MINIMIZE) != 0)
            {
                UserPostMessage( UserHMGetHandle(Wnd), WM_SYSCOMMAND, SC_RESTORE, 0L );
                break;
            }
            if ((HIWORD(lParam) & KF_ALTDOWN) && wParam)
            {
                if (wParam == VK_TAB || wParam == VK_ESCAPE) break;
                if (wParam == VK_SPACE && Wnd->style & WS_CHILD)
                    co_IntSendMessage( UserHMGetHandle(IntGetParent(Wnd)), Msg, wParam, lParam );
                else
                    co_IntSendMessage( UserHMGetHandle(Wnd), WM_SYSCOMMAND, SC_KEYMENU, wParam );
            }
            else /* check for Ctrl-Esc */
                if (wParam != VK_ESCAPE) UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_MESSAGE_BEEP, 0); //MessageBeep(0);
            break;
      }

      case WM_CANCELMODE:
      {
         pti->MessageQueue->QF_flags &= ~(QF_FMENUSTATUS|QF_FMENUSTATUSBREAK);

         MENU_EndMenu( Wnd );
         if (IntGetCaptureWindow() == UserHMGetHandle(Wnd))
         {
            IntReleaseCapture();
         }
         break;
      }

      case WM_CLOSE:
         co_UserDestroyWindow(Wnd);
         break;

      case WM_CTLCOLORMSGBOX:
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORLISTBOX:
      case WM_CTLCOLORBTN:
      case WM_CTLCOLORDLG:
      case WM_CTLCOLORSTATIC:
      case WM_CTLCOLORSCROLLBAR:
           return (LRESULT) DefWndControlColor((HDC)wParam, Msg - WM_CTLCOLORMSGBOX);

      case WM_CTLCOLOR:
           return (LRESULT) DefWndControlColor((HDC)wParam, HIWORD(lParam));

      case WM_SETCURSOR:
      {
         if (Wnd->style & WS_CHILD)
         {
             /* with the exception of the border around a resizable wnd,
              * give the parent first chance to set the cursor */
             if (LOWORD(lParam) < HTLEFT || LOWORD(lParam) > HTBOTTOMRIGHT)
             {
                 PWND parent = Wnd->spwndParent;//IntGetParent( Wnd );
                 if (!UserIsDesktopWindow(parent) &&
                     co_IntSendMessage( UserHMGetHandle(parent), WM_SETCURSOR, wParam, lParam))
                    return TRUE;
                 /* The parent's procedure can have destroyed this window: it is held, but freed (no class) */
                 if ((Wnd->state & WNDS_DESTROYED) || !Wnd->pcls)
                    return FALSE;
             }
         }
         return DefWndHandleSetCursor(Wnd, wParam, lParam);
      }

      case WM_MOUSEACTIVATE:
         if (Wnd->style & WS_CHILD)
         {
             HWND hwndParent;
             PWND pwndParent = IntGetParent(Wnd);
             hwndParent = pwndParent ? UserHMGetHandle(pwndParent) : NULL;
             if (hwndParent)
             {
                 lResult = co_IntSendMessage(hwndParent, WM_MOUSEACTIVATE, wParam, lParam);
                 if (lResult)
                     break;
             }
         }
         return ( (HIWORD(lParam) == WM_LBUTTONDOWN && LOWORD(lParam) == HTCAPTION) ? MA_NOACTIVATE : MA_ACTIVATE );

      case WM_ACTIVATE:
       /* The default action in Windows is to set the keyboard focus to
        * the window, if it's being activated and not minimized */
         if (LOWORD(wParam) != WA_INACTIVE &&
              !(Wnd->style & WS_MINIMIZE))
         {
            //ERR("WM_ACTIVATE %p\n",hWnd);
            co_UserSetFocus(Wnd);
         }
         break;

      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
         if (Wnd->style & WS_CHILD)
         {
            HWND hwndParent;
            PWND pwndParent = IntGetParent(Wnd);
            hwndParent = pwndParent ? UserHMGetHandle(pwndParent) : NULL;
            return co_IntSendMessage( hwndParent, Msg, wParam, lParam);
         }
         break;

      case WM_ERASEBKGND:
      case WM_ICONERASEBKGND:
      {
         RECT Rect;
         HBRUSH hBrush = Wnd->pcls->hbrBackground;
         if (!hBrush) return 0;
         if (hBrush <= (HBRUSH)COLOR_MENUBAR)
         {
            hBrush = IntGetSysColorBrush(HandleToUlong(hBrush));
         }
         if (Wnd->pcls->style & CS_PARENTDC)
         {
            /* can't use GetClipBox with a parent DC or we fill the whole parent */
            IntGetClientRect(Wnd, &Rect);
            GreDPtoLP((HDC)wParam, (LPPOINT)&Rect, 2);
         }
         else
         {
            GdiGetClipBox((HDC)wParam, &Rect);
         }
         FillRect((HDC)wParam, &Rect, hBrush);
         return (1);
      }

      case WM_GETHOTKEY:
         //ERR("WM_GETHOTKEY\n");
         return DefWndGetHotKey(Wnd);
      case WM_SETHOTKEY:
         //ERR("WM_SETHOTKEY\n");
         return DefWndSetHotKey(Wnd, wParam);

      case WM_NCHITTEST:
      {
         POINT Point;
         Point.x = GET_X_LPARAM(lParam);
         Point.y = GET_Y_LPARAM(lParam);
         return GetNCHitEx(Wnd, Point);
      }

      case WM_PRINT:
      {
         return DefWndPrint(Wnd, (HDC)wParam, lParam);
      }

      case WM_SYSCOLORCHANGE:
      {
         /* force to redraw non-client area */
         UserPaintCaption(Wnd, DC_NC);
         /* Use InvalidateRect to redraw client area, enable
          * erase to redraw all subcontrols otherwise send the
          * WM_SYSCOLORCHANGE to child windows/controls is required
          */
         co_UserRedrawWindow( Wnd, NULL, NULL, RDW_ALLCHILDREN|RDW_INVALIDATE|RDW_ERASE);
         return (0);
      }

      case WM_PAINTICON:
      case WM_PAINT:
      {
         PAINTSTRUCT Ps;
         HDC hDC;

         /* If already in Paint and Client area is not empty just return. */
         if (Wnd->state2 & WNDS2_STARTPAINT && !RECTL_bIsEmptyRect(&Wnd->rcClient))
         {
            ERR("In Paint and Client area is not empty!\n");
            return 0;
         }

         hDC = IntBeginPaint(Wnd, &Ps);
         if (hDC)
         {
             if (((Wnd->style & WS_MINIMIZE) != 0) && (Wnd->pcls->spicn))
             {
                 RECT ClientRect;
                 INT x, y;

                 ERR("Doing Paint and Client area is empty!\n");
                 IntGetClientRect(Wnd, &ClientRect);
                 x = (ClientRect.right - ClientRect.left - UserGetSystemMetrics(SM_CXICON)) / 2;
                 y = (ClientRect.bottom - ClientRect.top - UserGetSystemMetrics(SM_CYICON)) / 2;
                 UserReferenceObject(Wnd->pcls->spicn);
                 UserDrawIconEx(hDC, x, y, Wnd->pcls->spicn, 0, 0, 0, 0, DI_NORMAL | DI_COMPAT | DI_DEFAULTSIZE);
                 UserDereferenceObject(Wnd->pcls->spicn);
             }

             IntEndPaint(Wnd, &Ps);
         }
         return (0);
      }

      case WM_SYNCPAINT:
      {
         HRGN hRgn;
         Wnd->state &= ~WNDS_SYNCPAINTPENDING;
         TRACE("WM_SYNCPAINT\n");
         hRgn = NtGdiCreateRectRgn(0, 0, 0, 0);
         if (hRgn)
         {
             if (co_UserGetUpdateRgn(Wnd, hRgn, FALSE) != NULLREGION)
             {
                PREGION pRgn;
                USER_HELD_POOL_ENTRY HeldRgn;

                /* Without the copy (pRgn is NULL) it is the whole client area */
                UserCopyRegionCo(hRgn, &pRgn, &HeldRgn);
                if (!wParam)
                    wParam = (RDW_ERASENOW | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
                co_UserRedrawWindow(Wnd, NULL, pRgn, wParam);
                UserFreeRegionCo(&pRgn, &HeldRgn);
             }
             GreDeleteObject(hRgn);
         }
         return 0;
      }

      case WM_SETREDRAW:
          if (wParam)
          {
             if (!(Wnd->style & WS_VISIBLE))
             {
                IntSetStyle( Wnd, WS_VISIBLE, 0 );
                Wnd->state |= WNDS_SENDNCPAINT;
             }
          }
          else
          {
             if (Wnd->style & WS_VISIBLE)
             {
                /* Nothing is left to paint, for the children too, whichever thread asked for it (Windows 10, measured) */
                co_UserRedrawWindow( Wnd, NULL, NULL, RDW_ALLCHILDREN | RDW_VALIDATE | RDW_NOINTERNALPAINT | RDW_NOUPDATEDIRTY );
                IntSetStyle( Wnd, 0, WS_VISIBLE );
             }
          }
          return 0;

      /* lParam is the kernel copy of the caller's WINDOWPOS, or NULL when the caller gave none: the result is then 0
         (Windows 10, measured), as for WM_NCCALCSIZE */
      case WM_WINDOWPOSCHANGING:
      {
          if (!lParam) return 0;
          return (DefWndHandleWindowPosChanging(Wnd, (WINDOWPOS*)lParam));
      }

      case WM_WINDOWPOSCHANGED:
      {
          if (!lParam) return 0;
          return (DefWndHandleWindowPosChanged(Wnd, (WINDOWPOS*)lParam));
      }

      case WM_NCCALCSIZE:
      {
         return NC_HandleNCCalcSize( Wnd, wParam, (RECTL *)lParam, FALSE );
      }

      case WM_NCACTIVATE:
      {
          return NC_HandleNCActivate( Wnd, wParam, lParam );
      }

      //
      // NC Paint mode.
      //
      case WM_NCPAINT:
      {
          HDC hDC = UserGetDCEx(Wnd, (HRGN)wParam, DCX_WINDOW | DCX_INTERSECTRGN | DCX_USESTYLE | DCX_KEEPCLIPRGN);
          /* (uxtheme draws the frame of a window without a region of the program, and gives it one) */
          if (!Wnd->hrgnClip)
              UserNoteSystemFrame(Wnd, (HRGN)wParam);
          else if (Wnd->InNcPaint && (Wnd->style & WS_VISIBLE))
              Wnd->NcPaintDefault = TRUE;
          Wnd->state |= WNDS_FORCEMENUDRAW;
          NC_DoNCPaint(Wnd, hDC, -1);
          Wnd->state &= ~WNDS_FORCEMENUDRAW;
          UserReleaseDC(Wnd, hDC, FALSE);
          return 0;
      }
      //
      //  Draw Caption mode.
      //
      //  wParam are DC_* flags.
      //
      case WM_NCUAHDRAWCAPTION:
      {
          HDC hDC = UserGetDCEx(Wnd, NULL, DCX_WINDOW|DCX_USESTYLE);
          TRACE("WM_NCUAHDRAWCAPTION: wParam DC_ flags %08x\n",wParam);
          UserDrawCaptionBar(Wnd, hDC, wParam | DC_FRAME); // Include DC_FRAME to comp for drawing glitch.
          UserReleaseDC(Wnd, hDC, FALSE);
          return 0;
      }
      //
      //  Draw Frame mode.
      //
      //  wParam is HDC, lParam are DC_ACTIVE and or DC_REDRAWHUNGWND.
      //
      case WM_NCUAHDRAWFRAME:
      {
          TRACE("WM_NCUAHDRAWFRAME: wParam hDC %p lParam DC_ flags %08x\n",wParam,lParam);
          NC_DoNCPaint(Wnd, (HDC)wParam, lParam | DC_NC | DC_NOVISIBLE);
          return 0;
      }

      /* ReactOS only. */
      case WM_CBT:
      {
         switch (wParam)
         {
            case HCBT_MOVESIZE:
            {
               RECTL rt;

               if (lParam)
               {
                  _SEH2_TRY
                  {
                      ProbeForRead((PVOID)lParam,
                                   sizeof(RECT),
                                   1);

                      RtlCopyMemory(&rt,
                                    (PVOID)lParam,
                                    sizeof(RECT));
                  }
                  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                  {
                      lResult = 1;
                  }
                  _SEH2_END;
               }
               if (!lResult)
                  lResult = co_HOOK_CallHooks(WH_CBT, HCBT_MOVESIZE, (WPARAM)UserHMGetHandle(Wnd), lParam ? (LPARAM)&rt : 0);

               break;
            }
         }
         break;
      }
   }
   return lResult;
}

/* EOF */

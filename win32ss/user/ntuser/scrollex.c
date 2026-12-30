/*
 *  COPYRIGHT:        See COPYING in the top level directory
 *  PROJECT:          ReactOS Win32k subsystem
 *  PURPOSE:          Window scrolling function
 *  FILE:             win32ss/user/ntuser/scrollex.c
 *  PROGRAMER:        Filip Navara (xnavara@volny.cz)
 */

#include <win32k.h>

DBG_DEFAULT_CHANNEL(UserPainting);

static
HWND FASTCALL
co_IntFixCaret(PWND Window, RECTL *lprc, UINT flags)
{
   PTHRDCARETINFO CaretInfo;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND hWndCaret;
   PWND WndCaret;

   ASSERT_REFS_CO(Window);

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   CaretInfo = &ThreadQueue->CaretInfo;
   hWndCaret = CaretInfo->hWnd;

   WndCaret = ValidateHwndNoErr(hWndCaret);

   // FIXME: Check for WndCaret can be NULL

   /* A caret owned by a child window that belongs to another thread is left where it is: the scroll neither hides
      nor moves it */
   if (WndCaret && WndCaret != Window && WndCaret->head.pti != pti)
      return 0;

   if (WndCaret == Window ||
         ((flags & SW_SCROLLCHILDREN) && IntIsChildWindow(Window, WndCaret)))
   {
      POINT pt, FromOffset, ToOffset;
      RECTL rcCaret;

      pt.x = CaretInfo->Pos.x;
      pt.y = CaretInfo->Pos.y;
      IntGetClientOrigin(WndCaret, &FromOffset);
      IntGetClientOrigin(Window, &ToOffset);
      rcCaret.left = pt.x;
      rcCaret.top = pt.y;
      rcCaret.right = pt.x + CaretInfo->Size.cx;
      rcCaret.bottom = pt.y + CaretInfo->Size.cy;
      if (RECTL_bIntersectRect(lprc, lprc, &rcCaret))
      {
         co_UserHideCaret(0);
         lprc->left = pt.x;
         lprc->top = pt.y;
         return hWndCaret;
      }
   }

   return 0;
}

/*
    Old GetUpdateRgn, for scrolls, see above note.
 */
INT FASTCALL
co_IntGetUpdateRgn(PWND Window, PREGION Rgn, BOOL bErase)
{
    int RegionType;
    RECTL Rect;
    PREGION UpdateRgn;

    ASSERT_REFS_CO(Window);

    if (bErase)
    {
       co_IntPaintWindows(Window, RDW_NOCHILDREN, FALSE);
    }

    Window->state &= ~WNDS_UPDATEDIRTY;

    if (Window->hrgnUpdate == NULL)
    {
        REGION_SetRectRgn(Rgn, 0, 0, 0, 0);
        return NULLREGION;
    }

    UpdateRgn = REGION_LockRgn(Window->hrgnUpdate);
    if (!UpdateRgn)
       return ERROR;

    Rect = Window->rcClient;
    IntIntersectWithParents(Window, &Rect);
    REGION_SetRectRgn(Rgn, Rect.left, Rect.top, Rect.right, Rect.bottom);
    RegionType = IntGdiCombineRgn(Rgn, Rgn, UpdateRgn, RGN_AND);
    REGION_bOffsetRgn(Rgn, -Window->rcClient.left, -Window->rcClient.top);
    REGION_UnlockRgn(UpdateRgn);

    return RegionType;
}

/* The rectangle of the screen in the device units of the DC of a window. FALSE for a DC that belongs to no window. */
static
BOOL FASTCALL
UserGetScreenRectOfDC(HDC hDC, RECTL *prcScreen)
{
   PDCE Dce = DceGetDceFromDC(hDC);
   PWND Window, Desktop = UserGetDesktopWindow();
   const RECTL *prcWindow;

   if (!Dce || !Dce->hwndCurrent || !Desktop)
      return FALSE;

   Window = ValidateHwndNoErr(Dce->hwndCurrent);
   if (!Window)
      return FALSE;

   prcWindow = (Dce->DCXFlags & DCX_WINDOW) ? &Window->rcWindow : &Window->rcClient;
   *prcScreen = Desktop->rcWindow;
   RECTL_vOffsetRect(prcScreen, -prcWindow->left, -prcWindow->top);
   return TRUE;
}

/* Moves a rectangle by any distance: a coordinate beyond the range of a LONG stays at its end */
static
VOID FASTCALL
UserOffsetScrollRect(RECTL *prcl, INT dx, INT dy)
{
   prcl->left = (LONG)max(min((LONGLONG)prcl->left + dx, LONG_MAX), LONG_MIN);
   prcl->right = (LONG)max(min((LONGLONG)prcl->right + dx, LONG_MAX), LONG_MIN);
   prcl->top = (LONG)max(min((LONGLONG)prcl->top + dy, LONG_MAX), LONG_MIN);
   prcl->bottom = (LONG)max(min((LONGLONG)prcl->bottom + dy, LONG_MAX), LONG_MIN);
}

static
INT FASTCALL
IntScrollLockedDC(
   PDC pDC,
   INT dx,
   INT dy,
   const RECTL *prcScroll,
   const RECTL *prcClip,
   HRGN hrgnUpdate,
   PREGION RgnUpdate,
   RECTL *prcUpdate)
{
   HDC hDC = pDC->BaseObject.hHmgr;
   RECTL rcScroll, rcClip, rcSrc, rcDst;
   INT Result;

   if (GdiGetClipBox(hDC, &rcClip) == ERROR)
   {
       ERR("GdiGetClipBox failed for HDC %p\n", hDC);
       return ERROR;
   }

   /* Where x runs against its usual direction the sides of the clip box are not in order and nothing is scrolled. The clip
      box of the right-to-left layout is always in order: the same there */
   if (DC_bMirrored(pDC))
   {
      POINTL aptl[2] = { { 0, 0 }, { 1000, 0 } };

      IntLPtoDP(pDC, aptl, 2);
      if (aptl[1].x > aptl[0].x)
         RECTL_vSetEmptyRect(&rcClip);
   }

   rcScroll = rcClip;
   if (prcClip)
   {
      RECTL_bIntersectRect(&rcClip, &rcClip, prcClip);
   }

   if (prcScroll)
   {
      rcScroll = *prcScroll;
      RECTL_bIntersectRect(&rcSrc, &rcClip, prcScroll);
   }
   else
   {
      rcSrc = rcClip;
   }

   rcDst = rcSrc;
   UserOffsetScrollRect(&rcDst, dx, dy);
   RECTL_bIntersectRect(&rcDst, &rcDst, &rcClip);

   if (!NtGdiBitBlt( hDC,
                     rcDst.left,
                     rcDst.top,
                     rcDst.right - rcDst.left,
                     rcDst.bottom - rcDst.top,
                     hDC,
                     (LONG)((LONGLONG)rcDst.left - dx),
                     (LONG)((LONGLONG)rcDst.top - dy),
                     SRCCOPY,
                     CLR_INVALID,
                     0))
   {
      return ERROR;
   }

   /* A window DC that draws into a redirected window's surface: its release is one of a scroll (redir.c) */
   if (gRedirOn)
   {
      PDCE Dce = DceGetDceFromDC(hDC);

      if (Dce && Dce->pRedir)
         Dce->RedirFlags |= DCE_REDIR_SCROLLED;
   }

   /* Calculate the region that was invalidated by moving or
      could not be copied, because it was not visible */
   if (RgnUpdate || hrgnUpdate || prcUpdate)
   {
      PREGION RgnOwn, RgnTmp;
      BOOL bDeviceUnits = FALSE, bWraps = FALSE;

      /* The visible region and the region of ScrollDC are in device units, the update rectangle is in logical ones.
         FIXME: a rotated or sheared DC is still taken for one without a transform */
      if (!RgnUpdate && (DC_pmxWorldToDevice(pDC)->flAccel & XFORM_SCALE))
      {
         POINTL aptl[2] = { { 0, 0 }, { dx, dy } };

         IntLPtoDP(pDC, aptl, 2);
         dx = aptl[1].x - aptl[0].x;
         dy = aptl[1].y - aptl[0].y;
         /* In a DC with a scale, 2^28 pixels are no distance at all */
         bWraps = !(DC_pmxWorldToDevice(pDC)->flAccel & XFORM_UNITY) &&
                  (dx >= 0x0FFFFF00 || dx <= -0x0FFFFF00 || dy >= 0x0FFFFF00 || dy <= -0x0FFFFF00);
         IntLPtoDP(pDC, (PPOINTL)&rcScroll, 2);
         IntLPtoDP(pDC, (PPOINTL)&rcClip, 2);
         IntLPtoDP(pDC, (PPOINTL)&rcSrc, 2);
         RECTL_vMakeWellOrdered(&rcScroll);
         RECTL_vMakeWellOrdered(&rcClip);
         RECTL_vMakeWellOrdered(&rcSrc);
         bDeviceUnits = TRUE;
      }

       if (hrgnUpdate)
       {
           NT_ASSERT(RgnUpdate == NULL);
           RgnUpdate = REGION_LockRgn(hrgnUpdate);
           if (!RgnUpdate)
           {
               EngSetLastError(ERROR_INVALID_HANDLE);
               return ERROR;
           }
       }

      /* Begin with the shifted and then clipped scroll rect */
      rcDst = rcScroll;
      UserOffsetScrollRect(&rcDst, dx, dy);
      RECTL_bIntersectRect(&rcDst, &rcDst, &rcClip);
      if (RgnUpdate)
      {
         RgnOwn = RgnUpdate;
         REGION_SetRectRgn(RgnOwn, rcDst.left, rcDst.top, rcDst.right, rcDst.bottom);
      }
      else
      {
         RgnOwn = IntSysCreateRectpRgnIndirect(&rcDst);
      }

      /* Add the source rect */
      RgnTmp = IntSysCreateRectpRgnIndirect(&rcSrc);
      if (!RgnOwn || !RgnTmp)
      {
         REGION_Delete(RgnTmp);
         if (hrgnUpdate)
            REGION_UnlockRgn(RgnUpdate);
         else if (!RgnUpdate)
            REGION_Delete(RgnOwn);
         EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
         return ERROR;
      }
      IntGdiCombineRgn(RgnOwn, RgnOwn, RgnTmp, RGN_OR);

      /* Substract the part of the dest that was visible in source */
      IntGdiCombineRgn(RgnTmp, RgnTmp, pDC->prgnVis, RGN_AND);
      if (REGION_bOffsetRgn(RgnTmp, dx, dy) || bWraps)
      {
         Result = IntGdiCombineRgn(RgnOwn, RgnOwn, RgnTmp, RGN_DIFF);
      }
      else if (UserGetScreenRectOfDC(hDC, &rcDst))
      {
         /* A distance no region can be moved by: nothing of the source is left, and all of it that is on the
            screen is uncovered */
         REGION_SetRectRgn(RgnTmp, rcDst.left, rcDst.top, rcDst.right, rcDst.bottom);
         Result = IntGdiCombineRgn(RgnOwn, RgnOwn, RgnTmp, RGN_AND);
      }
      else
      {
         Result = REGION_Complexity(RgnOwn);
      }

      if (prcUpdate)
      {
         REGION_GetRgnBox(RgnOwn, prcUpdate);
         if (bDeviceUnits && !RECTL_bIsEmptyRect(prcUpdate))
         {
            /* In the right-to-left layout the left side is the greater one (measured on Windows 10) */
            IntDPtoLP(pDC, (PPOINTL)prcUpdate, 2);
            if (!DC_bMirrored(pDC))
                RECTL_vMakeWellOrdered(prcUpdate);
         }
      }

      REGION_Delete(RgnTmp);

      if (hrgnUpdate)
      {
         REGION_UnlockRgn(RgnUpdate);
      }
      else if (!RgnUpdate)
      {
         REGION_Delete(RgnOwn);
      }
   }
   else
      Result = NULLREGION;

   return Result;
}

/* The DC stays locked from the first question about its clip box to the last use of its visible region */
static
INT FASTCALL
UserScrollDC(
   HDC hDC,
   INT dx,
   INT dy,
   const RECTL *prcScroll,
   const RECTL *prcClip,
   HRGN hrgnUpdate,
   PREGION RgnUpdate,
   RECTL *prcUpdate)
{
   PDC pDC = DC_LockDc(hDC);
   INT Result;

   if (!pDC)
   {
      ERR("No DC %p\n", hDC);
      return ERROR;
   }

   Result = IntScrollLockedDC(pDC, dx, dy, prcScroll, prcClip, hrgnUpdate, RgnUpdate, prcUpdate);
   DC_UnlockDc(pDC);
   return Result;
}

DWORD
FASTCALL
IntScrollWindowEx(
   PWND Window,
   INT dx,
   INT dy,
   const RECT *prcScroll,
   const RECT *prcClip,
   HRGN hrgnUpdate,
   LPRECT prcUpdate,
   UINT flags)
{
   INT Result;
   RECTL rcScroll, rcClip, rcCaret;
   PWND CaretWnd;
   HDC hDC;
   PREGION RgnUpdate = NULL, RgnTemp, RgnWinupd = NULL;
   HWND hwndCaret;
   DWORD dcxflags = 0;
   int rdw_flags;
   USER_REFERENCE_ENTRY CaretRef;
   /* The temporary regions are kept across calls into user mode (the caret, WM_MOVE to the children, the
      redraws): held in the thread, the cleanup of a thread that ends inside one of those calls frees them */
   USER_HELD_POOL_ENTRY HeldUpdate, HeldWinupd, HeldTemp;

   if (!Window || !IntIsWindowDrawable(Window))
   {
      return ERROR;
   }

   IntGetClientRect(Window, &rcClip);

   if (prcScroll)
      RECTL_bIntersectRect(&rcScroll, &rcClip, prcScroll);
   else
      rcScroll = rcClip;

   if (prcClip)
      RECTL_bIntersectRect(&rcClip, &rcClip, prcClip);

   if (rcClip.right <= rcClip.left || rcClip.bottom <= rcClip.top ||
         (dx == 0 && dy == 0))
   {
      return NULLREGION;
   }

   /* We must use a copy of the region, as we can't hold an exclusive lock
    * on it while doing callouts to user-mode */
   RgnUpdate = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldUpdate);
   if(!RgnUpdate)
   {
       EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
       return ERROR;
   }

   if (hrgnUpdate)
   {
       RgnTemp = REGION_LockRgn(hrgnUpdate);
       if (!RgnTemp)
       {
           EngSetLastError(ERROR_INVALID_HANDLE);
           Result = ERROR;
           goto Cleanup;
       }
       IntGdiCombineRgn(RgnUpdate, RgnTemp, NULL, RGN_COPY);
       REGION_UnlockRgn(RgnTemp);
   }

   /* ScrollWindow uses the window DC, ScrollWindowEx doesn't */
   if (flags & SW_SCROLLWNDDCE)
   {
      dcxflags = DCX_USESTYLE;

      if (!(Window->pcls->style & (CS_OWNDC|CS_CLASSDC)))
         dcxflags |= DCX_CACHE; // AH??? wine~ If not Powned or with Class go Cheap!

      if (flags & SW_SCROLLCHILDREN && Window->style & WS_CLIPCHILDREN)
         dcxflags |= DCX_CACHE|DCX_NOCLIPCHILDREN;
   }
   else
   {
       /* So in this case ScrollWindowEx uses Cache DC. */
       dcxflags = DCX_CACHE|DCX_USESTYLE;
       if (flags & SW_SCROLLCHILDREN) dcxflags |= DCX_NOCLIPCHILDREN;
   }

   hDC = UserGetDCEx(Window, 0, dcxflags);
   if (!hDC)
   {
      /* FIXME: SetLastError? */
      Result = ERROR;
      goto Cleanup;
   }

   rdw_flags = (flags & SW_ERASE) && (flags & SW_INVALIDATE) ? RDW_INVALIDATE | RDW_ERASE : RDW_INVALIDATE ;

   rcCaret = rcScroll;
   hwndCaret = co_IntFixCaret(Window, &rcCaret, flags);

   Result = UserScrollDC( hDC,
                          dx,
                          dy,
                          &rcScroll,
                          &rcClip,
                          NULL,
                          RgnUpdate,
                          prcUpdate);

   UserReleaseDC(Window, hDC, FALSE);

   /*
    * Take into account the fact that some damage may have occurred during
    * the scroll. Keep a copy in hrgnWinupd to be added to hrngUpdate at the end.
    */

   RgnTemp = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldTemp);
   if (!RgnTemp)
   {
       /* Go on: the children and the caret still need their update */
       EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
       Result = ERROR;
   }
   else if (co_IntGetUpdateRgn(Window, RgnTemp, FALSE) != NULLREGION)
   {
      USER_HELD_POOL_ENTRY HeldClip;
      PREGION RgnClip = UserHoldRegionCo(IntSysCreateRectpRgnIndirect(&rcClip), &HeldClip);
      if (RgnClip)
      {
          if (hrgnUpdate)
          {
             RgnWinupd = UserHoldRegionCo(IntSysCreateRectpRgn(0, 0, 0, 0), &HeldWinupd);
             if (RgnWinupd)
             {
                IntGdiCombineRgn( RgnWinupd, RgnTemp, 0, RGN_COPY);
             }
             else
             {
                /* The damage cannot be returned to the caller */
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                Result = ERROR;
             }
          }

          REGION_bOffsetRgn(RgnTemp, dx, dy);

          IntGdiCombineRgn(RgnTemp, RgnTemp, RgnClip, RGN_AND);

          if (RgnWinupd)
              IntGdiCombineRgn( RgnWinupd, RgnWinupd, RgnTemp, RGN_OR );

          co_UserRedrawWindow(Window, NULL, RgnTemp, rdw_flags );

          UserFreeRegionCo(&RgnClip, &HeldClip);
      }
   }
   UserFreeRegionCo(&RgnTemp, &HeldTemp);

   if (flags & SW_SCROLLCHILDREN)
   {
      PWND Child;
      RECTL rcChild;
      USER_REFERENCE_ENTRY WndRef;
      USER_HELD_POOL_ENTRY HeldList;
      RECTL rcDummy, rcScrollChildren = rcScroll, rcTold = { 0 };
      LPARAM lParam;
      POINT ptParent;
      HWND *List, *phWnd;

      IntGetClientOrigin(Window->spwndParent, &ptParent);

      /* FIXME: A mirrored window is scrolled from its left edge, the pixels, the update region and the children alike.
         The rectangle and dx should count from its right edge for all three. */
      RECTL_vOffsetRect(&rcScrollChildren, Window->rcClient.left, Window->rcClient.top);

      /* WM_MOVE is sent inside the loop and may destroy or move any child, so walk a list of handles
         and look each one up again instead of following spwndNext of a window that may be gone */
      List = IntWinListChildren(Window);
      if (List)
         UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);

      /* Move each child that the scroll rectangle touches, with all that is inside it and with what it still has to
         paint, then the DCs in use. The clip rectangle does not matter. */
      for (phWnd = List; phWnd && *phWnd; phWnd++)
      {
         Child = ValidateHwndNoErr(*phWnd);
         if (!Child || Child->spwndParent != Window)
            continue;

         rcChild = Child->rcWindow;
         if (prcScroll && !RECTL_bIntersectRect(&rcDummy, &rcChild, &rcScrollChildren))
            continue;

         WinPosInternalMoveWindow(Child, dx, dy);
         if (Child->hrgnUpdate != NULL && Child->hrgnUpdate != HRGN_WINDOW)
            NtGdiOffsetRgn(Child->hrgnUpdate, dx, dy);
      }
      DceResetActiveDCEs(Window);

      /* With a scroll rectangle, Windows 10 sends WM_MOVE to the children that are now in the rectangle moved by dx,dy,
         whether they were moved or not. But it takes the rectangle as one in the client area of the parent of the
         scrolled window, for a top-level window on the screen: a child that moved may get no message, and one that
         stayed may get one. The sums wrap around at 32 bits, and a rectangle that wraps on one side is empty. */
      if (prcScroll)
      {
         rcTold.left = (LONG)((ULONG)prcScroll->left + (ULONG)ptParent.x + (ULONG)dx);
         rcTold.top = (LONG)((ULONG)prcScroll->top + (ULONG)ptParent.y + (ULONG)dy);
         rcTold.right = (LONG)((ULONG)prcScroll->right + (ULONG)ptParent.x + (ULONG)dx);
         rcTold.bottom = (LONG)((ULONG)prcScroll->bottom + (ULONG)ptParent.y + (ULONG)dy);
      }

      for (phWnd = List; phWnd && *phWnd; phWnd++)
      {
         Child = ValidateHwndNoErr(*phWnd);
         if (!Child || Child->spwndParent != Window)
            continue;

         rcChild = Child->rcWindow;
         if (prcScroll && !RECTL_bIntersectRect(&rcDummy, &rcChild, &rcTold))
            continue;

         UserRefObjectCo(Child, &WndRef);

         /* The place of the client area in that of the parent. WM_WINDOWPOSCHANGING and WM_WINDOWPOSCHANGED are not
            sent for a scroll. */
         lParam = MAKELONG(Child->rcClient.left - Window->rcClient.left, Child->rcClient.top - Window->rcClient.top);
         co_IntSendMessage(UserHMGetHandle(Child), WM_MOVE, 0, lParam);

         UserDerefObjectCo(Child);
      }

      if (List)
         UserFreePoolCo(&HeldList);
   }

   if (flags & (SW_INVALIDATE | SW_ERASE))
   {
      co_UserRedrawWindow( Window,
                           NULL,
                           RgnUpdate,
                           rdw_flags |                                    /*    HACK    */
                          ((flags & SW_SCROLLCHILDREN) ? RDW_ALLCHILDREN : RDW_NOCHILDREN) );
   }

   if (hwndCaret)
   {
      if ((CaretWnd = UserGetWindowObject(hwndCaret)))
      {
         UserRefObjectCo(CaretWnd, &CaretRef);

         co_IntSetCaretPos(rcCaret.left + dx, rcCaret.top + dy);

         UserDerefObjectCo(CaretWnd);
      }

      /* The show undoes the hide of co_IntFixCaret, which was counted whoever owns the caret window (a child of
         another thread of the same queue too): no owner check on either side */
      co_UserShowCaret(NULL);
   }

   if (hrgnUpdate && (Result != ERROR))
   {
       /* Give everything back to the caller */
       /* A callback may have deleted the caller's region */
       RgnTemp = REGION_LockRgn(hrgnUpdate);
       if (!RgnTemp)
       {
           EngSetLastError(ERROR_INVALID_HANDLE);
           Result = ERROR;
           goto Cleanup;
       }
       if (RgnWinupd)
           IntGdiCombineRgn(RgnTemp, RgnUpdate, RgnWinupd, RGN_OR);
       else
           IntGdiCombineRgn(RgnTemp, RgnUpdate, NULL, RGN_COPY);
       REGION_UnlockRgn(RgnTemp);
   }

Cleanup:
   UserFreeRegionCo(&RgnWinupd, &HeldWinupd);
   UserFreeRegionCo(&RgnUpdate, &HeldUpdate);

   return Result;
}


BOOL FASTCALL
IntScrollWindow(PWND pWnd,
                int dx,
                int dy,
                CONST RECT *lpRect,
                CONST RECT *prcClip)
{
   return IntScrollWindowEx( pWnd, dx, dy, lpRect, prcClip, 0, NULL,
                            (lpRect ? 0 : SW_SCROLLCHILDREN) | (SW_ERASE|SW_INVALIDATE|SW_SCROLLWNDDCE)) != ERROR;
}

/*
 * NtUserScrollDC
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserScrollDC(
   HDC hDC,
   INT dx,
   INT dy,
   const RECT *prcUnsafeScroll,
   const RECT *prcUnsafeClip,
   HRGN hrgnUpdate,
   LPRECT prcUnsafeUpdate)
{
   BOOL Ret = FALSE;
   DWORD Result;
   NTSTATUS Status = STATUS_SUCCESS;
   RECTL rcScroll, rcClip, rcUpdate;

   TRACE("Enter NtUserScrollDC\n");
   UserEnterExclusive();

   _SEH2_TRY
   {
      if (prcUnsafeScroll)
      {
         ProbeForRead(prcUnsafeScroll, sizeof(*prcUnsafeScroll), 1);
         rcScroll = *prcUnsafeScroll;
      }
      if (prcUnsafeClip)
      {
         ProbeForRead(prcUnsafeClip, sizeof(*prcUnsafeClip), 1);
         rcClip = *prcUnsafeClip;
      }
      if (prcUnsafeUpdate)
      {
         ProbeForWrite(prcUnsafeUpdate, sizeof(*prcUnsafeUpdate), 1);
      }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Status = _SEH2_GetExceptionCode();
   }
   _SEH2_END;

   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Exit; // Return FALSE
   }

   Result = UserScrollDC( hDC,
                          dx,
                          dy,
                          prcUnsafeScroll ? &rcScroll : NULL,
                          prcUnsafeClip   ? &rcClip   : NULL,
                          hrgnUpdate,
                          NULL,
                          prcUnsafeUpdate ? &rcUpdate : NULL);
   if(Result == ERROR)
   {
      /* FIXME: Only if hRgnUpdate is invalid we should SetLastError(ERROR_INVALID_HANDLE) */
      goto Exit; // Return FALSE
   }

   if (prcUnsafeUpdate)
   {
      _SEH2_TRY
      {
         *prcUnsafeUpdate = rcUpdate;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Status = _SEH2_GetExceptionCode();
      }
      _SEH2_END;

      if (!NT_SUCCESS(Status))
      {
         /* FIXME: SetLastError? */
         /* FIXME: correct? We have already scrolled! */
         goto Exit; // Return FALSE
      }
   }

   Ret = TRUE;

Exit:
   TRACE("Leave NtUserScrollDC, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * NtUserScrollWindowEx
 *
 * Status
 *    @implemented
 */

DWORD APIENTRY
NtUserScrollWindowEx(
   HWND hWnd,
   INT dx,
   INT dy,
   const RECT *prcUnsafeScroll,
   const RECT *prcUnsafeClip,
   HRGN hrgnUpdate,
   LPRECT prcUnsafeUpdate,
   UINT flags)
{
   DWORD Result = ERROR;
   NTSTATUS Status = STATUS_SUCCESS;
   PWND Window = NULL;
   RECTL rcScroll, rcClip, rcUpdate;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserScrollWindowEx\n");
   UserEnterExclusive();

   Window = UserGetWindowObject(hWnd);
   if (!Window || !IntIsWindowDrawable(Window))
   {
      Window = NULL; /* prevent deref at cleanup */
      goto Cleanup; // Return ERROR
   }
   UserRefObjectCo(Window, &Ref);

   _SEH2_TRY
   {
      if (prcUnsafeScroll)
      {
         ProbeForRead(prcUnsafeScroll, sizeof(*prcUnsafeScroll), 1);
         rcScroll = *prcUnsafeScroll;
      }

      if (prcUnsafeClip)
      {
         ProbeForRead(prcUnsafeClip, sizeof(*prcUnsafeClip), 1);
         rcClip = *prcUnsafeClip;
      }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Status = _SEH2_GetExceptionCode();
   }
   _SEH2_END;

   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Cleanup; // Return ERROR
   }

   /* Not set by a call that scrolls nothing */
   RECTL_vSetEmptyRect(&rcUpdate);
   Result = IntScrollWindowEx(Window,
                              dx, dy,
                              prcUnsafeScroll ? &rcScroll : NULL,
                              prcUnsafeClip   ? &rcClip   : NULL,
                              hrgnUpdate,
                              prcUnsafeUpdate ? &rcUpdate : NULL,
                              flags);

   if (prcUnsafeUpdate)
   {
      _SEH2_TRY
      {
         /* Probe here, to not fail on invalid pointer before scrolling */
         ProbeForWrite(prcUnsafeUpdate, sizeof(*prcUnsafeUpdate), 1);
         *prcUnsafeUpdate = rcUpdate;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Status = _SEH2_GetExceptionCode();
      }
      _SEH2_END;

      if (!NT_SUCCESS(Status))
      {
         SetLastNtError(Status);
         Result = ERROR;
      }
   }

Cleanup:
   if (Window)
      UserDerefObjectCo(Window);

   TRACE("Leave NtUserScrollWindowEx, ret=%lu\n", Result);
   UserLeave();
   return Result;
}

/* EOF */

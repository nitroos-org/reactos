/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Caret functions
 * FILE:             win32ss/user/ntuser/caret.c
 * PROGRAMERS:       Thomas Weidenmueller (w3seek@users.sourceforge.net)
 *                   Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserCaret);

/* FUNCTIONS *****************************************************************/

VOID FASTCALL
co_IntDrawCaret(PWND pWnd, PTHRDCARETINFO CaretInfo)
{
    HDC hdc, hdcMem;
    HBITMAP hbmOld;
    RECT rcClient;
    BOOL bDone = FALSE;
    INT SaveLevel;

    if (pWnd == NULL)
    {
       TRACE("Null Window!\n");
       return;
    }

    hdc = UserGetDCEx(pWnd, NULL, DCX_USESTYLE);
    if (!hdc)
    {
        ERR("GetDC failed\n");
        return;
    }

    /* The DC can be the window's own (CS_OWNDC, CS_CLASSDC), which keeps its state after the release.
       The clip region below is for the caret only: left there, it would clip all later painting, and
       elsewhere than the client area when the DC has its own viewport origin. */
    SaveLevel = NtGdiSaveDC(hdc);
    if (!SaveLevel)
    {
        UserReleaseDC(pWnd, hdc, FALSE);
        return;
    }

    IntGetClientRect(pWnd, &rcClient);
    NtGdiIntersectClipRect(hdc,
                           rcClient.left,
                           rcClient.top,
                           rcClient.right,
                           rcClient.bottom);

    if (CaretInfo->Bitmap)
    {
        if (!GreGetBitmapDimension(CaretInfo->Bitmap, &CaretInfo->Size))
        {
            ERR("Failed to get bitmap dimensions\n");
            goto cleanup;
        }

        hdcMem = NtGdiCreateCompatibleDC(hdc);
        if (hdcMem)
        {
            hbmOld = NtGdiSelectBitmap(hdcMem, CaretInfo->Bitmap);
            bDone = NtGdiBitBlt(hdc,
                                CaretInfo->Pos.x,
                                CaretInfo->Pos.y,
                                CaretInfo->Size.cx,
                                CaretInfo->Size.cy,
                                hdcMem,
                                0,
                                0,
                                SRCINVERT,
                                CLR_INVALID,
                                0);
            NtGdiSelectBitmap(hdcMem, hbmOld);
            GreDeleteObject(hdcMem);
        }
    }

    if (!bDone)
    {
        NtGdiPatBlt(hdc,
                    CaretInfo->Pos.x,
                    CaretInfo->Pos.y,
                    CaretInfo->Size.cx,
                    CaretInfo->Size.cy,
                    DSTINVERT);
    }

cleanup:
    NtGdiRestoreDC(hdc, SaveLevel);

    UserReleaseDC(pWnd, hdc, FALSE);
}

VOID
CALLBACK
CaretSystemTimerProc(HWND hwnd,
                     UINT uMsg,
                     UINT_PTR idEvent,
                     DWORD dwTime)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   PWND pWnd;

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;

   if (ThreadQueue->CaretInfo.hWnd != hwnd)
   {
      TRACE("Not the same caret window!\n");
      return;
   }

   if (hwnd)
   {
      pWnd = UserGetWindowObject(hwnd);
      if (!pWnd)
      {
         ERR("Caret System Timer Proc has invalid window handle! %p Id: %u\n", hwnd, idEvent);
         return;
      }
   }
   else
   {
      TRACE( "Windowless Caret Timer Running!\n" );
      return;
   }

   switch (idEvent)
   {
      case IDCARETTIMER:
      {
         if (!ThreadQueue->CaretInfo.Visible)
            return;
         ThreadQueue->CaretInfo.Showing = (ThreadQueue->CaretInfo.Showing ? 0 : 1);
         co_IntDrawCaret(pWnd, &ThreadQueue->CaretInfo);
      }
   }
   return;
}

/* Takes the blinking caret off the screen. TRUE when it was on it: the caller then sends EVENT_OBJECT_HIDE. */
static
BOOL FASTCALL
IntEraseCaret(PTHRDCARETINFO CaretInfo)
{
   PWND pWnd;
   if(CaretInfo->hWnd && CaretInfo->Visible && CaretInfo->Showing)
   {
      pWnd = ValidateHwndNoErr(CaretInfo->hWnd);
      CaretInfo->Showing = 0;

      co_IntDrawCaret(pWnd, CaretInfo);
      return TRUE;
   }
   return FALSE;
}

/* Sends a notification about the caret of a window. An in-context procedure runs in this thread with the user lock
   released: it can destroy the window, change the caret and give the thread another message queue. So the window is
   looked up by its handle here, and the caller uses neither a window nor a queue pointer it took before this call
   (it reads pti->MessageQueue again, or has nothing left to do). A window that is gone gets no notification. */
static
VOID FASTCALL
co_IntNotifyCaretEvent(DWORD Event, HWND hWnd)
{
   PWND pWnd = ValidateHwndNoErr(hWnd);

   if (pWnd)
   {
      IntNotifyWinEvent(Event, pWnd, OBJID_CARET, CHILDID_SELF, 0);
   }
}

/* Destroys the caret of the thread. FALSE when the thread has none (the user-mode call then reports
   ERROR_ACCESS_DENIED). The caret is taken off the screen and marked hidden first, then EVENT_OBJECT_HIDE is sent, so a
   procedure sees the caret already hidden; the procedure can destroy or replace it (a caret it creates does not survive:
   what the thread has when the notification returns is destroyed), so the queue is read again afterwards. */
BOOL FASTCALL
co_IntDestroyCaret(PTHREADINFO Win32Thread)
{
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND hWnd;
   BOOL bWasOnScreen;

   /* After the notification the queue is read again from the thread: only the current thread is known to be alive then */
   ASSERT(Win32Thread == PsGetCurrentThreadWin32Thread());
   ThreadQueue = Win32Thread->MessageQueue;

   if (!ThreadQueue)
      return FALSE;

   hWnd = ThreadQueue->CaretInfo.hWnd;
   if (!hWnd)
      return FALSE;

   bWasOnScreen = IntEraseCaret(&ThreadQueue->CaretInfo);
   ThreadQueue->CaretInfo.Visible = 0;
   ThreadQueue->CaretInfo.Showing = 0;
   if (bWasOnScreen)
   {
      co_IntNotifyCaretEvent(EVENT_OBJECT_HIDE, hWnd);

      /* The procedure can have destroyed or replaced the caret, and given the thread another queue */
      ThreadQueue = Win32Thread->MessageQueue;
      if (!ThreadQueue)
         return TRUE;
      hWnd = ThreadQueue->CaretInfo.hWnd;
      if (!hWnd)
         return TRUE;
      /* or shown it again */
      IntEraseCaret(&ThreadQueue->CaretInfo);
   }
   ThreadQueue->CaretInfo.Bitmap = (HBITMAP)0;
   ThreadQueue->CaretInfo.hWnd = (HWND)0;
   ThreadQueue->CaretInfo.Size.cx = ThreadQueue->CaretInfo.Size.cy = 0;
   ThreadQueue->CaretInfo.Showing = 0;
   ThreadQueue->CaretInfo.Visible = 0;
   ThreadQueue->CaretInfo.cHide = 0;
   ThreadQueue->CaretInfo.cHideSys = 0;
   co_IntNotifyCaretEvent(EVENT_OBJECT_DESTROY, hWnd);
   return TRUE;
}

BOOL FASTCALL
IntSetCaretBlinkTime(UINT uMSeconds)
{
    /* Don't save the new value to the registry! */
    ASSERT(gpsi);
    gpsi->dtCaretBlink = uMSeconds;
    return TRUE;
}

/* Moves the caret. The caret is taken off the screen and drawn at the new place; the only notification is
   EVENT_OBJECT_LOCATIONCHANGE, sent last (no hide event is sent for a move). FALSE when the thread has no caret (the
   user-mode call then reports ERROR_ACCESS_DENIED). */
BOOL FASTCALL
co_IntSetCaretPos(int X, int Y)
{
   PTHREADINFO pti;
   PWND pWnd;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND hWnd;

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   hWnd = ThreadQueue->CaretInfo.hWnd;

   if(hWnd)
   {
      if(ThreadQueue->CaretInfo.Pos.x != X || ThreadQueue->CaretInfo.Pos.y != Y)
      {
         IntEraseCaret(&ThreadQueue->CaretInfo);
         ThreadQueue->CaretInfo.Pos.x = X;
         ThreadQueue->CaretInfo.Pos.y = Y;
         if (ThreadQueue->CaretInfo.Visible)
         {
            pWnd = ValidateHwndNoErr(hWnd);
            ThreadQueue->CaretInfo.Showing = 1;
            co_IntDrawCaret(pWnd, &ThreadQueue->CaretInfo);
            IntSetTimer(pWnd, IDCARETTIMER, gpsi->dtCaretBlink, CaretSystemTimerProc, TMRF_SYSTEM);
         }

         /* Last: the procedure of an in-context hook runs with the user lock released */
         co_IntNotifyCaretEvent(EVENT_OBJECT_LOCATIONCHANGE, hWnd);
      }
      return TRUE;
   }

   return FALSE;
}

/* A caret is hidden until the HideCaret and ShowCaret calls balance: CreateCaret starts the count at 1, HideCaret adds 1,
   ShowCaret subtracts 1 down to 0, and the caret is shown when the count is 0. The system hides the caret around painting,
   scrolling and menus with a count of its own (cHideSys) that only its own show undoes, so a caret the application has not
   shown is never made visible by the system. */
static
BOOL FASTCALL
co_IntHideCaretCount(PWND Window OPTIONAL, BOOL bSystem)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   PTHRDCARETINFO CaretInfo;

   if (Window) ASSERT_REFS_CO(Window);

   /* The last error is the user-mode caller's: the hide and show the system does around painting, scrolling and menus
      (a window that does not own the caret, a thread without one) leave it alone */
   if(Window && Window->head.pti->pEThread != PsGetCurrentThread())
   {
      if (!bSystem)
         EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   CaretInfo = &ThreadQueue->CaretInfo;

   if(Window && CaretInfo->hWnd != UserHMGetHandle(Window))
   {
      if (!bSystem)
         EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   /* No caret: nothing to count, and the call fails. The system hide also reports that it counted nothing, so that
      nobody gives back a hide that is not theirs */
   if (!CaretInfo->hWnd)
   {
      if (!bSystem)
         EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   if (bSystem)
   {
      if (CaretInfo->cHideSys < MAXLONG)
         CaretInfo->cHideSys++;
   }
   else if (CaretInfo->cHide < MAXLONG)
   {
      CaretInfo->cHide++;
   }

   if(CaretInfo->Visible)
   {
      /* The caret's window may be gone: look it up without touching the last error (the callers include
         TrackPopupMenu). */
      HWND hWnd = CaretInfo->hWnd;
      PWND pwnd = ValidateHwndNoErr(hWnd);
      BOOL bWasOnScreen;

      IntKillTimer(pwnd, IDCARETTIMER, TRUE);

      /* The caret is hidden first and the notification is the last thing done: its procedure runs with the
         user lock released and can change the caret and the queue. HideCaret reports the hide of a visible caret
         whether the blink has it on or off the screen at that moment; the hide of the system only when it was on it */
      bWasOnScreen = IntEraseCaret(CaretInfo);
      CaretInfo->Visible = 0;
      CaretInfo->Showing = 0;
      if (bWasOnScreen || !bSystem)
      {
         co_IntNotifyCaretEvent(EVENT_OBJECT_HIDE, hWnd);
      }
   }

   return TRUE;
}

static
BOOL FASTCALL
co_IntShowCaretCount(PWND Window OPTIONAL, BOOL bSystem)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   PTHRDCARETINFO CaretInfo;
   PWND pWnd = NULL;

   if (Window) ASSERT_REFS_CO(Window);

   if(Window && Window->head.pti->pEThread != PsGetCurrentThread())
   {
      if (!bSystem)
         EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   CaretInfo = &ThreadQueue->CaretInfo;

   if(Window && CaretInfo->hWnd != UserHMGetHandle(Window))
   {
      if (!bSystem)
         EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   /* No caret: ShowCaret fails; the show of the system has nothing to undo and succeeds */
   if (!CaretInfo->hWnd)
   {
      if (bSystem)
         return TRUE;
      EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }

   if (bSystem)
   {
      /* Only a hide the system did is undone by the system */
      if (CaretInfo->cHideSys <= 0)
         return TRUE;
      CaretInfo->cHideSys--;
   }
   else if (CaretInfo->cHide > 0)
   {
      CaretInfo->cHide--;
   }

   if (!CaretInfo->Visible && CaretInfo->cHide == 0 && CaretInfo->cHideSys == 0)
   {
      HWND hWnd = CaretInfo->hWnd;
      BOOL bDrawn = FALSE;

      CaretInfo->Visible = 1;
      pWnd = ValidateHwndNoErr(hWnd);
      /* The caret is drawn at once and blinks from here. BeginPaint hides it and EndPaint shows it again: it is
         back when the paint ends, not one blink period later */
      if (pWnd && !CaretInfo->Showing)
      {
          CaretInfo->Showing = 1;
          co_IntDrawCaret(pWnd, CaretInfo);
          bDrawn = TRUE;
      }
      if ((INT)gpsi->dtCaretBlink > 0)
      {
          IntSetTimer(pWnd, IDCARETTIMER, gpsi->dtCaretBlink, CaretSystemTimerProc, TMRF_SYSTEM);
      }
      /* The notification is the last thing done: its procedure runs with the user lock released and can destroy
         the window, change the caret and give the thread another queue */
      if (bDrawn)
      {
         co_IntNotifyCaretEvent(EVENT_OBJECT_SHOW, hWnd);
      }
   }
   return TRUE;
}

/* The system hides the caret around painting, scrolling and menus. The result is TRUE when a hide was counted */
BOOL FASTCALL co_UserHideCaret(PWND Window OPTIONAL)
{
   return co_IntHideCaretCount(Window, TRUE);
}

BOOL FASTCALL co_UserShowCaret(PWND Window OPTIONAL)
{
   return co_IntShowCaretCount(Window, TRUE);
}

/* SYSCALLS *****************************************************************/

BOOL
APIENTRY
NtUserCreateCaret(
   HWND hWnd,
   HBITMAP hBitmap,
   int nWidth,
   int nHeight)
{
   PWND Window;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND hWndOld;
   BOOL bWasOnScreen;
   BOOL Ret = FALSE;

   TRACE("Enter NtUserCreateCaret\n");
   UserEnterExclusive();

   if(!(Window = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return FALSE
   }

   if(Window->head.pti->pEThread != PsGetCurrentThread())
   {
      EngSetLastError(ERROR_ACCESS_DENIED);
      goto Exit; // Return FALSE
   }

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;

   /* The caret the thread had is taken off the screen, the new one is put in its place, and only then are the old
      caret's notifications sent: a procedure sees the new caret, hidden. After the first notification nothing is
      taken from ThreadQueue or Window: the procedure can destroy the window, change the caret and give the thread
      another queue */
   hWndOld = ThreadQueue->CaretInfo.hWnd;
   if (ThreadQueue->CaretInfo.Visible)
   {
      IntKillTimer(Window, IDCARETTIMER, TRUE);
   }
   bWasOnScreen = IntEraseCaret(&ThreadQueue->CaretInfo);

   ThreadQueue->CaretInfo.hWnd = hWnd;
   if(hBitmap)
   {
      ThreadQueue->CaretInfo.Bitmap = hBitmap;
      ThreadQueue->CaretInfo.Size.cx = ThreadQueue->CaretInfo.Size.cy = 0;
   }
   else
   {
      if (nWidth == 0)
      {
          nWidth = UserGetSystemMetrics(SM_CXBORDER);
      }
      if (nHeight == 0)
      {
          nHeight = UserGetSystemMetrics(SM_CYBORDER);
      }
      ThreadQueue->CaretInfo.Bitmap = (HBITMAP)0;
      ThreadQueue->CaretInfo.Size.cx = nWidth;
      ThreadQueue->CaretInfo.Size.cy = nHeight;
   }
   ThreadQueue->CaretInfo.Visible = 0;
   ThreadQueue->CaretInfo.Showing = 0;
   /* The caret stays hidden until the application calls ShowCaret */
   ThreadQueue->CaretInfo.cHide = 1;
   ThreadQueue->CaretInfo.cHideSys = 0;

   Ret = TRUE;

   /* Last: the procedures of in-context hooks run with the user lock released. The caret that was replaced is
      reported hidden when it was on the screen and destroyed when it belonged to another window (a caret of the same
      window is replaced without a destroy event), then the new one is reported created */
   if (hWndOld)
   {
      if (bWasOnScreen)
         co_IntNotifyCaretEvent(EVENT_OBJECT_HIDE, hWndOld);
      if (hWndOld != hWnd)
         co_IntNotifyCaretEvent(EVENT_OBJECT_DESTROY, hWndOld);
   }
   co_IntNotifyCaretEvent(EVENT_OBJECT_CREATE, hWnd);

Exit:
   TRACE("Leave NtUserCreateCaret, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

UINT
APIENTRY
NtUserGetCaretBlinkTime(VOID)
{
    UINT ret;

    UserEnterShared();

    ASSERT(gpsi);
    ret = gpsi->dtCaretBlink;

    UserLeave();

    return ret;
}

BOOL
APIENTRY
NtUserGetCaretPos(
   LPPOINT lpPoint)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   NTSTATUS Status;
   BOOL Ret = TRUE;

   TRACE("Enter NtUserGetCaretPos\n");
   UserEnterShared();

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;

   Status = MmCopyToCaller(lpPoint, &ThreadQueue->CaretInfo.Pos, sizeof(POINT));
   if(!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      Ret = FALSE;
   }

   TRACE("Leave NtUserGetCaretPos, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

BOOL
APIENTRY
NtUserShowCaret(HWND hWnd OPTIONAL)
{
   PWND Window = NULL;
   USER_REFERENCE_ENTRY Ref;
   BOOL ret = FALSE;

   TRACE("Enter NtUserShowCaret\n");
   UserEnterExclusive();

   if(hWnd && !(Window = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return FALSE
   }

   if (Window) UserRefObjectCo(Window, &Ref);

   ret = co_IntShowCaretCount(Window, FALSE);

   if (Window) UserDerefObjectCo(Window);

Exit:
   TRACE("Leave NtUserShowCaret, ret=%i\n", ret);
   UserLeave();
   return ret;
}

BOOL
APIENTRY
NtUserHideCaret(HWND hWnd OPTIONAL)
{
   PWND Window = NULL;
   USER_REFERENCE_ENTRY Ref;
   BOOL ret = FALSE;

   TRACE("Enter NtUserHideCaret\n");
   UserEnterExclusive();

   if(hWnd && !(Window = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return FALSE
   }

   if (Window) UserRefObjectCo(Window, &Ref);

   ret = co_IntHideCaretCount(Window, FALSE);

   if (Window) UserDerefObjectCo(Window);

Exit:
   TRACE("Leave NtUserHideCaret, ret=%i\n", ret);
   UserLeave();
   return ret;
}

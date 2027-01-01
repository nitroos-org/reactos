/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Focus functions
 * FILE:             win32ss/user/ntuser/focus.c
 * PROGRAMER:        ReactOS Team
 */

#include <win32k.h>
#include <immdev.h>
DBG_DEFAULT_CHANNEL(UserFocus);

PUSER_MESSAGE_QUEUE gpqForeground = NULL;
PUSER_MESSAGE_QUEUE gpqForegroundPrev = NULL;
/* The window that got the foreground last, and the one that had it before. Handles: both windows can be gone. */
static HWND ghwndForegroundLast = NULL;
static HWND ghwndForegroundBefore = NULL;
/* The active window that is getting the messages of its deactivation because another window of its queue is being activated */
static HWND ghwndBeingDeactivated = NULL;
PTHREADINFO gptiForeground = NULL;
PPROCESSINFO gppiLockSFW = NULL;
ULONG guSFWLockCount = 0; // Rule #8, No menus are active. So should be zero.
PTHREADINFO ptiLastInput = NULL;
HWND ghwndOldFullscreen = NULL;

/* The process that currently runs with the foreground scheduling mode (referenced) */
static PEPROCESS gpepForegroundProcess = NULL;

/*
 * Foreground priority class: the process that owns the foreground window runs with
 * PsProcessPriorityForeground (longer quantum, foreground wake boost, Win32PrioritySeparation),
 * the previous one goes back to background. NULL ptiNew clears it (process exit).
 * Processes that own no interactive windows of their own are skipped: the system process, and
 * CSRSS, which owns the console windows (CONSRV switches the console's client processes itself
 * when the console window gains or loses focus).
 */
VOID FASTCALL
IntSetForegroundProcess(PTHREADINFO ptiNew)
{
    PEPROCESS NewProcess = NULL, OldProcess;

    if (ptiNew && ptiNew->ppi &&
        !(ptiNew->TIF_flags & (TIF_INCLEANUP | TIF_SYSTEMTHREAD)) &&
        !(ptiNew->ppi->W32PF_flags & W32PF_TERMINATED))
    {
        NewProcess = ptiNew->ppi->peProcess;
        if (NewProcess == gpepCSRSS || NewProcess == PsInitialSystemProcess)
            NewProcess = NULL;
    }

    if (NewProcess == gpepForegroundProcess)
        return;

    OldProcess = gpepForegroundProcess;
    gpepForegroundProcess = NewProcess;

    if (OldProcess)
    {
        PsSetProcessPriorityByClass(OldProcess, PsProcessPriorityBackground);
        ObDereferenceObject(OldProcess);
    }
    if (NewProcess)
    {
        ObReferenceObject(NewProcess);
        PsSetProcessPriorityByClass(NewProcess, PsProcessPriorityForeground);
    }
}

/*
 * NtUserSwitchDesktop: the global foreground (gpqForeground, gptiForeground: keyboard, Alt-Tab,
 * GetForegroundWindow, hot keys, the foreground rules of SetForegroundWindow) becomes the
 * foreground of the new input desktop, the one it had when it was last switched away from. The
 * desktop left keeps its own foreground queue, it is just no longer the global one: switched to
 * again, its foreground window is the foreground window again.
 */
VOID FASTCALL
IntForegroundFollowsInputDesktop(VOID)
{
    PDESKTOP pdesk = IntGetActiveDesktop();
    PUSER_MESSAGE_QUEUE pumq = pdesk ? pdesk->ActiveMessageQueue : NULL;
    PTHREADINFO pti = NULL;

    if (pumq)
    {
        if (pumq->spwndActive && !(pumq->spwndActive->state & WNDS_DESTROYED))
            pti = pumq->spwndActive->head.pti;
        else
            pti = pumq->ptiKeyboard;

        if (pti && (pti->MessageQueue != pumq || (pti->TIF_flags & TIF_INCLEANUP) ||
                    (pti->rpdesk != pdesk && pti != gptiDesktopThread)))
            pti = NULL;
    }

    gpqForeground = pumq;
    gptiForeground = pti;
    IntSetForegroundProcess(pti);
}

VOID FASTCALL
IntForegroundProcessExit(PEPROCESS Process)
{
    if (Process == gpepForegroundProcess)
        IntSetForegroundProcess(NULL);
}

/*
 * Check locking of a process or one or more menus are active.
 */
BOOL FASTCALL
IsFGLocked(VOID)
{
    PTHREADINFO ptiCurrent;

    if (gppiLockSFW || guSFWLockCount)
        return TRUE;

    /* While the foreground thread tracks a menu, a thread of another process does not become the foreground
     * thread: its window is active in its own queue, and the menu goes on until it ends itself (measured on
     * Windows with two processes: the second one was not the foreground window and its menu, and the menu of
     * the first, ended at their own EndMenu). The state belongs to the thread, so it vanishes with it. */
    ptiCurrent = PsGetCurrentThreadWin32Thread();
    if (gptiForeground && ptiCurrent && gptiForeground->ppi != ptiCurrent->ppi &&
        !(gptiForeground->TIF_flags & TIF_INCLEANUP) && gptiForeground->fMenuInsideLoop)
        return TRUE;

    return FALSE;
}

/*
 * Get capture window via foreground Queue.
 */
HWND FASTCALL
IntGetCaptureWindow(VOID)
{
    PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
    if (!ForegroundQueue)
        return NULL;
    return (ForegroundQueue->spwndCapture ? UserHMGetHandle(ForegroundQueue->spwndCapture) : NULL);
}

HWND FASTCALL
IntGetThreadFocusWindow(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PUSER_MESSAGE_QUEUE ThreadQueue = pti->MessageQueue;
    if (!ThreadQueue)
        return NULL;
    return (ThreadQueue->spwndFocus ? UserHMGetHandle(ThreadQueue->spwndFocus) : NULL);
}

BOOL FASTCALL IntIsWindowFullscreen(PWND Window)
{
    RECTL rclAnd, rclMonitor, rclWindow;
    PMONITOR pMonitor;

    if (!Window || !(Window->style & WS_VISIBLE) || (Window->style & WS_CHILD) ||
        !IntGetWindowRect(Window, &rclWindow))
    {
        return FALSE;
    }

    pMonitor = UserGetPrimaryMonitor();
    if (!pMonitor)
    {
        RECTL_vSetRect(&rclMonitor, 0, 0,
                       UserGetSystemMetrics(SM_CXSCREEN), UserGetSystemMetrics(SM_CYSCREEN));
    }
    else
    {
        rclMonitor = *(LPRECTL)&pMonitor->rcMonitor;
    }

    RECTL_bIntersectRect(&rclAnd, &rclMonitor, &rclWindow);
    return RtlEqualMemory(&rclAnd, &rclMonitor, sizeof(RECTL));
}

BOOL FASTCALL IntCheckFullscreen(PWND Window)
{
    HWND hWnd;

    if (ghwndOldFullscreen && !IntIsWindowFullscreen(ValidateHwndNoErr(ghwndOldFullscreen)))
        ghwndOldFullscreen = NULL;

    if (!IntIsWindowFullscreen(Window))
        return FALSE;

    hWnd = UserHMGetHandle(Window);
    if (ghwndOldFullscreen != hWnd)
    {
        co_IntShellHookNotify(HSHELL_RUDEAPPACTIVATED, (WPARAM)hWnd, TRUE);
        ghwndOldFullscreen = hWnd;
    }
    return TRUE;
}

VOID FASTCALL
UpdateShellHook(PWND Window)
{
   if (IntCheckFullscreen(Window))
       return;

   if ( UserIsDesktopWindow(Window->spwndParent) && /* top-level on its own desktop */
       (!(Window->ExStyle & WS_EX_TOOLWINDOW) ||
         (Window->ExStyle & WS_EX_APPWINDOW)))
   {
       // FIXME lParam; The value is TRUE if the window is in full-screen mode, or FALSE otherwise.
       co_IntShellHookNotify(HSHELL_WINDOWACTIVATED, (WPARAM) UserHMGetHandle(Window), FALSE);
   }
   else
   {
       co_IntShellHookNotify(HSHELL_WINDOWACTIVATED, 0, FALSE);
   }
}

BOOL FASTCALL
co_IntSendDeactivateMessages(HWND hWndPrev, HWND hWnd, BOOL Clear)
{
   USER_REFERENCE_ENTRY RefPrev;
   PWND WndPrev;
   BOOL Ret = TRUE;
   LPARAM lParam = hWnd ? (LPARAM)hWnd : 0;

   if (hWndPrev && (WndPrev = ValidateHwndNoErr(hWndPrev)))
   {
      UserRefObjectCo(WndPrev, &RefPrev);

      if (co_IntSendMessage(hWndPrev, WM_NCACTIVATE, FALSE, lParam))
      {
         co_IntSendMessage(hWndPrev, WM_ACTIVATE,
                    MAKEWPARAM(WA_INACTIVE, (WndPrev->style & WS_MINIMIZE) != 0),
                    (LPARAM)hWnd);

         if (WndPrev && Clear)
            WndPrev->state &= ~(WNDS_ACTIVEFRAME|WNDS_HASCAPTION);
      }
      else
      {
         ERR("Application is keeping itself Active to prevent the change!\n");
         Ret = FALSE;
      }

      UserDerefObjectCo(WndPrev);
   }
   return Ret;
}

VOID IntFocusSetInputContext(PWND pWnd, BOOL bActivate, BOOL bCallback)
{
    PTHREADINFO pti;
    PWND pImeWnd;
    USER_REFERENCE_ENTRY Ref;
    HWND hImeWnd;
    WPARAM wParam;
    LPARAM lParam;

    if (!pWnd || !pWnd->pcls || IS_WND_IMELIKE(pWnd))
        return;

    pti = pWnd->head.pti;
    if (!pti || (pti->TIF_flags & TIF_INCLEANUP))
        return;

    pImeWnd = pti->spwndDefaultIme;
    if (!pImeWnd)
        return;

    UserRefObjectCo(pImeWnd, &Ref);

    hImeWnd = UserHMGetHandle(pImeWnd);
    wParam = (bActivate ? IMS_IMEACTIVATE : IMS_IMEDEACTIVATE);
    lParam = (LPARAM)UserHMGetHandle(pWnd);

    if (bCallback)
        co_IntSendMessageWithCallBack(hImeWnd, WM_IME_SYSTEM, wParam, lParam, NULL, 0, NULL);
    else
        co_IntSendMessage(hImeWnd, WM_IME_SYSTEM, wParam, lParam);

    UserDerefObjectCo(pImeWnd);
}

/*
 * The THREADINFO of a thread of another window, found again after callbacks during which that thread can end
 * and its THREADINFO be freed: it is used again only while it is still on the thread list of a process (a
 * THREADINFO leaves it in its thread's exit cleanup, after TIF_INCLEANUP is set, and is freed only after
 * that), for the same thread id. NULL otherwise. (Not held with IntReferenceThreadInfo across the callbacks:
 * when the running thread is terminated inside one of them, it never comes back to give the reference back,
 * and the THREADINFO would never be freed.)
 */
static PTHREADINFO FASTCALL
IntFindThreadInfoAgain(_In_opt_ PTHREADINFO pti, _In_ HANDLE Tid)
{
   PPROCESSINFO ppi;
   PTHREADINFO ptiNode;

   if (!pti || !Tid)
      return NULL;
   for (ppi = gppiList; ppi; ppi = ppi->ppiNext)
   {
      for (ptiNode = ppi->ptiList; ptiNode; ptiNode = ptiNode->ptiSibling)
      {
         if (ptiNode == pti)
            return (PsGetThreadId(pti->pEThread) == Tid) ? pti : NULL;
      }
   }
   return NULL;
}

static VOID
IntNoteForegroundWindow(_In_ PWND Wnd)
{
   HWND hWnd = UserHMGetHandle(Wnd);

   if (hWnd == ghwndForegroundLast) return;
   ghwndForegroundBefore = ghwndForegroundLast;
   ghwndForegroundLast = hWnd;
}

/*
 * The window that had the foreground before Wnd got it, if it can take it back when Wnd goes away: it is a window of the same
 * desktop, of any process, visible, enabled and not minimized. Not the taskbar and not the window of the desktop icons.
 * A window that goes away while it is being deactivated leaves that to the z-order.
 */
PWND FASTCALL
IntGetForegroundBefore(_In_ PWND Wnd)
{
   PWND WndBefore;

   if (UserHMGetHandle(Wnd) != ghwndForegroundLast || !ghwndForegroundBefore) return NULL;
   if (UserHMGetHandle(Wnd) == ghwndBeingDeactivated) return NULL;

   WndBefore = ValidateHwndNoJob(ghwndForegroundBefore);
   if (!WndBefore || WndBefore == Wnd || (WndBefore->state & WNDS_DESTROYED) || WndBefore->head.rpdesk != Wnd->head.rpdesk ||
       (WndBefore->style & (WS_VISIBLE | WS_DISABLED | WS_MINIMIZE)) != WS_VISIBLE ||
       (WndBefore->style & (WS_POPUP | WS_CHILD)) == WS_CHILD ||
       (WndBefore->ExStyle & WS_EX_NOACTIVATE) || IntIsShellBarOrDesktop(WndBefore))
   {
      return NULL;
   }
   return WndBefore;
}

//
// Deactivating the foreground message queue.
//
// Release Active, Capture and Focus Windows associated with this message queue.
//
BOOL FASTCALL
IntDeactivateWindow(PTHREADINFO pti, HANDLE tid)
{
   USER_REFERENCE_ENTRY Ref;
   PTHREADINFO ptiPrev;
   HANDLE TidPrev;
   PWND pwndPrev;
   BOOL InAAPM = FALSE;
   PTHREADINFO ptiCurrent = PsGetCurrentThreadWin32Thread();

   if ( !pti->MessageQueue->spwndActive )
   {
      TRACE("IDAW E : Nothing to do, Active is NULL! pti 0x%p tid 0x%p\n",pti,tid);
      return TRUE;
   }

   TRACE("IDAW : pti 0x%p tid 0x%p\n",pti,tid);

   if (ptiCurrent != pti)
   {
      IntReferenceThreadInfo(pti);
      IntReferenceThreadInfo(ptiCurrent);
   }

   if (!(pti->TIF_flags & TIF_INACTIVATEAPPMSG) )
   {
      pti->TIF_flags |= TIF_INACTIVATEAPPMSG;
      InAAPM = TRUE;
   }

   //
   // Check for Capture and release it.
   //
   if ( pti->MessageQueue->spwndCapture )
   {
      MSG msg;
      PWND pwndCapture = pti->MessageQueue->spwndCapture;

      UserRefObjectCo(pwndCapture, &Ref);
      co_IntSendMessage(UserHMGetHandle(pwndCapture), WM_CANCELMODE, 0, 0);
      UserDerefObjectCo(pwndCapture);

      /* Generate mouse move message */
      msg.message = WM_MOUSEMOVE;
      msg.wParam = UserGetMouseButtonsState();
      msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
      msg.pt = gpsi->ptCursor;
      /* A move the system makes up: no low-level hook sees it (it is not input) */
      co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);
   }

   //
   // Check for Active and release it.
   //
   if ( pti->MessageQueue->spwndActive )
   {
      pwndPrev = pti->MessageQueue->spwndActive;
      ptiPrev = pwndPrev->head.pti;

      /* The window can belong to another thread of the queue, which can end during the messages below */
      TidPrev = PsGetThreadId(ptiPrev->pEThread);

      if (!co_IntSendDeactivateMessages(UserHMGetHandle(pwndPrev), 0, TRUE))
      {
         if (InAAPM) pti->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
         if (ptiCurrent != pti)
         {
            IntDereferenceThreadInfo(pti);
            IntDereferenceThreadInfo(ptiCurrent);
         }
         return FALSE;
      }

      if ( pti->MessageQueue->spwndActive == pwndPrev )
      {
          pti->MessageQueue->spwndActivePrev = pwndPrev;
          pti->MessageQueue->spwndActive     = NULL;
      }

      ptiPrev = IntFindThreadInfoAgain(ptiPrev, TidPrev);
      if (ptiPrev && (ptiPrev->TIF_flags & TIF_INCLEANUP)) ptiPrev = NULL;
   }
   else
   {
      ptiPrev = pti;
      pwndPrev = (PWND)-1; // Avoid zero Active window.
   }

   if ( ptiPrev )
   {
      HANDLE OldTID = PsGetThreadId(ptiPrev->pEThread);
      PWND cWindow;
      HWND *List, *phWnd;
      USER_HELD_POOL_ENTRY HeldList;

      /* The windows of ptiPrev are on ptiPrev's desktop */
      cWindow = ptiPrev->rpdesk ? IntGetThreadDesktopWindow(ptiPrev) : NULL;
      List = cWindow ? IntWinListChildren(cWindow) : NULL;
      if ( List )
      {
         /* Held across WM_ACTIVATEAPP: the thread can end inside it */
         UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
         if ( OldTID )
         {
            for (phWnd = List; *phWnd; ++phWnd)
            {
               cWindow = ValidateHwndNoErr(*phWnd);
               if ( cWindow && cWindow->head.pti == ptiPrev )
               { // FALSE if the window is being deactivated,
                 // ThreadId that owns the window being activated.
                 //ERR("IDW : WM_ACTIVATEAPP(0) hwnd %p tid Old %p New %p\n",UserHMGetHandle(cWindow),OldTID,tid);
                 UserRefObjectCo(cWindow, &Ref);
                 co_IntSendMessage(*phWnd, WM_ACTIVATEAPP, FALSE, (LPARAM)tid);
                 UserDerefObjectCo(cWindow);
               }
            }
         }
         UserFreePoolCo(&HeldList);
      }
   }

   //
   // Now check for a change (Bounce), if Active same as previous window, release it too.
   //
   if ( pti->MessageQueue->spwndActive == pwndPrev )
   {
      if (!co_IntSendDeactivateMessages(UserHMGetHandle(pwndPrev), 0, FALSE))
      {
         if (InAAPM) pti->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
         if (ptiCurrent != pti)
         {
            IntDereferenceThreadInfo(pti);
            IntDereferenceThreadInfo(ptiCurrent);
         }
         return FALSE;
      }

      if ( pti->MessageQueue->spwndActive == pwndPrev )
      {
          pti->MessageQueue->spwndActivePrev = pwndPrev;
          pti->MessageQueue->spwndActive     = NULL;
      }
   }

   //
   // Check for Focus and release it.
   //
   if ( pti->MessageQueue->spwndFocus )
   {
      PWND pwndFocus = pti->MessageQueue->spwndFocus;

      //
      // Fix win.c:test_SetForegroundWindow:SetActiveWindow(0)!
      //
      pti->MessageQueue->spwndFocus = NULL; // Null out Focus.

      UserRefObjectCo(pwndFocus, &Ref);
      co_IntSendMessage(UserHMGetHandle(pwndFocus), WM_KILLFOCUS, 0, 0);
      if (IS_IMM_MODE())
      {
         IntFocusSetInputContext(pwndFocus, FALSE, FALSE);
      }
      UserDerefObjectCo(pwndFocus);
   }

   /* Check for keyboard modifiers and release them (CORE-14768) */
   MsqReleaseModifierKeys(pti->MessageQueue);

   if (InAAPM) pti->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
   if (ptiCurrent != pti)
   {
      IntDereferenceThreadInfo(pti);
      IntDereferenceThreadInfo(ptiCurrent);
   }
   return TRUE;
}

//
// Activating another threads foreground window after a switch.
//
VOID FASTCALL
IntActivateWindow(PWND Wnd, PTHREADINFO pti, HANDLE tid, DWORD Type)
{
   USER_REFERENCE_ENTRY Ref;
   PUSER_MESSAGE_QUEUE pmq = pti->MessageQueue;

   if (Wnd)
   {
      Wnd = VerifyWnd(Wnd);

      if (!Wnd) return;

      UserRefObjectCo(Wnd, &Ref);

      if (!gpqForeground)
      {
          // No foreground queue set.
          co_IntSetForegroundMessageQueue( Wnd, pti, (BOOL)Type, 0);
      }
      else
      {
          // Same Active and Wnd.
          if ( pmq->spwndActive == Wnd )
          {
              WPARAM wParam = (Wnd->head.pti->MessageQueue == gpqForeground);

              co_IntSendMessage( UserHMGetHandle(Wnd), WM_NCACTIVATE, wParam, 0);

              if (wParam)
              {
                  UpdateShellHook(Wnd);

                  co_WinPosSetWindowPos(Wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);
              }
          }
          else // Not the same, set the active Wnd.
          {
              co_IntSetActiveWindow(Wnd,(BOOL)Type,TRUE,TRUE);
          }
      }
      UserDerefObjectCo(Wnd);
   }
   else // Handle no Wnd!
   {
      if ( tid &&                  // TID,
           pmq->spwndActive &&     // Active WND not zero,
           gpqForeground == pmq )  // Same message queues.
      {
           Wnd = pmq->spwndActive; // Use active window from current queue.

           UserRefObjectCo(Wnd, &Ref);

           co_IntSendMessage( UserHMGetHandle(Wnd), WM_NCACTIVATE, TRUE, 0);

           UpdateShellHook(Wnd);

           co_WinPosSetWindowPos(Wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);

           UserDerefObjectCo(Wnd);
      }
      else if (gpqForeground != pmq)
      {
           // Not the same message queue so clear flags for foreground switching.
           pti->TIF_flags &= ~TIF_ALLOWFOREGROUNDACTIVATE;
           pti->ppi->W32PF_flags &= ~W32PF_ALLOWFOREGROUNDACTIVATE;
      }
   }
}

BOOL FASTCALL
co_IntMakeWindowActive(PWND Window)
{
   PWND spwndOwner;
   if (VerifyWnd(Window))
   {  // Set last active for window and it's owner.
      spwndOwner = Window;
      while (spwndOwner->spwndOwner)
      {
         spwndOwner = spwndOwner->spwndOwner;
      }
      WndSetLastActive(spwndOwner, Window);
      return TRUE;
   }
   ERR("MakeWindowActive Failed!\n");
   return FALSE;
}

BOOL FASTCALL
co_IntSendActivateMessages(PWND WindowPrev, PWND Window, BOOL MouseActivate, BOOL Async)
{
   USER_REFERENCE_ENTRY Ref, RefPrev, RefCall;
   HANDLE OldTID, NewTID;
   PTHREADINFO pti, ptiOld, ptiNew;
   HWND hWndPrev;
   BOOL InAAPM = FALSE;

   //ERR("SendActivateMessages\n");

   pti = PsGetCurrentThreadWin32Thread();

   /* WM_ACTIVATE still passes the handle of the previous window after the reference on it is given
      back below, when it can be freed */
   hWndPrev = WindowPrev ? UserHMGetHandle(WindowPrev) : NULL;

   if (Window)
   {
      UserRefObjectCo(Window, &Ref);

      if (WindowPrev) UserRefObjectCo(WindowPrev, &RefPrev);

      pti->MessageQueue->QF_flags &= ~QF_EVENTDEACTIVATEREMOVED;

      /* Send palette messages */
      if (gpsi->PUSIFlags & PUSIF_PALETTEDISPLAY &&
          //co_IntPostOrSendMessage(UserHMGetHandle(Window), WM_QUERYNEWPALETTE, 0, 0))
          co_IntSendMessage(UserHMGetHandle(Window), WM_QUERYNEWPALETTE, 0, 0))
      {
         UserSendNotifyMessage( HWND_BROADCAST,
                                WM_PALETTEISCHANGING,
                               (WPARAM)UserHMGetHandle(Window),
                                0);
      }
      //// Fixes CORE-6434.
      if (!(Window->style & WS_CHILD))
      {
         PWND pwndTemp = co_GetDesktopWindow(Window)->spwndChild;

         while (pwndTemp && !(pwndTemp->style & WS_VISIBLE)) pwndTemp = pwndTemp->spwndNext;

         if (Window != pwndTemp || (WindowPrev && !IntIsWindowVisible(WindowPrev)))
         {
            if (!Async || pti->MessageQueue == gpqForeground)
            {
               UINT flags = SWP_NOSIZE | SWP_NOMOVE;
               if (Window == pwndTemp) flags |= SWP_NOACTIVATE;
               //ERR("co_IntSendActivateMessages SetWindowPos! Async %d pti Q == FGQ %d\n",Async,pti->MessageQueue == gpqForeground);
               co_WinPosSetWindowPos(Window, HWND_TOP, 0, 0, 0, 0, flags);
            }
         }
      }
      ////
      //// CORE-1161 and CORE-6651
      if (Window->spwndPrev)
      {
         HWND *phwndTopLevel, *phwndCurrent;
         PWND pwndCurrent, pwndDesktop;

         pwndDesktop = co_GetDesktopWindow(Window);//UserGetDesktopWindow();
         if (Window->spwndParent == pwndDesktop )
         {
            USER_HELD_POOL_ENTRY HeldTopLevel;

            phwndTopLevel = IntWinListChildren(pwndDesktop);
            /* Held across WM_WINDOWPOSCHANGING: the thread can end inside it */
            if (phwndTopLevel)
               UserHoldPoolCo(phwndTopLevel, USERTAG_WINDOWLIST, &HeldTopLevel);
            phwndCurrent = phwndTopLevel;
            while(phwndCurrent && *phwndCurrent)
            {
                pwndCurrent = UserGetWindowObject(*phwndCurrent);

                if (pwndCurrent && pwndCurrent->spwndOwner == Window )
                {
                    /* An owned window can belong to another thread, which can end (and destroy the
                       window) while it is sent WM_WINDOWPOSCHANGING: hold it for the whole call */
                    UserRefObjectCo(pwndCurrent, &RefCall);
                    co_WinPosSetWindowPos(pwndCurrent, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);
                    UserDerefObjectCo(pwndCurrent);
                }
                phwndCurrent++;
            }
            if (phwndTopLevel) UserFreePoolCo(&HeldTopLevel);
          }
      }
      ////
   }

   OldTID = WindowPrev ? IntGetWndThreadId(WindowPrev) : NULL;
   NewTID = Window ? IntGetWndThreadId(Window) : NULL;
   ptiOld = WindowPrev ? WindowPrev->head.pti : NULL;
   ptiNew = Window ? Window->head.pti : NULL;

   //ERR("SendActivateMessage Old -> %x, New -> %x\n", OldTID, NewTID);

   if (!(pti->TIF_flags & TIF_INACTIVATEAPPMSG) &&
        (OldTID != NewTID) )
   {
      PWND cWindow;
      HWND *List, *phWnd;
      USER_HELD_POOL_ENTRY HeldList;

      /* The windows of the activated and deactivated threads, on their (own) desktop */
      cWindow = co_GetDesktopWindow(Window ? Window : WindowPrev);
      List = cWindow ? IntWinListChildren(cWindow) : NULL;
      if ( List )
      {
         /* Held across WM_ACTIVATEAPP: the thread can end inside it */
         UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
         if ( OldTID )
         {
            ptiOld->TIF_flags |= TIF_INACTIVATEAPPMSG;
            // Note: Do not set pci flags, this does crash!
            for (phWnd = List; *phWnd; ++phWnd)
            {
               cWindow = ValidateHwndNoErr(*phWnd);
               if (cWindow && cWindow->head.pti == ptiOld)
               { // FALSE if the window is being deactivated,
                 // ThreadId that owns the window being activated.
                 //ERR("SAM : WM_ACTIVATEAPP(0) tid Old %p New %p\n",OldTID,NewTID);
                 UserRefObjectCo(cWindow, &RefCall);
                 co_IntSendMessage(*phWnd, WM_ACTIVATEAPP, FALSE, (LPARAM)NewTID);
                 UserDerefObjectCo(cWindow);
               }
            }
            ptiOld->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
         }
         if ( NewTID )
         {  //// Prevents a resource crash due to reentrance!
            InAAPM = TRUE;
            pti->TIF_flags |= TIF_INACTIVATEAPPMSG;
            ////
            for (phWnd = List; *phWnd; ++phWnd)
            {
               cWindow = ValidateHwndNoErr(*phWnd);
               if (cWindow && cWindow->head.pti == ptiNew)
               { // TRUE if the window is being activated,
                 // ThreadId that owns the window being deactivated.
                 //ERR("SAM : WM_ACTIVATEAPP(1) hwnd %p tid New %p Old %p\n",UserHMGetHandle(cWindow),NewTID,OldTID);
                 UserRefObjectCo(cWindow, &RefCall);
                 co_IntSendMessage(*phWnd, WM_ACTIVATEAPP, TRUE, (LPARAM)OldTID);
                 UserDerefObjectCo(cWindow);
               }
            }
         }
         UserFreePoolCo(&HeldList);
      }
   }

   if (Window)
   {
      if (WindowPrev)
         UserDerefObjectCo(WindowPrev); // Now allow the previous window to die.

      if (Window->state & WNDS_ACTIVEFRAME)
      {  // If already active frame do not allow NCPaint.
         //ERR("SendActivateMessage Is Active Frame!\n");
         Window->state |= WNDS_NONCPAINT;
      }

      if (Window->style & WS_MINIMIZE)
      {
         TRACE("Widow was minimized\n");
      }

      co_IntMakeWindowActive(Window);

      co_IntSendMessage( UserHMGetHandle(Window),
                         WM_NCACTIVATE,
                        (WPARAM)(Window == (gpqForeground ? gpqForeground->spwndActive : NULL)),
                         0);

      co_IntSendMessage( UserHMGetHandle(Window),
                         WM_ACTIVATE,
                         MAKEWPARAM(MouseActivate ? WA_CLICKACTIVE : WA_ACTIVE, (Window->style & WS_MINIMIZE) != 0),
                        (LPARAM)hWndPrev);

      if (Window->style & WS_VISIBLE)
         UpdateShellHook(Window);

      Window->state &= ~WNDS_NONCPAINT;

      UserDerefObjectCo(Window);
   }
   return InAAPM;
}

VOID FASTCALL
IntSendFocusMessages( PTHREADINFO pti, PWND pWnd)
{
   PWND pWndPrev;
   PUSER_MESSAGE_QUEUE ThreadQueue = pti->MessageQueue; // Queue can change...
   HWND hwndPrev;
   USER_REFERENCE_ENTRY Ref, RefNew;

   /* A window whose storage is gone (co_UserFreeWindow) is not made the focus: nothing would clear the
      queue's pointer to it again, and it is freed once its last reference goes */
   if (pWnd && (pWnd->state & WNDS_DESTROYED))
      return;

   ThreadQueue->QF_flags &= ~QF_FOCUSNULLSINCEACTIVE;
   if (!pWnd && ThreadQueue->spwndActive)
   {
      ThreadQueue->QF_flags |= QF_FOCUSNULLSINCEACTIVE;
   }

   /* The new focus window is used after WM_KILLFOCUS and the focus event, which call user mode */
   if (pWnd)
      UserRefObjectCo(pWnd, &RefNew);

   pWndPrev = ThreadQueue->spwndFocus;
   if (pWndPrev)
      UserRefObjectCo(pWndPrev, &Ref);

   /* check if the specified window can be set in the input data of a given queue */
   if (!pWnd || ThreadQueue == pWnd->head.pti->MessageQueue)
      /* set the current thread focus window */
      ThreadQueue->spwndFocus = pWnd;

   if (pWnd)
   {
      if (pWndPrev)
      {
         co_IntSendMessage(UserHMGetHandle(pWndPrev), WM_KILLFOCUS, (WPARAM)UserHMGetHandle(pWnd), 0);
         if (IS_IMM_MODE())
         {
            IntFocusSetInputContext(pWndPrev, FALSE, FALSE);
         }
      }
      /* AttachThreadInput during the callback above can give this thread another queue and free the old
         one (MsqDestroyMessageQueue): the queue is read only while it is still the thread's */
      if (ThreadQueue == pti->MessageQueue && ThreadQueue->spwndFocus == pWnd)
      {
         if (IS_IMM_MODE())
         {
            IntFocusSetInputContext(pWnd, TRUE, FALSE);
         }

         IntNotifyWinEvent(EVENT_OBJECT_FOCUS, pWnd, OBJID_CLIENT, CHILDID_SELF, 0);

         hwndPrev = (pWndPrev ? UserHMGetHandle(pWndPrev) : NULL);
         co_IntSendMessage(UserHMGetHandle(pWnd), WM_SETFOCUS, (WPARAM)hwndPrev, 0);
      }
   }
   else
   {
      if (pWndPrev)
      {
         IntNotifyWinEvent(EVENT_OBJECT_FOCUS, NULL, OBJID_CLIENT, CHILDID_SELF, 0);

         co_IntSendMessage(UserHMGetHandle(pWndPrev), WM_KILLFOCUS, 0, 0);
         if (IS_IMM_MODE())
         {
            IntFocusSetInputContext(pWndPrev, FALSE, FALSE);
         }
      }
   }

   if (pWndPrev)
      UserDerefObjectCo(pWndPrev);
   if (pWnd)
      UserDerefObjectCo(pWnd);
}

BOOL FASTCALL
FindRemoveEventMsg(PTHREADINFO pti, DWORD Event, DWORD EventLast)
{
   PUSER_MESSAGE Message;
   PLIST_ENTRY Entry;
   BOOL Ret = FALSE;

   Entry = pti->PostedMessagesListHead.Flink;
   while (Entry != &pti->PostedMessagesListHead)
   {
      // Scan posted queue messages to see if we received async messages.
      Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      Entry = Entry->Flink;

      if (Message->dwQEvent == EventLast)
      {
         //ERR("Event D/SAW: Last Activate/Deactivate %d\n", EventLast);
         return Ret;
      }

      if (Message->dwQEvent == Event)
      {
         //ERR("Event D/SAW: Found one in the Post Msg Queue! Activate/Deactivate %d\n", Event);
         ClearMsgBitsMask(pti, Message->QS_Flags);
         MsqDestroyMessage(Message);
         Ret = TRUE;
      }
   }
   return Ret;
}

BOOL FASTCALL
ToggleFGActivate(PTHREADINFO pti)
{
   BOOL Ret;
   PPROCESSINFO ppi = pti->ppi;

   Ret = !!(pti->TIF_flags & TIF_ALLOWFOREGROUNDACTIVATE);
   if (Ret)
   {
      pti->TIF_flags &= ~TIF_ALLOWFOREGROUNDACTIVATE;
   }
   else
      Ret = !!(ppi->W32PF_flags & W32PF_ALLOWFOREGROUNDACTIVATE);

   if (Ret)
      ppi->W32PF_flags &= ~W32PF_ALLOWFOREGROUNDACTIVATE;
   //ERR("ToggleFGActivate is %d\n",Ret);
   return Ret;
}

BOOL FASTCALL
IsAllowedFGActive(PTHREADINFO pti, PWND Wnd)
{
   // Not allowed if one or more,,
   if (!ToggleFGActivate(pti) ||              // bits not set,
        pti->rpdesk != gpdeskInputDesktop ||  // not current Desktop,
        pti->MessageQueue == gpqForeground || // if already the queue foreground,
        IsFGLocked() ||                       // foreground is locked,
        (Wnd->ExStyle & WS_EX_NOACTIVATE))    // or, does not become the foreground window when the user clicks it.
   {
      return FALSE;
   }
   //ERR("IsAllowedFGActive is TRUE\n");
   return TRUE;
}

/*
   Can the system force foreground from one or more conditions.
 */
BOOL FASTCALL
CanForceFG(PPROCESSINFO ppi)
{
   if (!ptiLastInput ||
        ptiLastInput->ppi == ppi ||
       !gptiForeground ||
        gptiForeground->ppi == ppi ||
        ppi->W32PF_flags & (W32PF_ALLOWFOREGROUNDACTIVATE | W32PF_SETFOREGROUNDALLOWED) ||
        gppiInputProvider == ppi ||
       !gpqForeground
      ) return TRUE;
   //ERR("CanForceFG is FALSE\n");
   return FALSE;
}

//
//  Switching out foreground message queues.
//
BOOL FASTCALL
co_IntSetForegroundMessageQueue(
    _In_opt_ PWND Wnd,
    _In_ PTHREADINFO pti,
    _In_ BOOL MouseActivate,
    _In_ DWORD Type )
{
   PTHREADINFO ptiChg, ptiPrev;
   PUSER_MESSAGE_QUEUE pumq, pumqChg, pumqPrev;
   BOOL Removed, Ret = TRUE;
   HANDLE TidPrev;

   if (Wnd && !VerifyWnd(Wnd))
   {
      return FALSE;
   }

   // A queue still active on a desktop that is no longer the input desktop cannot become the foreground queue:
   // IntSetFocusMessageQueue refuses it, and activating anyway re-enters here through co_WinPosSetWindowPos.
   if (Wnd && Wnd->head.pti->MessageQueue->Desktop &&
       Wnd->head.pti->MessageQueue->Desktop != IntGetActiveDesktop())
   {
      return FALSE;
   }

   // The same for a window of another desktop than the input desktop, whatever the desktop of its queue says (a queue
   // that has not been on a desktop yet has none): the keyboard would go to a program that cannot be seen, while a
   // screen saver on its own desktop or the lock screen has the input.
   if (Wnd && Wnd->head.rpdesk && Wnd->head.rpdesk != IntGetActiveDesktop())
   {
      return FALSE;
   }

   // No foreground at all is set only from the desktop that has the input: a program of another desktop
   // whose last window goes away must not leave the lock screen or the Security screen without the keyboard.
   if (!Wnd && pti && pti->rpdesk && pti->rpdesk != IntGetActiveDesktop())
   {
      return FALSE;
   }

   if ( !gptiForeground || gptiForeground->TIF_flags & TIF_INCLEANUP )
      ptiPrev = NULL;
   else
      ptiPrev = gptiForeground;

   /* ptiPrev is read again after the callbacks below, during which its thread can end: found again by its id */
   TidPrev = ptiPrev ? PsGetThreadId(ptiPrev->pEThread) : NULL;

   if (Wnd)
   {
      ptiChg = Wnd->head.pti;
      if (!IntSetFocusMessageQueue(Wnd->head.pti))
      {
         return FALSE;
      }
      gptiForeground = Wnd->head.pti;
      IntSetForegroundProcess(gptiForeground);
      //ERR("Set Foreground pti 0x%p Q 0x%p hWnd 0x%p\n", Wnd->head.pti, Wnd->head.pti->MessageQueue, UserHMGetHandle(Wnd));
   }
   else
   {
      ptiChg = NULL;
      IntSetFocusMessageQueue(NULL);
      gptiForeground = NULL;
      IntSetForegroundProcess(NULL);
      //ERR("Set Foreground pti 0x0 Q 0x0 hWnd 0x0\n");
   }

   //
   // Process the changing out of the message queues.
   //
   if (gpqForegroundPrev != gpqForeground)
   {
      pumqPrev = NULL;
      if ( ptiPrev && !(ptiPrev->TIF_flags & TIF_INCLEANUP) )
      {
         pumqPrev = ptiPrev->MessageQueue;
      }

      pumq = pti ? pti->MessageQueue : NULL;

      // Deactivate the previous message queue.
      if (pumqPrev)
      {
          if ( pumq != pumqPrev )
          {
              MSG Msg;
              HWND hWndPrev = pumqPrev->spwndActive ? UserHMGetHandle(pumqPrev->spwndActive) : NULL;
              HANDLE tid = gptiForeground ? PsGetThreadId(gptiForeground->pEThread) : NULL; // TID from changing Window PTI.

              Msg.message = WM_ASYNC_SETACTIVEWINDOW;
              Msg.hwnd = hWndPrev;
              Msg.wParam = (WPARAM)pumqPrev->spwndActive;
              Msg.lParam = 0;
              Msg.time = 0;
              //ERR("SFWAMQ : DAW P pti 0x%p tid 0x%p hWndPrev 0x%p\n",ptiPrev,tid,hWndPrev);
              MsqPostMessage(ptiPrev, &Msg, FALSE, QS_EVENT, POSTEVENT_DAW, (LONG_PTR)tid);
          }
      }

      pumqChg = NULL;
      if ( ptiChg && !(ptiChg->TIF_flags & TIF_INCLEANUP) )
      {
         pumqChg = ptiChg->MessageQueue;
      }

      pumq = pti ? pti->MessageQueue : NULL;

      // Activate changing message queue.
      if (pumqChg)
      {
         /*
            Henri Verbeet,
            What happens is that we get the WM_WINE_SETACTIVEWINDOW message sent by the
            other thread after we already changed the foreground window back to our own
            window.
          */
          //ERR("SFWAMQ : 1\n");
          Removed = FindRemoveEventMsg(ptiChg, POSTEVENT_DAW, POSTEVENT_NONE);

          if (pumqChg != pumq)
          {
              MSG Msg;
              HWND hWnd = Wnd ? UserHMGetHandle(Wnd) : NULL;
              HANDLE tid = ptiPrev ? PsGetThreadId(ptiPrev->pEThread) : NULL;

              if (Removed) pumqChg->QF_flags |= QF_EVENTDEACTIVATEREMOVED;

              Msg.message = WM_ASYNC_SETACTIVEWINDOW;
              Msg.hwnd = hWnd;
              Msg.wParam = (WPARAM)Wnd;
              Msg.lParam = (LPARAM)tid; //// Fixme! Type flags?
              Msg.time = 0;
              //ERR("SFWAMQ : SAW P pti 0x%p tid 0x%p hWnd 0x%p\n",ptiChg,tid,hWnd);
              MsqPostMessage(ptiChg, &Msg, FALSE, QS_EVENT, POSTEVENT_SAW, (LONG_PTR)Type|MouseActivate);
          }
          else // Current message queue same as changed message queue.
          {
              if (pumq->spwndActive == Wnd)
              {
                 if (Wnd) IntNoteForegroundWindow(Wnd);
                 co_IntSendMessage( UserHMGetHandle(Wnd), WM_NCACTIVATE, TRUE, (LPARAM)UserHMGetHandle(Wnd));

                 UpdateShellHook(Wnd);

                 /* Only the z-order is wanted here. The window is being activated by this very call: without
                  * SWP_NOACTIVATE, co_WinPosSetWindowPosEx makes the window's queue the foreground queue again
                  * whenever another thread took the foreground during the WM_NCACTIVATE callback above (the user
                  * lock is released there). With many threads showing windows at once (50 notepads started from
                  * one cmd loop) the threads then take it from each other and each retry nests one level deeper
                  * in the same kernel stack, until the stack overflows. */
                 co_WinPosSetWindowPos(Wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
              }
              else
              {
                 //ERR("SFWAMQ : SAW I pti 0x%p hWnd 0x%p\n", ptiChg, Wnd ? UserHMGetHandle(Wnd) : NULL);
                 Ret = co_IntSetActiveWindow(Wnd, MouseActivate, TRUE/*Type*/, FALSE);
                 //if (!Ret) ERR("SFWAMQ : ISAW : return error\n");
                 return Ret;
              }
          }
      }

      // Handle same message queue after switch out.
      pumqPrev = NULL;
      ptiPrev = IntFindThreadInfoAgain(ptiPrev, TidPrev);
      if ( ptiPrev && !(ptiPrev->TIF_flags & TIF_INCLEANUP) )
      {
         pumqPrev = ptiPrev->MessageQueue;
      }
      pumq = pti ? pti->MessageQueue : NULL;

      if ( pumqPrev && pumq == pumqPrev )
      {
          HANDLE tid = Wnd ? PsGetThreadId(Wnd->head.pti->pEThread) : NULL;
          //ERR("SFWAMQ : DAW I pti 0x%p tid 0x%p hWnd 0x%p\n", ptiPrev, tid, Wnd ? UserHMGetHandle(Wnd) : NULL);
          IntDeactivateWindow(pti, tid);
      }
   }
   return Ret;
}

/*
   MSDN:
   The system restricts which processes can set the foreground window. A process
   can set the foreground window only if one of the following conditions is true:

    * The process is the foreground process.
    * The process was started by the foreground process.
    * The process received the last input event.
    * There is no foreground process.
    * The foreground process is being debugged.
    * The foreground is not locked (see LockSetForegroundWindow).
    * The foreground lock time-out has expired (see SPI_GETFOREGROUNDLOCKTIMEOUT in SystemParametersInfo).
    * No menus are active.
*/
static
BOOL FASTCALL
co_IntSetForegroundAndFocusWindow(
    _In_opt_ PWND Wnd,
    _In_ BOOL MouseActivate,
    _In_ BOOL bFlash )
{
   HWND hWnd = Wnd ? UserHMGetHandle(Wnd) : NULL;
   PUSER_MESSAGE_QUEUE PrevForegroundQueue;
   PTHREADINFO pti;
   BOOL Ret = FALSE;

   if (Wnd) ASSERT_REFS_CO(Wnd);

   TRACE("SetForegroundAndFocusWindow(%x, %s)\n", hWnd, (MouseActivate ? "TRUE" : "FALSE"));

   /* A destroyed window (the top-level window above a child of another process that outlived it)
      is not activated: its thread is gone */
   if (Wnd && (Wnd->state & WNDS_DESTROYED))
      return FALSE;

   PrevForegroundQueue = IntGetFocusMessageQueue(); // Use this active desktop.
   pti = PsGetCurrentThreadWin32Thread();

   /* A menu that a thread of the same process tracks stays the foreground: SetForegroundWindow of any thread of that
      process (the menu's own thread too) fails and the menu goes on (measured on Windows 10). A thread of another
      process is held back by IsFGLocked. */
   if (Wnd && !MouseActivate && pti && PrevForegroundQueue && PrevForegroundQueue->spwndActive)
   {
      /* The thread of the foreground window is the thread that tracks the menu */
      PTHREADINFO ptiMenu = PrevForegroundQueue->spwndActive->head.pti;

      if (ptiMenu != Wnd->head.pti && ptiMenu->ppi == pti->ppi &&
          !(ptiMenu->TIF_flags & TIF_INCLEANUP) && ptiMenu->fMenuInsideLoop)
         return FALSE;
   }

   if (Wnd && PrevForegroundQueue)
   {  // Same Window Q as foreground just do active.
      if (Wnd->head.pti->MessageQueue == PrevForegroundQueue)
      {
         //ERR("Same Window Q as foreground just do active.\n");
         if (pti->MessageQueue == PrevForegroundQueue)
         { // Same WQ and TQ go active.
            //ERR("Same WQ and TQ go active.\n");
            Ret = IntUserSetActiveWindow(Wnd, MouseActivate, TRUE, FALSE);
         }
         else if (Wnd->head.pti->MessageQueue->spwndActive == Wnd)
         { // Same WQ and it is active.
            //ERR("Same WQ and it is active.\n");
            Ret = TRUE;
         }
         else
         { // Same WQ as FG but not the same TQ send active.
            //ERR("Same WQ as FG but not the same TQ send active.\n");
            MSG Msg;
            PTHREADINFO ptiNew = Wnd->head.pti;

            Msg.message = WM_ASYNC_SETACTIVEWINDOW;
            Msg.hwnd = hWnd;
            Msg.wParam = (WPARAM)Wnd;
            Msg.lParam = 0;
            Msg.time = 0;
            //ERR("SFAFW 1 : SAW P pti 0x%p hWnd 0x%p\n",ptiNew,hWnd);
            MsqPostMessage(ptiNew, &Msg, FALSE, QS_EVENT, POSTEVENT_SAW, (LONG_PTR)MouseActivate);

            Ret = TRUE;
         }
         return Ret;
      }
   }

   if ( (( !IsFGLocked() || pti->ppi == gppiInputProvider ) &&
         ( CanForceFG(pti->ppi) || pti->TIF_flags & (TIF_SYSTEMTHREAD|TIF_CSRSSTHREAD|TIF_ALLOWFOREGROUNDACTIVATE) )) ||
        pti->ppi == ppiScrnSaver
      )
   {

      ToggleFGActivate(pti);

      return co_IntSetForegroundMessageQueue( Wnd, pti, MouseActivate, 0 );
   }

   if (!Wnd) return FALSE; // No window, always return FALSE.

   //// if (bFlash) FIXME : handle flash!!!

   if (pti->MessageQueue == Wnd->head.pti->MessageQueue)
   {
       //ERR("Same PQ and WQ go active.\n");
       Ret = IntUserSetActiveWindow(Wnd, MouseActivate, TRUE, FALSE);
       //if (!Ret) ERR("ISFAFW : IUSAW : return error\n");
   }
   else if (Wnd->head.pti->MessageQueue->spwndActive == Wnd)
   {
       TRACE("Same Active and Wnd.\n"); // Leave this for now.
   }
   else
   {
       //ERR("Activate Not same PQ and WQ and Wnd.\n");
       //// CORE-10785 fix hang, ROSTESTS-208 allows test to run.
       MSG Msg;
       PTHREADINFO ptiNew = Wnd->head.pti;

       Msg.message = WM_ASYNC_SETACTIVEWINDOW;
       Msg.hwnd = hWnd;
       Msg.wParam = (WPARAM)Wnd;
       Msg.lParam = 0;
       Msg.time = 0;
       //ERR("SFAFW 2 : SAW P pti 0x%p hWnd 0x%p\n",ptiNew,hWnd);
       MsqPostMessage(ptiNew, &Msg, FALSE, QS_EVENT, POSTEVENT_SAW, (LONG_PTR)MouseActivate);
   }
   // Always return FALSE.
   return FALSE;
}

/*
 * WNDS_BEINGACTIVATED marks a window whose activation is in progress across the callbacks of
 * co_IntSetActiveWindow. The window can belong to another thread of the same (attached) queue: a thread that
 * ends inside one of those callbacks never comes back to clear the mark, and the window could never be
 * activated again. Each activation records in a frame on the stack, listed in its thread, whether it set the
 * mark; the exit cleanup of the thread clears the marks its frames left set (IntRundownActivations).
 */
typedef struct _USER_ACTIVATION_FRAME
{
   struct _USER_ACTIVATION_FRAME *Next;
   PWND pwnd;      /* held by the caller with a Co reference (ASSERT_REFS_CO) */
   BOOLEAN bMarked;
} USER_ACTIVATION_FRAME, *PUSER_ACTIVATION_FRAME;

static inline VOID
IntMarkBeingActivated(_Inout_ PUSER_ACTIVATION_FRAME Frame)
{
   Frame->pwnd->state |= WNDS_BEINGACTIVATED;
   Frame->bMarked = TRUE;
}

static inline VOID
IntUnmarkBeingActivated(_Inout_ PUSER_ACTIVATION_FRAME Frame)
{
   Frame->pwnd->state &= ~WNDS_BEINGACTIVATED;
   Frame->bMarked = FALSE;
}

/* Thread cleanup: activations the thread never came back to (it ended inside one of their callbacks).
   Called before the Co references of the thread are given back: the windows of the frames are still held */
VOID FASTCALL
IntRundownActivations(PTHREADINFO pti)
{
   PUSER_ACTIVATION_FRAME Frame;

   for (Frame = pti->pActivationFrames; Frame; Frame = Frame->Next)
   {
      if (Frame->bMarked)
      {
         TRACE("Thread %p ended in the activation of %p\n", pti, Frame->pwnd);
         Frame->pwnd->state &= ~WNDS_BEINGACTIVATED;
      }
   }
   pti->pActivationFrames = NULL;
}

static BOOL FASTCALL
co_IntSetActiveWindowInFrame(
   _In_ PWND Wnd,
   _In_ BOOL bMouse,
   _In_ BOOL bFocus,
   _In_ BOOL Async,
   _Inout_ PUSER_ACTIVATION_FRAME Frame);

//
// Set the Active Window.
//
BOOL FASTCALL
co_IntSetActiveWindow(
   _In_ PWND Wnd,
   _In_ BOOL bMouse,
   _In_ BOOL bFocus,
   _In_ BOOL Async )
{
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
   USER_ACTIVATION_FRAME Frame;
   BOOL Ret;

   Frame.pwnd = Wnd;
   Frame.bMarked = FALSE;
   Frame.Next = pti->pActivationFrames;
   pti->pActivationFrames = &Frame;

   Ret = co_IntSetActiveWindowInFrame(Wnd, bMouse, bFocus, Async, &Frame);

   ASSERT(pti->pActivationFrames == &Frame);
   ASSERT(!Frame.bMarked);
   pti->pActivationFrames = Frame.Next;
   return Ret;
}

static BOOL FASTCALL
co_IntSetActiveWindowInFrame(
   _In_ PWND Wnd,
   _In_ BOOL bMouse,
   _In_ BOOL bFocus,
   _In_ BOOL Async,
   _Inout_ PUSER_ACTIVATION_FRAME Frame)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   PWND pWndChg, WndPrev; // State changes.
   HWND hWnd = 0, hWndPrev;
   BOOL InAAPM, Deactivated;
   LRESULT Hooked;
   CBTACTIVATESTRUCT cbt;

   //ERR("co_IntSetActiveWindow 1\n");

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   ASSERT(ThreadQueue != 0);

   pWndChg = ThreadQueue->spwndActive; // Keep to notify of a preemptive switch.

   if ( !Wnd || UserIsDesktopWindow(Wnd) ) /* any desktop window */
   {
      //ERR("ISAW : NULL %p\n",Wnd);
      return FALSE;
   }

   ASSERT_REFS_CO(Wnd);
   hWnd = UserHMGetHandle(Wnd);
   //ERR("co_IntSetActiveWindow 2 hWnd 0x%p\n",hWnd);

   if (Wnd->ExStyle & WS_EX_NOACTIVATE)
       return TRUE;

   /* check if the specified window can be set in the input data of a given queue */
   if ( ThreadQueue != Wnd->head.pti->MessageQueue )
   {
      //ERR("ISAW : Must have the same Message Queue\n");
      return FALSE;
   }

   if (!VerifyWnd(Wnd))
   {
      //ERR("ISAW : Window is in Destroy!\n");
      return FALSE;
   }

   if ( Wnd == pWndChg )
   {
      //ERR("ISAW : Nothing to do\n");
      return TRUE; // Fix CORE-8780 and CORE-11979. See CORE-11324 for breakage.
   }

   if ( Wnd->state & WNDS_BEINGACTIVATED ) return TRUE;

   /* The activation of Wnd is in progress while the CBT hook runs: an activation of Wnd from inside the
      hook (SetFocus on one of its children, a click on one of its buttons) does not call the hook again.
      It did, each time one level deeper on the kernel stack, until no callback fitted any more (and the
      number of HCBT_ACTIVATE calls was the number of levels that fitted). Wnd is held by the caller. */
   IntMarkBeingActivated(Frame);

   /* Call CBT hook chain */
   RtlZeroMemory(&cbt, sizeof(cbt));
   cbt.fMouse     = bMouse;
   /* Windows gives the hook the window that is being activated, not the one that was active */
   cbt.hWndActive = hWnd;
   Hooked = co_HOOK_CallHooks( WH_CBT, HCBT_ACTIVATE, (WPARAM)hWnd, (LPARAM)&cbt);
   IntUnmarkBeingActivated(Frame);
   if (Hooked)
   {
      ERR("SetActiveWindow: WH_CBT Call Hook return!\n");
      return FALSE;
   }

   /* AttachThreadInput during a callback (from the hook, from another thread, or the end of an attached
      thread) gives this thread another queue and can free the old one (MsqDestroyMessageQueue, or the
      THREADINFO it stayed with): ThreadQueue is used only while it is still the thread's queue */
   if (ThreadQueue != pti->MessageQueue)
   {
      ERR("SetActiveWindow: the queue of the thread changed in the CBT hook\n");
      return FALSE;
   }

   ThreadQueue->QF_flags &= ~QF_EVENTDEACTIVATEREMOVED;

   if ( ThreadQueue->spwndActive && ThreadQueue->spwndActive->state & WNDS_DESTROYED )
      ThreadQueue->spwndActive = NULL;
   else
      ThreadQueue->spwndActivePrev = ThreadQueue->spwndActive;

   WndPrev = ThreadQueue->spwndActive; // Keep to save changing active.

   if (WndPrev)
   {
      if (ThreadQueue == gpqForeground) gpqForegroundPrev = ThreadQueue;
      hWndPrev = UserHMGetHandle(WndPrev);
      ghwndBeingDeactivated = hWndPrev;
      Deactivated = co_IntSendDeactivateMessages(hWndPrev, hWnd, TRUE);
      if (ghwndBeingDeactivated == hWndPrev) ghwndBeingDeactivated = NULL;
      if (!Deactivated) return FALSE;
   }

   if (ThreadQueue != pti->MessageQueue)
   {
      ERR("SetActiveWindow: the queue of the thread changed in the deactivation messages\n");
      return FALSE;
   }

   WndPrev = ThreadQueue->spwndActive; // Again keep to save changing active.

   // While in calling message proc or hook:
   // Fail if a preemptive switch was made, current active not made previous,
   // focus window is dead or no longer the same thread queue.
   if ( ThreadQueue->spwndActivePrev != ThreadQueue->spwndActive ||
        pWndChg != WndPrev ||
        (Wnd && !VerifyWnd(Wnd)) )
   {
      ERR("SetActiveWindow: Summary ERROR, active state changed!\n");
      return FALSE;
   }

   if (!WndPrev) ThreadQueue->QF_flags &= ~QF_FOCUSNULLSINCEACTIVE;

   /* set the current thread active window */
   ThreadQueue->spwndActive = Wnd;
   if (Wnd && ThreadQueue == gpqForeground) IntNoteForegroundWindow(Wnd);

   // Set state flag to prevent recursions.
   IntMarkBeingActivated(Frame);

   IntNotifyWinEvent(EVENT_SYSTEM_FOREGROUND, Wnd, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);

   /* An in-context WinEvent procedure ran in this thread: it can have attached the input of the thread
      (the queue is freed) or destroyed Wnd, as the hook above */
   if (ThreadQueue != pti->MessageQueue || !VerifyWnd(Wnd))
   {
      ERR("SetActiveWindow: the queue or the window changed in the foreground event\n");
      IntUnmarkBeingActivated(Frame);
      return FALSE;
   }

   // Clear out activate EVENT messages.
   FindRemoveEventMsg(pti, POSTEVENT_SAW, POSTEVENT_DAW);

   WndPrev = VerifyWnd(ThreadQueue->spwndActivePrev); // Now should be set but verify it again.

   InAAPM = co_IntSendActivateMessages(WndPrev, Wnd, bMouse, Async);

   if (ThreadQueue != pti->MessageQueue)
   {
      ERR("SetActiveWindow: the queue of the thread changed in the activation messages\n");
      if (InAAPM) pti->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
      IntUnmarkBeingActivated(Frame);
      return FALSE;
   }

   /* now change focus if necessary */
   //// Fixes CORE-6452 allows setting focus on window.
   if (bFocus && !(ThreadQueue->QF_flags & QF_FOCUSNULLSINCEACTIVE))
   {
      /* Do not change focus if the window is no longer active */
      if (pti->MessageQueue->spwndActive != IntGetNonChildAncestor(pti->MessageQueue->spwndFocus))
      {
         PWND pWndSend = pti->MessageQueue->spwndActive;
         // Clear focus if the active window is minimized.
         if (pWndSend && pti->MessageQueue->spwndActive->style & WS_MINIMIZE) pWndSend = NULL;
         // Send focus messages and if so, set the focus.
         IntSendFocusMessages( pti, pWndSend);
      }
   }
   ////
   if (InAAPM)
   {
      pti->TIF_flags &= ~TIF_INACTIVATEAPPMSG;
   }

   // Checked in MENU_TrackMenu (the focus messages above can have changed the queue as well)
   if (ThreadQueue == pti->MessageQueue)
      ThreadQueue->QF_flags |= QF_ACTIVATIONCHANGE;

   //ERR("co_IntSetActiveWindow Exit\n");
   IntUnmarkBeingActivated(Frame);
   return (pti->MessageQueue->spwndActive == Wnd);
}

//
// Set the Active Window.
//
// Window is not optional!
//
BOOL FASTCALL
IntUserSetActiveWindow(
   _In_ PWND Wnd,
   _In_ BOOL bMouse,
   _In_ BOOL bFocus,
   _In_ BOOL Async)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;

   //ERR("IntUserSetActiveWindow 1\n");
   ASSERT_REFS_CO(Wnd);
   if ((Wnd->style & (WS_POPUP|WS_CHILD)) == WS_CHILD) return FALSE;
   //ERR("IntUserSetActiveWindow 1a hWnd 0x%p\n",UserHMGetHandle(Wnd));

   //ERR("IntUserSetActiveWindow 2\n");
   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   ASSERT(ThreadQueue != 0);

   while (Wnd)
   {
      BOOL Ret, DoFG, AllowFG;

      if (ThreadQueue == Wnd->head.pti->MessageQueue)
      {
         if (IsAllowedFGActive(pti, Wnd))
         {
             DoFG = TRUE;
         }
         else
         {
             //ERR("IntUserSetActiveWindow 3 Go Out!\n");
             break;
         }
         AllowFG = !pti->cVisWindows; // Nothing is visable.
         //ERR("IntUserSetActiveWindow 3a DoFG = %d AllowFG = %d\n",DoFG,AllowFG);
      }
      else //if (ThreadQueue != Wnd->head.pti->MessageQueue)
      {
         //PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
         // Rule 1 & 4, We are foreground so set this FG window or NULL foreground....
         if (!gpqForeground || gpqForeground == ThreadQueue)
         {
            DoFG = TRUE;
         }
         else
            DoFG = FALSE;
         if (DoFG)
         {
            if (pti->TIF_flags & TIF_ALLOWFOREGROUNDACTIVATE || pti->cVisWindows)
               AllowFG = TRUE;
            else
               AllowFG = FALSE;
         }
         else
            AllowFG = FALSE;
         //ERR("IntUserSetActiveWindow 3b DoFG = %d AllowFG = %d\n",DoFG,AllowFG);
      }
      Ret = FALSE;
      if (DoFG)
      {
         pti->TIF_flags |= TIF_ALLOWFOREGROUNDACTIVATE;
         //ERR("IntUserSetActiveWindow 3c FG set\n");
         Ret = co_IntSetForegroundAndFocusWindow(Wnd, bMouse, TRUE);
         if (AllowFG)
         {
            pti->TIF_flags |= TIF_ALLOWFOREGROUNDACTIVATE;
         }
         else
         {
            pti->TIF_flags &= ~TIF_ALLOWFOREGROUNDACTIVATE;
         }
      }
      return Ret;
   }

   return co_IntSetActiveWindow(Wnd, bMouse, bFocus, Async);
}

BOOL FASTCALL
co_IntMouseActivateWindow(PWND Wnd)
{
   TRACE("Mouse Active\n");
   if (Wnd && (Wnd->ExStyle & WS_EX_NOACTIVATE))
      return TRUE;
   return co_IntSetForegroundAndFocusWindow(Wnd, TRUE, TRUE);
}

BOOL FASTCALL
UserSetActiveWindow( _In_opt_ PWND Wnd )
{
  PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

  if (Wnd)
  {
     if ((Wnd->style & (WS_POPUP|WS_CHILD)) == WS_CHILD) return FALSE;

     return IntUserSetActiveWindow(Wnd, FALSE, TRUE, FALSE);
  }
  /*
     Yes your eye are not deceiving you~!

     First part of wines Win.c test_SetActiveWindow:

     flush_events( TRUE );
     ShowWindow(hwnd, SW_HIDE);
     SetFocus(0);
     SetActiveWindow(0);
     check_wnd_state(0, 0, 0, 0); <-- This should pass if ShowWindow does it's job!!! As of 10/28/2012 it does!

     Now Handle wines Msg.c test_SetActiveWindow( 0 )...
  */
  TRACE("USAW: Previous active window\n");
  if (  gpqForegroundPrev &&
        gpqForegroundPrev->spwndActivePrev &&
       (gpqForegroundPrev->spwndActivePrev->style & (WS_VISIBLE|WS_DISABLED)) == WS_VISIBLE  &&
      !(gpqForegroundPrev->spwndActivePrev->state2 & WNDS2_BOTTOMMOST) &&
       (Wnd = VerifyWnd(gpqForegroundPrev->spwndActivePrev)) != NULL )
  {
     USER_REFERENCE_ENTRY Ref;
     BOOL Ret;

     TRACE("USAW:PAW hwnd %p\n", UserHMGetHandle(Wnd));
     /* The window of another queue (thread), which can end during the activation callbacks */
     UserRefObjectCo(Wnd, &Ref);
     Ret = IntUserSetActiveWindow(Wnd, FALSE, TRUE, FALSE);
     UserDerefObjectCo(Wnd);
     return Ret;
  }

  // Activate anyone but the active window.
  if ( pti->MessageQueue->spwndActive &&
      (Wnd = VerifyWnd(pti->MessageQueue->spwndActive)) != NULL )
  {
      USER_REFERENCE_ENTRY Ref;

      //ERR("USAW:AOWM hwnd %p\n", UserHMGetHandle(Wnd));
      /* co_WinPosActivateOtherWindow reads it after the callbacks of the activation */
      UserRefObjectCo(Wnd, &Ref);
      if (!ActivateOtherWindowMin(Wnd))
      {
         // Okay, now go find someone else to play with!
         //ERR("USAW: Going to WPAOW\n");
         co_WinPosActivateOtherWindow(Wnd);
      }
      UserDerefObjectCo(Wnd);
      return TRUE;
  }

  TRACE("USAW: Nothing\n");
  return FALSE;
}

/*
 * co_UserSetFocus: activate pwndTop, the top-level window above Window, before Window gets the focus.
 * pwndTop is held for the whole activation: the activation callbacks (the CBT hook, the deactivation and
 * activation messages, the shell hook) can destroy it, and co_IntSetForegroundAndFocusWindow and
 * co_IntSetActiveWindow use their window after them. Window (held by the caller) and the queue of the
 * thread are checked again after it. FALSE: the focus does not change.
 */
static BOOL FASTCALL
co_IntSetFocusActivateTop(
   _In_ PTHREADINFO pti,
   _In_ PUSER_MESSAGE_QUEUE ThreadQueue,
   _In_ PWND Window,
   _In_ PWND pwndTop)
{
   USER_REFERENCE_ENTRY RefTop;
   PUSER_MESSAGE_QUEUE ForegroundQueue;
   HWND hWnd = UserHMGetHandle(Window), hwndTop = UserHMGetHandle(pwndTop);
   BOOL Ret = FALSE;

   UserRefObjectCo(pwndTop, &RefTop);

   ForegroundQueue = IntGetFocusMessageQueue(); // Keep it based on desktop.
   if (ThreadQueue != ForegroundQueue && IsAllowedFGActive(pti, pwndTop)) // Rule 2 & 3.
   {
      //ERR("SetFocus: Set Foreground!\n");
      if (!(pwndTop->style & WS_VISIBLE))
      {
          pti->ppi->W32PF_flags |= W32PF_ALLOWFOREGROUNDACTIVATE;
      }
      if (!co_IntSetForegroundAndFocusWindow(pwndTop, FALSE, TRUE))
      {
         ERR("SetFocus: Set Foreground and Focus Failed!\n");
         goto Exit;
      }
      /* A held window that was destroyed keeps its memory, not its handle */
      if (ThreadQueue != pti->MessageQueue || ValidateHwndNoErr(hWnd) != Window ||
          ValidateHwndNoErr(hwndTop) != pwndTop)
      {
         goto Exit;
      }
   }

   /* Set Active when it is needed. */
   if (pwndTop != ThreadQueue->spwndActive)
   {
      //ERR("SetFocus: Set Active! %p\n",pwndTop?UserHMGetHandle(pwndTop):0);
      if (!co_IntSetActiveWindow(pwndTop, FALSE, FALSE, FALSE))
      {
         ERR("SetFocus: Set Active Failed!\n");
         goto Exit;
      }
   }

   if (ThreadQueue != pti->MessageQueue || ValidateHwndNoErr(hWnd) != Window)
      goto Exit;
   /* Abort if window destroyed */
   if (Window->state2 & WNDS2_INDESTROY)
      goto Exit;
   /* Do not change focus if the window is no longer active (pointers compared only) */
   if (pwndTop != ThreadQueue->spwndActive)
   {
      ERR("SetFocus: Top window did not go active!\n");
      goto Exit;
   }
   Ret = TRUE;

Exit:
   UserDerefObjectCo(pwndTop);
   return Ret;
}

HWND FASTCALL
co_UserSetFocus(PWND Window)
{
   HWND hWndPrev = 0;
   PWND pwndTop;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND hwndTop, hWnd;

   if (Window)
      ASSERT_REFS_CO(Window);

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   ASSERT(ThreadQueue != 0);

   TRACE("Enter SetFocus hWnd 0x%p pti 0x%p\n",Window ? UserHMGetHandle(Window) : 0, pti );

   hWndPrev = ThreadQueue->spwndFocus ? UserHMGetHandle(ThreadQueue->spwndFocus) : 0;

   if (Window != 0)
   {
      if (hWndPrev == UserHMGetHandle(Window))
      {
         return hWndPrev ? (IntIsWindow(hWndPrev) ? hWndPrev : 0) : 0; /* Nothing to do */
      }

      if (Window->head.pti->MessageQueue != ThreadQueue)
      {
         ERR("SetFocus Must have the same Q!\n");
         return 0;
      }

      /* Check if we can set the focus to this window */
      //// Fixes wine win test_SetParent both "todo" line 3710 and 3720...
      for (pwndTop = Window; pwndTop; pwndTop = pwndTop->spwndParent)
      {
         if (pwndTop->style & (WS_MINIMIZED|WS_DISABLED)) return 0;
         if ((pwndTop->style & (WS_POPUP|WS_CHILD)) != WS_CHILD) break;
         if (pwndTop->spwndParent == NULL) break;
      }
      ////
      /* A window below a destroyed parent of another thread (process) takes no focus, and its
         destroyed top-level window cannot be activated (Windows: user32 winetest win.c
         test_thread_exit_destroy, the focus stays where it was) */
      if (!pwndTop || (pwndTop->state & WNDS_DESTROYED) || IntIsWindowOrphaned(Window))
      {
         ERR("SetFocus: %p is below a destroyed window\n", UserHMGetHandle(Window));
         EngSetLastError(ERROR_INVALID_PARAMETER); /* Windows 10 22H2, oracle 2026-11-04 */
         return 0;
      }
      /* pwndTop is held only through the parent chain of Window, which the hook can change (and the old
         parent then be destroyed): it is found again by its handle after the hook, and held from then on
         while it is activated (co_IntSetFocusActivateTop) */
      hwndTop = UserHMGetHandle(pwndTop);
      /* So is Window when the caller passes a parent (co_UserSetFocus(Window->spwndParent)); and a window
         destroyed by the callbacks must not become the focus. AttachThreadInput during them can free the
         queue of this thread (MsqDestroyMessageQueue). All three are checked after every callback. */
      hWnd = UserHMGetHandle(Window);

      if (co_HOOK_CallHooks( WH_CBT, HCBT_SETFOCUS, (WPARAM)hWnd, (LPARAM)hWndPrev))
      {
         ERR("SetFocus 1 WH_CBT Call Hook return!\n");
         return 0;
      }
      if (ThreadQueue != pti->MessageQueue || ValidateHwndNoErr(hWnd) != Window)
         return 0;
      if (!(pwndTop = ValidateHwndNoErr(hwndTop)))
         return 0;

      /* Activate pwndTop if needed. */
      if (pwndTop != ThreadQueue->spwndActive)
      {
         if (!co_IntSetFocusActivateTop(pti, ThreadQueue, Window, pwndTop))
            return 0;
      }

      // Check again! SetActiveWindow could have set the focus via WM_ACTIVATE.
      hWndPrev = ThreadQueue->spwndFocus ? UserHMGetHandle(ThreadQueue->spwndFocus) : 0;

      IntSendFocusMessages( pti, Window);

      TRACE("Focus: %p -> %p\n", hWndPrev, UserHMGetHandle(Window));
   }
   else /* NULL hwnd passed in */
   {
      if (co_HOOK_CallHooks( WH_CBT, HCBT_SETFOCUS, (WPARAM)0, (LPARAM)hWndPrev))
      {
         ERR("SetFocus: 2 WH_CBT Call Hook return!\n");
         return 0;
      }
      //ERR("SetFocus: Set Focus NULL\n");
      /* set the current thread focus window null */
      IntSendFocusMessages( pti, NULL);
   }
   return hWndPrev ? (IntIsWindow(hWndPrev) ? hWndPrev : 0) : 0;
}

HWND FASTCALL
UserGetForegroundWindow(VOID)
{
    PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
    if (!ForegroundQueue)
        return NULL;
    return (ForegroundQueue->spwndActive ? UserHMGetHandle(ForegroundQueue->spwndActive) : NULL);
}

HWND FASTCALL UserGetActiveWindow(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PUSER_MESSAGE_QUEUE ThreadQueue = pti->MessageQueue;
    if (!ThreadQueue)
        return NULL;
    return (ThreadQueue->spwndActive ? UserHMGetHandle(ThreadQueue->spwndActive) : NULL);
}

HWND APIENTRY
IntGetCapture(VOID)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   HWND Ret;

   TRACE("Enter IntGetCapture\n");

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;
   Ret = ((ThreadQueue && ThreadQueue->spwndCapture) ? UserHMGetHandle(ThreadQueue->spwndCapture) : NULL);

   TRACE("Leave IntGetCapture, ret=%p\n", Ret);
   return Ret;
}

HWND FASTCALL
co_UserSetCapture(HWND hWnd)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;
   PWND pWnd, Window = NULL;
   HWND hWndPrev;
   USER_REFERENCE_ENTRY Ref, RefPrev;

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;

   if (ThreadQueue->QF_flags & QF_CAPTURELOCKED)
      return NULL;

   if (hWnd && (Window = UserGetWindowObject(hWnd)))
   {
      if (Window->head.pti->MessageQueue != ThreadQueue)
      {
         ERR("Window Thread does not match Current!\n");
         return NULL;
      }
   }

   /* The capture events can run in-context WinEvent procedures in this thread, which can destroy either
      window or attach the input of the thread (which frees its queue): both windows are held across them,
      and the queue is used only while it is still the thread's */
   if (Window)
      UserRefObjectCo(Window, &Ref);

   hWndPrev = MsqSetStateWindow(pti, MSQ_STATE_CAPTURE, hWnd);

   if (hWndPrev)
   {
      pWnd = UserGetWindowObject(hWndPrev);
      if (pWnd)
      {
         UserRefObjectCo(pWnd, &RefPrev);
         IntNotifyWinEvent(EVENT_SYSTEM_CAPTUREEND, pWnd, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);
         UserDerefObjectCo(pWnd);
      }
   }

   if (Window)
      IntNotifyWinEvent(EVENT_SYSTEM_CAPTURESTART, Window, OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);

   //
   // Only send the message if we have a previous Window!
   // Fix msg_menu tracking popup menu and win test_capture_4!!!!
   //
   if (hWndPrev)
   {
      if (ThreadQueue == pti->MessageQueue && ThreadQueue->MenuOwner && Window) ThreadQueue->QF_flags |= QF_CAPTURELOCKED;

      co_IntSendMessage(hWndPrev, WM_CAPTURECHANGED, 0, (LPARAM)hWnd);

      /* The queue can have been replaced (and freed) by AttachThreadInput during the message */
      if (ThreadQueue == pti->MessageQueue)
         ThreadQueue->QF_flags &= ~QF_CAPTURELOCKED;
   }

   if (hWnd == NULL) // Release mode.
   {
      MOUSEINPUT mi;
   /// These are HACKS!
      /* Also remove other windows if not capturing anymore */
      MsqSetStateWindow(pti, MSQ_STATE_MENUOWNER, NULL);
      MsqSetStateWindow(pti, MSQ_STATE_MOVESIZE, NULL);
   ///
      /* Somebody may have missed some mouse movements */
      mi.dx = 0;
      mi.dy = 0;
      mi.mouseData = 0;
      mi.dwFlags = MOUSEEVENTF_MOVE;
      mi.time = 0;
      mi.dwExtraInfo = 0;
      UserSendMouseInput(&mi, FALSE);
   }
   if (Window)
      UserDerefObjectCo(Window);
   return hWndPrev;
}

/*
  API Call
*/
BOOL
FASTCALL
IntReleaseCapture(VOID)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE ThreadQueue;

   pti = PsGetCurrentThreadWin32Thread();
   ThreadQueue = pti->MessageQueue;

   // Can not release inside WM_CAPTURECHANGED!!
   if (ThreadQueue->QF_flags & QF_CAPTURELOCKED) return FALSE;

   co_UserSetCapture(NULL);

   return TRUE;
}

/*
  API Call
*/
BOOL FASTCALL
co_IntSetForegroundWindow(PWND Window)
{
   if (Window) ASSERT_REFS_CO(Window);

   return co_IntSetForegroundAndFocusWindow(Window, FALSE, TRUE);
}

/*
  API Call
*/
BOOL FASTCALL
co_IntSetForegroundWindowMouse(PWND Window)
{
   if (Window) ASSERT_REFS_CO(Window);

   return co_IntSetForegroundAndFocusWindow(Window, TRUE, FALSE);
}

/*
  API Call
*/
BOOL FASTCALL
IntLockSetForegroundWindow(UINT uLockCode)
{
   ULONG Err = ERROR_ACCESS_DENIED;
   PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();
   switch (uLockCode)
   {
      case LSFW_LOCK:
         if ( CanForceFG(ppi) && !gppiLockSFW )
         {
            gppiLockSFW = ppi;
            return TRUE;
         }
         break;
      case LSFW_UNLOCK:
         if ( gppiLockSFW == ppi)
         {
            gppiLockSFW = NULL;
            return TRUE;
         }
         break;
      default:
         Err = ERROR_INVALID_PARAMETER;
   }
   EngSetLastError(Err);
   return FALSE;
}

/*
  API Call
*/
BOOL FASTCALL
IntAllowSetForegroundWindow(DWORD dwProcessId)
{
   PPROCESSINFO ppi, ppiCur;
   PEPROCESS Process = NULL;

   ppi = NULL;
   if (dwProcessId != ASFW_ANY)
   {
      if (!NT_SUCCESS(PsLookupProcessByProcessId(UlongToHandle(dwProcessId), &Process)))
      {
         EngSetLastError(ERROR_INVALID_PARAMETER);
         return FALSE;
      }
      ppi = PsGetProcessWin32Process(Process);
      if (!ppi)
      {
         ObDereferenceObject(Process);
         return FALSE;
      }
   }
   ppiCur = PsGetCurrentProcessWin32Process();
   if (!CanForceFG(ppiCur))
   {
      if (Process) ObDereferenceObject(Process);
      EngSetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
   }
   if (dwProcessId == ASFW_ANY)
   {  // All processes will be enabled to set the foreground window.
      //ERR("ptiLastInput is CLEARED!!\n");
      ptiLastInput = NULL;
   }
   else
   {  // Rule #3, last input event in force.
      ERR("ptiLastInput is SET!!\n");
      //ptiLastInput = ppi->ptiList; // See CORE-6384 & CORE-7030.
      ObDereferenceObject(Process);
   }
   return TRUE;
}

/*
 * @implemented
 */
HWND APIENTRY
NtUserGetForegroundWindow(VOID)
{
   HWND Ret;

   TRACE("Enter NtUserGetForegroundWindow\n");
   UserEnterShared();

   /* A thread of a desktop without the input has no foreground window: the foreground window is
      on the other desktop (the Wine user32 winstation test expects NULL there) */
   if (IntIsThreadOnInputDesktop(PsGetCurrentThreadWin32Thread()))
      Ret = UserGetForegroundWindow();
   else
      Ret = NULL;

   TRACE("Leave NtUserGetForegroundWindow, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

HWND APIENTRY
NtUserSetActiveWindow(HWND hWnd)
{
   USER_REFERENCE_ENTRY Ref;
   HWND hWndPrev;
   PWND Window, pwndPrev;
   HWND Ret = NULL;

   TRACE("Enter NtUserSetActiveWindow(%p)\n", hWnd);
   UserEnterExclusive();

   Window = NULL;
   if (hWnd)
   {
      if (!(Window = UserGetWindowObject(hWnd)))
      {
         ERR("NtUserSetActiveWindow: Invalid handle 0x%p!\n",hWnd);
         goto Exit; // Return NULL
      }
   }

   if (Window)
      UserEndAppStarting(Window);

   if (!Window ||
        Window->head.pti->MessageQueue == gptiCurrent->MessageQueue)
   {
      pwndPrev = gptiCurrent->MessageQueue->spwndActive;
      hWndPrev = (pwndPrev ? UserHMGetHandle(pwndPrev) : NULL);
      if (Window) UserRefObjectCo(Window, &Ref);
      UserSetActiveWindow(Window);
      if (Window) UserDerefObjectCo(Window);
      Ret = ((hWndPrev && IntIsWindow(hWndPrev)) ? hWndPrev : NULL);
   }

Exit:
   TRACE("Leave NtUserSetActiveWindow, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
HWND APIENTRY
NtUserSetCapture(HWND hWnd)
{
   HWND Ret;

   TRACE("Enter NtUserSetCapture(%p)\n", hWnd);
   UserEnterExclusive();

   Ret = co_UserSetCapture(hWnd);

   TRACE("Leave NtUserSetCapture, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
HWND APIENTRY
NtUserSetFocus(HWND hWnd)
{
   PWND Window;
   USER_REFERENCE_ENTRY Ref;
   HWND ret = NULL;

   TRACE("Enter NtUserSetFocus(%p)\n", hWnd);
   UserEnterExclusive();

   if (hWnd)
   {
      if (!(Window = UserGetWindowObject(hWnd)))
      {
         ERR("NtUserSetFocus: Invalid handle 0x%p!\n",hWnd);
         goto Exit; // Return NULL
      }

      UserEndAppStarting(Window);
      UserRefObjectCo(Window, &Ref);
      ret = co_UserSetFocus(Window);
      UserDerefObjectCo(Window);
   }
   else
   {
      ret = co_UserSetFocus(NULL);
   }

Exit:
   TRACE("Leave NtUserSetFocus, ret=%p\n", ret);
   UserLeave();
   return ret;
}

/* EOF */

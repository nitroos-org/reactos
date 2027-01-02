/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Windows
 * FILE:             win32ss/user/ntuser/window.c
 * PROGRAMERS:       Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                   Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include <win32k.h>
#include <immdev.h>
#include <unaligned.h>

DBG_DEFAULT_CHANNEL(UserWnd);

INT gNestedWindowLimit = 50;

/*
 * Windows Server 2022, measured (32 and 64 bit): a window is at most 50 levels below the desktop (a top-level
 * window is level 1). CreateWindowEx of a child one level deeper and SetParent that would put a window of the
 * moved subtree one level deeper fail with ERROR_INVALID_PARAMETER. Painting, invalidation, destruction and the
 * searches of the window tree recurse once per level on the kernel stack.
 */
#define USER_MAX_WINDOW_LEVEL 50

/* The level of a window: 0 for the desktop and the message window, 1 for their children */
static ULONG
IntWindowLevel(PWND Wnd)
{
   ULONG Level = 0;

   while (Wnd && Wnd->spwndParent)
   {
      Level++;
      Wnd = Wnd->spwndParent;
   }
   return Level;
}

/* Whether the subtree of Wnd fits below NewParent; the subtree is walked without recursion */
static BOOL
IntWindowSubtreeFits(PWND Wnd, PWND NewParent)
{
   ULONG Room = USER_MAX_WINDOW_LEVEL - min(IntWindowLevel(NewParent), USER_MAX_WINDOW_LEVEL);
   ULONG Depth = 1;
   PWND Cur = Wnd;

   if (Room < 1) return FALSE;
   for (;;)
   {
      if (Cur->spwndChild)
      {
         Cur = Cur->spwndChild;
         if (++Depth > Room) return FALSE;
         continue;
      }
      while (Cur != Wnd && !Cur->spwndNext)
      {
         Cur = Cur->spwndParent;
         Depth--;
      }
      if (Cur == Wnd) return TRUE;
      Cur = Cur->spwndNext;
   }
}

PWINDOWLIST gpwlList = NULL;
PWINDOWLIST gpwlCache = NULL;

/* HELPER FUNCTIONS ***********************************************************/

PVOID FASTCALL
IntReAllocatePoolWithTag(
    POOL_TYPE PoolType,
    PVOID pOld,
    SIZE_T cbOld,
    SIZE_T cbNew,
    ULONG Tag)
{
    PVOID pNew = ExAllocatePoolWithTag(PoolType, cbNew, Tag);
    if (!pNew)
        return NULL;

    RtlCopyMemory(pNew, pOld, min(cbOld, cbNew));
    ExFreePoolWithTag(pOld, Tag);
    return pNew;
}

BOOL FASTCALL UserUpdateUiState(PWND Wnd, WPARAM wParam)
{
    WORD Action = LOWORD(wParam);
    WORD Flags = HIWORD(wParam);

    if (Flags & ~(UISF_HIDEFOCUS | UISF_HIDEACCEL | UISF_ACTIVE))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    switch (Action)
    {
        case UIS_INITIALIZE:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;

        case UIS_SET:
            if (Flags & UISF_HIDEFOCUS)
                Wnd->HideFocus = TRUE;
            if (Flags & UISF_HIDEACCEL)
                Wnd->HideAccel = TRUE;
            break;

        case UIS_CLEAR:
            if (Flags & UISF_HIDEFOCUS)
                Wnd->HideFocus = FALSE;
            if (Flags & UISF_HIDEACCEL)
                Wnd->HideAccel = FALSE;
            break;
    }

    return TRUE;
}

PWND FASTCALL IntGetWindowObject(HWND hWnd)
{
   PWND Window;

   if (!hWnd) return NULL;

   Window = UserGetWindowObject(hWnd);
   if (Window)
      Window->head.cLockObj++;

   return Window;
}

PWND FASTCALL VerifyWnd(PWND pWnd)
{
    ULONG Error;

    if (!pWnd ||
        (pWnd->state & WNDS_DESTROYED) ||
        (pWnd->state2 & WNDS2_INDESTROY))
    {
        return NULL;
    }

    Error = EngGetLastError();

    if (UserObjectInDestroy(UserHMGetHandle(pWnd)))
        pWnd = NULL;

    EngSetLastError(Error);
    return pWnd;
}

PWND FASTCALL ValidateHwndNoErr(HWND hWnd)
{
    PWND Window;

    if (!hWnd)
        return NULL;

    Window = (PWND)UserGetObjectNoErr(gHandleTable, hWnd, TYPE_WINDOW);
    if (!Window || (Window->state & WNDS_DESTROYED))
        return NULL;

    return Window;
}

/* ValidateHwndNoErr for the system walking the window tree on its own account (input routing):
   the job handle limit of the process whose thread runs the walk does not hide windows from it */
PWND FASTCALL ValidateHwndNoJob(HWND hWnd)
{
    PWND Window;

    if (!hWnd)
        return NULL;

    Window = (PWND)UserGetObjectNoJob(gHandleTable, hWnd, TYPE_WINDOW);
    if (!Window || (Window->state & WNDS_DESTROYED))
        return NULL;

    return Window;
}

/* Temp HACK */
PWND FASTCALL UserGetWindowObject(HWND hWnd)
{
    PWND Window;

   if (!hWnd)
   {
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return NULL;
   }

   Window = (PWND)UserGetObject(gHandleTable, hWnd, TYPE_WINDOW);
   if (!Window || 0 != (Window->state & WNDS_DESTROYED))
   {
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return NULL;
   }

   return Window;
}

ULONG FASTCALL
IntSetStyle( PWND pwnd, ULONG set_bits, ULONG clear_bits )
{
    ULONG styleOld, styleNew;
    styleOld = pwnd->style;
    styleNew = (pwnd->style | set_bits) & ~clear_bits;
    if (styleNew == styleOld) return styleNew;
    pwnd->style = styleNew;
    if ((styleOld ^ styleNew) & WS_VISIBLE) // State Change.
    {
       if (styleOld & WS_VISIBLE) pwnd->head.pti->cVisWindows--;
       if (styleNew & WS_VISIBLE) pwnd->head.pti->cVisWindows++;
       if (styleNew & WS_VISIBLE) pwnd->MaxMovedHidden = 0;
       IntRecountDirtyWindow( pwnd );
       DceResetActiveDCEs( pwnd );
    }
    return styleOld;
}

/*
 * IntIsWindow
 *
 * The function determines whether the specified window handle identifies
 * an existing window.
 *
 * Parameters
 *    hWnd
 *       Handle to the window to test.
 *
 * Return Value
 *    If the window handle identifies an existing window, the return value
 *    is TRUE. If the window handle does not identify an existing window,
 *    the return value is FALSE.
 */

BOOL FASTCALL
IntIsWindow(HWND hWnd)
{
   PWND Window;

   if (!(Window = UserGetWindowObject(hWnd)))
   {
      return FALSE;
   }

   return TRUE;
}

BOOL FASTCALL
IntIsWindowVisible(PWND Wnd)
{
   PWND Temp = Wnd;
   for (;;)
   {
      if (!Temp) return TRUE;
      if (!(Temp->style & WS_VISIBLE)) break;
      if (Temp->style & WS_MINIMIZE && Temp != Wnd) break;
      if (Temp->fnid == FNID_DESKTOP) return TRUE;
      Temp = Temp->spwndParent;
   }
   return FALSE;
}

PWND FASTCALL
IntGetParent(PWND Wnd)
{
   if (Wnd->style & WS_POPUP)
   {
      return Wnd->spwndOwner;
   }
   else if (Wnd->style & WS_CHILD)
   {
      return Wnd->spwndParent;
   }

   return NULL;
}

BOOL
FASTCALL
IntEnableWindow( HWND hWnd, BOOL bEnable )
{
   BOOL Update;
   PWND pWnd;
   UINT bIsDisabled;
   USER_REFERENCE_ENTRY Ref;

   if(!(pWnd = UserGetWindowObject(hWnd)))
   {
      return FALSE;
   }

   /* WM_CANCELMODE and the loss of the focus call the window's thread, which may
      destroy the window meanwhile */
   UserRefObjectCo(pWnd, &Ref);

   /* check if updating is needed */
   bIsDisabled = !!(pWnd->style & WS_DISABLED);
   Update = bIsDisabled;

    if (bEnable)
    {
       IntSetStyle( pWnd, 0, WS_DISABLED );
    }
    else
    {
       Update = !bIsDisabled;

       co_IntSendMessage( hWnd, WM_CANCELMODE, 0, 0);

       /* Remove keyboard focus from that window if it had focus */
       if (hWnd == IntGetThreadFocusWindow())
       {
          TRACE("IntEnableWindow SF NULL\n");
          co_UserSetFocus(NULL);
       }
       if (!(pWnd->state & WNDS_DESTROYED))
          IntSetStyle( pWnd, WS_DISABLED, 0 );
    }

    if (Update && !(pWnd->state & WNDS_DESTROYED))
    {
        IntNotifyWinEvent(EVENT_OBJECT_STATECHANGE, pWnd, OBJID_WINDOW, CHILDID_SELF, 0);
        co_IntSendMessage(hWnd, WM_ENABLE, (LPARAM)bEnable, 0);
    }
    UserDerefObjectCo(pWnd);
    // Return nonzero if it was disabled, or zero if it wasn't:
    return bIsDisabled;
}

/*
 * IntWinListChildren
 *
 * Compile a list of all child window handles from given window.
 *
 * Remarks
 *    This function is similar to Wine WIN_ListChildren. The caller
 *    must free the returned list with ExFreePool.
 */

HWND* FASTCALL
IntWinListChildren(PWND Window)
{
    PWND Child;
    HWND *List;
    UINT Index, NumChildren = 0;

    if (!Window) return NULL;

    for (Child = Window->spwndChild; Child; Child = Child->spwndNext)
    {
        ++NumChildren;
    }

    List = ExAllocatePoolWithTag(PagedPool, (NumChildren + 1) * sizeof(HWND), USERTAG_WINDOWLIST);
    if(!List)
    {
        ERR("Failed to allocate memory for children array\n");
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    Index = 0;
    for (Child = Window->spwndChild; Child; Child = Child->spwndNext)
    {
        List[Index++] = UserHMGetHandle(Child);
    }
    List[Index] = NULL;

    return List;
}

static BOOL
IntWndIsDefaultIme(_In_ PWND Window)
{
    PTHREADINFO pti = Window->head.pti;

    return (IS_IMM_MODE() && !(pti->TIF_flags & TIF_INCLEANUP) &&
            Window == pti->spwndDefaultIme);
}

HWND* FASTCALL
IntWinListOwnedPopups(PWND Window)
{
    PWND Child, Desktop;
    HWND *List;
    UINT Index, NumOwned = 0;

    Desktop = co_GetDesktopWindow(Window);
    if (!Desktop)
        return NULL;

    for (Child = Desktop->spwndChild; Child; Child = Child->spwndNext)
    {
        if (Child->spwndOwner == Window && !IntWndIsDefaultIme(Child))
            ++NumOwned;
    }

    List = ExAllocatePoolWithTag(PagedPool, (NumOwned + 1) * sizeof(HWND), USERTAG_WINDOWLIST);
    if (!List)
    {
        ERR("Failed to allocate memory for children array\n");
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    Index = 0;
    for (Child = Desktop->spwndChild; Child; Child = Child->spwndNext)
    {
        if (Child->spwndOwner == Window && !IntWndIsDefaultIme(Child))
            List[Index++] = UserHMGetHandle(Child);
    }
    List[Index] = NULL;

    return List;
}

/* The top-level window above pWnd. NULL when that window was destroyed: a window of another thread
   (another process, with SetParent) outlives a parent that its thread destroyed, until its own thread
   reaps it; a destroyed window can be neither activated nor focused. */
PWND FASTCALL
IntGetNonChildAncestor(PWND pWnd)
{
   while(pWnd && (pWnd->style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
      pWnd = pWnd->spwndParent;
   if (pWnd && (pWnd->state & WNDS_DESTROYED))
      return NULL;
   return pWnd;
}

/* The parent chain of Wnd does not lead to a desktop window: an ancestor of another thread was destroyed
   while Wnd stayed alive. co_UserFreeWindow only sends such a child WM_ASYNC_DESTROYWINDOW (from a dying
   thread: queued), so it keeps its destroyed parent until its own thread processes that message or exits.
   Windows keeps it the same way (GetParent still returns the destroyed parent) and refuses SetParent,
   SetWindowPos and child creation on it (user32 winetest win.c test_thread_exit_destroy). The destroyed
   parent has no parent, class or visible style any more. */
BOOL FASTCALL
IntIsWindowOrphaned(PWND Wnd)
{
   PWND pwnd;

   if (!Wnd)
      return FALSE;
   for (pwnd = Wnd->spwndParent; pwnd; pwnd = pwnd->spwndParent)
   {
      if (pwnd->state & WNDS_DESTROYED)
         return TRUE;
      if (pwnd->fnid == FNID_DESKTOP || pwnd->fnid == FNID_MESSAGEWND)
         return FALSE;
   }
   /* the chain ended without a desktop window (only a desktop or message window has no parent) */
   return Wnd->spwndParent != NULL;
}

BOOL FASTCALL
IntIsTopLevelWindow(PWND pWnd)
{
   if ( pWnd->spwndParent &&
        pWnd->spwndParent == co_GetDesktopWindow(pWnd) ) return TRUE;
   return FALSE;
}

BOOL FASTCALL
IntValidateOwnerDepth(PWND Wnd, PWND Owner)
{
   INT Depth = 1;
   for (;;)
   {
      if ( !Owner ) return gNestedWindowLimit >= Depth;
      if (Owner == Wnd) break;
      Owner = Owner->spwndOwner;
      Depth++;
   }
   return FALSE;
}

HWND FASTCALL
IntGetWindow(HWND hWnd,
          UINT uCmd)
{
    PWND Wnd, FoundWnd;
    HWND Ret = NULL;

    Wnd = ValidateHwndNoErr(hWnd);
    if (!Wnd)
        return NULL;

    FoundWnd = NULL;
    switch (uCmd)
    {
            case GW_OWNER:
                if (Wnd->spwndOwner != NULL)
                    FoundWnd = Wnd->spwndOwner;
                break;

            case GW_HWNDFIRST:
                if(Wnd->spwndParent != NULL)
                {
                    FoundWnd = Wnd->spwndParent;
                    if (FoundWnd->spwndChild != NULL)
                        FoundWnd = FoundWnd->spwndChild;
                }
                break;
            case GW_HWNDNEXT:
                if (Wnd->spwndNext != NULL)
                    FoundWnd = Wnd->spwndNext;
                break;

            case GW_HWNDPREV:
                if (Wnd->spwndPrev != NULL)
                    FoundWnd = Wnd->spwndPrev;
                break;

            case GW_CHILD:
                if (Wnd->spwndChild != NULL)
                    FoundWnd = Wnd->spwndChild;
                break;

            case GW_HWNDLAST:
                FoundWnd = Wnd;
                while ( FoundWnd->spwndNext != NULL)
                    FoundWnd = FoundWnd->spwndNext;
                break;

            default:
                EngSetLastError(ERROR_INVALID_GW_COMMAND);
                break;
    }

    if (FoundWnd != NULL)
        Ret = UserHMGetHandle(FoundWnd);
    return Ret;
}

DWORD FASTCALL IntGetWindowContextHelpId( PWND pWnd )
{
   DWORD HelpId;

   do
   {
      HelpId = HandleToUlong(UserGetProp(pWnd, gpsi->atomContextHelpIdProp, TRUE));
      if (!HelpId) break;
      pWnd = IntGetParent(pWnd);
   }
   while (pWnd && pWnd->fnid != FNID_DESKTOP);
   return HelpId;
}


VOID
FASTCALL
IntRemoveTrackMouseEvent(
    PDESKTOP pDesk);

/***********************************************************************
 *           IntSendDestroyMsg
 */
static void IntSendDestroyMsg(HWND hWnd)
{
   PTHREADINFO ti;
   PWND Window;
   USER_REFERENCE_ENTRY Ref;

   ti = PsGetCurrentThreadWin32Thread();
   Window = UserGetWindowObject(hWnd);

   /* Held for the whole function: the calls below leave the lock, and the children are sent through here
      without a hold of their own. The activation, the focus and the caret run window procedures and hooks:
      the window is looked for again after each of them */
   if (Window)
      UserRefObjectCo(Window, &Ref);

   if (Window)
   {
      /*
       * Look whether the focus is within the tree of windows
       * we will be destroying.
       */
      // Rule #1
      if ( ti->MessageQueue->spwndActive == Window || // Fixes CORE-106 RegSvr32 exit and return focus to CMD.
          (ti->MessageQueue->spwndActive == NULL && Window->head.rpdesk &&
           ti->MessageQueue == Window->head.rpdesk->ActiveMessageQueue) )
      {
         co_WinPosActivateOtherWindow(Window);
         if (!IntIsWindow(hWnd))
            goto Done;
      }

      /* Fixes CMD properties closing and returning focus to CMD */
      if (ti->MessageQueue->spwndFocus == Window)
      {
         if ((Window->style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
         {
            co_UserSetFocus(Window->spwndParent);
         }
         else
         {
            co_UserSetFocus(NULL);
         }
         if (!IntIsWindow(hWnd))
            goto Done;
      }

      if (ti->MessageQueue->CaretInfo.hWnd == UserHMGetHandle(Window))
      {
         co_IntDestroyCaret(ti);
         if (!IntIsWindow(hWnd))
            goto Done;
      }

      /* If the window being destroyed is currently tracked... */
      if (ti->rpdesk && ti->rpdesk->spwndTrack == Window)
      {
          IntRemoveTrackMouseEvent(ti->rpdesk);
      }
   }

   /* If the window being destroyed is the current clipboard owner... */
   if (ti->ppi->prpwinsta != NULL && Window == ti->ppi->prpwinsta->spwndClipOwner)
   {
       /* ... make it release the clipboard */
       UserClipboardRelease(Window);
   }

   /* Send the WM_DESTROY to the window */
   co_IntSendMessage(hWnd, WM_DESTROY, 0, 0);

   /*
    * This WM_DESTROY message can trigger re-entrant calls to DestroyWindow
    * make sure that the window still exists when we come back.
    */
   if (Window && IntIsWindow(hWnd) && !(Window->state & WNDS_DESTROYED))
   {
      HWND* pWndArray;
      USER_HELD_POOL_ENTRY HeldList;
      int i;

      if (!(pWndArray = IntWinListChildren( Window ))) goto Done;

      /* The children's WM_DESTROY: the list goes with the thread if it ends in one */
      UserHoldPoolCo(pWndArray, USERTAG_WINDOWLIST, &HeldList);
      for (i = 0; pWndArray[i]; i++)
      {
         if (IntIsWindow( pWndArray[i] )) IntSendDestroyMsg( pWndArray[i] );
      }
      UserFreePoolCo(&HeldList);
   }
   else
   {
      TRACE("destroyed itself while in WM_DESTROY!\n");
   }

Done:
   if (Window)
      UserDerefObjectCo(Window);
}

static VOID
UserFreeWindowInfo(PTHREADINFO ti, PWND Wnd)
{
    PCLIENTINFO ClientInfo = GetWin32ClientInfo();

    if (!Wnd) return;

    /* A desktop window is never the callback window of a thread, and a thread that
       frees one for a deleted desktop may not have a TEB at all */
    if (Wnd->head.pti != gptiDesktopThread && NtCurrentTeb() != NULL)
    {
        PVOID UserWnd = DesktopHeapAddressToUser(Wnd);

        CLIENT_ACCESS(if (ClientInfo->CallbackWnd.pWnd == UserWnd)
                      {
                          ClientInfo->CallbackWnd.hWnd = NULL;
                          ClientInfo->CallbackWnd.pWnd = NULL;
                      });
    }

   if (Wnd->strName.Buffer != NULL)
   {
       Wnd->strName.Length = 0;
       Wnd->strName.MaximumLength = 0;
       DesktopHeapFree(Wnd->head.rpdesk,
                       Wnd->strName.Buffer);
       Wnd->strName.Buffer = NULL;
   }

//    DesktopHeapFree(Wnd->head.rpdesk, Wnd);
//    WindowObject->hWnd = NULL;
}

/* A program can show a window again while it is destroyed: it shows the windows an owner has when that owner is
   activated, or it does so in WM_DESTROY. Hidden once more, what is below it is painted and the shell is told.
   The window gets no message for it: it has already had WM_DESTROY. */
static VOID
IntHideDyingWindow(PWND Window)
{
   ASSERT_REFS_CO(Window);

   co_WinPosSetWindowPosEx(Window, NULL, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_DEFERERASE | SWP_HIDEWINDOW,
                           TRUE);
}

/***********************************************************************
 *           co_UserFreeWindow
 *
 * Destroy storage associated to a window. "Internals" p.358
 *
 * This is the "functional" DestroyWindows function i.e. all stuff
 * done in CreateWindow is undone here and not in DestroyWindow :-P
 */
LRESULT co_UserFreeWindow(PWND Window,
                          PPROCESSINFO ProcessData,
                          PTHREADINFO ThreadData,
                          BOOLEAN SendMessages)
{
   HWND *Children;
   HWND *ChildHandle;
   PWND Child;
   PMENU Menu;
   BOOLEAN BelongsToThreadData;
   USER_REFERENCE_ENTRY Ref;

   ASSERT(Window);

   if(Window->state2 & WNDS2_INDESTROY)
   {
      /* The thread of the window ended inside a callback of an earlier free of it (WM_NCDESTROY, a send
         to a child of another thread, a termination in such a wait): that frame never comes back, and the
         window kept its class, handle and links. Its thread cleanup, where no callback runs any more,
         finishes the free. Everything after the marking above WNDS_DESTROYED runs without a callback, so
         a window still without WNDS_DESTROYED is one whose free stopped before that point. */
      if (!(Window->state & WNDS_DESTROYED) && ThreadData == PsGetCurrentThreadWin32Thread() &&
          Window->head.pti == ThreadData && (ThreadData->TIF_flags & TIF_INCLEANUP))
      {
         ERR("Finishing the free of window %p that its thread left in a callback\n", UserHMGetHandle(Window));
         goto ResumeFree;
      }
      TRACE("Tried to call co_UserFreeWindow() twice\n");
      return 0;
   }
   Window->state2 |= WNDS2_INDESTROY;
   /* The thread counts its visible windows: a hidden one was not counted */
   if (Window->style & WS_VISIBLE)
   {
      Window->style &= ~WS_VISIBLE;
      Window->head.pti->cVisWindows--;
      IntRecountDirtyWindow(Window);
   }

   /* remove the window already at this point from the thread window list so we
      don't get into trouble when destroying the thread windows while we're still
      in co_UserFreeWindow() */
   if (!IsListEmpty(&Window->ThreadListEntry))
       RemoveEntryList(&Window->ThreadListEntry);

ResumeFree:
   BelongsToThreadData = IntWndBelongsToThread(Window, ThreadData);

   IntDeRegisterShellHookWindow(Window);

   /* free child windows */
   Children = IntWinListChildren(Window);
   if (Children)
   {
      USER_HELD_POOL_ENTRY HeldChildren;

      /* The sends to children of other threads and the children's own free can end the thread: the list and
         each child are held so that its cleanup gives them back */
      UserHoldPoolCo(Children, USERTAG_WINDOWLIST, &HeldChildren);
      for (ChildHandle = Children; *ChildHandle; ++ChildHandle)
      {
         USER_REFERENCE_ENTRY ChildRef;

         if ((Child = UserGetWindowObject(*ChildHandle)))
         {
            UserRefObjectCo(Child, &ChildRef);
            if (!IntWndBelongsToThread(Child, ThreadData))
            {
               /* send WM_DESTROY messages to windows not belonging to the same thread */
               co_IntSendMessage( UserHMGetHandle(Child), WM_ASYNC_DESTROYWINDOW, 0, 0 );

               /* Still there: its thread did not run the message (this thread is dying, the message
                  waits in the other thread's queue until it next looks at its messages, or that thread
                  dies too). The child keeps this window as its parent, as on Windows; Windows also hides
                  it and it loses the focus of its thread (oracle 2026-11-04: style without WS_VISIBLE,
                  GetFocus() NULL, the capture stays). */
               if (IntIsWindow(*ChildHandle) && Child->spwndParent == Window &&
                   !(Child->state2 & WNDS2_INDESTROY))
               {
                  PUSER_MESSAGE_QUEUE ChildQueue = Child->head.pti->MessageQueue;

                  if (Child->style & WS_VISIBLE)
                     IntSetStyle(Child, 0, WS_VISIBLE);
                  if (ChildQueue && ChildQueue->spwndFocus &&
                      (ChildQueue->spwndFocus == Child || IntIsChildWindow(Child, ChildQueue->spwndFocus)))
                  {
                     ChildQueue->spwndFocus = NULL;
                  }
               }
            }
            else
               co_UserFreeWindow(Child, ProcessData, ThreadData, SendMessages);

            UserDerefObjectCo(Child);
         }
      }
      UserFreePoolCo(&HeldChildren);
   }

   if (SendMessages)
   {
      /*
       * Clear the update region to make sure no WM_PAINT messages will be
       * generated for this window while processing the WM_NCDESTROY.
       */
      co_UserRedrawWindow(Window, NULL, 0,
                          RDW_VALIDATE | RDW_NOFRAME | RDW_NOERASE |
                          RDW_NOINTERNALPAINT | RDW_NOCHILDREN);
      if (BelongsToThreadData)
         co_IntSendMessage(UserHMGetHandle(Window), WM_NCDESTROY, 0, 0);
   }

   /* A menu window keeps its popup state in the desktop heap and a reference on its menu; its server-side
      procedure gives both back at WM_NCDESTROY (and forgets the window as the top popup at WM_DESTROY). No
      message reaches a window whose thread is ending (a program terminated or ended by a logoff while its
      popup menu is open frees the window in its thread cleanup): the menu stayed referenced and was never
      deleted, keeping its owner's process record. Do here what the procedure did not get to do; it runs
      in the kernel and calls nothing back. */
   if (Window->fnid == FNID_MENU)
   {
      LRESULT lResult;

      PopupMenuWndProc(Window, WM_DESTROY, 0, 0, &lResult);
      PopupMenuWndProc(Window, WM_NCDESTROY, 0, 0, &lResult);
   }

   UserClipboardFreeWindow(Window);

   DestroyTimersForWindow(ThreadData, Window);

   /* Unregister hot keys */
   UnregisterWindowHotKeys(Window);

   /* flush the message queue */
   MsqRemoveWindowMessagesFromQueue(Window);

   /* Windows still owned by this one: co_UserDestroyWindow destroys the windows of its thread it owns before it
      sends WM_DESTROY (they keep their owner until then), but the owned windows of other threads stay, and another
      thread can create a window with this owner after that (during the destroy messages). Their owner link keeps
      this window's memory, not its storage (the class, the
      links): every walk of the owner chain would read the freed storage. They have no owner from now on,
      before this window is marked destroyed below (user32 reads the owner of a window without the USER
      lock: once it sees this window destroyed, no window names it as its owner any more). A window created
      later with this owner drops it before it is linked (co_UserCreateWindowEx).
      Every window is looked at, not only the ones linked below the desktop window or the message window:
      a window whose own destroy is under way is unlinked (co_UserDestroyWindow walks its owner chain after
      its messages, IntImeCanDestroyDefIME), and a top-level window that SetParent or a hide moved can be
      linked elsewhere at this moment. The handle table holds them all; the objects of every entry are
      mapped (each holds its desktop, IntReferenceDesktopForObject). Desktop and message windows own
      nothing, and neither does a window that was never made an owner (WndSetOwner marks every owner):
      the pass over the handle table is left out for those, most windows (child windows, controls). */
   if (!IntIsDesktopOwnedWindow(Window) && Window->HasOwned)
   {
      ULONG i;

      for (i = 0; i < gHandleTable->nb_handles; i++)
      {
         PUSER_HANDLE_ENTRY Entry = &gHandleTable->handles[i];
         PWND pwndNode;

         if (Entry->type != TYPE_WINDOW)
            continue;
         pwndNode = Entry->ptr;
         if (pwndNode && pwndNode != Window && pwndNode->spwndOwner == Window)
         {
            WndSetOwner(pwndNode, NULL);
            /* An attachment to this owner lasts until one of the threads ends: a later owner gets its own */
            pwndNode->OwnerAttached = FALSE;
         }
      }
   }

   /* from now on no messages can be sent to this window anymore */
   Window->state |= WNDS_DESTROYED;
   Window->fnid |= FNID_FREED;

   /* don't remove the WINDOWSTATUS_DESTROYING bit */

   /* reset shell window handles */
   if (ThreadData->rpdesk)
   {
      if (UserHMGetHandle(Window) == ThreadData->rpdesk->rpwinstaParent->ShellWindow)
         ThreadData->rpdesk->rpwinstaParent->ShellWindow = NULL;

      if (UserHMGetHandle(Window) == ThreadData->rpdesk->rpwinstaParent->ShellListView)
         ThreadData->rpdesk->rpwinstaParent->ShellListView = NULL;
   }

   if (ThreadData->spwndDefaultIme &&
       ThreadData->spwndDefaultIme->spwndOwner == Window)
   {
      WndSetOwner(ThreadData->spwndDefaultIme, NULL);
   }

   if (IS_IMM_MODE() && Window == ThreadData->spwndDefaultIme)
   {
      UserAssignmentUnlock((PVOID*)&(ThreadData->spwndDefaultIme));
   }

   /* Fixes dialog test_focus breakage due to r66237. */
   if (ThreadData->MessageQueue->spwndFocus == Window)
      ThreadData->MessageQueue->spwndFocus = NULL;

   if (ThreadData->MessageQueue->spwndActive == Window)
      ThreadData->MessageQueue->spwndActive = NULL;

   /* The previous active window too: a window freed here without co_UserDestroyWindow (a child of a
      window being destroyed, that SetParent made a child while it was the previous active window) would
      be left as a plain pointer, read later by the activation (VerifyWnd, can_activate_window). Its own
      thread's queue as well, when another thread frees it (a child of another thread) */
   if (ThreadData->MessageQueue->spwndActivePrev == Window)
      ThreadData->MessageQueue->spwndActivePrev = NULL;
   if (Window->head.pti->MessageQueue &&
       Window->head.pti->MessageQueue->spwndActivePrev == Window)
   {
      Window->head.pti->MessageQueue->spwndActivePrev = NULL;
   }

   /* Every other queue that names this window as its active, focus, previous active or capture window: a
      queue the window's thread shared before it detached (AttachThreadInput, a thread that ended), or the
      window's own queue when another thread frees it. Those pointers hold nothing; left as they are, the
      next activation of that queue read the freed window (IntDeactivateWindow, co_IntSetActiveWindow). The
      queues are those of the threads on the window's desktop (a queue is shared only within a desktop). */
   if (Window->head.rpdesk)
   {
      PLIST_ENTRY Entry;

      for (Entry = Window->head.rpdesk->PtiList.Flink; Entry != &Window->head.rpdesk->PtiList; Entry = Entry->Flink)
      {
         PTHREADINFO ptiNode = CONTAINING_RECORD(Entry, THREADINFO, PtiLink);
         PUSER_MESSAGE_QUEUE Queue = ptiNode->MessageQueue;

         if (!Queue || Queue == ThreadData->MessageQueue)
            continue;
         if (Queue->spwndActive == Window)
            Queue->spwndActive = NULL;
         if (Queue->spwndFocus == Window)
            Queue->spwndFocus = NULL;
         if (Queue->spwndActivePrev == Window)
            Queue->spwndActivePrev = NULL;
         if (Queue->spwndCapture == Window)
            Queue->spwndCapture = NULL;
      }
   }

   if (ThreadData->MessageQueue->spwndCapture == Window)
   {
      IntReleaseCapture();
   }

   //// Now kill those remaining "PAINTING BUG: Thread marked as containing dirty windows" spam!!!
   if ( Window->hrgnUpdate != NULL || Window->state & WNDS_INTERNALPAINT )
   {
      IntUncountDirtyWindow(Window);
      if (Window->hrgnUpdate > HRGN_WINDOW && GreIsHandleValid(Window->hrgnUpdate))
      {
         IntGdiSetRegionOwner(Window->hrgnUpdate, GDI_OBJ_HMGR_POWNED);
         GreDeleteObject(Window->hrgnUpdate);
      }
      Window->hrgnUpdate = NULL;
      Window->state &= ~WNDS_INTERNALPAINT;
   }

   if (Window->state & (WNDS_SENDERASEBACKGROUND|WNDS_SENDNCPAINT))
   {
      Window->state &= ~(WNDS_SENDERASEBACKGROUND|WNDS_SENDNCPAINT);
   }

   if ( ((Window->style & (WS_CHILD|WS_POPUP)) != WS_CHILD) &&
        Window->IDMenu &&
        (Menu = UserGetMenuObject((HMENU)Window->IDMenu)))
   {
      TRACE("UFW: IDMenu %p\n",Window->IDMenu);
      IntDestroyMenuObject(Menu, TRUE);
      Window->IDMenu = 0;
   }

   if (Window->SystemMenu
        && (Menu = UserGetMenuObject(Window->SystemMenu)))
   {
      IntDestroyMenuObject(Menu, TRUE);
      Window->SystemMenu = (HMENU)0;
   }

   IntConsoleWindowLevelForget(UserHMGetHandle(Window));
   GlassBackdropDrop(UserHMGetHandle(Window));
   GlassDecorDrop(UserHMGetHandle(Window));
   UserSpbDrop(Window);
   UserRedirDetachWindow(Window);
   DceFreeWindowDCE(Window);    /* Always do this to catch orphaned DCs */

   IntUnlinkWindow(Window);

   UserLayeredFreeProp(Window);
   IntDdeFreeTrackProp(Window);

   if (Window->PropListItems)
   {
      UserRemoveWindowProps(Window);
      TRACE("Window->PropListItems %lu\n",Window->PropListItems);
      ASSERT(Window->PropListItems==0);
   }

   /* Kill any reference to linked windows. Prev & Next are taken care of in IntUnlinkWindow */
   WndSetOwner(Window, NULL);
   WndSetParent(Window, NULL);
   WndSetChild(Window, NULL);
   WndSetLastActive(Window, NULL);

   UserRefObjectCo(Window, &Ref);
   UserMarkObjectDestroy(Window);

   IntDestroyScrollBars(Window);

   if (Window->pcls->atomClassName == gaGuiConsoleWndClass)
   {
       /* Count only console windows manually */
       co_IntUserManualGuiCheck(FALSE);
   }

   /* dereference the class */
   NT_ASSERT(Window->head.pti != NULL);
   IntDereferenceClass(Window->pcls,
                       Window->head.pti->pDeskInfo,
                       Window->head.pti->ppi);
   Window->pcls = NULL;

   if (Window->hrgnClip)
   {
      IntGdiSetRegionOwner(Window->hrgnClip, GDI_OBJ_HMGR_POWNED);
      GreDeleteObject(Window->hrgnClip);
      Window->hrgnClip = NULL;
   }
   /* A region SetWindowRgn had not applied yet (the window went while its SetWindowPos ran) */
   if (Window->hrgnNewFrame > HRGN_WINDOW)
   {
      IntGdiSetRegionOwner(Window->hrgnNewFrame, GDI_OBJ_HMGR_POWNED);
      GreDeleteObject(Window->hrgnNewFrame);
   }
   Window->hrgnNewFrame = NULL;
   Window->head.pti->cWindows--;

//   ASSERT(Window != NULL);
   UserFreeWindowInfo(Window->head.pti, Window);

   UserDerefObjectCo(Window);
   UserDeleteObject(UserHMGetHandle(Window), TYPE_WINDOW);

   return 0;
}

//
// Same as User32:IntGetWndProc.
//
WNDPROC FASTCALL
IntGetWindowProc(PWND pWnd,
                 BOOL Ansi)
{
   INT i;
   PCLS Class;
   WNDPROC gcpd, Ret = 0;

   ASSERT(UserIsEnteredExclusive());

   Class = pWnd->pcls;

   if (pWnd->state & WNDS_SERVERSIDEWINDOWPROC)
   {
      for ( i = FNID_FIRST; i <= FNID_SWITCH; i++)
      {
         if (IntGetClientProcServer(pWnd->head.pti->ppi, i) == pWnd->lpfnWndProc)
         {
            if (Ansi)
               Ret = IntGetClientProcA(pWnd->head.pti->ppi, i);
            else
               Ret = IntGetClientProcW(pWnd->head.pti->ppi, i);
         }
      }
      return Ret;
   }

   if (Class->fnid == FNID_EDIT)
      Ret = pWnd->lpfnWndProc;
   else
   {
      Ret = pWnd->lpfnWndProc;

      if (Class->fnid <= FNID_GHOST && Class->fnid >= FNID_BUTTON)
      {
         if (Ansi)
         {
            if (IntGetClientProcW(pWnd->head.pti->ppi, Class->fnid) == pWnd->lpfnWndProc)
               Ret = IntGetClientProcA(pWnd->head.pti->ppi, Class->fnid);
         }
         else
         {
            if (IntGetClientProcA(pWnd->head.pti->ppi, Class->fnid) == pWnd->lpfnWndProc)
               Ret = IntGetClientProcW(pWnd->head.pti->ppi, Class->fnid);
         }
      }
      if ( Ret != pWnd->lpfnWndProc)
         return Ret;
   }
   if ( Ansi == !!(pWnd->state & WNDS_ANSIWINDOWPROC) )
      return Ret;

   gcpd = (WNDPROC)UserGetCPD(
                       pWnd,
                      (Ansi ? UserGetCPDA2U : UserGetCPDU2A )|UserGetCPDWindow,
                      (ULONG_PTR)Ret);

   return (gcpd ? gcpd : Ret);
}

static WNDPROC
IntSetWindowProc(PWND pWnd,
                 WNDPROC NewWndProc,
                 BOOL Ansi)
{
   INT i;
   PCALLPROCDATA CallProc;
   PCLS Class;
   WNDPROC Ret, chWndProc = NULL;

   // Retrieve previous window proc.
   Ret = IntGetWindowProc(pWnd, Ansi);

   Class = pWnd->pcls;

   if (IsCallProcHandle(NewWndProc))
   {
      CallProc = UserGetObject(gHandleTable, NewWndProc, TYPE_CALLPROC);
      if (CallProc)
      {  // Reset new WndProc.
         NewWndProc = CallProc->pfnClientPrevious;
         // Reset Ansi from CallProc handle. This is expected with wine "deftest".
         Ansi = !!(CallProc->wType & UserGetCPDU2A);
      }
   }
   // Switch from Client Side call to Server Side call if match. Ref: "deftest".
   for ( i = FNID_FIRST; i <= FNID_SWITCH; i++)
   {
       if (IntGetClientProcW(pWnd->head.pti->ppi, i) == NewWndProc)
       {
          chWndProc = IntGetClientProcServer(pWnd->head.pti->ppi, i);
          break;
       }
       if (IntGetClientProcA(pWnd->head.pti->ppi, i) == NewWndProc)
       {
          chWndProc = IntGetClientProcServer(pWnd->head.pti->ppi, i);
          break;
       }
   }
   // If match, set/reset to Server Side and clear ansi.
   if (chWndProc)
   {
      pWnd->lpfnWndProc = chWndProc;
      pWnd->Unicode = TRUE;
      pWnd->state &= ~WNDS_ANSIWINDOWPROC;
      pWnd->state |= WNDS_SERVERSIDEWINDOWPROC;
   }
   else
   {
      pWnd->Unicode = !Ansi;
      // Handle the state change in here.
      if (Ansi)
         pWnd->state |= WNDS_ANSIWINDOWPROC;
      else
         pWnd->state &= ~WNDS_ANSIWINDOWPROC;

      if (pWnd->state & WNDS_SERVERSIDEWINDOWPROC)
         pWnd->state &= ~WNDS_SERVERSIDEWINDOWPROC;

      if (!NewWndProc) NewWndProc = pWnd->lpfnWndProc;

      if (Class->fnid <= FNID_GHOST && Class->fnid >= FNID_BUTTON)
      {
         if (Ansi)
         {
            if (IntGetClientProcW(pWnd->head.pti->ppi, Class->fnid) == NewWndProc)
               chWndProc = IntGetClientProcA(pWnd->head.pti->ppi, Class->fnid);
         }
         else
         {
            if (IntGetClientProcA(pWnd->head.pti->ppi, Class->fnid) == NewWndProc)
               chWndProc = IntGetClientProcW(pWnd->head.pti->ppi, Class->fnid);
         }
      }
      // Now set the new window proc.
      pWnd->lpfnWndProc = (chWndProc ? chWndProc : NewWndProc);
   }
   return Ret;
}


/* INTERNAL ******************************************************************/

////
//   This fixes a check for children messages that need paint while searching the parents messages!
//   Fixes wine msg:test_paint_messages:WmParentErasePaint ..
////
BOOL FASTCALL
IntIsChildWindow(PWND Parent, PWND BaseWindow)
{
   PWND Window = BaseWindow;
   do
   {
     if ( Window == NULL || (Window->style & (WS_POPUP|WS_CHILD)) != WS_CHILD )
        return FALSE;

     Window = Window->spwndParent;
   }
   while(Parent != Window);
   return TRUE;
}
////

/* Link the window into siblings list. Children and parent are kept in place. */
VOID FASTCALL
IntLinkWindow(
    PWND Wnd,
    PWND WndInsertAfter /* Set to NULL if top sibling */
)
{
    if (Wnd == WndInsertAfter)
    {
        ERR("Trying to link window 0x%p to itself\n", Wnd);
        ASSERT(WndInsertAfter != Wnd);
        return;
    }

    if (WndInsertAfter && WndInsertAfter->spwndParent != Wnd->spwndParent)
    {
        /* Siblings have one parent. A window of another desktop in the list would make
           this window reachable from the wrong desktop window, and it would outlive its
           own desktop heap. */
        ERR("Refusing to link window %p after %p of another parent\n", Wnd, WndInsertAfter);
        WndInsertAfter = NULL;
    }

    WndSetPrev(Wnd, WndInsertAfter);
    if (Wnd->spwndPrev)
    {
        /* Link after WndInsertAfter */
        ASSERT(Wnd != WndInsertAfter->spwndNext);
        WndSetNext(Wnd, WndInsertAfter->spwndNext);
        if (Wnd->spwndNext)
            WndSetPrev(Wnd->spwndNext, Wnd);

        ASSERT(Wnd != Wnd->spwndPrev);
        WndSetNext(Wnd->spwndPrev, Wnd);
    }
    else
    {
        /* Link at the top */
        ASSERT(Wnd != Wnd->spwndParent->spwndChild);
        WndSetNext(Wnd, Wnd->spwndParent->spwndChild);
        if (Wnd->spwndNext)
            WndSetPrev(Wnd->spwndNext, Wnd);

        WndSetChild(Wnd->spwndParent, Wnd);
    }
}

/*
 Note: Wnd->spwndParent can be null if it is the desktop.
*/
VOID FASTCALL IntLinkHwnd(PWND Wnd, HWND hWndPrev)
{
    if (hWndPrev == HWND_NOTOPMOST)
    {
        if (!(Wnd->ExStyle & WS_EX_TOPMOST) && (Wnd->ExStyle2 & WS_EX2_LINKED))
            return;  /* nothing to do */
        Wnd->ExStyle &= ~WS_EX_TOPMOST;
        hWndPrev = HWND_TOP;  /* fallback to the HWND_TOP case */
    }

    IntUnlinkWindow(Wnd);  /* unlink it from the previous location */

    if (hWndPrev == HWND_BOTTOM)
    {
        /* Link in the bottom of the list */
        PWND WndInsertAfter;

        WndInsertAfter = Wnd->spwndParent->spwndChild;
        while (WndInsertAfter && WndInsertAfter->spwndNext)
        {
            WndInsertAfter = WndInsertAfter->spwndNext;
        }

        IntLinkWindow(Wnd, WndInsertAfter);
        Wnd->ExStyle &= ~WS_EX_TOPMOST;
    }
    else if (hWndPrev == HWND_TOPMOST)
    {
        /* Link in the top of the list */
        IntLinkWindow(Wnd, NULL);
        Wnd->ExStyle |= WS_EX_TOPMOST;
    }
    else if (hWndPrev == HWND_TOP)
    {
        /* Link it after the last topmost window */
        PWND WndInsertBefore;

        WndInsertBefore = Wnd->spwndParent->spwndChild;

        if (!(Wnd->ExStyle & WS_EX_TOPMOST))  /* put it above the first non-topmost window */
        {
            while (WndInsertBefore != NULL && WndInsertBefore->spwndNext != NULL)
            {
                if (!(WndInsertBefore->ExStyle & WS_EX_TOPMOST))
                    break;

                if (WndInsertBefore == Wnd->spwndOwner)  /* keep it above owner */
                {
                    Wnd->ExStyle |= WS_EX_TOPMOST;
                    break;
                }
                WndInsertBefore = WndInsertBefore->spwndNext;
            }
        }

        IntLinkWindow(Wnd, WndInsertBefore ? WndInsertBefore->spwndPrev : NULL);
    }
    else
    {
        /* Link it after hWndPrev */
        PWND WndInsertAfter;

        WndInsertAfter = UserGetWindowObject(hWndPrev);
        /* Are we called with an erroneous handle */
        if (WndInsertAfter == NULL)
        {
            /* Link in a default position */
            IntLinkHwnd(Wnd, HWND_TOP);
            return;
        }

        if (Wnd == WndInsertAfter)
        {
            ERR("Trying to link window 0x%p to itself\n", Wnd);
            ASSERT(WndInsertAfter != Wnd);
            // FIXME: IntUnlinkWindow(Wnd) was already called. Continuing as is seems wrong!
        }
        else
        {
            IntLinkWindow(Wnd, WndInsertAfter);
        }

        /* Fix the WS_EX_TOPMOST flag */
        if (!(WndInsertAfter->ExStyle & WS_EX_TOPMOST))
        {
            Wnd->ExStyle &= ~WS_EX_TOPMOST;
        }
        else
        {
            /* A top-level window above a topmost one is topmost */
            if (Wnd->spwndNext && UserIsDesktopWindow(Wnd->spwndParent) &&
                (Wnd->spwndNext->ExStyle & WS_EX_TOPMOST))
            {
                Wnd->ExStyle |= WS_EX_TOPMOST;
            }
        }
    }
    Wnd->ExStyle2 |= WS_EX2_LINKED;
}

/* The input queues of the thread of Wnd and of the thread of its owner. An attachment is counted for each window that
   makes one: a window ends only the one it made itself, another window of the thread can still need the queue (a child
   of a window of the owner's thread, for one) */
static VOID
IntAttachToOwner(_In_ PWND Wnd, _In_ PWND WndOwner, _In_ BOOL fAttach)
{
   if (!fAttach == !Wnd->OwnerAttached)
      return;
   if (NT_SUCCESS(UserAttachThreadInput(Wnd->head.pti, WndOwner->head.pti, fAttach)) || !fAttach)
      Wnd->OwnerAttached = !!fAttach;
}

VOID FASTCALL
IntProcessOwnerSwap(PWND Wnd, PWND WndNewOwner, PWND WndOldOwner)
{
   if (WndOldOwner)
   {
      if (Wnd->head.pti != WndOldOwner->head.pti)
      {
         if (!WndNewOwner ||
              Wnd->head.pti == WndNewOwner->head.pti ||
              WndOldOwner->head.pti != WndNewOwner->head.pti )
         {
            //ERR("ProcessOwnerSwap Old out.\n");
            IntAttachToOwner(Wnd, WndOldOwner, FALSE);
         }
      }
   }
   if (WndNewOwner)
   {
      if (Wnd->head.pti != WndNewOwner->head.pti)
      {
         if (!WndOldOwner ||
              WndOldOwner->head.pti != WndNewOwner->head.pti )
         {
            //ERR("ProcessOwnerSwap New in.\n");
            IntAttachToOwner(Wnd, WndNewOwner, TRUE);
         }
      }
   }
   // FIXME: System Tray checks.
}

static
HWND FASTCALL
IntSetOwner(HWND hWnd, HWND hWndNewOwner)
{
   PWND Wnd, WndOldOwner, WndNewOwner;
   HWND ret;

   Wnd = IntGetWindowObject(hWnd);
   if(!Wnd)
      return NULL;

   WndOldOwner = Wnd->spwndOwner;

   ret = WndOldOwner ? UserHMGetHandle(WndOldOwner) : 0;
   WndNewOwner = UserGetWindowObject(hWndNewOwner);

   if (!WndNewOwner && hWndNewOwner)
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      ret = NULL;
      goto Error;
   }

   /* An owner on another desktop would be referenced from a window of this one: its desktop's heap is freed
      when that desktop goes, with the owner still referenced (as for a parent, see co_IntSetParent) */
   if (WndNewOwner && WndNewOwner->head.rpdesk != Wnd->head.rpdesk)
   {
      ERR("IntSetOwner: owner %p is on another desktop than %p\n", hWndNewOwner, hWnd);
      EngSetLastError(ERROR_INVALID_PARAMETER);
      ret = NULL;
      goto Error;
   }

   /* if parent belongs to a different thread and the window isn't */
   /* top-level, attach the two threads */
   IntProcessOwnerSwap(Wnd, WndNewOwner, WndOldOwner);

   if (IntValidateOwnerDepth(Wnd, WndNewOwner))
   {
      WndSetOwner(Wnd, WndNewOwner);
   }
   else
   {
      IntProcessOwnerSwap(Wnd, WndOldOwner, WndNewOwner);
      EngSetLastError(ERROR_INVALID_PARAMETER);
      ret = NULL;
   }
Error:
   UserDereferenceObject(Wnd);
   return ret;
}

PWND FASTCALL
co_IntSetParent(PWND Wnd, PWND WndNewParent)
{
   PWND WndOldParent, pWndExam;
   BOOL WasVisible;
   POINT pt;
   int swFlags = SWP_NOSIZE|SWP_NOZORDER;

   ASSERT(Wnd);
   ASSERT(WndNewParent);
   ASSERT_REFS_CO(Wnd);
   ASSERT_REFS_CO(WndNewParent);

   if (Wnd == Wnd->head.rpdesk->spwndMessage)
   {
      EngSetLastError(ERROR_ACCESS_DENIED);
      return NULL;
   }

   /* A window in destroy (SetParent from its own WM_NCDESTROY) gets no new parent: the user32 winetest
      win.c ncdestroy_test_proc expects 0 and ERROR_INVALID_PARAMETER, and nothing is hidden first */
   if ((Wnd->state & WNDS_DESTROYED) || (Wnd->state2 & WNDS2_INDESTROY))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   /* Some applications try to set a child as a parent */
   if (IntIsChildWindow(Wnd, WndNewParent))
   {
      TRACE("IntSetParent try to set a child as a parent.\n");
      EngSetLastError( ERROR_INVALID_PARAMETER );
      return NULL;
   }

   pWndExam = WndNewParent; // Load parent Window to examine.
   // Now test for set parent to parent hit.
   while (pWndExam)
   {
      if (Wnd == pWndExam)
      {
         TRACE("IntSetParent Failed Test for set parent to parent!\n");
         EngSetLastError(ERROR_INVALID_PARAMETER);
         return NULL;
      }
      pWndExam = pWndExam->spwndParent;
   }

   /* No window deeper than the nesting limit, also of the moved subtree */
   if (!IntWindowSubtreeFits(Wnd, WndNewParent))
   {
      TRACE("IntSetParent: the subtree would be nested too deep\n");
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   /*
    * Windows hides the window first, then shows it again
    * including the WM_SHOWWINDOW messages and all
    */
   WasVisible = co_WinPosShowWindow(Wnd, SW_HIDE);

   /* Hiding sends messages to the window's thread: the window, or the new parent, can have been destroyed
      there (both are held, their storage is gone). Linking either would put a freed window into a list of
      siblings (every walk of it reads the freed storage), or a child below a freed parent */
   if ((Wnd->state & WNDS_DESTROYED) || (Wnd->state2 & WNDS2_INDESTROY) ||
       (WndNewParent->state & WNDS_DESTROYED) || (WndNewParent->state2 & WNDS2_INDESTROY))
   {
      ERR("IntSetParent: the window or its new parent was destroyed while it was hidden\n");
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      return NULL;
   }

   /*
    * The messages of the hide (they reach the window's procedure, also of this thread) can have moved the new
    * parent below the window itself: linking it then would make the window its own ancestor, a loop in the tree
    * that every recursive walk of a subtree follows until the kernel stack overflows. Walk the parent chain
    * itself, as before the hide (IntIsChildWindow stops at a window without WS_CHILD, and a top-level window
    * moved by SetParent keeps its style). Then the nesting, which the hide can have changed as well.
    */
   for (pWndExam = WndNewParent; pWndExam; pWndExam = pWndExam->spwndParent)
   {
      if (pWndExam == Wnd)
      {
         ERR("IntSetParent: the new parent was moved below the window while it was hidden\n");
         EngSetLastError(ERROR_INVALID_PARAMETER);
         return NULL;
      }
   }
   if (!IntWindowSubtreeFits(Wnd, WndNewParent))
   {
      TRACE("IntSetParent: the tree changed while the window was hidden\n");
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   /* Windows allows the window to belong to another process (WebView2 hosting: the host process
      re-parents the browser process' window into its own). The two threads are attached below. */

   WndOldParent = Wnd->spwndParent;

   if ( WndOldParent &&
        WndOldParent->ExStyle & WS_EX_LAYOUTRTL)
      pt.x = Wnd->rcWindow.right;
   else
      pt.x = Wnd->rcWindow.left;
   pt.y = Wnd->rcWindow.top;

   IntScreenToClient(WndOldParent, &pt);

   if (WndOldParent) UserReferenceObject(WndOldParent); /* Caller must deref */

   /* Even if WndNewParent == WndOldParent continue because the
    * child window (Wnd) should be moved to the top of the z-order */

   /* Unlink the window from the siblings list */
   IntUnlinkWindow(Wnd);
   Wnd->ExStyle2 &= ~WS_EX2_LINKED;

   /* Set the new parent */
   WndSetParent(Wnd, WndNewParent);

   if (Wnd->style & WS_CHILD &&
       Wnd->spwndOwner &&
       Wnd->spwndOwner->ExStyle & WS_EX_TOPMOST)
   {
      ERR("SetParent Top Most from Pop up\n");
      Wnd->ExStyle |= WS_EX_TOPMOST;
   }

   /* Link the window with its new siblings */
   IntLinkHwnd(Wnd,
               ((0 == (Wnd->ExStyle & WS_EX_TOPMOST) &&
               UserIsDesktopWindow(WndNewParent)) ? HWND_TOP : HWND_TOPMOST));

   if ( WndNewParent == co_GetDesktopWindow(Wnd) &&
       !(Wnd->style & WS_CLIPSIBLINGS) )
   {
      Wnd->style |= WS_CLIPSIBLINGS;
      DceResetActiveDCEs(Wnd);
   }

   /* if parent belongs to a different thread and the window isn't */
   /* top-level, attach the two threads */
   if ((Wnd->style & (WS_CHILD|WS_POPUP)) == WS_CHILD)
   {
      /* the old parent, not the new one (Wnd->spwndParent already is the new one): a window moved
         from a parent of another thread to the desktop was never detached */
      if ( WndOldParent != co_GetDesktopWindow(Wnd))
      {
         if (WndOldParent && (Wnd->head.pti != WndOldParent->head.pti))
         {
            //ERR("SetParent Old out.\n");
            UserAttachThreadInput(Wnd->head.pti, WndOldParent->head.pti, FALSE);
         }
      }
      if ( WndNewParent != co_GetDesktopWindow(Wnd))
      {
         if (Wnd->head.pti != WndNewParent->head.pti)
         {
            //ERR("SetParent New in.\n");
            UserAttachThreadInput(Wnd->head.pti, WndNewParent->head.pti, TRUE);
         }
      }
   }

   if (UserIsMessageWindow(WndOldParent) || UserIsMessageWindow(WndNewParent))
      swFlags |= SWP_NOACTIVATE;

   IntNotifyWinEvent(EVENT_OBJECT_PARENTCHANGE, Wnd ,OBJID_WINDOW, CHILDID_SELF, WEF_SETBYWNDPTI);
   /*
    * SetParent additionally needs to make hwnd the top window
    * in the z-order and send the expected WM_WINDOWPOSCHANGING and
    * WM_WINDOWPOSCHANGED notification messages.
    */
   //ERR("IntSetParent SetWindowPos 1\n");
   co_WinPosSetWindowPos( Wnd,
                         (0 == (Wnd->ExStyle & WS_EX_TOPMOST) ? HWND_TOP : HWND_TOPMOST),
                          pt.x, pt.y, 0, 0, swFlags);
   //ERR("IntSetParent SetWindowPos 2 X %d Y %d\n",pt.x, pt.y);
   if (WasVisible) co_WinPosShowWindow(Wnd, SW_SHOWNORMAL);

   return WndOldParent;
}

HWND FASTCALL
co_UserSetParent(HWND hWndChild, HWND hWndNewParent)
{
   PWND Wnd = NULL, WndParent = NULL, WndOldParent;
   HWND hWndOldParent = NULL;
   USER_REFERENCE_ENTRY Ref, ParentRef;

   if (IntIsBroadcastHwnd(hWndChild) || IntIsBroadcastHwnd(hWndNewParent))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   if (UserIsDesktopWindow(ValidateHwndNoErr(hWndChild)))
   {
      ERR("UserSetParent Access Denied!\n");
      EngSetLastError(ERROR_ACCESS_DENIED);
      return NULL;
   }

   if (!(Wnd = UserGetWindowObject(hWndChild)))
   {
      ERR("UserSetParent Bad Child!\n");
      return NULL;
   }

   if (hWndNewParent)
   {
      if (!(WndParent = UserGetWindowObject(hWndNewParent)))
      {
         ERR("UserSetParent Bad New Parent!\n");
         return NULL;
      }
   }
   else
   {
      /* NULL = the desktop window of the child's own desktop, not of the input desktop */
      if (!(WndParent = co_GetDesktopWindow(Wnd)))
      {
         EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
         return NULL;
      }
   }

   /* A window and its parent live in the heap of the same desktop: a parent on another
      desktop would link the window into that desktop's window lists, which outlive or
      are outlived by the window's own desktop heap (see IntLinkWindow) */
   if (WndParent->head.rpdesk != Wnd->head.rpdesk)
   {
      ERR("UserSetParent: parent %p is on another desktop than %p\n", hWndNewParent, hWndChild);
      /* Windows 10 22H2 (oracle, 2026-11-03): SetParent returns NULL with ERROR_INVALID_PARAMETER,
         from a thread on either desktop, and the parent is left unchanged */
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   /* A window whose parent of another thread (process) was destroyed cannot be adopted, and cannot
      adopt: Windows fails with ERROR_INVALID_PARAMETER (user32 winetest win.c test_thread_exit_destroy) */
   if (IntIsWindowOrphaned(Wnd) || IntIsWindowOrphaned(WndParent))
   {
      ERR("UserSetParent: %p or %p is below a destroyed window\n", hWndChild, hWndNewParent);
      EngSetLastError(ERROR_INVALID_PARAMETER);
      return NULL;
   }

   UserRefObjectCo(Wnd, &Ref);
   UserRefObjectCo(WndParent, &ParentRef);
   //ERR("Enter co_IntSetParent\n");
   WndOldParent = co_IntSetParent(Wnd, WndParent);
   //ERR("Leave co_IntSetParent\n");
   UserDerefObjectCo(WndParent);
   UserDerefObjectCo(Wnd);

   if (WndOldParent)
   {
      hWndOldParent = UserHMGetHandle(WndOldParent);
      UserDereferenceObject(WndOldParent);
   }

   return hWndOldParent;
}

/* Unlink the window from siblings. Children and parent are kept in place. */
VOID FASTCALL
IntUnlinkWindow(PWND Wnd)
{
    ASSERT(Wnd != Wnd->spwndNext);
    ASSERT(Wnd != Wnd->spwndPrev);

    if (Wnd->spwndNext)
        WndSetPrev(Wnd->spwndNext, Wnd->spwndPrev);

    if (Wnd->spwndPrev)
        WndSetNext(Wnd->spwndPrev, Wnd->spwndNext);

    if (Wnd->spwndParent && Wnd->spwndParent->spwndChild == Wnd)
        WndSetChild(Wnd->spwndParent, Wnd->spwndNext);

    WndSetPrev(Wnd, NULL);
    WndSetNext(Wnd, NULL);
}

BOOL FASTCALL IntGrowHwndList(PWINDOWLIST *ppwl)
{
    PWINDOWLIST pwlOld, pwlNew;
    SIZE_T ibOld, ibNew;

#define GROW_COUNT 8
    pwlOld = *ppwl;
    ibOld = (LPBYTE)pwlOld->phwndLast - (LPBYTE)pwlOld;
    ibNew = ibOld + GROW_COUNT * sizeof(HWND);
#undef GROW_COUNT
    pwlNew = IntReAllocatePoolWithTag(PagedPool, pwlOld, ibOld, ibNew, USERTAG_WINDOWLIST);
    if (!pwlNew)
        return FALSE;

    pwlNew->phwndLast = (HWND *)((LPBYTE)pwlNew + ibOld);
    pwlNew->phwndEnd = (HWND *)((LPBYTE)pwlNew + ibNew);
    *ppwl = pwlNew;
    return TRUE;
}

/*
 * Adds the window and, with IACE_CHILDREN, all its descendants (pre-order, a window before its children) to the list;
 * with IACE_LIST also the siblings that follow it. A walk with the parent links, not a recursion: no stack is used
 * per level of the tree. A failed growth leaves the list bad (WL_IS_BAD) and ends the walk.
 */
PWINDOWLIST FASTCALL IntPopulateHwndList(PWINDOWLIST pwl, PWND pwnd, DWORD dwFlags)
{
    ULONG Depth = 0;

    ASSERT(!WL_IS_BAD(pwl));

    while (pwnd)
    {
        if (!pwl->pti || pwl->pti == pwnd->head.pti)
        {
            *(pwl->phwndLast) = UserHMGetHandle(pwnd);
            ++(pwl->phwndLast);

            if (pwl->phwndLast == pwl->phwndEnd && !IntGrowHwndList(&pwl))
                break;
        }

        if ((dwFlags & IACE_CHILDREN) && pwnd->spwndChild)
        {
            pwnd = pwnd->spwndChild;
            Depth++;
            continue;
        }

        /* The next window: a sibling, or the next one of an ancestor. The siblings of the first window are walked
           only with IACE_LIST; those of its descendants always */
        for (;;)
        {
            if (Depth == 0 && !(dwFlags & IACE_LIST))
                return pwl;
            if (pwnd->spwndNext)
            {
                pwnd = pwnd->spwndNext;
                break;
            }
            if (Depth == 0)
                return pwl;
            pwnd = pwnd->spwndParent;
            Depth--;
        }
    }

    return pwl;
}

PWINDOWLIST FASTCALL IntBuildHwndList(PWND pwnd, DWORD dwFlags, PTHREADINFO pti)
{
    PWINDOWLIST pwl;
    DWORD cbWL;

    if (gpwlCache)
    {
        pwl = gpwlCache;
        gpwlCache = NULL;
    }
    else
    {
#define INITIAL_COUNT 32
        cbWL = sizeof(WINDOWLIST) + (INITIAL_COUNT - 1) * sizeof(HWND);
        pwl = ExAllocatePoolWithTag(PagedPool, cbWL, USERTAG_WINDOWLIST);
        if (!pwl)
            return NULL;

        pwl->phwndEnd = &pwl->ahwnd[INITIAL_COUNT];
#undef INITIAL_COUNT
    }

    pwl->pti = pti;
    pwl->phwndLast = pwl->ahwnd;
    pwl = IntPopulateHwndList(pwl, pwnd, dwFlags);
    if (WL_IS_BAD(pwl))
    {
        ExFreePoolWithTag(pwl, USERTAG_WINDOWLIST);
        return NULL;
    }

    *(pwl->phwndLast) = HWND_TERMINATOR;

    if (dwFlags & 0x8)
    {
        // TODO:
    }

    pwl->pti = GetW32ThreadInfo();
    pwl->pNextList = gpwlList;
    gpwlList = pwl;

    return pwl;
}

VOID FASTCALL IntFreeHwndList(PWINDOWLIST pwlTarget)
{
    PWINDOWLIST pwl, *ppwl;

    for (ppwl = &gpwlList; *ppwl; ppwl = &(*ppwl)->pNextList)
    {
        if (*ppwl != pwlTarget)
            continue;

        *ppwl = pwlTarget->pNextList;

        if (gpwlCache)
        {
            if (WL_CAPACITY(pwlTarget) > WL_CAPACITY(gpwlCache))
            {
                pwl = gpwlCache;
                gpwlCache = pwlTarget;
                ExFreePoolWithTag(pwl, USERTAG_WINDOWLIST);
            }
            else
            {
                ExFreePoolWithTag(pwlTarget, USERTAG_WINDOWLIST);
            }
        }
        else
        {
            gpwlCache = pwlTarget;
        }

        break;
    }
}

/* FUNCTIONS *****************************************************************/

/*
 * As best as I can figure, this function is used by EnumWindows,
 * EnumChildWindows, EnumDesktopWindows, & EnumThreadWindows.
 *
 * It's supposed to build a list of HWNDs to return to the caller.
 * We can figure out what kind of list by what parameters are
 * passed to us.
 */
/*
 * @implemented
 */
NTSTATUS
NTAPI
NtUserBuildHwndList(
   HDESK hDesktop,
   HWND hwndParent,
   BOOLEAN bChildren,
   ULONG dwThreadId,
   ULONG cHwnd,
   HWND* phwndList,
   ULONG* pcHwndNeeded)
{
   NTSTATUS Status;
   ULONG dwCount = 0;
   /* Let go of after the USER lock: the last reference of a thread can take its process
      and that process's job with it, and deleting a job with UI limits takes the USER
      lock exclusively, which this thread must not hold shared then */
   PETHREAD ThreadToRelease = NULL;

   if (pcHwndNeeded == NULL)
       return STATUS_INVALID_PARAMETER;

   UserEnterShared();

   if (hwndParent || !dwThreadId)
   {
      PDESKTOP Desktop;
      PWND Parent, Window;

      if(!hwndParent)
      {
         /* EnumWindows / EnumDesktopWindows(NULL): the desktop of the calling thread
            (Windows: "the current desktop"), not the input desktop */
         PTHREADINFO ptiCur = PsGetCurrentThreadWin32Thread();

         if(hDesktop == NULL &&
            !(Desktop = (ptiCur && ptiCur->rpdesk) ? ptiCur->rpdesk : IntGetActiveDesktop()))
         {
            Status = STATUS_INVALID_HANDLE;
            goto Quit;
         }

         if(hDesktop)
         {
            /* EnumDesktopWindows lists the windows of the desktop: the handle must let the caller read its objects */
            Status = IntValidateDesktopHandle(hDesktop,
                                              UserMode,
                                              DESKTOP_READOBJECTS,
                                              &Desktop);
            if(!NT_SUCCESS(Status))
            {
                if (Status != STATUS_ACCESS_DENIED)
                    Status = STATUS_INVALID_HANDLE;
                goto Quit;
            }
         }
         hwndParent = Desktop->DesktopWindow;
      }
      else
      {
         hDesktop = 0;
      }

      if((Parent = UserGetWindowObject(hwndParent)) &&
         (Window = Parent->spwndChild))
      {
         BOOL bGoDown = TRUE;

         Status = STATUS_SUCCESS;
         while(TRUE)
         {
            if (bGoDown)
            {
               if (dwCount++ < cHwnd && phwndList)
               {
                  _SEH2_TRY
                  {
                     ProbeForWrite(phwndList, sizeof(HWND), 1);
                     *phwndList = UserHMGetHandle(Window);
                     phwndList++;
                  }
                  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                  {
                     Status = _SEH2_GetExceptionCode();
                  }
                  _SEH2_END
                  if(!NT_SUCCESS(Status))
                  {
                     break;
                  }
               }
               if (Window->spwndChild && bChildren)
               {
                  Window = Window->spwndChild;
                  continue;
               }
               bGoDown = FALSE;
            }
            if (Window->spwndNext)
            {
               Window = Window->spwndNext;
               bGoDown = TRUE;
               continue;
            }
            Window = Window->spwndParent;
            if (Window == Parent)
            {
               break;
            }
         }
      }

      if(hDesktop)
      {
         ObDereferenceObject(Desktop);
      }
   }
   else // Build EnumThreadWindows list!
   {
      PETHREAD Thread;
      PTHREADINFO W32Thread;
      PWND Window;
      HWND *List = NULL;

      Status = PsLookupThreadByThreadId(UlongToHandle(dwThreadId), &Thread);
      if (!NT_SUCCESS(Status))
      {
         ERR("Thread Id is not valid!\n");
         Status = STATUS_INVALID_PARAMETER;
         goto Quit;
      }
      ThreadToRelease = Thread;
      if (!(W32Thread = (PTHREADINFO)Thread->Tcb.Win32Thread))
      {
         TRACE("Tried to enumerate windows of a non gui thread\n");
         Status = STATUS_INVALID_PARAMETER;
         goto Quit;
      }

     // Do not use Thread link list due to co_UserFreeWindow!!!
     // Current = W32Thread->WindowListHead.Flink;
     // Fixes Api:CreateWindowEx tests!!!
      /* The top-level windows of that thread are on the thread's desktop */
      Window = W32Thread->rpdesk ? IntGetThreadDesktopWindow(W32Thread) : UserGetDesktopWindow();
      List = Window ? IntWinListChildren(Window) : NULL;
      if (List)
      {
         int i;
         for (i = 0; List[i]; i++)
         {
            Window = ValidateHwndNoErr(List[i]);
            if (Window && Window->head.pti == W32Thread)
            {
               if (dwCount < cHwnd && phwndList)
               {
                  _SEH2_TRY
                  {
                     ProbeForWrite(phwndList, sizeof(HWND), 1);
                     *phwndList = UserHMGetHandle(Window);
                     phwndList++;
                  }
                  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                  {
                     Status = _SEH2_GetExceptionCode();
                  }
                  _SEH2_END
                  if (!NT_SUCCESS(Status))
                  {
                     ERR("Failure to build window list!\n");
                     break;
                  }
               }
               dwCount++;
            }
         }
         ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
      }
   }

   _SEH2_TRY
   {
      ProbeForWrite(pcHwndNeeded, sizeof(*pcHwndNeeded), 1);
      *pcHwndNeeded = dwCount;
      Status = STATUS_SUCCESS;
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Status = _SEH2_GetExceptionCode();
   }
   _SEH2_END;

Quit:
   SetLastNtError(Status);
   UserLeave();
   if (ThreadToRelease)
      ObDereferenceObject(ThreadToRelease);
   return Status;
}

static void IntSendParentNotify( PWND pWindow, UINT msg )
{
    PWND Parent;

    if ( (pWindow->style & (WS_CHILD | WS_POPUP)) == WS_CHILD &&
         !(pWindow->ExStyle & WS_EX_NOPARENTNOTIFY))
    {
        Parent = pWindow->spwndParent;
        if (VerifyWnd(Parent) && !UserIsDesktopWindow(Parent))
        {
            USER_REFERENCE_ENTRY Ref;
            UserRefObjectCo(Parent, &Ref);
            co_IntSendMessage( UserHMGetHandle(Parent),
                               WM_PARENTNOTIFY,
                               MAKEWPARAM( msg, pWindow->IDMenu),
                               (LPARAM)UserHMGetHandle(pWindow) );
            UserDerefObjectCo(Parent);
        }
    }
}

void FASTCALL
IntFixWindowCoordinates(CREATESTRUCTW* Cs, PWND ParentWindow, DWORD* dwShowMode)
{
#define IS_DEFAULT(x)  ((x) == CW_USEDEFAULT || (x) == (SHORT)0x8000)

   /* default positioning for overlapped windows */
    if(!(Cs->style & (WS_POPUP | WS_CHILD)))
   {
      PMONITOR pMonitor = NULL;
      PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

      if (ppi && ppi->hMonitor)
         pMonitor = UserGetMonitorObject(ppi->hMonitor);
      if (!pMonitor)
         pMonitor = UserGetPrimaryMonitor();

      /* Check if we don't have a monitor attached yet */
      if (pMonitor == NULL)
      {
          Cs->x = Cs->y = 0;
          Cs->cx = 800;
          Cs->cy = 600;
          return;
      }

      if (IS_DEFAULT(Cs->x))
      {
          if (!IS_DEFAULT(Cs->y)) *dwShowMode = Cs->y;

          /* The startup values were copied from the process parameters when the process connected */
          if(ppi && (ppi->usiDefault.dwFlags & STARTF_USEPOSITION))
          {
              Cs->x = ppi->usiDefault.dwX;
              Cs->y = ppi->usiDefault.dwY;
          }
          else
          {
               Cs->x = pMonitor->cWndStack * (UserGetSystemMetrics(SM_CXSIZE) + UserGetSystemMetrics(SM_CXFRAME));
               Cs->y = pMonitor->cWndStack * (UserGetSystemMetrics(SM_CYSIZE) + UserGetSystemMetrics(SM_CYFRAME));
               if (Cs->x > ((pMonitor->rcWork.right - pMonitor->rcWork.left) / 4) ||
                   Cs->y > ((pMonitor->rcWork.bottom - pMonitor->rcWork.top) / 4))
               {
                  /* reset counter and position */
                  Cs->x = 0;
                  Cs->y = 0;
                  pMonitor->cWndStack = 0;
               }
               pMonitor->cWndStack++;
          }
      }

      if (IS_DEFAULT(Cs->cx))
      {
          if (ppi && (ppi->usiDefault.dwFlags & STARTF_USEPOSITION))
          {
              Cs->cx = ppi->usiDefault.dwXSize;
              Cs->cy = ppi->usiDefault.dwYSize;
          }
          else
          {
              Cs->cx = (pMonitor->rcWork.right - pMonitor->rcWork.left) * 3 / 4;
              Cs->cy = (pMonitor->rcWork.bottom - pMonitor->rcWork.top) * 3 / 4;
          }
      }
      /* neither x nor cx are default. Check the y values .
       * In the trace we see Outlook and Outlook Express using
       * cy set to CW_USEDEFAULT when opening the address book.
       */
      else if (IS_DEFAULT(Cs->cy))
      {
          TRACE("Strange use of CW_USEDEFAULT in nHeight\n");
          Cs->cy = (pMonitor->rcWork.bottom - pMonitor->rcWork.top) * 3 / 4;
      }
   }
   else
   {
      /* if CW_USEDEFAULT is set for non-overlapped windows, both values are set to zero */
      if(IS_DEFAULT(Cs->x))
      {
         Cs->x = 0;
         Cs->y = 0;
      }
      if(IS_DEFAULT(Cs->cx))
      {
         Cs->cx = 0;
         Cs->cy = 0;
      }
   }

#undef IS_DEFAULT
}

/* A window that IntCreateWindow made but could not finish. The window holds a reference on its class of its own
   (taken where it got the pointer), co_UserFreeWindow gives that back, and the reference that the caller passed stays
   with the caller. A window that never was visible did not count in cVisWindows, which co_UserFreeWindow takes it
   out of. The window can have been ended by its own thread in a callout of the creation: then the free is done
   (class given back, pointer cleared, counts settled) and only the reference of the creation is left. The reference
   of the creation goes last, and the last error stays. */
static VOID
IntAbandonNewWindow(PWND pWnd, PTHREADINFO pti)
{
   DWORD dwError = EngGetLastError();

   if (!(pWnd->state2 & WNDS2_INDESTROY))
   {
      pWnd->head.pti->cVisWindows++;
      co_UserFreeWindow(pWnd, pti->ppi, pti, FALSE);
   }
   UserDereferenceObject(pWnd);
   /* the error of the failure stays */
   EngSetLastError(dwError);
}

/* Allocates and initializes a window. When it fails the window is gone, the reference on the class that the caller
   passed is still the caller's to give back; when it works the window holds that reference. */
PWND FASTCALL IntCreateWindow(CREATESTRUCTW* Cs,
                              PLARGE_STRING WindowName,
                              PCLS Class,
                              PWND ParentWindow,
                              PWND OwnerWindow,
                              PVOID acbiBuffer,
                              PDESKTOP pdeskCreated,
                              DWORD dwVer )
{
   PWND pWnd = NULL;
   HWND hWnd;
   PTHREADINFO pti;
   BOOL MenuChanged;
   BOOL bUnicodeWindow;
   PCALLPROCDATA pcpd;

   pti = pdeskCreated ? gptiDesktopThread : GetW32ThreadInfo();

   if (!(Cs->dwExStyle & WS_EX_LAYOUTRTL))
   {      // Need both here for wine win.c test_CreateWindow.
      //if (Cs->hwndParent && ParentWindow)
      if (ParentWindow) // It breaks more tests..... WIP.
      {
         if ( (Cs->style & (WS_CHILD|WS_POPUP)) == WS_CHILD &&
              ParentWindow->ExStyle & WS_EX_LAYOUTRTL &&
             !(ParentWindow->ExStyle & WS_EX_NOINHERITLAYOUT) )
            Cs->dwExStyle |= WS_EX_LAYOUTRTL;
      }
      else
      { /*
         * Note from MSDN <https://learn.microsoft.com/en-us/previous-versions/aa913269(v=msdn.10)>:
         *
         * Dialog boxes and message boxes do not inherit layout, so you must
         * set the layout explicitly.
         */
         if ( Class->fnid != FNID_DIALOG )
         {
            if (pti->ppi->dwLayout & LAYOUT_RTL)
            {
               Cs->dwExStyle |= WS_EX_LAYOUTRTL;
            }
         }
      }
   }

   /* Automatically add WS_EX_WINDOWEDGE */
   if ((Cs->dwExStyle & WS_EX_DLGMODALFRAME) ||
         ((!(Cs->dwExStyle & WS_EX_STATICEDGE)) &&
         (Cs->style & (WS_DLGFRAME | WS_THICKFRAME))))
      Cs->dwExStyle |= WS_EX_WINDOWEDGE;
   else
      Cs->dwExStyle &= ~WS_EX_WINDOWEDGE;

   /* Is it a unicode window? */
   bUnicodeWindow =!(Cs->dwExStyle & WS_EX_SETANSICREATOR);
   Cs->dwExStyle &= ~WS_EX_SETANSICREATOR;

   /* Allocate the new window */
   pWnd = (PWND) UserCreateObject( gHandleTable,
                                   pdeskCreated ? pdeskCreated : pti->rpdesk,
                                   pti,
                                  (PHANDLE)&hWnd,
                                   TYPE_WINDOW,
                                   sizeof(WND) + Class->cbwndExtra);

   if (!pWnd)
   {
      goto AllocError;
   }

   TRACE("Created window object with handle %p\n", hWnd);

   /*
    * Fill out the structure describing it.
    */
   /* Remember, pWnd->head is setup in object.c ... */
   WndSetParent(pWnd, ParentWindow);
   WndSetOwner(pWnd, OwnerWindow);
   pWnd->fnid = 0;
   WndSetLastActive(pWnd, pWnd);
   // Ramp up compatible version sets.
   if ( dwVer >= WINVER_WIN31 )
   {
       pWnd->state2 |= WNDS2_WIN31COMPAT;
       if ( dwVer >= WINVER_WINNT4 )
       {
           pWnd->state2 |= WNDS2_WIN40COMPAT;
           if ( dwVer >= WINVER_WIN2K )
           {
               pWnd->state2 |= WNDS2_WIN50COMPAT;
           }
       }
   }
   pWnd->pcls = Class;
   /* the window has its own reference on the class from here on, whatever happens in the callouts below */
   IntReferenceClassAgain(Class);
   pWnd->hModule = Cs->hInstance;
   pWnd->style = Cs->style & ~WS_VISIBLE;
   pWnd->ExStyle = Cs->dwExStyle;
   pWnd->cbwndExtra = pWnd->pcls->cbwndExtra;
   pWnd->pActCtx = acbiBuffer;

   if (pti->spDefaultImc && Class->atomClassName != gpsi->atomSysClass[ICLS_BUTTON])
      pWnd->hImc = UserHMGetHandle(pti->spDefaultImc);

   pWnd->InternalPos.MaxPos.x  = pWnd->InternalPos.MaxPos.y  = -1;
   pWnd->InternalPos.IconPos.x = pWnd->InternalPos.IconPos.y = -1;

   if (pWnd->spwndParent != NULL && Cs->hwndParent != 0)
   {
       pWnd->HideFocus = pWnd->spwndParent->HideFocus;
       pWnd->HideAccel = pWnd->spwndParent->HideAccel;
   }

   InitializeListHead(&pWnd->ThreadListEntry);
   /* the list of properties is needed by the free of the window from the first callout on */
   InitializeListHead(&pWnd->PropListHead);
   pWnd->PropListItems = 0;
   pWnd->head.pti->cWindows++;

   if (Class->spicn && !Class->spicnSm)
   {
       HICON IconSmHandle = NULL;
       /* The copies are callouts: only the handle of the large icon is kept across them */
       HICON LargeHandle = UserHMGetHandle(Class->spicn);
       if((Class->spicn->CURSORF_flags & (CURSORF_LRSHARED | CURSORF_FROMRESOURCE))
               == (CURSORF_LRSHARED | CURSORF_FROMRESOURCE))
       {
           IconSmHandle = co_IntCopyImage(
               LargeHandle,
               IMAGE_ICON,
               UserGetSystemMetrics( SM_CXSMICON ),
               UserGetSystemMetrics( SM_CYSMICON ),
               LR_COPYFROMRESOURCE);
       }
       if (!IconSmHandle)
       {
           /* Retry without copying from resource */
           IconSmHandle = co_IntCopyImage(
               LargeHandle,
               IMAGE_ICON,
               UserGetSystemMetrics( SM_CXSMICON ),
               UserGetSystemMetrics( SM_CYSMICON ),
               0);
       }

       /* The class is held by the window being created, but its icons can change during the callouts:
          the copy is taken only if it is a valid copy and no small icon was set meanwhile */
       {
           PCURICON_OBJECT SmallIcon = IntReferenceSmallIconCopy(IconSmHandle, LargeHandle);

           if (SmallIcon && Class->spicnSm)
           {
               UserDereferenceObject(SmallIcon);
               IntDestroyCurIconObject(SmallIcon);
           }
           else if (SmallIcon)
           {
               Class->spicnSm = SmallIcon;
               Class->CSF_flags |= CSF_CACHEDSMICON;
           }
       }
   }

   /* The copies of the icon are callouts: the window can have been ended in them */
   if (pWnd->state2 & WNDS2_INDESTROY)
   {
      EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
      goto Error;
   }

   if (pWnd->pcls->CSF_flags & CSF_SERVERSIDEPROC)
      pWnd->state |= WNDS_SERVERSIDEWINDOWPROC;

 /* BugBoy Comments: Comment below say that System classes are always created
    as UNICODE. In windows, creating a window with the ANSI version of CreateWindow
    sets the window to ansi as verified by testing with IsUnicodeWindow API.

    No where can I see in code or through testing does the window change back
    to ANSI after being created as UNICODE in ROS. I didnt do more testing to
    see what problems this would cause. */

   // Set WndProc from Class.
   if (IsCallProcHandle(pWnd->pcls->lpfnWndProc))
   {
      pcpd = UserGetObject(gHandleTable, pWnd->pcls->lpfnWndProc, TYPE_CALLPROC);
      if (pcpd)
         pWnd->lpfnWndProc = pcpd->pfnClientPrevious;
   }
   else
   {
      pWnd->lpfnWndProc = pWnd->pcls->lpfnWndProc;
   }

   // GetWindowProc, test for non server side default classes and set WndProc.
    if ( pWnd->pcls->fnid <= FNID_GHOST && pWnd->pcls->fnid >= FNID_BUTTON )
    {
      if (bUnicodeWindow)
      {
         if (IntGetClientProcA(pWnd->head.pti->ppi, pWnd->pcls->fnid) == pWnd->lpfnWndProc)
            pWnd->lpfnWndProc = IntGetClientProcW(pWnd->head.pti->ppi, pWnd->pcls->fnid);
      }
      else
      {
         if (IntGetClientProcW(pWnd->head.pti->ppi, pWnd->pcls->fnid) == pWnd->lpfnWndProc)
            pWnd->lpfnWndProc = IntGetClientProcA(pWnd->head.pti->ppi, pWnd->pcls->fnid);
      }
    }

   // If not an Unicode caller, set Ansi creator bit.
   if (!bUnicodeWindow) pWnd->state |= WNDS_ANSICREATOR;

   // Clone Class Ansi/Unicode proc type.
   if (pWnd->pcls->CSF_flags & CSF_ANSIPROC)
   {
      pWnd->state |= WNDS_ANSIWINDOWPROC;
      pWnd->Unicode = FALSE;
   }
   else
   { /*
      * It seems there can be both an Ansi creator and Unicode Class Window
      * WndProc, unless the following overriding conditions occur:
      */
      if ( !bUnicodeWindow &&
          ( Class->atomClassName == gpsi->atomSysClass[ICLS_BUTTON]    ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_COMBOBOX]  ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_COMBOLBOX] ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_DIALOG]    ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_EDIT]      ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_IME]       ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_LISTBOX]   ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_MDICLIENT] ||
            Class->atomClassName == gpsi->atomSysClass[ICLS_STATIC] ) )
      { // Override Class and set the window Ansi WndProc.
         pWnd->state |= WNDS_ANSIWINDOWPROC;
         pWnd->Unicode = FALSE;
      }
      else
      { // Set the window Unicode WndProc.
         pWnd->state &= ~WNDS_ANSIWINDOWPROC;
         pWnd->Unicode = TRUE;
      }
   }

   /* BugBoy Comments: if the window being created is a edit control, ATOM 0xCxxx,
      then my testing shows that windows (2k and XP) creates a CallProc for it immediately
      Dont understand why it does this. */
   if (Class->atomClassName == gpsi->atomSysClass[ICLS_EDIT])
   {
      PCALLPROCDATA CallProc;

      /* The CallProc is owned by the class, which keeps it until the class is
         destroyed, so a window must reuse the one an earlier window of the class
         already added instead of adding another per window. Otherwise every
         EDIT (and every COMBOBOX, which contains one) window consumes one USER
         object of the process quota for the life of the process. */
      CallProc = UserSearchForCallProc(Class->pclsBase->spcpdFirst,
                                       pWnd->lpfnWndProc,
                                       pWnd->Unicode ? UserGetCPDA2U : UserGetCPDU2A,
                                       pWnd->head.rpdesk);
      if (!CallProc)
      {
         CallProc = CreateCallProc(pWnd->head.rpdesk, pWnd->lpfnWndProc, pWnd->Unicode , pWnd->head.pti->ppi);

         if (!CallProc)
         {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            ERR("Warning: Unable to create CallProc for edit control. Control may not operate correctly! hwnd %p\n", hWnd);
         }
         else
         {
            UserAddCallProcToClass(pWnd->pcls, CallProc);
         }
      }
   }

   if ( WindowName->Buffer != NULL && WindowName->Length > 0 )
   {
      pWnd->strName.Buffer = DesktopHeapAlloc(pWnd->head.rpdesk,
                                             WindowName->Length + sizeof(UNICODE_NULL));
      if (pWnd->strName.Buffer == NULL)
      {
          goto AllocError;
      }

      RtlCopyMemory(pWnd->strName.Buffer, WindowName->Buffer, WindowName->Length);
      pWnd->strName.Buffer[WindowName->Length / sizeof(WCHAR)] = L'\0';
      pWnd->strName.Length = WindowName->Length;
      pWnd->strName.MaximumLength = WindowName->Length + sizeof(UNICODE_NULL);
   }

   /* Correct the window style. */
   if ((pWnd->style & (WS_CHILD | WS_POPUP)) != WS_CHILD)
   {
      pWnd->style |= WS_CLIPSIBLINGS;
      if (!(pWnd->style & WS_POPUP))
      {
         pWnd->style |= WS_CAPTION;
      }
   }

   /* WS_EX_WINDOWEDGE depends on some other styles */
   if (pWnd->ExStyle & WS_EX_DLGMODALFRAME)
       pWnd->ExStyle |= WS_EX_WINDOWEDGE;
   else if (pWnd->style & (WS_DLGFRAME | WS_THICKFRAME))
   {
       if (!((pWnd->ExStyle & WS_EX_STATICEDGE) &&
            (pWnd->style & (WS_CHILD | WS_POPUP))))
           pWnd->ExStyle |= WS_EX_WINDOWEDGE;
   }
    else
        pWnd->ExStyle &= ~WS_EX_WINDOWEDGE;

   if (!(pWnd->style & (WS_CHILD | WS_POPUP)))
      pWnd->state |= WNDS_SENDSIZEMOVEMSGS;

   /* Set the window menu */
   if ((Cs->style & (WS_CHILD | WS_POPUP)) != WS_CHILD)
   {
      if (Cs->hMenu)
      {
         IntSetMenu(pWnd, Cs->hMenu, &MenuChanged);
      }
      else if (pWnd->pcls->lpszMenuName) // Take it from the parent.
      {
          UNICODE_STRING MenuName;
          HMENU hMenu;

          if (IS_INTRESOURCE(pWnd->pcls->lpszMenuName))
          {
             MenuName.Length = 0;
             MenuName.MaximumLength = 0;
             MenuName.Buffer = pWnd->pcls->lpszMenuName;
          }
          else
          {
             RtlInitUnicodeString( &MenuName, pWnd->pcls->lpszMenuName);
          }
          hMenu = co_IntCallLoadMenu( pWnd->pcls->hModule, &MenuName);
          /* a callout: the window can have been ended in it (the menu loaded stays with the process) */
          if (pWnd->state2 & WNDS2_INDESTROY)
          {
             EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
             goto Error;
          }
          /* the handle comes from user mode, and the window destroys its menu: only one of this process */
          if (hMenu && UserGetHandleOwner(hMenu) == GetW32ProcessInfo()) IntSetMenu(pWnd, hMenu, &MenuChanged);
      }
   }
   else // Not a child
      pWnd->IDMenu = (UINT_PTR)Cs->hMenu;


   if ( ParentWindow &&
        ParentWindow != ParentWindow->head.rpdesk->spwndMessage &&
        ParentWindow != ParentWindow->head.rpdesk->pDeskInfo->spwnd )
   {
       PWND Owner = IntGetNonChildAncestor(ParentWindow);

       if (!IntValidateOwnerDepth(pWnd, Owner))
       {
          EngSetLastError(ERROR_INVALID_PARAMETER);
          goto Error;
       }
       if ( pWnd->spwndOwner &&
            pWnd->spwndOwner->ExStyle & WS_EX_TOPMOST )
       {
          pWnd->ExStyle |= WS_EX_TOPMOST;
       }
       if ( pWnd->spwndOwner &&
            Class->atomClassName != gpsi->atomSysClass[ICLS_IME] &&
            pti != pWnd->spwndOwner->head.pti)
       {
          //ERR("CreateWindow Owner in.\n");
          IntAttachToOwner(pWnd, pWnd->spwndOwner, TRUE);
       }
   }

   /* Insert the window into the thread's window list. */
   InsertTailList (&pti->WindowListHead, &pWnd->ThreadListEntry);

   /* Handle "CS_CLASSDC", it is tested first. */
   if ( (pWnd->pcls->style & CS_CLASSDC) && !DceGetClassDC(pWnd->pcls) )
   {  /* One DCE per class to have CLASS. */
      pWnd->pcls->pdce = DceAllocDCE( pWnd, DCE_CLASS_DC );
      /* The DCE can be freed without the class (its thread ends after its window went): it clears pdce then */
      if (pWnd->pcls->pdce)
         ((PDCE)pWnd->pcls->pdce)->pclsClassDC = pWnd->pcls;
   }
   else if ( pWnd->pcls->style & CS_OWNDC)
   {  /* Allocate a DCE for this window. */
      DceAllocDCE(pWnd, DCE_WINDOW_DC);
   }

   /* The window took its own reference on the class: the one that the caller passed is not needed any more */
   IntDereferenceClass(Class, pWnd->head.pti->pDeskInfo, pWnd->head.pti->ppi);

   return pWnd;

AllocError:
   ERR("IntCreateWindow Allocation Error.\n");
   /* the process holds its quota of user objects: that error (ERROR_NO_MORE_USER_HANDLES) stays */
   if (EngGetLastError() != ERROR_NO_MORE_USER_HANDLES)
      SetLastNtError(STATUS_INSUFFICIENT_RESOURCES);
Error:
   if(pWnd)
      IntAbandonNewWindow(pWnd, pti);
   return NULL;
}

/*
 * IntDwmNcResolve
 *
 * Runs when an application takes a WM_DWMNCRENDERINGCHANGED that was posted with DWMNC_PENDING (when a captioned
 * top-level window is first shown, IntDwmNcAnnounceFirstShow) or DWMNC_POLICY (by dwmapi, after DwmSetWindowAttribute(DWMWA_NCRENDERING_POLICY)), and
 * answers whether the application gets it, with the state in wParam. Measured on Windows 10 22H2:
 *  - a captioned window is told TRUE once, unless its policy turned the rendering off before the message is
 *    taken: then it hears nothing. Windows 10 tells a hidden window too, a moment after its creation; here it is
 *    told when it is first shown, so that the queue of a thread that creates windows it never shows stays empty;
 *  - later, when the state changes the window gets a frame change (a visible one) and the message with the new
 *    state; a policy that changes nothing says nothing; a window without a caption starts as "off".
 * The policy is the system property SysDwmNcPolicy (0 the style decides, 1 disabled, 2 enabled); what has been
 * announced is the system property SysDwmNc (bit 0 announced, bit 1 the state announced).
 */
VOID FASTCALL
IntDwmNcAnnounceFirstShow(PWND Window)
{
   ULONG_PTR State;

   if (!AtomDwmNcState)
      return;

   /* Bit 0: told already; bit 2: the notification is on its way. */
   State = (ULONG_PTR)UserGetProp(Window, AtomDwmNcState, TRUE);
   if (State & (1 | 4))
      return;
   UserSetProp(Window, AtomDwmNcState, (HANDLE)(State | 4), TRUE);
   UserPostMessage(UserHMGetHandle(Window), WM_DWMNCRENDERINGCHANGED, TRUE, DWMNC_PENDING);
}

BOOL FASTCALL
IntDwmNcResolve(PWND Window, PMSG Msg)
{
   ULONG_PTR Policy = 0, State = 0;
   BOOL Captioned = ((Window->style & WS_CAPTION) == WS_CAPTION);
   BOOL FromCreation = (Msg->lParam == DWMNC_PENDING);
   BOOL Enabled, Announced, OldState;

   if (AtomDwmNc)
      Policy = (ULONG_PTR)UserGetProp(Window, AtomDwmNc, TRUE) & 3;
   if (AtomDwmNcState)
      State = (ULONG_PTR)UserGetProp(Window, AtomDwmNcState, TRUE);

   switch (Policy)
   {
      case 1:  Enabled = FALSE; break;
      case 2:  Enabled = TRUE; break;
      default: Enabled = Captioned; break;
   }
   Announced = (State & 1) != 0;

   Msg->lParam = 0;
   Msg->wParam = Enabled;

   if (!Announced && Captioned)
   {
      /* Not looked at yet: the notification of its creation is the first, a policy waits for it */
      if (!FromCreation)
         return FALSE;
      if (AtomDwmNcState)
         UserSetProp(Window, AtomDwmNcState, (HANDLE)(ULONG_PTR)(1 | (Enabled ? 2 : 0)), TRUE);
      return Enabled;
   }

   OldState = Announced ? ((State & 2) != 0) : FALSE;
   if (Enabled == OldState)
      return FALSE;

   if (AtomDwmNcState)
      UserSetProp(Window, AtomDwmNcState, (HANDLE)(ULONG_PTR)(1 | (Enabled ? 2 : 0)), TRUE);

   if (Window->style & WS_VISIBLE)
   {
      USER_REFERENCE_ENTRY Ref;
      HWND hWnd = UserHMGetHandle(Window);

      UserRefObjectCo(Window, &Ref);
      co_WinPosSetWindowPos(Window, 0, 0, 0, 0, 0,
                            SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      UserDerefObjectCo(Window);
      if (!IntIsWindow(hWnd))
         return FALSE;
   }
   return TRUE;
}

/* The parent of a window being created was destroyed, or went into its destroy, while the creation called out
   (the CBT hook, WM_NCCREATE): its child list is gone or being taken down, so nothing is linked under it.
   A parent that was already in its destroy when the creation began is not counted (as before). */
static BOOL
IntCreateParentLost(_In_opt_ PWND ParentWindow, _In_ BOOL ParentDyingAtStart)
{
   if (!ParentWindow)
      return FALSE;
   if (ParentWindow->state & WNDS_DESTROYED)
      return TRUE;
   return !ParentDyingAtStart && (ParentWindow->state2 & WNDS2_INDESTROY);
}

/* A window that its own thread destroyed in a callout of its creation: its links and its class are gone */
static BOOL
IntCreateWindowGone(_In_ PWND Window)
{
   return (Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY);
}

/* The longest window name of a created window, in bytes: 65535 characters (Windows 10, measured: a longer name
   makes no window and sets no last error; the class is looked at first, the creation hook sees the name) */
#define CREATE_NAME_MAX_BYTES (65535 * sizeof(WCHAR))

/*
 * @implemented
 */
PWND FASTCALL
co_UserCreateWindowEx(CREATESTRUCTW* Cs,
                     PUNICODE_STRING ClassName,
                     PLARGE_STRING WindowName,
                     PVOID acbiBuffer,
                     DWORD dwVer )
{
   ULONG style;
   PWND Window = NULL, ParentWindow = NULL, OwnerWindow;
   BOOL ParentDyingAtStart = FALSE;
   HWND hWnd, hWndParent, hWndOwner, hwndInsertAfter;
   PWINSTATION_OBJECT WinSta;
   PCLS Class = NULL;
   SIZE Size;
   POINT MaxSize, MaxPos, MinTrack, MaxTrack;
   CBT_CREATEWNDW * pCbtCreate;
   LRESULT Result;
   USER_REFERENCE_ENTRY ParentRef, Ref;
   PTHREADINFO pti;
   DWORD dwShowMode = SW_SHOW;
   CREATESTRUCTW *pCsw = NULL;
   USER_HELD_POOL_ENTRY HeldCsw, HeldCbtCreate, HeldClass, HeldName;
   CREATEHOOKFRAME HookFrame;
   BOOL bGuiConsoleClass = FALSE;
   DWORD dwDestroyedError = 0; /* the error of a creation whose window was destroyed in a callout (the destroy sets its own) */
   DWORD dwEntryError = EngGetLastError(); /* the last error at the call: the callouts of the creation (the hook) change it */
   BOOL bDestroyedErrorSet = FALSE; /* dwDestroyedError is given, also when it is 0 */
   BOOL bDestroyedErrorKeep = FALSE; /* the creation fails without an error of its own: the last error is the one at the call */
   BOOL bGoneBeforeSizeMove = FALSE;
   PVOID pszClass = NULL, pszName = NULL;
   LARGE_STRING EditedName;
   LPCWSTR OriginalName = NULL;   /* the name of the structure that EditedName stands in for until the creation ends */
   USER_HELD_POOL_ENTRY HeldEdited;
   BOOL bEdited = FALSE;
   PWND ret = NULL;

   /* Get the current window station and reference it */
   pti = GetW32ThreadInfo();
   if (pti == NULL || pti->rpdesk == NULL)
   {
      ERR("Thread is not attached to a desktop! Cannot create window (%wZ)\n", ClassName);
      return NULL; // There is nothing to cleanup.
   }
   WinSta = pti->rpdesk->rpwinstaParent;
   ObReferenceObjectByPointer(WinSta, KernelMode, ExWindowStationObjectType, 0);

   pCsw = NULL;
   pCbtCreate = NULL;

   /* Get the class and reference it */
   Class = IntGetAndReferenceClass(ClassName, Cs->hInstance, FALSE);
   if(!Class)
   {
       /* An atom that is not in the atom table is an invalid handle, a name or an atom that no class has is no
          class (measured on Windows 10.0.19045.2006) */
       if (IS_ATOM(ClassName->Buffer) && ClassName->Buffer != NULL &&
           !NT_SUCCESS(RtlQueryAtomInAtomTable(gAtomTable, (RTL_ATOM)(ULONG_PTR)ClassName->Buffer, NULL, NULL, NULL, NULL)))
           EngSetLastError(ERROR_INVALID_HANDLE);
       else
           EngSetLastError(ERROR_CANNOT_FIND_WND_CLASS);
       ERR("Failed to find class %wZ\n", ClassName);
       goto cleanup;
   }

   /* Read now: the window's reference on the class goes when the window is destroyed during its
      creation messages, and the class can go with it */
   bGuiConsoleClass = (Class->atomClassName == gaGuiConsoleWndClass);

   /* The desktop and message windows of the desktop are gone once CSRSS has exited
      (IntDesktopThreadProcessExit): nothing to create a window under */
   if (!pti->rpdesk->pDeskInfo || !pti->rpdesk->pDeskInfo->spwnd ||
       (Cs->hwndParent == HWND_MESSAGE && !pti->rpdesk->spwndMessage))
   {
       WARN("The desktop of the thread has no desktop window, cannot create %wZ\n", ClassName);
       EngSetLastError(ERROR_INVALID_PARAMETER);
       goto cleanup;
   }

   /* Now find the parent and the owner window */
   hWndParent = UserHMGetHandle(pti->rpdesk->pDeskInfo->spwnd);
   hWndOwner = NULL;

    if (Cs->hwndParent == HWND_MESSAGE)
    {
        Cs->hwndParent = hWndParent = UserHMGetHandle(pti->rpdesk->spwndMessage);
    }
    else if (Cs->hwndParent)
    {
        if ((Cs->style & (WS_CHILD|WS_POPUP)) != WS_CHILD)
            hWndOwner = Cs->hwndParent;
        else
            hWndParent = Cs->hwndParent;
    }
    else if ((Cs->style & (WS_CHILD|WS_POPUP)) == WS_CHILD)
    {
         ERR("Cannot create a child window (%wZ) without a parent\n", ClassName);
         EngSetLastError(ERROR_TLW_WITH_WSCHILD);
         goto cleanup;  /* WS_CHILD needs a parent, but WS_POPUP doesn't */
    }
    else if (Cs->lpszClass != (LPCWSTR)MAKEINTATOM(gpsi->atomSysClass[ICLS_DESKTOP]) &&
             (IS_INTRESOURCE(Cs->lpszClass) ||
              Cs->lpszClass != (LPCWSTR)MAKEINTATOM(gpsi->atomSysClass[ICLS_HWNDMESSAGE]) ||
              _wcsicmp(Cs->lpszClass, L"Message") != 0))
    {
        if (pti->ppi->dwLayout & LAYOUT_RTL)
        {
            Cs->dwExStyle |= WS_EX_LAYOUTRTL;
        }
    }

    ParentWindow = hWndParent ? UserGetWindowObject(hWndParent): NULL;
    OwnerWindow = hWndOwner ? UserGetWindowObject(hWndOwner): NULL;

    if (hWndParent && !ParentWindow)
    {
        ERR("Got invalid parent window handle for %wZ\n", ClassName);
        goto cleanup;
    }
    else if (hWndOwner && !OwnerWindow)
    {
        ERR("Got invalid owner window handle for %wZ\n", ClassName);
        ParentWindow = NULL;
        goto cleanup;
    }

    /* The window is made in the heap of this thread's desktop. A parent or an owner on another desktop
       would reference it from there, and be referenced by it (spwndParent, spwndOwner): the heap of either
       desktop is freed when that desktop goes, while the other window still references a window in it (the
       last dereference, or a walk of its owner chain, then reads unmapped memory). As SetParent does for a
       parent on another desktop: ERROR_INVALID_PARAMETER */
    if ((ParentWindow && ParentWindow->head.rpdesk != pti->rpdesk) ||
        (OwnerWindow && OwnerWindow->head.rpdesk != pti->rpdesk))
    {
        ERR("The parent or the owner of %wZ is on another desktop\n", ClassName);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        ParentWindow = NULL;
        goto cleanup;
    }

    /* No children below a window whose parent of another thread was destroyed: Windows fails with
       ERROR_INVALID_PARAMETER (user32 winetest win.c test_thread_exit_destroy) */
    if (ParentWindow && IntIsWindowOrphaned(ParentWindow))
    {
        ERR("Parent window of %wZ is below a destroyed window\n", ClassName);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        ParentWindow = NULL;
        goto cleanup;
    }

    /* No child deeper than the nesting limit (Windows: ERROR_INVALID_PARAMETER) */
    if (ParentWindow && IntWindowLevel(ParentWindow) >= USER_MAX_WINDOW_LEVEL)
    {
        TRACE("Parent window of %wZ is nested too deep\n", ClassName);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        ParentWindow = NULL;
        goto cleanup;
    }

    if(OwnerWindow)
    {
       if (IntIsDesktopWindow(OwnerWindow)) OwnerWindow = NULL;
       else if (ParentWindow && !IntIsDesktopWindow(ParentWindow))
       {
          ERR("an owned window must be created as top-level\n");
          EngSetLastError( STATUS_ACCESS_DENIED );
          goto cleanup;
       }
       else /* owner must be a top-level window */
       {
          while ((OwnerWindow->style & (WS_POPUP|WS_CHILD)) == WS_CHILD && !IntIsDesktopWindow(OwnerWindow->spwndParent))
                 OwnerWindow = OwnerWindow->spwndParent;
       }
    }

   /* Fix the position and the size of the window */
   if (ParentWindow)
   {
       UserRefObjectCo(ParentWindow, &ParentRef);
       ParentDyingAtStart = !!(ParentWindow->state2 & WNDS2_INDESTROY);
       IntFixWindowCoordinates(Cs, ParentWindow, &dwShowMode);
   }

   /* Allocate and initialize the new window */
   Window = IntCreateWindow(Cs,
                            WindowName,
                            Class,
                            ParentWindow,
                            OwnerWindow,
                            acbiBuffer,
                            NULL,
                            dwVer );
   if(!Window)
   {
       ERR("IntCreateWindow(%wZ) failed\n", ClassName);
       goto cleanup;
   }

   hWnd = UserHMGetHandle(Window);
   hwndInsertAfter = HWND_TOP;

   UserRefObjectCo(Window, &Ref);
   UserDereferenceObject(Window);
   ObDereferenceObject(WinSta);
   WinSta = NULL;

   /* NCCREATE, WM_NCCALCSIZE and Hooks need the original values */
   Cs->lpszName = (LPCWSTR) WindowName;
   Cs->lpszClass = (LPCWSTR) ClassName;

   //// Check for a hook to eliminate overhead. ////
   if ( ISITHOOKED(WH_CBT) ||  (pti->rpdesk->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_CBT)) )
   {
      // Allocate the calling structures Justin Case this goes Global.
      pCsw = ExAllocatePoolWithTag(NonPagedPool, sizeof(CREATESTRUCTW), TAG_HOOK);
      pCbtCreate = ExAllocatePoolWithTag(NonPagedPool, sizeof(CBT_CREATEWNDW), TAG_HOOK);
      if (!pCsw || !pCbtCreate)
      {
      	 ERR("UserHeapAlloc() failed!\n");
      	 goto cleanup;
      }

      if (!IntMsgCreateStructW( Window, pCsw, Cs, &pszClass, &pszName ) )
      {
          ERR("IntMsgCreateStructW() failed!\n");
          goto cleanup;
      }

      pCbtCreate->lpcs = pCsw;
      pCbtCreate->hwndInsertAfter = hwndInsertAfter;

      //// Call the WH_CBT hook ////
      /* The two blocks are needed for the hook only: held across it (the thread can end inside the hook
         procedure), freed right after it. Kept to the end of the creation, they were lost whenever the
         thread ended inside one of the creation messages */
      UserHoldPoolCo(pCsw, TAG_HOOK, &HeldCsw);
      UserHoldPoolCo(pCbtCreate, TAG_HOOK, &HeldCbtCreate);
      /* So are the class and window names of the structure, blocks of the calling process (a name can be
         large: they are released when the hook returns or the thread ends inside it) */
      if (pszClass)
         UserHoldPoolCo(pszClass, USER_HELD_HOOK_STRING, &HeldClass);
      if (pszName)
         UserHoldPoolCo(pszName, USER_HELD_HOOK_STRING, &HeldName);
      IntCreateHookFrameEnter(&HookFrame, Window, WH_CBT, HCBT_CREATEWND, Cs);
      Result = co_HOOK_CallHooks(WH_CBT, HCBT_CREATEWND, (WPARAM) hWnd, (LPARAM) pCbtCreate);
      {
         PVOID pEdited = IntCreateHookNameBack(Window, &HookFrame, pszName, &EditedName);

         if (pEdited)
         {
            /* held until the creation ends (the thread can end in a hook or a window procedure of the next messages) */
            UserHoldPoolCo(pEdited, TAG_HOOK, &HeldEdited);
            bEdited = TRUE;
            OriginalName = Cs->lpszName;
            Cs->lpszName = (LPCWSTR)&EditedName;
         }
      }
      IntCreateHookFrameLeave(&HookFrame);
      if (Result == 0)
      {
         // Write back changes.
         Cs->cx = pCsw->cx;
         Cs->cy = pCsw->cy;
         Cs->x = pCsw->x;
         Cs->y = pCsw->y;
         hwndInsertAfter = pCbtCreate->hwndInsertAfter;
      }
      if (pszName)
         UserFreePoolCo(&HeldName);
      if (pszClass)
         UserFreePoolCo(&HeldClass);
      UserFreePoolCo(&HeldCbtCreate);
      UserFreePoolCo(&HeldCsw);
      pszName = NULL;
      pszClass = NULL;
      pCbtCreate = NULL;
      pCsw = NULL;
      if (Result != 0)
      {
         ERR("WH_CBT HCBT_CREATEWND hook failed! 0x%x\n", Result);
         /* A hook that refuses the window after it destroyed it: Windows 10 gives ERROR_INVALID_HANDLE */
         if ((Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY))
            dwDestroyedError = ERROR_INVALID_HANDLE;
         goto cleanup;
      }
   }

   if (IntCreateParentLost(ParentWindow, ParentDyingAtStart))
   {
      ERR("co_UserCreateWindowEx(%wZ): the parent was destroyed meanwhile (hook)\n", ClassName);
      goto cleanup;
   }

   /* The window can have been destroyed in the hook as well: it has no class reference of the caller to rely on any more */
   if ((Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY))
   {
      ERR("co_UserCreateWindowEx(%wZ): the window was destroyed meanwhile (hook)\n", ClassName);
      /* measured on Windows 10: a window destroyed in the hook that lets the creation go on gives ERROR_INVALID_PARAMETER */
      dwDestroyedError = ERROR_INVALID_PARAMETER;
      goto cleanup;
   }

   /* The name was captured up to one character more than the longest one: a name of that length is a longer name. The
      creation hook has seen it (Windows 10, measured: a name of 65536 characters reaches the WH_CBT hook, then no
      window is made and the last error is left as it was) */
   if (WindowName->Length > CREATE_NAME_MAX_BYTES)
   {
      WARN("The window name of %wZ is too long\n", ClassName);
      bDestroyedErrorKeep = TRUE;
      goto cleanup;
   }

   if ((Cs->style & (WS_CHILD|WS_POPUP)) == WS_CHILD)
   {
      if (ParentWindow != co_GetDesktopWindow(Window))
      {
         Cs->x += ParentWindow->rcClient.left;
         Cs->y += ParentWindow->rcClient.top;
      }
   }

   /* Send the WM_GETMINMAXINFO message */
   Size.cx = Cs->cx;
   Size.cy = Cs->cy;

   if ((Cs->style & WS_THICKFRAME) || !(Cs->style & (WS_POPUP | WS_CHILD)))
   {
      co_WinPosGetMinMaxInfo(Window, &MaxSize, &MaxPos, &MinTrack, &MaxTrack);
      if (Size.cx > MaxTrack.x) Size.cx = MaxTrack.x;
      if (Size.cy > MaxTrack.y) Size.cy = MaxTrack.y;
      if (Size.cx < MinTrack.x) Size.cx = MinTrack.x;
      if (Size.cy < MinTrack.y) Size.cy = MinTrack.y;
   }

   /* WM_GETMINMAXINFO is a callout too */
   if ((Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY))
   {
      ERR("co_UserCreateWindowEx(%wZ): the window was destroyed meanwhile (WM_GETMINMAXINFO)\n", ClassName);
      /* as above (measured on Windows 10) */
      dwDestroyedError = ERROR_INVALID_PARAMETER;
      goto cleanup;
   }

   /* A new window starts within the coordinates and sizes of 16 bits (Windows 10, measured) */
   Window->rcWindow.left = min(max(Cs->x, -32768), 32767);
   Window->rcWindow.top = min(max(Cs->y, -32768), 32767);
   Window->rcWindow.right = Window->rcWindow.left + min(max(Size.cx, 0), MAXUSHORT);
   Window->rcWindow.bottom = Window->rcWindow.top + min(max(Size.cy, 0), MAXUSHORT);
 /*
   if (0 != (Window->style & WS_CHILD) && ParentWindow)
   {
      ERR("co_UserCreateWindowEx(): Offset rcWindow\n");
      RECTL_vOffsetRect(&Window->rcWindow,
                        ParentWindow->rcClient.left,
                        ParentWindow->rcClient.top);
   }
 */
   /* correct child window coordinates if mirroring on parent is enabled */
   if (ParentWindow != NULL)
   {
      if ( ((Cs->style & WS_CHILD) == WS_CHILD) &&
          ((ParentWindow->ExStyle & WS_EX_LAYOUTRTL) ==  WS_EX_LAYOUTRTL))
      {
          /* Mirrored from the position and size the window starts with, so the limits above hold for it too
             (Windows 10, measured). In 64 bits: the parent can be at an end of the range of a LONG */
          LONG Width = Window->rcWindow.right - Window->rcWindow.left;
          LONGLONG Right = (LONGLONG)ParentWindow->rcClient.right -
                           ((LONGLONG)Window->rcWindow.left - ParentWindow->rcClient.left);

          Window->rcWindow.right = IntWindowCoord(Right);
          Window->rcWindow.left = IntWindowCoord(Right - Width);
      }
   }

   Window->rcClient = Window->rcWindow;

   if (Window->spwndNext || Window->spwndPrev)
   {
      ERR("Window 0x%p has been linked too early!\n", Window);
   }

   if (!(Window->state2 & WNDS2_WIN31COMPAT))
   {
      /* through the window, which holds the class (the reference of the caller was given back when the window was complete) */
      if (Window->pcls->style & CS_PARENTDC && !(ParentWindow->style & WS_CLIPCHILDREN))
         Window->style &= ~(WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
   }

   if ((Window->style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
   {
      if ( !IntIsTopLevelWindow(Window) )
      {
         if (pti != ParentWindow->head.pti)
         {
            //ERR("CreateWindow Parent in.\n");
            UserAttachThreadInput(pti, ParentWindow->head.pti, TRUE);
         }
      }
   }

   /* Send the NCCREATE message */
   Result = co_IntSendMessage(UserHMGetHandle(Window), WM_NCCREATE, 0, (LPARAM) Cs);
   if (!Result)
   {
      ERR("co_UserCreateWindowEx(%wZ): NCCREATE message failed\n", ClassName);
      goto cleanup;
   }

   /* A window destroyed in WM_NCCREATE that returned TRUE has no parent any more: it is not linked (ERROR_INVALID_PARAMETER,
      measured on Windows 10) */
   if (IntCreateWindowGone(Window))
   {
      ERR("co_UserCreateWindowEx(%wZ): the window was destroyed meanwhile (WM_NCCREATE)\n", ClassName);
      dwDestroyedError = ERROR_INVALID_PARAMETER;
      goto cleanup;
   }

   /* The owner can have been destroyed by its thread during the callbacks above (the hook, WM_NCCREATE):
      its storage went (co_UserFreeWindow) while this window, not linked yet, kept it as the owner. Owned
      windows that are linked lose such an owner in co_UserFreeWindow; this one has none from now on */
   if (Window->spwndOwner &&
       ((Window->spwndOwner->state & WNDS_DESTROYED) || (Window->spwndOwner->state2 & WNDS2_INDESTROY)))
   {
      ERR("co_UserCreateWindowEx(%wZ): the owner was destroyed meanwhile\n", ClassName);
      WndSetOwner(Window, NULL);
   }

   /* The parent can have been destroyed during the callbacks above too (WM_NCCREATE): the window is not
      linked yet, and a destroyed parent has no child list to take it */
   if (IntCreateParentLost(ParentWindow, ParentDyingAtStart))
   {
      ERR("co_UserCreateWindowEx(%wZ): the parent was destroyed meanwhile\n", ClassName);
      goto cleanup;
   }

   /* Link the window */
   if (ParentWindow != NULL)
   {
      /* Link the window into the siblings list */
      if ((Cs->style & (WS_CHILD | WS_MAXIMIZE)) == WS_CHILD)
          IntLinkHwnd(Window, HWND_BOTTOM);
      else
          IntLinkHwnd(Window, hwndInsertAfter);
   }

   /* Create the IME window for pWnd */
   if (IS_IMM_MODE() && !pti->spwndDefaultIme && IntWantImeWindow(Window))
   {
      PWND pwndDefaultIme = co_IntCreateDefaultImeWindow(Window, Window->hModule);
      UserAssignmentLock((PVOID*)&pti->spwndDefaultIme, pwndDefaultIme);

      if (pwndDefaultIme)
      {
         HWND hImeWnd;
         USER_REFERENCE_ENTRY Ref;
         UserRefObjectCo(pwndDefaultIme, &Ref);

         hImeWnd = UserHMGetHandle(pwndDefaultIme);

         co_IntSendMessage(hImeWnd, WM_IME_SYSTEM, IMS_LOADTHREADLAYOUT, 0);

         if (pti->bImmActivatePending)
         {
            HKL hKL = pti->KeyboardLayout->hkl;
            /* The client bit stays set during the message: imm32 reads it to force the activation */
            co_IntSendMessage(hImeWnd, WM_IME_SYSTEM, IMS_ACTIVATELAYOUT, (LPARAM)hKL);
            pti->bImmActivatePending = FALSE;
            CLIENT_ACCESS(pti->pClientInfo->CI_flags &= ~CI_IMMACTIVATE);
         }

         UserDerefObjectCo(pwndDefaultIme);
      }
   }

   /* The default IME window of the thread is a callout too */
   if (IntCreateWindowGone(Window))
   {
      ERR("co_UserCreateWindowEx(%wZ): the window was destroyed meanwhile (IME window)\n", ClassName);
      dwDestroyedError = ERROR_INVALID_PARAMETER;
      goto cleanup;
   }

   /* Send the WM_NCCALCSIZE message */
   {
  // RECT rc;
   MaxPos.x = Window->rcWindow.left;
   MaxPos.y = Window->rcWindow.top;

   Result = co_WinPosGetNonClientSize(Window, &Window->rcWindow, &Window->rcClient);
   //rc = Window->rcWindow;
   //Result = co_IntSendMessageNoWait(UserHMGetHandle(Window), WM_NCCALCSIZE, FALSE, (LPARAM)&rc);
   //Window->rcClient = rc;

   RECTL_vOffsetRect(&Window->rcWindow, MaxPos.x - Window->rcWindow.left,
                                     MaxPos.y - Window->rcWindow.top);
   }

   if (IntCreateWindowGone(Window))
   {
      ERR("co_UserCreateWindowEx(%wZ): the window was destroyed meanwhile (WM_NCCALCSIZE)\n", ClassName);
      /* measured on Windows 10: NULL and the last error 0 for an overlapped top-level window, the last error left as it was for a
         child; a window with WS_POPUP is not measured and ends as it did: with ERROR_INVALID_PARAMETER */
      if (Window->style & WS_POPUP)
         dwDestroyedError = ERROR_INVALID_PARAMETER;
      else if (Window->style & WS_CHILD)
         bDestroyedErrorKeep = TRUE;
      else
         bDestroyedErrorSet = TRUE;
      goto cleanup;
   }

   /* Send the WM_CREATE message. */
   Result = co_IntSendMessage(UserHMGetHandle(Window), WM_CREATE, 0, (LPARAM) Cs);
   if (Result == (LRESULT)-1)
   {
      ERR("co_UserCreateWindowEx(%wZ): WM_CREATE message failed\n", ClassName);
      goto cleanup;
   }

   /* Send the EVENT_OBJECT_CREATE event */
   IntNotifyWinEvent(EVENT_OBJECT_CREATE, Window, OBJID_WINDOW, CHILDID_SELF, 0);

   /* By setting the flag below it can be examined to determine if the window
      was created successfully and a valid pwnd was passed back to caller since
      from here the function has to succeed. */
   Window->state2 |= WNDS2_WMCREATEMSGPROCESSED;

   /* Send the WM_SIZE and WM_MOVE messages. Whether the window is gone before them (destroyed in WM_CREATE, or by the procedure of
      the event above) is read just before the call: only a window that is destroyed by the call itself ends the creation with
      the last error of the call (below) */
   bGoneBeforeSizeMove = (Window->state & WNDS_DESTROYED) != 0;
   if (!(Window->state & WNDS_SENDSIZEMOVEMSGS))
   {
        co_WinPosSendSizeMoveEx(Window, TRUE);
   }

   /* From here on the creation has succeeded, but the window procedure can destroy the window in any of
      the messages below (WM_SIZE, WM_MOVE, the show messages ...): its storage is gone then (the class,
      the links), the window itself is held. The steps that read it are skipped once it is destroyed; the
      result is the same as before (the handle). */
   if (Window->state & WNDS_DESTROYED)
   {
      /* A child window destroyed in WM_SIZE while it is made (measured on Windows 10): NULL and the last error left as it was.
         Nothing else is measured, so nothing else gets this: a top-level window destroyed by the call, a window that was gone before
         it (WM_CREATE, the procedure of an event) and a window destroyed later, in the show messages or the minimize or maximize
         messages (caught by the checks below), end the creation as they did: with the error that the destroy and the messages leave.
         WM_MOVE is sent by the same call: a child destroyed in it gets the same here, which is not measured either */
      if (!bGoneBeforeSizeMove && (Window->style & (WS_CHILD | WS_POPUP)) == WS_CHILD)
         bDestroyedErrorKeep = TRUE;
      goto created;
   }

   /* Show or maybe minimize or maximize the window. */

   style = IntSetStyle( Window, 0, WS_MAXIMIZE | WS_MINIMIZE );
   if (style & (WS_MINIMIZE | WS_MAXIMIZE))
   {
      RECTL NewPos;
      UINT SwFlag = (style & WS_MINIMIZE) ? SW_MINIMIZE : SW_MAXIMIZE;

      SwFlag = LOWORD(co_WinPosMinMaximize(Window, SwFlag, &NewPos)); /* SetWindowPos flags only */
      SwFlag |= SWP_FRAMECHANGED; /* Frame always gets changed */
      /* NT6+ does not pass SWP_NOZORDER here (it is added again in WM_WINDOWPOSCHANGED if unchanged) */
      if (SharedUserData->NtMajorVersion < 6)
         SwFlag |= SWP_NOZORDER;
      if (!(style & WS_VISIBLE) || (style & WS_CHILD) || UserGetActiveWindow() ||
          (Window->ExStyle & WS_EX_NOACTIVATE))
      {
         SwFlag |= SWP_NOACTIVATE;
      }
      co_WinPosSetWindowPos(Window, 0, NewPos.left, NewPos.top,
                            NewPos.right, NewPos.bottom, SwFlag);

      /* Win8+ recalculates the non-client area once more after the state change took effect */
      if ((style & WS_MAXIMIZE) &&
          (SharedUserData->NtMajorVersion > 6 ||
           (SharedUserData->NtMajorVersion == 6 && SharedUserData->NtMinorVersion >= 2)))
      {
         co_WinPosSendNcCalcSizeStateChanged(Window);
      }
      if (Window->state & WNDS_DESTROYED)
         goto created;
   }

   /* Send the WM_PARENTNOTIFY message */
   IntSendParentNotify(Window, WM_CREATE);
   if (Window->state & WNDS_DESTROYED)
      goto created;

   /* Notify the shell that a new window was created */
   if (Window->spwndOwner == NULL ||
       !(Window->spwndOwner->style & WS_VISIBLE) ||
       (Window->spwndOwner->ExStyle & WS_EX_TOOLWINDOW))
   {
      if (UserIsDesktopWindow(Window->spwndParent) &&
          (Window->style & WS_VISIBLE) &&
          (!(Window->ExStyle & WS_EX_TOOLWINDOW) ||
           (Window->ExStyle & WS_EX_APPWINDOW)))
      {
         Window->ShellCreated = TRUE;
         co_IntShellHookNotify(HSHELL_WINDOWCREATED, (WPARAM)hWnd, 0);
      }
   }

   /* Initialize and show the window's scrollbars */
   if (Window->style & WS_VSCROLL)
   {
      co_UserShowScrollBar(Window, SB_VERT, FALSE, TRUE);
   }
   if (!(Window->state & WNDS_DESTROYED) && (Window->style & WS_HSCROLL))
   {
      co_UserShowScrollBar(Window, SB_HORZ, TRUE, FALSE);
   }
   if (Window->state & WNDS_DESTROYED)
      goto created;

   /* Show the new window */
   if (Cs->style & WS_VISIBLE)
   {
      if (Window->style & WS_MAXIMIZE)
         dwShowMode = SW_SHOW;
      else if (Window->style & WS_MINIMIZE)
         dwShowMode = SW_SHOWMINIMIZED;

      co_WinPosShowWindow(Window, dwShowMode);

      if (!(Window->state & WNDS_DESTROYED) && (Window->ExStyle & WS_EX_MDICHILD))
      {
          ASSERT(ParentWindow);
          if(!ParentWindow)
              goto cleanup;
        co_IntSendMessage(UserHMGetHandle(ParentWindow), WM_MDIREFRESHMENU, 0, 0);
        /* ShowWindow won't activate child windows */
        co_WinPosSetWindowPos(Window, HWND_TOP, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);

        /* NT6+: once a maximized MDI child is shown and activated, the MDI frame gets its caption
           and system buttons refreshed */
        if (SharedUserData->NtMajorVersion >= 6 && (Window->style & WS_MAXIMIZE) &&
            ParentWindow->spwndParent && !UserIsDesktopWindow(ParentWindow->spwndParent))
        {
            USER_REFERENCE_ENTRY FrameRef;
            PWND FrameWnd = ParentWindow->spwndParent;

            UserRefObjectCo(FrameWnd, &FrameRef);
            co_WinPosSetWindowPos(FrameWnd, NULL, 0, 0, 0, 0,
                                  SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            UserDerefObjectCo(FrameWnd);
        }
      }
   }

created:
   if (bGuiConsoleClass)
   {
       /* Count only console windows manually */
       co_IntUserManualGuiCheck(TRUE);
   }

   /* Set the hotkey */
   if (!(Window->state & WNDS_DESTROYED) &&
       (!(Window->style & (WS_POPUP | WS_CHILD)) || (Window->ExStyle & WS_EX_APPWINDOW)))
   {
       if (pti->ppi->dwHotkey)
       {
          co_IntSendMessage(UserHMGetHandle(Window), WM_SETHOTKEY, pti->ppi->dwHotkey, 0);
          pti->ppi->dwHotkey = 0; /* Only the first suitable window gets the hotkey */
       }
   }

   TRACE("co_UserCreateWindowEx(%wZ): Created window %p\n", ClassName, hWnd);
   /* A window its procedure (or an in-context WinEvent procedure for EVENT_OBJECT_CREATE) destroyed during
      the creation messages lives only on the reference of this function, which goes below: the caller
      would get freed memory (the IME window of the thread is assignment-locked with it, NtUserCreateWindowEx
      reads its handle from it). The creation fails then. */
   if (Window->state & WNDS_DESTROYED)
   {
      ERR("co_UserCreateWindowEx(%wZ): window %p was destroyed during its creation\n", ClassName, hWnd);
      goto cleanup;
   }
   ret = Window;

cleanup:
   if (!ret)
   {
       TRACE("co_UserCreateWindowEx(): Error Created window!\n");
       /* If the window was created, the class will be dereferenced by co_UserDestroyWindow */
       if (Window)
       {
            co_UserDestroyWindow(Window);
            if (dwDestroyedError || bDestroyedErrorSet)
                EngSetLastError(dwDestroyedError);
            else if (bDestroyedErrorKeep)
                EngSetLastError(dwEntryError);
       }
       else if (Class)
           IntDereferenceClass(Class, pti->pDeskInfo, pti->ppi);
   }

   /* Still referenced when the window was not created */
   if (WinSta) ObDereferenceObject(WinSta);

   if (pCsw) ExFreePoolWithTag(pCsw, TAG_HOOK);
   if (pCbtCreate) ExFreePoolWithTag(pCbtCreate, TAG_HOOK);
   if (pszName) IntHookStringFree(pszName);
   if (pszClass) IntHookStringFree(pszClass);

   if (bEdited)
   {
      /* the caller's structure does not keep a pointer to the stack */
      Cs->lpszName = OriginalName;
      UserFreePoolCo(&HeldEdited);
   }
   if (Window)
   {
      UserDerefObjectCo(Window);
   }
   if (ParentWindow) UserDerefObjectCo(ParentWindow);

   // See CORE-13717, not setting error on success.
   if (ret)
      EngSetLastError(ERROR_SUCCESS);

   return ret;
}

/* The longest text of a window, in characters (Windows 10, measured for the default window procedure: 65535 is
   stored, a longer text is refused and the window text is left empty) */
#define DEF_TEXT_MAX_CHARS 65535

/* The most bytes a desktop heap can hold, whichever the desktop is (the sizes of the heaps are those of desktop.c) */
static ULONG
IntMaxDesktopHeapBytes(VOID)
{
    ULONG Kb = max(gdwDesktopSectionSize, max(gdwNOIOSectionSize, gdwWinlogonSectionSize));
    return Kb * 1024;
}

/* The string is captured up to MaxLength bytes: a longer one is cut at MaxLength, or refused with TooLongStatus
   when that is not STATUS_SUCCESS, before anything is allocated or copied */
NTSTATUS
NTAPI
ProbeAndCaptureLargeString(
    OUT PLARGE_STRING plstrSafe,
    IN PLARGE_STRING plstrUnsafe,
    IN ULONG MaxLength,
    IN NTSTATUS TooLongStatus)
{
    LARGE_STRING lstrTemp;
    PVOID pvBuffer = NULL;

    _SEH2_TRY
    {
        /* Probe and copy the string */
        ProbeForRead(plstrUnsafe, sizeof(LARGE_STRING), sizeof(ULONG));
        lstrTemp = *plstrUnsafe;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Fail */
        _SEH2_YIELD(return _SEH2_GetExceptionCode();)
    }
    _SEH2_END

    if (lstrTemp.Length > MaxLength)
    {
        if (!NT_SUCCESS(TooLongStatus))
            return TooLongStatus;
        lstrTemp.Length = MaxLength;
    }

    if (lstrTemp.Length != 0)
    {
        /* Allocate a buffer from paged pool */
        pvBuffer = ExAllocatePoolWithTag(PagedPool, lstrTemp.Length, TAG_STRING);
        if (!pvBuffer)
        {
            return STATUS_NO_MEMORY;
        }

        _SEH2_TRY
        {
            /* Probe and copy the buffer */
            ProbeForRead(lstrTemp.Buffer, lstrTemp.Length, sizeof(WCHAR));
            RtlCopyMemory(pvBuffer, lstrTemp.Buffer, lstrTemp.Length);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Cleanup and fail */
            ExFreePoolWithTag(pvBuffer, TAG_STRING);
            _SEH2_YIELD(return _SEH2_GetExceptionCode();)
        }
        _SEH2_END
    }

    /* Set the output string */
    plstrSafe->Buffer = pvBuffer;
    plstrSafe->Length = lstrTemp.Length;
    plstrSafe->MaximumLength = lstrTemp.Length;

    return STATUS_SUCCESS;
}

/* Whether the calling thread may make the window that NtUserCreateWindowEx was asked for. Every window is
   checked, top-level, child (of the desktop window or of any other window) and message-only alike: the thread
   desktop handle must grant DESKTOP_CREATEWINDOW, and that handle must still be one to the thread's desktop.
   A WS_CHILD style without a parent is checked too: as on Windows (10.0.19045, cell W-G) the access comes first
   (ERROR_ACCESS_DENIED), and only with it does the creation refuse the style (ERROR_TLW_WITH_WSCHILD). The last
   error is set when it may not */
static
BOOL
IntCreateWindowAllowed(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP pdesk;
    BOOL Same;

    if (!pti || !pti->hdesk || PsGetCurrentProcess() == gpepCSRSS)
        return TRUE;

    if (!NT_SUCCESS(IntValidateDesktopHandle(pti->hdesk, UserMode, DESKTOP_CREATEWINDOW, &pdesk)))
        return FALSE; /* the last error is set */

    /* The thread desktop handle cannot be closed while the thread has it (IntDesktopOkToClose); checked all
       the same, a handle value that names another desktop gives no window */
    Same = (pdesk == pti->rpdesk);
    ObDereferenceObject(pdesk);
    if (!Same)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return TRUE;
}

/**
 * \todo Allow passing plstrClassName as ANSI.
 */
HWND
NTAPI
NtUserCreateWindowEx(
    DWORD dwExStyle,
    PLARGE_STRING plstrClassName,
    PLARGE_STRING plstrClsVersion,
    PLARGE_STRING plstrWindowName,
    DWORD dwStyle,
    int x,
    int y,
    int nWidth,
    int nHeight,
    HWND hWndParent,
    HMENU hMenu,
    HINSTANCE hInstance,
    LPVOID lpParam,
    DWORD dwFlags,
    PVOID acbiBuffer)
{
    NTSTATUS Status;
    LARGE_STRING lstrWindowName;
    LARGE_STRING lstrClassName;
    LARGE_STRING lstrClsVersion;
    UNICODE_STRING ustrClassName;
    UNICODE_STRING ustrClsVersion;
    CREATESTRUCTW Cs;
    HWND hwnd = NULL;
    PWND pwnd;
    USER_HELD_POOL_ENTRY HeldWindowName, HeldClassName, HeldClsVersion;
    BOOL bHeld;

    lstrWindowName.Buffer = NULL;
    lstrClassName.Buffer = NULL;
    lstrClsVersion.Buffer = NULL;

    if ( (dwStyle & (WS_POPUP|WS_CHILD)) != WS_CHILD)
    {
        /* check hMenu is valid handle */
        if (hMenu && !UserGetMenuObject(hMenu))
        {
            ERR("NtUserCreateWindowEx: Got an invalid menu handle!\n");
            EngSetLastError(ERROR_INVALID_MENU_HANDLE);
            return NULL;
        }
    }

    /* Copy the window name to kernel mode */
    /* A name of more than 65535 characters makes no window: it is captured up to one character more than that, so
       that its length tells co_UserCreateWindowEx, which refuses it once the class is found (a name as long as
       the desktop heap is not copied). A name that fits is stored in the heap of the desktop, and the creation
       fails when the heap has no room for it */
    Status = ProbeAndCaptureLargeString(&lstrWindowName, plstrWindowName,
                                        min(CREATE_NAME_MAX_BYTES + sizeof(WCHAR), IntMaxDesktopHeapBytes()),
                                        STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtUserCreateWindowEx: failed to capture plstrWindowName\n");
        SetLastNtError(Status);
        return NULL;
    }

    plstrWindowName = &lstrWindowName;

    /* Check if the class is an atom */
    if (IS_ATOM(plstrClassName))
    {
        /* It is, pass the atom in the UNICODE_STRING */
        ustrClassName.Buffer = (PVOID)plstrClassName;
        ustrClassName.Length = 0;
        ustrClassName.MaximumLength = 0;
    }
    else
    {
        /* It's not, capture the class name */
        Status = ProbeAndCaptureLargeString(&lstrClassName, plstrClassName, MAXUSHORT, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtUserCreateWindowEx: failed to capture plstrClassName\n");
            /* Set last error, cleanup and return */
            SetLastNtError(Status);
            goto cleanup;
        }

        /* We pass it on as a UNICODE_STRING */
        ustrClassName.Buffer = lstrClassName.Buffer;
        ustrClassName.Length = (USHORT)min(lstrClassName.Length, MAXUSHORT); // FIXME: LARGE_STRING truncated
        ustrClassName.MaximumLength = (USHORT)min(lstrClassName.MaximumLength, MAXUSHORT);
    }

    /* Check if the class version is an atom */
    if (IS_ATOM(plstrClsVersion))
    {
        /* It is, pass the atom in the UNICODE_STRING */
        ustrClsVersion.Buffer = (PVOID)plstrClsVersion;
        ustrClsVersion.Length = 0;
        ustrClsVersion.MaximumLength = 0;
    }
    else
    {
        /* It's not, capture the class name */
        Status = ProbeAndCaptureLargeString(&lstrClsVersion, plstrClsVersion, MAXUSHORT, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtUserCreateWindowEx: failed to capture plstrClsVersion\n");
            /* Set last error, cleanup and return */
            SetLastNtError(Status);
            goto cleanup;
        }

        /* We pass it on as a UNICODE_STRING */
        ustrClsVersion.Buffer = lstrClsVersion.Buffer;
        ustrClsVersion.Length = (USHORT)min(lstrClsVersion.Length, MAXUSHORT); // FIXME: LARGE_STRING truncated
        ustrClsVersion.MaximumLength = (USHORT)min(lstrClsVersion.MaximumLength, MAXUSHORT);
    }

    /* Fill the CREATESTRUCTW */
    /* we will keep here the original parameters */
    RtlZeroMemory(&Cs, sizeof(Cs));
    Cs.style = dwStyle;
    Cs.lpCreateParams = lpParam;
    Cs.hInstance = hInstance;
    Cs.hMenu = hMenu;
    Cs.hwndParent = hWndParent;
    Cs.cx = nWidth;
    Cs.cy = nHeight;
    Cs.x = x;
    Cs.y = y;
    Cs.lpszName = (LPCWSTR) plstrWindowName->Buffer;
    Cs.lpszClass = ustrClassName.Buffer;
    Cs.dwExStyle = dwExStyle;

    UserEnterExclusive();

    /* The captured names are held across the creation, which calls the hooks and the window procedure: a thread
       that ends inside one of them gives them back in its cleanup (a 64 KB title stayed in paged pool for each
       such thread) */
    bHeld = (PsGetCurrentThreadWin32Thread() != NULL);
    if (bHeld)
    {
        if (lstrWindowName.Buffer)
            UserHoldPoolCo(lstrWindowName.Buffer, TAG_STRING, &HeldWindowName);
        if (lstrClassName.Buffer)
            UserHoldPoolCo(lstrClassName.Buffer, TAG_STRING, &HeldClassName);
        if (lstrClsVersion.Buffer)
            UserHoldPoolCo(lstrClsVersion.Buffer, TAG_STRING, &HeldClsVersion);
    }

    /* A window is made only through a thread desktop handle with DESKTOP_CREATEWINDOW (measured on Windows 10:
       a thread put on a desktop with a handle without it gets ERROR_ACCESS_DENIED for a top-level, a child and
       a message-only window). CSRSS uses the handle of its client for console windows and is not checked here */
    if (!IntCreateWindowAllowed())
    {
        pwnd = NULL;
    }
    else
    {
        pwnd = co_UserCreateWindowEx(&Cs, &ustrClsVersion, plstrWindowName, acbiBuffer, dwFlags);
        if (!pwnd)
            ERR("co_UserCreateWindowEx failed!\n");
    }
    hwnd = pwnd ? UserHMGetHandle(pwnd) : NULL;

    if (bHeld)
    {
        if (lstrClsVersion.Buffer)
            UserFreePoolCo(&HeldClsVersion);
        if (lstrClassName.Buffer)
            UserFreePoolCo(&HeldClassName);
        if (lstrWindowName.Buffer)
            UserFreePoolCo(&HeldWindowName);
        lstrWindowName.Buffer = lstrClassName.Buffer = lstrClsVersion.Buffer = NULL;
    }

    UserLeave();

cleanup:
    if (lstrWindowName.Buffer)
    {
        ExFreePoolWithTag(lstrWindowName.Buffer, TAG_STRING);
    }
    if (lstrClassName.Buffer)
    {
        ExFreePoolWithTag(lstrClassName.Buffer, TAG_STRING);
    }
    if (lstrClsVersion.Buffer)
    {
        ExFreePoolWithTag(lstrClsVersion.Buffer, TAG_STRING);
    }

   return hwnd;
}

VOID FASTCALL IntDestroyOwnedWindows(PWND Window)
{
    HWND* List;
    HWND* phWnd;
    PWND pWnd;
    USER_REFERENCE_ENTRY Ref;
    USER_HELD_POOL_ENTRY HeldList;

    List = IntWinListOwnedPopups(Window);
    if (!List)
        return;

    /* The destroy of each owned window calls its procedure: the list goes with the thread if it ends there */
    UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
    for (phWnd = List; *phWnd; ++phWnd)
    {
        pWnd = ValidateHwndNoErr(*phWnd);
        if (pWnd == NULL)
            continue;
        /* A window the earlier destroys gave another owner (or none) is not owned by this one any more */
        if (pWnd->spwndOwner != Window)
            continue;
        ASSERT(pWnd != Window);

        /* The owned window keeps its owner while it is destroyed: it is destroyed before the owner is. An owned
           window of another thread stays and loses its owner in co_UserFreeWindow */
        if (IntWndBelongsToThread(pWnd, PsGetCurrentThreadWin32Thread()))
        {
            UserRefObjectCo(pWnd, &Ref); // Temp HACK?
            co_UserDestroyWindow(pWnd);
            UserDerefObjectCo(pWnd); // Temp HACK?
        }
        else
        {
            ERR("IntWndBelongsToThread(0x%p) is FALSE, ignoring.\n", pWnd);
        }
    }

    UserFreePoolCo(&HeldList);
}

BOOLEAN co_UserDestroyWindow(PVOID Object)
{
   HWND hWnd;
   PWND pwndTemp;
   PTHREADINFO ti;
   MSG msg;
   PWND Window = Object;

   ASSERT_REFS_CO(Window); // FIXME: Temp HACK?

   /* NtUserDestroyWindow does check if the window has already been destroyed
      but co_UserDestroyWindow can be called from more paths which means
      that it can also be called for a window that has already been destroyed. */
   if (!IntIsWindow(UserHMGetHandle(Window)))
   {
      TRACE("Tried to destroy a window twice\n");
      return TRUE;
   }

   hWnd = UserHMGetHandle(Window);
   ti = PsGetCurrentThreadWin32Thread();

   TRACE("co_UserDestroyWindow(Window = 0x%p, hWnd = 0x%p)\n", Window, hWnd);

   /* Check for owner thread */
   if (Window->head.pti != ti)
   {
       /* Check if we are destroying the desktop window */
       if (! ((Window->head.rpdesk->dwDTFlags & DF_DESTROYED) && Window == Window->head.rpdesk->pDeskInfo->spwnd))
       {
           EngSetLastError(ERROR_ACCESS_DENIED);
           return FALSE;
       }
   }

   /* If window was created successfully and it is hooked */
   if ((Window->state2 & WNDS2_WMCREATEMSGPROCESSED))
   {
      if (co_HOOK_CallHooks(WH_CBT, HCBT_DESTROYWND, (WPARAM) hWnd, 0))
      {
         ERR("Destroy Window WH_CBT Call Hook return!\n");
         return FALSE;
      }

      /* The hook procedure can destroy the window itself: nothing of it is read any more then (pcls is gone) */
      if (!IntIsWindow(hWnd) || (Window->state & WNDS_DESTROYED))
      {
         TRACE("Window destroyed while in the CBT hook\n");
         return TRUE;
      }
   }

   if (Window->pcls->atomClassName != gpsi->atomSysClass[ICLS_IME])
   {
      if ((Window->style & (WS_POPUP|WS_CHILD)) != WS_CHILD)
      {
         if (Window->spwndOwner)
         {
            //ERR("DestroyWindow Owner out.\n");
            IntAttachToOwner(Window, Window->spwndOwner, FALSE);
         }
      }
   }

   /* Inform the parent */
   if (Window->style & WS_CHILD)
   {
      IntSendParentNotify(Window, WM_DESTROY);
   }

   /* A window the shell was told about (an owned or a child window too: an owned window
      with WS_EX_APPWINDOW, for one, whose WS_VISIBLE was taken away without hiding it)
      is reported gone, so that its task bar button goes with it */
   if ((!Window->spwndOwner && !IntGetParent(Window)) || Window->ShellCreated)
   {
      Window->ShellCreated = FALSE;
      co_IntShellHookNotify(HSHELL_WINDOWDESTROYED, (WPARAM) hWnd, 0);
   }

   /* Hide the window */
   if (Window->style & WS_VISIBLE)
   {
      if (Window->style & WS_CHILD)
      {
         /* Only child windows receive WM_SHOWWINDOW in DestroyWindow() */
         co_WinPosShowWindow(Window, SW_HIDE);
      }
      else
      {
         co_WinPosSetWindowPos(Window, 0, 0, 0, 0, 0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_HIDEWINDOW );
      }
   }

   /* Adjust last active */
   if ((pwndTemp = Window->spwndOwner))
   {
      while (pwndTemp->spwndOwner)
         pwndTemp = pwndTemp->spwndOwner;

      if (pwndTemp->spwndLastActive == Window)
         WndSetLastActive(pwndTemp, Window->spwndOwner);
   }

   if (Window->spwndParent && IntIsWindow(UserHMGetHandle(Window)))
   {
      if ((Window->style & (WS_POPUP | WS_CHILD)) == WS_CHILD)
      {
         if (!IntIsTopLevelWindow(Window))
         {
            //ERR("DestroyWindow Parent out.\n");
            UserAttachThreadInput(Window->head.pti, Window->spwndParent->head.pti, FALSE);
         }
      }
   }

   if (Window->head.pti->MessageQueue->spwndActive == Window)
      Window->head.pti->MessageQueue->spwndActive = NULL;
   if (Window->head.pti->MessageQueue->spwndFocus == Window)
      Window->head.pti->MessageQueue->spwndFocus = NULL;
   if (Window->head.pti->MessageQueue->spwndActivePrev == Window)
      Window->head.pti->MessageQueue->spwndActivePrev = NULL;
   if (Window->head.pti->MessageQueue->spwndCapture == Window)
      Window->head.pti->MessageQueue->spwndCapture = NULL;

   /*
    * Check if this window is the Shell's Desktop Window. If so set hShellWindow to NULL
    */

   if (ti->pDeskInfo != NULL)
   {
      if (ti->pDeskInfo->hShellWindow == hWnd)
      {
         ERR("Destroying the ShellWindow!\n");
         ti->pDeskInfo->hShellWindow = NULL;
      }
   }

   IntEngWindowChanged(Window, WOC_DELETE);

   if (!IntIsWindow(UserHMGetHandle(Window)))
   {
      return TRUE;
   }

    /* Recursively destroy owned windows */
    if (!(Window->style & WS_CHILD))
    {
        IntDestroyOwnedWindows(Window);
    }

    /* Generate mouse move message for the next window */
    msg.message = WM_MOUSEMOVE;
    msg.wParam = UserGetMouseButtonsState();
    msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
    msg.pt = gpsi->ptCursor;
    /* A move the system makes up: no low-level hook sees it (it is not input) */
    co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);

   IntNotifyWinEvent(EVENT_OBJECT_DESTROY, Window, OBJID_WINDOW, CHILDID_SELF, 0);

   /* Send destroy messages */
   IntSendDestroyMsg(UserHMGetHandle(Window));

   /* Destroy the default IME window if necessary */
   if (IS_IMM_MODE() && !(ti->TIF_flags & TIF_INCLEANUP) &&
       ti->spwndDefaultIme && (ti->spwndDefaultIme != Window) &&
       !(Window->state & WNDS_DESTROYED) && !IS_WND_IMELIKE(Window))
   {
       if (IS_WND_CHILD(Window))
       {
           if (IntImeCanDestroyDefIMEforChild(ti->spwndDefaultIme, Window))
               co_UserDestroyWindow(ti->spwndDefaultIme);
       }
       else
       {
           if (IntImeCanDestroyDefIME(ti->spwndDefaultIme, Window))
               co_UserDestroyWindow(ti->spwndDefaultIme);
       }
   }

   if (!IntIsWindow(UserHMGetHandle(Window)))
   {
      return TRUE;
   }

   /* The activation of another window and WM_DESTROY went to the program, which can have shown it again */
   if (Window->style & WS_VISIBLE)
   {
      IntHideDyingWindow(Window);
      if (!IntIsWindow(hWnd))
      {
         return TRUE;
      }
   }

   /* Destroy the window storage */
   co_UserFreeWindow(Window, PsGetCurrentProcessWin32Process(), PsGetCurrentThreadWin32Thread(), TRUE);

   return TRUE;
}


/*
 * @implemented
 */
BOOLEAN APIENTRY
NtUserDestroyWindow(HWND Wnd)
{
   PWND Window;
   BOOLEAN ret = FALSE;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserDestroyWindow\n");
   UserEnterExclusive();

   Window = UserGetWindowObject(Wnd);
   if (Window)
   {
      UserRefObjectCo(Window, &Ref); // FIXME: Dunno if win should be reffed during destroy...
      ret = co_UserDestroyWindow(Window);
      UserDerefObjectCo(Window); // FIXME: Dunno if win should be reffed during destroy...
   }

   TRACE("Leave NtUserDestroyWindow, ret=%u\n", ret);
   UserLeave();
   return ret;
}


HWND FASTCALL
IntFindWindow(PWND Parent,
              PWND ChildAfter,
              RTL_ATOM ClassAtom,
              PUNICODE_STRING WindowName)
{
   BOOL CheckWindowName;
   HWND *List, *phWnd;
   HWND Ret = NULL;
   UNICODE_STRING CurrentWindowName;

   ASSERT(Parent);

   CheckWindowName = WindowName->Buffer != 0;

   if((List = IntWinListChildren(Parent)))
   {
      phWnd = List;
      if(ChildAfter)
      {
         /* skip handles before and including ChildAfter */
         while(*phWnd && (*(phWnd++) != UserHMGetHandle(ChildAfter)))
            ;
      }

      /* search children */
      while(*phWnd)
      {
         PWND Child;
         if(!(Child = UserGetWindowObject(*(phWnd++))))
         {
            continue;
         }

         /* Do not send WM_GETTEXT messages in the kernel mode version!
            The user mode version however calls GetWindowText() which will
            send WM_GETTEXT messages to windows belonging to its processes */
         if (!ClassAtom || Child->pcls->atomNVClassName == ClassAtom)
         {
             // FIXME: LARGE_STRING truncated
             CurrentWindowName.Buffer = Child->strName.Buffer;
             CurrentWindowName.Length = (USHORT)min(Child->strName.Length, MAXUSHORT);
             CurrentWindowName.MaximumLength = (USHORT)min(Child->strName.MaximumLength, MAXUSHORT);
             if(!CheckWindowName ||
                (Child->strName.Length < 0xFFFF &&
                 !RtlCompareUnicodeString(WindowName, &CurrentWindowName, TRUE)))
             {
                Ret = UserHMGetHandle(Child);
                break;
             }
         }
      }
      ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
   }

   return Ret;
}

/*
 * FUNCTION:
 *   Searches a window's children for a window with the specified
 *   class and name
 * ARGUMENTS:
 *   hwndParent     = The window whose childs are to be searched.
 *       NULL = desktop
 *       HWND_MESSAGE = message-only windows
 *
 *   hwndChildAfter = Search starts after this child window.
 *       NULL = start from beginning
 *
 *   ucClassName    = Class name to search for
 *       Reguired parameter.
 *
 *   ucWindowName   = Window name
 *       ->Buffer == NULL = don't care
 *
 * RETURNS:
 *   The HWND of the window if it was found, otherwise NULL
 */
/*
 * @implemented
 */
HWND APIENTRY
NtUserFindWindowEx(HWND hwndParent,
                   HWND hwndChildAfter,
                   PUNICODE_STRING ucClassName,
                   PUNICODE_STRING ucWindowName,
                   DWORD dwUnknown)
{
   PWND Parent, ChildAfter;
   UNICODE_STRING ClassName = {0}, WindowName = {0};
   HWND Desktop, Ret = NULL;
   BOOL DoMessageWnd = FALSE;
   RTL_ATOM ClassAtom = (RTL_ATOM)0;

   TRACE("Enter NtUserFindWindowEx\n");
   UserEnterShared();

   if (ucClassName != NULL || ucWindowName != NULL)
   {
       _SEH2_TRY
       {
           if (ucClassName != NULL)
           {
               ClassName = ProbeForReadUnicodeString(ucClassName);
               if (ClassName.Length != 0)
               {
                   ProbeForRead(ClassName.Buffer,
                                ClassName.Length,
                                sizeof(WCHAR));
               }
               else if (!IS_ATOM(ClassName.Buffer))
               {
                   EngSetLastError(ERROR_INVALID_PARAMETER);
                   _SEH2_LEAVE;
               }

               if (!IntGetAtomFromStringOrAtom(&ClassName,
                                               &ClassAtom))
               {
                   EngSetLastError(ERROR_CANNOT_FIND_WND_CLASS);
                   _SEH2_LEAVE;
               }
           }

           if (ucWindowName != NULL)
           {
               WindowName = ProbeForReadUnicodeString(ucWindowName);
               if (WindowName.Length != 0)
               {
                   ProbeForRead(WindowName.Buffer,
                                WindowName.Length,
                                sizeof(WCHAR));
               }
           }
       }
       _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
       {
           SetLastNtError(_SEH2_GetExceptionCode());
           _SEH2_YIELD(goto Exit); // Return NULL
       }
       _SEH2_END;

       if (ucClassName != NULL)
       {
           if (ClassName.Length == 0 && ClassName.Buffer != NULL &&
               !IS_ATOM(ClassName.Buffer))
           {
               EngSetLastError(ERROR_INVALID_PARAMETER);
               goto Exit; // Return NULL
           }
           else if (ClassAtom == (RTL_ATOM)0)
           {
               /* LastError code was set by IntGetAtomFromStringOrAtom */
               goto Exit; // Return NULL
           }
       }
   }

   Desktop = IntGetCurrentThreadDesktopWindow();

   if(hwndParent == NULL)
   {
      hwndParent = Desktop;
      DoMessageWnd = TRUE;
   }
   else if(hwndParent == HWND_MESSAGE)
   {
     /* The message-only windows of the caller's desktop */
     hwndParent = IntGetCurrentThreadMessageWindow();
   }

   if(!(Parent = UserGetWindowObject(hwndParent)))
   {
      goto Exit; // Return NULL
   }

   ChildAfter = NULL;
   if(hwndChildAfter && !(ChildAfter = UserGetWindowObject(hwndChildAfter)))
   {
      goto Exit; // Return NULL
   }

   _SEH2_TRY
   {
       if(UserHMGetHandle(Parent) == Desktop)
       {
          HWND *List, *phWnd;
          PWND TopLevelWindow;
          BOOLEAN CheckWindowName;
          BOOLEAN WindowMatches;
          BOOLEAN ClassMatches;

          /* windows searches through all top-level windows if the parent is the desktop
             window */

          if((List = IntWinListChildren(Parent)))
          {
             phWnd = List;

             if(ChildAfter)
             {
                /* skip handles before and including ChildAfter */
                while(*phWnd && (*(phWnd++) != UserHMGetHandle(ChildAfter)))
                   ;
             }

             CheckWindowName = WindowName.Buffer != 0;

             /* search children */
             while(*phWnd)
             {
                 UNICODE_STRING ustr;

                if(!(TopLevelWindow = UserGetWindowObject(*(phWnd++))))
                {
                   continue;
                }

                /* Do not send WM_GETTEXT messages in the kernel mode version!
                   The user mode version however calls GetWindowText() which will
                   send WM_GETTEXT messages to windows belonging to its processes */
                ustr.Buffer = TopLevelWindow->strName.Buffer;
                ustr.Length = (USHORT)min(TopLevelWindow->strName.Length, MAXUSHORT); // FIXME:LARGE_STRING truncated
                ustr.MaximumLength = (USHORT)min(TopLevelWindow->strName.MaximumLength, MAXUSHORT);
                WindowMatches = !CheckWindowName ||
                                (TopLevelWindow->strName.Length < 0xFFFF &&
                                 !RtlCompareUnicodeString(&WindowName, &ustr, TRUE));
                ClassMatches = (ClassAtom == (RTL_ATOM)0) ||
                               ClassAtom == TopLevelWindow->pcls->atomNVClassName;

                if (WindowMatches && ClassMatches)
                {
                   Ret = UserHMGetHandle(TopLevelWindow);
                   break;
                }

                if (IntFindWindow(TopLevelWindow, NULL, ClassAtom, &WindowName))
                {
                   /* window returns the handle of the top-level window, in case it found
                      the child window */
                   Ret = UserHMGetHandle(TopLevelWindow);
                   break;
                }

             }
             ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
          }
       }
       else
       {
          TRACE("FindWindowEx: Not Desktop Parent!\n");
          Ret = IntFindWindow(Parent, ChildAfter, ClassAtom, &WindowName);
       }

       if (Ret == NULL && DoMessageWnd)
       {
          PWND MsgWindows;

          if((MsgWindows = UserGetWindowObject(IntGetCurrentThreadMessageWindow())))
          {
             Ret = IntFindWindow(MsgWindows, ChildAfter, ClassAtom, &WindowName);
          }
       }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       SetLastNtError(_SEH2_GetExceptionCode());
       Ret = NULL;
   }
   _SEH2_END;

Exit:
   TRACE("Leave NtUserFindWindowEx, ret %p\n", Ret);
   UserLeave();
   return Ret;
}

/* @implemented */
PWND FASTCALL
UserGetAncestor(_In_ PWND pWnd, _In_ UINT uType)
{
    PWND WndAncestor, Parent, pwndMessage;
    PDESKTOP pDesktop;
    PWND pwndDesktop;

    pDesktop = pWnd->head.rpdesk;
    ASSERT(pDesktop);
    ASSERT(pDesktop->pDeskInfo);

    pwndDesktop = pDesktop->pDeskInfo->spwnd;
    if (pWnd == pwndDesktop)
        return NULL;

    pwndMessage = pDesktop->spwndMessage;
    if (pWnd == pwndMessage)
        return NULL;

    Parent = pWnd->spwndParent;
    if (!Parent)
        return NULL;

    switch (uType)
    {
        case GA_PARENT:
            return Parent;

        case GA_ROOT:
            WndAncestor = pWnd;
            if (Parent == pwndDesktop)
                break;

            do
            {
                if (Parent == pwndMessage)
                    break;

                WndAncestor = Parent;

                pDesktop = Parent->head.rpdesk;
                ASSERT(pDesktop);
                ASSERT(pDesktop->pDeskInfo);

                Parent = Parent->spwndParent;
                if (!Parent) /* the chain ends at a destroyed window: do not walk off it */
                    break;
            } while (Parent != pDesktop->pDeskInfo->spwnd);
            break;

        case GA_ROOTOWNER:
            WndAncestor = pWnd;
            for (PWND pwndNode = IntGetParent(pWnd); pwndNode; pwndNode = IntGetParent(pwndNode))
            {
                WndAncestor = pwndNode;
            }
            break;

        default:
            return NULL;
    }

    return WndAncestor;
}

/* @implemented */
HWND APIENTRY
NtUserGetAncestor(_In_ HWND hWnd, _In_ UINT uType)
{
    PWND Window, pwndAncestor;
    HWND hwndAncestor = NULL;

    TRACE("Enter NtUserGetAncestor\n");
    UserEnterShared();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Quit;

    if (!uType || uType > GA_ROOTOWNER)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Quit;
    }

    pwndAncestor = UserGetAncestor(Window, uType);
    if (pwndAncestor)
        hwndAncestor = UserHMGetHandle(pwndAncestor);

Quit:
    UserLeave();
    TRACE("Leave NtUserGetAncestor returning %p\n", hwndAncestor);
    return hwndAncestor;
}

////
//// ReactOS work around! Keep it the sames as in Combo.c and Controls.h
////
/* combo state struct */
typedef struct
{
   HWND           self;
   HWND           owner;
   UINT           dwStyle;
   HWND           hWndEdit;
   HWND           hWndLBox;
   UINT           wState;
   HFONT          hFont;
   RECT           textRect;
   RECT           buttonRect;
   RECT           droppedRect;
   INT            droppedIndex;
   INT            fixedOwnerDrawHeight;
   INT            droppedWidth;   /* last two are not used unless set */
   INT            editHeight;     /* explicitly */
   LONG           UIState;
} HEADCOMBO,*LPHEADCOMBO;

// Window Extra data container.
typedef struct _WND2CBOX
{
  WND;
  LPHEADCOMBO pCBox;
} WND2CBOX, *PWND2CBOX;

#define CBF_BUTTONDOWN          0x0002
////
////
////
BOOL
APIENTRY
NtUserGetComboBoxInfo(
   HWND hWnd,
   PCOMBOBOXINFO pcbi)
{
   PWND Wnd;
   PPROCESSINFO ppi;
   BOOL NotSameppi = FALSE;
   BOOL Ret = TRUE;
   DWORD cbSize = 0;
   COMBOBOXINFO Info;

   TRACE("Enter NtUserGetComboBoxInfo\n");
   /* (exclusive: a combo box that is not the system's is sent a message) */
   UserEnterExclusive();

   if (!(Wnd = UserGetWindowObject(hWnd)))
   {
      Ret = FALSE;
      goto Exit;
   }
   _SEH2_TRY
   {
        ProbeForWrite(pcbi, sizeof(COMBOBOXINFO), 1);
        cbSize = pcbi->cbSize;
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       SetLastNtError(_SEH2_GetExceptionCode());
       Ret = FALSE;
       _SEH2_YIELD(goto Exit);
   }
   _SEH2_END;

   if (cbSize < sizeof(COMBOBOXINFO))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      Ret = FALSE;
      goto Exit;
   }

   ppi = PsGetCurrentProcessWin32Process();

   /* A combo box that is not the system's (the version 6 combo box of comctl32) is asked, with a kernel copy of
      the caller's record, in this process or another one (measured on Windows 10: answered in another process
      of either bitness): its window procedure gets the record in its own layout, which for a 32-bit procedure
      is not the layout of the record of this kernel */
   if (Wnd->fnid != FNID_COMBOBOX || Wnd->cbwndExtra < sizeof(PVOID))
   {
      Ret = (BOOL)co_IntSendMessageWithRecord(UserHMGetHandle(Wnd), CB_GETCOMBOBOXINFO, 0, (LPARAM)pcbi);
      goto Exit;
   }

   /* The combo box's data is read in its process, into a record of the kernel; the caller's record is written
      only after the detach, in the caller's process */
   NotSameppi = ppi != Wnd->head.pti->ppi;
   if (NotSameppi)
   {
      KeAttachProcess(&Wnd->head.pti->ppi->peProcess->Pcb);
   }

   RtlZeroMemory(&Info, sizeof(Info));
   _SEH2_TRY
   {
      LPHEADCOMBO lphc = ((PWND2CBOX)Wnd)->pCBox;
      /* The pointer is kept in the extra bytes of the window, which its owner can set */
      ProbeForRead(lphc, sizeof(*lphc), 1);
      Info.rcItem = lphc->textRect;
      Info.rcButton = lphc->buttonRect;
      Info.stateButton = 0;
      if (lphc->wState & CBF_BUTTONDOWN)
         Info.stateButton |= STATE_SYSTEM_PRESSED;
      if (RECTL_bIsEmptyRect(&lphc->buttonRect))
         Info.stateButton |= STATE_SYSTEM_INVISIBLE;
      Info.hwndCombo = lphc->self;
      Info.hwndItem = lphc->hWndEdit;
      Info.hwndList = lphc->hWndLBox;
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Ret = FALSE;
      SetLastNtError(_SEH2_GetExceptionCode());
   }
   _SEH2_END;

   if (NotSameppi)
   {
      KeDetachProcess();
      NotSameppi = FALSE;
   }

   if (Ret)
   {
      _SEH2_TRY
      {
         pcbi->rcItem = Info.rcItem;
         pcbi->rcButton = Info.rcButton;
         pcbi->stateButton = Info.stateButton;
         pcbi->hwndCombo = Info.hwndCombo;
         pcbi->hwndItem = Info.hwndItem;
         pcbi->hwndList = Info.hwndList;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Ret = FALSE;
         SetLastNtError(_SEH2_GetExceptionCode());
      }
      _SEH2_END;
   }

Exit:
   if (NotSameppi) KeDetachProcess();
   TRACE("Leave NtUserGetComboBoxInfo, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

////
//// ReactOS work around! Keep it the sames as in Listbox.c
////
/* Listbox structure */
typedef struct
{
    HWND        self;           /* Our own window handle */
    HWND        owner;          /* Owner window to send notifications to */
    UINT        style;          /* Window style */
    INT         width;          /* Window width */
    INT         height;         /* Window height */
    VOID       *items;          /* Array of items */
    INT         nb_items;       /* Number of items */
    UINT        items_size;     /* Total number of allocated items in the array */
    INT         top_item;       /* Top visible item */
    INT         selected_item;  /* Selected item */
    INT         focus_item;     /* Item that has the focus */
    INT         anchor_item;    /* Anchor item for extended selection */
    INT         item_height;    /* Default item height */
    INT         page_size;      /* Items per listbox page */
    INT         column_width;   /* Column width for multi-column listboxes */
} LB_DESCR;

// Window Extra data container.
typedef struct _WND2LB
{
  WND;
  LB_DESCR * pLBiv;
} WND2LB, *PWND2LB;
////
////
////
DWORD
APIENTRY
NtUserGetListBoxInfo(
   HWND hWnd)
{
   PWND Wnd;
   PPROCESSINFO ppi;
   BOOL NotSameppi = FALSE;
   DWORD Ret = 0;
   USER_REFERENCE_ENTRY Ref;

   TRACE("Enter NtUserGetListBoxInfo\n");
   /* Exclusive: a message is sent below */
   UserEnterExclusive();

   if (!(Wnd = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return 0
   }

   if (Wnd->fnid != FNID_LISTBOX || Wnd->cbwndExtra < sizeof(PVOID))
   {
      UserRefObjectCo(Wnd, &Ref);
      Ret = (DWORD)co_IntSendMessage(UserHMGetHandle(Wnd), LB_GETLISTBOXINFO, 0, 0);
      UserDerefObjectCo(Wnd);
      goto Exit;
   }

   // wine lisbox:test_GetListBoxInfo lb_getlistboxinfo = 0, should not send a message!
   ppi = PsGetCurrentProcessWin32Process();
   NotSameppi = ppi != Wnd->head.pti->ppi;
   if (NotSameppi)
   {
      KeAttachProcess(&Wnd->head.pti->ppi->peProcess->Pcb);
   }

   _SEH2_TRY
   {
      LB_DESCR *descr = ((PWND2LB)Wnd)->pLBiv;
      /* The pointer is kept in the extra bytes of the window, which its owner can set */
      ProbeForRead(&descr->page_size, sizeof(descr->page_size), 1);
      // See Controls ListBox.c:LB_GETLISTBOXINFO must match...
      Ret = descr->page_size;
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Ret = 0;
      SetLastNtError(_SEH2_GetExceptionCode());
   }
   _SEH2_END;

Exit:
   if (NotSameppi) KeDetachProcess();
   TRACE("Leave NtUserGetListBoxInfo, ret=%lu\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * NtUserSetParent
 *
 * The NtUserSetParent function changes the parent window of the specified
 * child window.
 *
 * Remarks
 *    The new parent window and the child window must belong to the same
 *    application. If the window identified by the hWndChild parameter is
 *    visible, the system performs the appropriate redrawing and repainting.
 *    For compatibility reasons, NtUserSetParent does not modify the WS_CHILD
 *    or WS_POPUP window styles of the window whose parent is being changed.
 *
 * Status
 *    @implemented
 */

HWND APIENTRY
NtUserSetParent(HWND hWndChild, HWND hWndNewParent)
{
   HWND Ret;

   TRACE("Enter NtUserSetParent\n");
   UserEnterExclusive();

   /*
      Check Parent first from user space, set it here.
    */
   /* NULL and HWND_MESSAGE mean the desktop / message window of the child's own desktop
      (the input desktop may be another one: the child would be linked into its lists) */
   if (!hWndNewParent || hWndNewParent == HWND_MESSAGE)
   {
      PWND pwndChild = ValidateHwndNoErr(hWndChild);
      PDESKTOP pdeskChild = pwndChild ? pwndChild->head.rpdesk : NULL;

      if (!pdeskChild)
         hWndNewParent = hWndNewParent ? IntGetMessageWindow() : IntGetDesktopWindow();
      else if (!hWndNewParent)
         hWndNewParent = pdeskChild->DesktopWindow;
      else if (pdeskChild->spwndMessage)
         hWndNewParent = UserHMGetHandle(pdeskChild->spwndMessage);
      else
      {
         /* No message window (desktop being destroyed): NULL would mean the desktop
            window to co_UserSetParent, fail as for a parent that does not exist */
         ERR("NtUserSetParent: desktop %p of %p has no message window\n", pdeskChild, hWndChild);
         EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
         Ret = NULL;
         goto Exit;
      }
   }

   Ret = co_UserSetParent(hWndChild, hWndNewParent);

Exit:
   TRACE("Leave NtUserSetParent, ret=%p\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * UserGetShellWindow
 *
 * Returns a handle to shell window that was set by NtUserSetShellWindowEx.
 *
 * Status
 *    @implemented
 */
HWND FASTCALL UserGetShellWindow(VOID)
{
   PWINSTATION_OBJECT WinStaObject;
   HWND Ret;

   NTSTATUS Status = IntValidateWindowStationHandle(PsGetCurrentProcess()->Win32WindowStation,
                     UserMode,
                     0,
                     &WinStaObject,
                     0);

   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      return NULL;
   }

   Ret = (HWND)WinStaObject->ShellWindow;

   ObDereferenceObject(WinStaObject);
   return Ret;
}

/*
 * A NtUserSetShellWindowEx call marks its window station (ShellWindowSetter) while it positions its window,
 * which sends messages. A thread that ends inside one of those messages never comes back to clear the mark,
 * and no other call could register a shell window on that window station again. Each call lists a frame in
 * its thread, on the stack, and the exit cleanup of the thread gives back what its frames still hold
 * (IntRundownShellWindowSetting).
 */
typedef struct _USER_SHELL_SET_FRAME
{
   struct _USER_SHELL_SET_FRAME *Next;
   PWINSTATION_OBJECT pwinsta; /* referenced by the call */
   PWND pwndShell;             /* held by the call with a Co reference */
   BOOL WasBottomMost;
} USER_SHELL_SET_FRAME, *PUSER_SHELL_SET_FRAME;

/* Thread cleanup: calls the thread never came back to. Called before the Co references of the thread are
   given back: the windows of the frames are still held */
VOID FASTCALL
IntRundownShellWindowSetting(PTHREADINFO pti)
{
   PUSER_SHELL_SET_FRAME Frame;

   for (Frame = pti->pShellSetFrames; Frame; Frame = Frame->Next)
   {
      TRACE("Thread %p ended in the positioning of shell window %p\n", pti, Frame->pwndShell);
      if (Frame->pwinsta->ShellWindowSetter == pti)
         Frame->pwinsta->ShellWindowSetter = NULL;
      if (!Frame->WasBottomMost && Frame->pwinsta->ShellWindow != UserHMGetHandle(Frame->pwndShell))
         Frame->pwndShell->state2 &= ~WNDS2_BOTTOMMOST;
      ObDereferenceObject(Frame->pwinsta);
   }
   pti->pShellSetFrames = NULL;
}

/*
 * NtUserSetShellWindowEx
 *
 * This is undocumented function to set global shell window. The global
 * shell window has special handling of window position.
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserSetShellWindowEx(HWND hwndShell, HWND hwndListView)
{
   PWINSTATION_OBJECT WinStaObject;
   PWND WndShell, WndListView;
   BOOL Ret = FALSE;
   USER_REFERENCE_ENTRY Ref, RefListView;
   NTSTATUS Status;
   PTHREADINFO ti;
   BOOL WasBottomMost;
   USER_SHELL_SET_FRAME SetFrame;

   TRACE("Enter NtUserSetShellWindowEx\n");
   UserEnterExclusive();

   if (!(WndShell = UserGetWindowObject(hwndShell)))
   {
      goto Exit; // Return FALSE
   }

   if (!(WndListView = UserGetWindowObject(hwndListView)))
   {
      goto Exit; // Return FALSE
   }

   Status = IntValidateWindowStationHandle(PsGetCurrentProcess()->Win32WindowStation,
                     UserMode,
                     0,
                     &WinStaObject,
                     0);

   if (!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Exit; // Return FALSE
   }

   /*
    * A call made while another call positions its window (from a window procedure
    * that runs during that call) is refused.
    */
   if (WinStaObject->ShellWindowSetter)
   {
      ObDereferenceObject(WinStaObject);
      EngSetLastError(ERROR_ACCESS_DENIED);
      goto Exit; // Return FALSE
   }

   /*
    * Test if we are permitted to change the shell window.
    */
   if (WinStaObject->ShellWindow)
   {
      ObDereferenceObject(WinStaObject);
      goto Exit; // Return FALSE
   }

   /*
    * Move shell window into background.
    */
   if (hwndListView && hwndListView != hwndShell)
   {
      /*
       * Disabled for now to get Explorer working.
       * -- Filip, 01/nov/2003
       */
#if 0
      co_WinPosSetWindowPos(WndListView, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
#endif

      if (WndListView->ExStyle & WS_EX_TOPMOST)
      {
         ObDereferenceObject(WinStaObject);
         goto Exit; // Return FALSE
      }
   }

   if (WndShell->ExStyle & WS_EX_TOPMOST)
   {
      ObDereferenceObject(WinStaObject);
      goto Exit; // Return FALSE
   }

   UserRefObjectCo(WndShell, &Ref);
   UserRefObjectCo(WndListView, &RefListView);
   WasBottomMost = (WndShell->state2 & WNDS2_BOTTOMMOST) != 0;
   WndShell->state2 |= WNDS2_BOTTOMMOST;
   ti = GetW32ThreadInfo();
   SetFrame.pwinsta = WinStaObject;
   SetFrame.pwndShell = WndShell;
   SetFrame.WasBottomMost = WasBottomMost;
   SetFrame.Next = ti->pShellSetFrames;
   ti->pShellSetFrames = &SetFrame;
   WinStaObject->ShellWindowSetter = ti;
   co_WinPosSetWindowPos(WndShell, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
   WinStaObject->ShellWindowSetter = NULL;
   ASSERT(ti->pShellSetFrames == &SetFrame);
   ti->pShellSetFrames = SetFrame.Next;

   /* That sent messages: either window can have been destroyed, or the shell window set by another thread */
   if ((WndShell->state & WNDS_DESTROYED) || (WndShell->state2 & WNDS2_INDESTROY) ||
       (WndListView->state & WNDS_DESTROYED) || (WndListView->state2 & WNDS2_INDESTROY) ||
       WinStaObject->ShellWindow)
   {
      /* The window is not the shell window: it does not stay bottom-most. When it is the shell window,
         a nested call for the same window has set it and the mark stays. */
      if (!WasBottomMost && WinStaObject->ShellWindow != hwndShell)
         WndShell->state2 &= ~WNDS2_BOTTOMMOST;
      UserDerefObjectCo(WndListView);
      UserDerefObjectCo(WndShell);
      ObDereferenceObject(WinStaObject);
      goto Exit; // Return FALSE
   }

   WinStaObject->ShellWindow = hwndShell;
   WinStaObject->ShellListView = hwndListView;

   ti = GetW32ThreadInfo();
   if (ti->pDeskInfo)
   {
       ti->pDeskInfo->hShellWindow = hwndShell;
       ti->pDeskInfo->spwndShell = WndShell;
       ti->pDeskInfo->spwndBkGnd = WndListView;
       ti->pDeskInfo->ppiShellProcess = ti->ppi;
   }

   UserRegisterHotKey(WndShell, SC_TASKLIST, MOD_CONTROL, VK_ESCAPE);

   UserDerefObjectCo(WndListView);
   UserDerefObjectCo(WndShell);

   ObDereferenceObject(WinStaObject);
   Ret = TRUE;

Exit:
   TRACE("Leave NtUserSetShellWindowEx, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

// Fixes wine Win test_window_styles and todo tests...
static BOOL FASTCALL
IntCheckFrameEdge(ULONG Style, ULONG ExStyle)
{
   if (ExStyle & WS_EX_DLGMODALFRAME)
      return TRUE;
   else if (!(ExStyle & WS_EX_STATICEDGE) && (Style & (WS_DLGFRAME | WS_THICKFRAME)))
      return TRUE;
   else
      return FALSE;
}

/* SECURITY (ASTRA8-FU): a menu (WC_MENU / #32768) window stores its PPOPUPMENU
   at extra-byte offset 0 (see MENUWND in ntuser.h). The pointer is written by the
   kernel (PopupMenuWndProc, via a direct (PMENUWND)Wnd->ppopupmenu assignment)
   and later dereferenced/freed by the kernel server procedure (MN_SETHMENU writes
   pPopupMenu->spmenu; WM_NCDESTROY does DesktopHeapFree(pPopupMenu)). A process
   may legitimately OWN a menu window (CreateWindowExW(L"#32768"), or any
   TrackPopupMenu popup it creates), so it must never be able to plant a value in
   that slot via SetWindowLong(Ptr)/SetWindowWord -> otherwise arbitrary kernel
   write/free. Refuse user-mode writes into a menu window's extra bytes.

   Scope is deliberately the menu class only: it is the single system class whose
   extra bytes hold a kernel-owned, kernel-dereferenced heap pointer. The switch
   class (WC_SWITCH) also keeps a pointer in extra[0], but it is a user-heap
   ALTTABINFO written AND read by the user32 client proc (appswitch.c) - blocking
   it would break Alt+Tab. Scrollbar extra is the SBWND value tail (positions/
   flags, not a heap pointer); desktop extra holds DT_GWL_* process/thread IDs
   (values, written by the kernel via co_UserSetWindowLong); message windows have
   no extra bytes. Legitimate user controls (FNID_BUTTON and above) are not system
   classes at all, so their extra-byte usage is unaffected. */
static BOOL FASTCALL
IntIsSystemClassExtra(PWND Window)
{
    return (Window->pcls != NULL &&
            (Window->pcls->CSF_flags & CSF_SYSTEMCLASS) != 0 &&
            Window->pcls->fnid == FNID_MENU);
}

/* WM_STYLECHANGING goes to the window's thread, which may destroy the window in it:
   the caller holds a reference, and nothing of the window is used once it is destroyed */
static BOOL
IntStyleChangeWindowGone(PWND Window)
{
   if (!(Window->state & WNDS_DESTROYED))
      return FALSE;

   EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
   return TRUE;
}

/* Do these extra bytes reach into the dialog procedure of a dialog of another process? The procedure follows
   the message result at the start of the extra bytes, and both have the pointer size of the process that owns
   the dialog: it is bytes 4 to 7 for a 32-bit program, also on a 64-bit system, and 8 to 15 for a 64-bit one. */
static BOOL
IntReachesDialogProcOfOtherProcess(PWND Window, DWORD Index, ULONG Size)
{
   PPROCESSINFO ppiOwner = Window->head.pti->ppi;
   ULONG PointerSize = sizeof(LONG_PTR);

   if (!(Window->state & WNDS_DIALOGWINDOW) || ppiOwner == PsGetCurrentProcessWin32Process())
      return FALSE;

#ifdef _WIN64
   if (ppiOwner->peProcess->Wow64Process != NULL)
      PointerSize = sizeof(LONG);
#endif

   return Index < 2 * PointerSize && Index + Size > PointerSize;
}

static LONG_PTR
co_IntSetWindowLongPtrRef(PWND Window, HWND hWnd, DWORD Index, LONG_PTR NewValue, BOOL Ansi, ULONG Size, BOOL bAlter, BOOL bUserMode)
{
   PWND Parent;
   PWINSTATION_OBJECT WindowStation;
   LONG_PTR OldValue;
   STYLESTRUCT Style;
   DWORD CurStyle;

   ASSERT_REFS_CO(Window);

   if ((INT)Index >= 0)
   {
      if ((Index + Size) > Window->cbwndExtra)
      {
         EngSetLastError(ERROR_INVALID_INDEX);
         return 0;
      }

      /* SECURITY (ASTRA8-FU): refuse user-mode writes into a system class's
         kernel-owned extra bytes. See IntIsSystemClassExtra. */
      if (bUserMode && IntIsSystemClassExtra(Window))
      {
         WARN("SetWindowLong: refused user write to system-class extra bytes (fnid 0x%x, index %lu)\n",
              Window->pcls->fnid, Index);
         EngSetLastError(ERROR_ACCESS_DENIED);
         return 0;
      }

      /* The dialog procedure of a dialog is set by the dialog's own process, like a window procedure.
         Windows 10 (19045): 0 and ERROR_ACCESS_DENIED for the dialog of another process; the other extra
         bytes of a window of another process, DWLP_USER and DWLP_MSGRESULT included, are written.
         A write that covers the procedure together with other bytes, or a part of it, is refused too:
         it would replace the procedure all the same. Windows was not measured there. */
      if (bUserMode && IntReachesDialogProcOfOtherProcess(Window, Index, Size))
      {
         EngSetLastError(ERROR_ACCESS_DENIED);
         return 0;
      }

      PVOID Address = (PUCHAR)(&Window[1]) + Index;

#ifdef _WIN64
      if (Size == sizeof(LONG))
      {
         OldValue = ReadUnalignedU32(Address);
         WriteUnalignedU32(Address, NewValue);
      }
      else
#endif
      {
         OldValue = ReadUnalignedUlongPtr(Address);
         /*
         if ( Index == DWLP_DLGPROC && Wnd->state & WNDS_DIALOGWINDOW)
         {
            OldValue = (LONG_PTR)IntSetWindowProc( Wnd, (WNDPROC)NewValue, Ansi);
            if (!OldValue) return 0;
         }
         */
         WriteUnalignedUlongPtr(Address, NewValue);
      }

   }
   else
   {
#ifdef _WIN64
      if (Size == sizeof(LONG))
      {
         if ((Index != GWL_STYLE) &&
             (Index != GWL_EXSTYLE) &&
             (Index != GWL_ID) &&
             (Index != GWL_USERDATA))
         {
            ERR("NtUserSetWindowLong(): Index requires pointer size: %lu\n", Index);
            EngSetLastError(ERROR_INVALID_INDEX);
            return 0;
         }
      }
#endif

      switch (Index)
      {
         case GWL_EXSTYLE: // LONG
            OldValue = (LONG) Window->ExStyle;
            Style.styleOld = OldValue;
            Style.styleNew = NewValue;

            co_IntSendMessage(hWnd, WM_STYLECHANGING, GWL_EXSTYLE, (LPARAM) &Style);
            if (IntStyleChangeWindowGone(Window))
               return 0;

            /*
             * Remove extended window style bit WS_EX_TOPMOST for shell windows.
             */
            WindowStation = Window->head.pti->rpdesk->rpwinstaParent;
            if(WindowStation)
            {
               if (hWnd == WindowStation->ShellWindow || hWnd == WindowStation->ShellListView)
                  Style.styleNew &= ~WS_EX_TOPMOST;
            }
            /* WS_EX_WINDOWEDGE depends on some other styles */
            if (IntCheckFrameEdge(Window->style, NewValue))
               Style.styleNew |= WS_EX_WINDOWEDGE;
            else
               Style.styleNew &= ~WS_EX_WINDOWEDGE;

            if (!(Window->ExStyle & WS_EX_LAYERED))
            {
               SetLayeredStatus(Window, 0);
            }

            Window->ExStyle = (DWORD)Style.styleNew;

            /* What its surface covers of the windows below changes (redir.c) */
            if ((Style.styleOld ^ Style.styleNew) & WS_EX_TRANSPARENT)
               UserRedirSeeThroughChanged(Window);

            /* Layered or not any more: a redirection surface does not hold what the window shows now (redir.c) */
            if ((Style.styleOld ^ Style.styleNew) & WS_EX_LAYERED)
            {
               UserRedirDetachWindow(Window);
               UserRedirDropSnapshot(Window);
               co_UserLayeredStyleChanged(Window);
            }

            co_IntSendMessage(hWnd, WM_STYLECHANGED, GWL_EXSTYLE, (LPARAM) &Style);
            break;

         case GWL_STYLE: // LONG
            OldValue = (LONG) Window->style;
            Style.styleOld = OldValue;
            Style.styleNew = NewValue;

            if (!bAlter)
            {
                co_IntSendMessage(hWnd, WM_STYLECHANGING, GWL_STYLE, (LPARAM) &Style);
                if (IntStyleChangeWindowGone(Window))
                   return 0;
            }
            /* WM_STYLECHANGING may have changed the window and the new style: the checks below use the style the
               window has now and the new style as the message left it */
            CurStyle = Window->style;

            /* WS_CLIPSIBLINGS can't be reset on top-level windows */
            if (UserIsDesktopWindow(Window->spwndParent)) Style.styleNew |= WS_CLIPSIBLINGS;
            /* WS_MINIMIZE can't be reset */
            if (CurStyle & WS_MINIMIZE) Style.styleNew |= WS_MINIMIZE;
            /* Fixes wine FIXME: changing WS_DLGFRAME | WS_THICKFRAME is supposed to change WS_EX_WINDOWEDGE too */
            if (IntCheckFrameEdge(NewValue, Window->ExStyle))
               Window->ExStyle |= WS_EX_WINDOWEDGE;
            else
               Window->ExStyle &= ~WS_EX_WINDOWEDGE;

            if ((CurStyle & (WS_CHILD | WS_POPUP)) == WS_CHILD)
            {
               if ((Style.styleNew & (WS_CHILD | WS_POPUP)) != WS_CHILD)
               {
                  //// From child to non-child it should be null already.
                  ERR("IDMenu going null! %d\n",Window->IDMenu);
                  Window->IDMenu = 0; // Window->spmenu = 0;
               }
            }
            else
            {
               if ((Style.styleNew & (WS_CHILD | WS_POPUP)) == WS_CHILD)
               {
                  /* IDMenu is 0 for a window without a menu: the lookup would set ERROR_INVALID_MENU_HANDLE
                     and SetWindowLong(GWL_STYLE, WS_CHILD..) must not change the last error */
                  ULONG Error = EngGetLastError();
                  PMENU pMenu = UserGetMenuObject(UlongToHandle(Window->IDMenu));
                  EngSetLastError(Error);
                  Window->state &= ~WNDS_HASMENU;
                  if (pMenu)
                  {
                     ERR("IDMenu released 0x%p\n",pMenu);
                     // ROS may not hold a lock after setting menu to window. But it should!
                     //IntReleaseMenuObject(pMenu);
                  }
               }
            }

            /* The visible-window count and the DC regions follow CurStyle too (nothing above
               calls back); WM_STYLECHANGED keeps the style read before WM_STYLECHANGING */
            if ((CurStyle ^ Style.styleNew) & WS_VISIBLE)
            {
               if (CurStyle & WS_VISIBLE) Window->head.pti->cVisWindows--;
               if (Style.styleNew & WS_VISIBLE) Window->head.pti->cVisWindows++;
               /* Shown or hidden through its style: a parent-clip DC keeps the parent's region */
               Window->state2 &= ~WNDS2_HIDDENBYSWP;
               if (Style.styleNew & WS_VISIBLE) Window->MaxMovedHidden = 0;
            }
            Window->style = (DWORD)Style.styleNew;
            /* The visible regions of the DCs and the count of dirty windows follow the style the window has now */
            if ((CurStyle ^ Style.styleNew) & WS_VISIBLE)
            {
               IntRecountDirtyWindow( Window );
               DceResetActiveDCEs( Window );
            }

            if (!bAlter)
                co_IntSendMessage(hWnd, WM_STYLECHANGED, GWL_STYLE, (LPARAM) &Style);
            break;

         case GWLP_WNDPROC: // LONG_PTR
         {
            if ( Window->head.pti->ppi != PsGetCurrentProcessWin32Process() ||
                 Window->fnid & FNID_FREED)
            {
               EngSetLastError(ERROR_ACCESS_DENIED);
               return 0;
            }
            OldValue = (LONG_PTR)IntSetWindowProc(Window,
                                                  (WNDPROC)NewValue,
                                                  Ansi);
            break;
         }

         case GWLP_HINSTANCE: // LONG_PTR
            OldValue = (LONG_PTR) Window->hModule;
            Window->hModule = (HINSTANCE) NewValue;
            break;

         case GWLP_HWNDPARENT: // LONG_PTR
            Parent = Window->spwndParent;
            /* A top-level window (child of the desktop window of ITS desktop): set the owner */
            if (UserIsDesktopWindow(Parent))
            {
               OldValue = (LONG_PTR)IntSetOwner(UserHMGetHandle(Window), (HWND)NewValue);

               /* A window the shell was told about that now has an owner is reported gone: an owned
                  window has no task bar button of its own (as on Windows). Clearing the owner again
                  does not report it created (as on Windows). A WS_EX_APPWINDOW window is left as it was. */
               if (Window->spwndOwner && Window->ShellCreated && !(Window->ExStyle & WS_EX_APPWINDOW))
               {
                  Window->ShellCreated = FALSE;
                  co_IntShellHookNotify(HSHELL_WINDOWDESTROYED, (WPARAM)UserHMGetHandle(Window), 0);
               }
            }
            else
               OldValue = (LONG_PTR)co_UserSetParent(UserHMGetHandle(Window), (HWND)NewValue);
            break;

         case GWLP_ID: // LONG
            OldValue = (LONG) Window->IDMenu;
            Window->IDMenu = (UINT) NewValue;
            break;

         case GWLP_USERDATA: // LONG or LONG_PTR
            OldValue = Window->dwUserData;
            Window->dwUserData = NewValue;
            break;

         default:
            ERR("NtUserSetWindowLong(): Unsupported index %lu\n", Index);
            EngSetLastError(ERROR_INVALID_INDEX);
            OldValue = 0;
            break;
      }
   }

   return OldValue;
}

static LONG_PTR
co_IntSetWindowLongPtr(HWND hWnd, DWORD Index, LONG_PTR NewValue, BOOL Ansi, ULONG Size, BOOL bAlter, BOOL bUserMode)
{
   PWND Window;
   LONG_PTR Ret;
   USER_REFERENCE_ENTRY Ref;

   if (!(Window = UserGetWindowObject(hWnd)))
   {
      return 0;
   }

   /* The style messages are sent to the window's thread, which may destroy it meanwhile */
   UserRefObjectCo(Window, &Ref);
   Ret = co_IntSetWindowLongPtrRef(Window, hWnd, Index, NewValue, Ansi, Size, bAlter, bUserMode);
   UserDerefObjectCo(Window);

   return Ret;
}

LONG FASTCALL
co_UserSetWindowLong(HWND hWnd, DWORD Index, LONG NewValue, BOOL Ansi)
{
    return (LONG)co_IntSetWindowLongPtr(hWnd, Index, NewValue, Ansi, sizeof(LONG), FALSE, FALSE);
}

LONG_PTR FASTCALL
co_UserSetWindowLongPtr(HWND hWnd, DWORD Index, LONG_PTR NewValue, BOOL Ansi)
{
    return co_IntSetWindowLongPtr(hWnd, Index, NewValue, Ansi, sizeof(LONG_PTR), FALSE, FALSE);
}

/*
 * NtUserSetWindowLong
 *
 * The NtUserSetWindowLong function changes an attribute of the specified
 * window. The function also sets the 32-bit (long) value at the specified
 * offset into the extra window memory.
 *
 * Status
 *    @implemented
 */

LONG APIENTRY
NtUserSetWindowLong(HWND hWnd, DWORD Index, LONG NewValue, BOOL Ansi)
{
   LONG ret;

   UserEnterExclusive();

   if (UserIsDesktopWindow(ValidateHwndNoErr(hWnd)))
   {
      EngSetLastError(STATUS_ACCESS_DENIED);
      UserLeave();
      return 0;
   }

   ret = (LONG)co_IntSetWindowLongPtr(hWnd, Index, NewValue, Ansi, sizeof(LONG), FALSE, TRUE);

   UserLeave();

   return ret;
}

#ifdef _WIN64
LONG_PTR APIENTRY
NtUserSetWindowLongPtr(HWND hWnd, DWORD Index, LONG_PTR NewValue, BOOL Ansi)
{
    LONG_PTR ret;

    UserEnterExclusive();

    if (UserIsDesktopWindow(ValidateHwndNoErr(hWnd)))
    {
        EngSetLastError(STATUS_ACCESS_DENIED);
        UserLeave();
        return 0;
    }

    ret = co_IntSetWindowLongPtr(hWnd, Index, NewValue, Ansi, sizeof(LONG_PTR), FALSE, TRUE);

    UserLeave();

    return ret;
}
#endif // _WIN64

DWORD APIENTRY
NtUserAlterWindowStyle(HWND hWnd, DWORD Index, LONG NewValue)
{
   LONG ret;

   UserEnterExclusive();

   if (UserIsDesktopWindow(ValidateHwndNoErr(hWnd)))
   {
      EngSetLastError(STATUS_ACCESS_DENIED);
      UserLeave();
      return 0;
   }

   ret = co_IntSetWindowLongPtr(hWnd, Index, NewValue, FALSE, sizeof(LONG), TRUE, TRUE);

   UserLeave();

   return ret;
}


/*
 * NtUserSetWindowWord
 *
 * Legacy function similar to NtUserSetWindowLong.
 *
 * Status
 *    @implemented
 */

WORD APIENTRY
NtUserSetWindowWord(HWND hWnd, INT Index, WORD NewValue)
{
   PWND Window;
   WORD OldValue;
   WORD Ret = 0;

   TRACE("Enter NtUserSetWindowWord\n");
   UserEnterExclusive();

   if (UserIsDesktopWindow(ValidateHwndNoErr(hWnd)))
   {
      EngSetLastError(STATUS_ACCESS_DENIED);
      goto Exit; // Return 0
   }

   if (!(Window = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return 0
   }

   switch (Index)
   {
      case GWL_ID:
      case GWL_HINSTANCE:
      case GWL_HWNDPARENT:
         Ret = (WORD)co_UserSetWindowLong(UserHMGetHandle(Window), Index, (UINT)NewValue, TRUE);
         goto Exit;

      default:
         if (Index < 0)
         {
            EngSetLastError(ERROR_INVALID_INDEX);
            goto Exit; // Return 0
         }
   }

   /* Do not subtract: cbwndExtra < sizeof(WORD) would wrap and accept any Index */
   if (((ULONG)Index + sizeof(WORD)) > Window->cbwndExtra)
   {
      EngSetLastError(ERROR_INVALID_INDEX);
      goto Exit; // Return 0
   }

   /* SECURITY (ASTRA8-FU): NtUserSetWindowWord is a user-mode syscall; the same
      kernel-owned-extra-bytes rule as co_IntSetWindowLongPtr applies (a pointer
      could be forged two bytes at a time). See IntIsSystemClassExtra. */
   if (IntIsSystemClassExtra(Window))
   {
      WARN("NtUserSetWindowWord: refused user write to system-class extra bytes (fnid 0x%x, index %d)\n",
           Window->pcls->fnid, Index);
      EngSetLastError(ERROR_ACCESS_DENIED);
      goto Exit; // Return 0
   }

   /* Nor may the dialog procedure of another process's dialog be replaced two bytes at a time */
   if (IntReachesDialogProcOfOtherProcess(Window, Index, sizeof(WORD)))
   {
      EngSetLastError(ERROR_ACCESS_DENIED);
      goto Exit; // Return 0
   }

   OldValue = *((WORD *)((PCHAR)(Window + 1) + Index));
   *((WORD *)((PCHAR)(Window + 1) + Index)) = NewValue;

   Ret = OldValue;

Exit:
   TRACE("Leave NtUserSetWindowWord, ret=%u\n", Ret);
   UserLeave();
   return Ret;
}

/*
 QueryWindow based on KJK::Hyperion and James Tabor.

 0 = QWUniqueProcessId
 1 = QWUniqueThreadId
 2 = QWActiveWindow
 3 = QWFocusWindow
 4 = QWIsHung            Implements IsHungAppWindow found
                                by KJK::Hyperion.

 9 = QWKillWindow        When I called this with hWnd ==
                           DesktopWindow, it shutdown the system
                           and rebooted.
*/
/*
 * @implemented
 */
DWORD_PTR APIENTRY
NtUserQueryWindow(HWND hWnd, DWORD Index)
{
/* Console Leader Process CID Window offsets: two 32-bit values side by side in the extra bytes of a console window */
#define GWLP_CONSOLE_LEADER_PID 0
#define GWLP_CONSOLE_LEADER_TID 4

   DWORD_PTR Result = 0;
   PWND pWnd, pwndActive;
   PTHREADINFO pti, ptiActive;

   TRACE("Enter NtUserQueryWindow\n");
   UserEnterShared();

   if (!(pWnd = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return 0
   }

   switch(Index)
   {
      case QUERY_WINDOW_UNIQUE_PROCESS_ID:
      {
         if ( (pWnd->head.pti->TIF_flags & TIF_CSRSSTHREAD) &&
              (pWnd->pcls->atomClassName == gaGuiConsoleWndClass) &&
              (pWnd->cbwndExtra >= GWLP_CONSOLE_LEADER_PID + sizeof(ULONG)) )
         {
            // IntGetWindowLong(offset == GWLP_CONSOLE_LEADER_PID): a 32-bit slot
            Result = (DWORD_PTR)(*((PULONG)((PCHAR)(pWnd + 1) + GWLP_CONSOLE_LEADER_PID)));
         }
         else
         {
            Result = (DWORD_PTR)IntGetWndProcessId(pWnd);
         }
         break;
      }

      case QUERY_WINDOW_UNIQUE_THREAD_ID:
      {
         if ( (pWnd->head.pti->TIF_flags & TIF_CSRSSTHREAD) &&
              (pWnd->pcls->atomClassName == gaGuiConsoleWndClass) &&
              (pWnd->cbwndExtra >= GWLP_CONSOLE_LEADER_TID + sizeof(ULONG)) )
         {
            // IntGetWindowLong(offset == GWLP_CONSOLE_LEADER_TID): a 32-bit slot
            Result = (DWORD_PTR)(*((PULONG)((PCHAR)(pWnd + 1) + GWLP_CONSOLE_LEADER_TID)));
         }
         else
         {
            Result = (DWORD_PTR)IntGetWndThreadId(pWnd);
         }
         break;
      }

      case QUERY_WINDOW_ACTIVE:
         Result = (DWORD_PTR)(pWnd->head.pti->MessageQueue->spwndActive ? UserHMGetHandle(pWnd->head.pti->MessageQueue->spwndActive) : 0);
         break;

      case QUERY_WINDOW_FOCUS:
         Result = (DWORD_PTR)(pWnd->head.pti->MessageQueue->spwndFocus ? UserHMGetHandle(pWnd->head.pti->MessageQueue->spwndFocus) : 0);
         break;

      case QUERY_WINDOW_ISHUNG:
         Result = (pWnd->fnid == FNID_GHOST) || MsqIsHung(pWnd->head.pti, MSQ_HUNG);
         break;

      case QUERY_WINDOW_REAL_ID:
         Result = (DWORD_PTR)pWnd->head.pti->pEThread->Cid.UniqueProcess;
         break;

      case QUERY_WINDOW_FOREGROUND:
         Result = (pWnd->head.pti->MessageQueue == gpqForeground);
         break;

      case QUERY_WINDOW_DEFAULT_IME: /* default IME window */
         if (pWnd->head.pti->spwndDefaultIme)
            Result = (DWORD_PTR)UserHMGetHandle(pWnd->head.pti->spwndDefaultIme);
         break;

      case QUERY_WINDOW_DEFAULT_ICONTEXT: /* default input context handle */
         if (pWnd->head.pti->spDefaultImc)
            Result = (DWORD_PTR)UserHMGetHandle(pWnd->head.pti->spDefaultImc);
         break;

      case QUERY_WINDOW_ACTIVE_IME:
         if (gpqForeground && gpqForeground->spwndActive)
         {
             pwndActive = gpqForeground->spwndActive;
             pti = PsGetCurrentThreadWin32Thread();
             if (pti->rpdesk == pwndActive->head.rpdesk)
             {
                ptiActive = pwndActive->head.pti;
                if (ptiActive->spwndDefaultIme)
                   Result = (DWORD_PTR)UserHMGetHandle(ptiActive->spwndDefaultIme);
             }
         }
         break;
   }

Exit:
   TRACE("Leave NtUserQueryWindow, ret=%u\n", Result);
   UserLeave();
   return Result;
}

/*
 * @implemented
 */
UINT APIENTRY
NtUserRegisterWindowMessage(PUNICODE_STRING MessageNameUnsafe)
{
   UNICODE_STRING SafeMessageName;
   NTSTATUS Status;
   UINT Ret = 0;

   TRACE("Enter NtUserRegisterWindowMessage\n");
   UserEnterExclusive();

   if(MessageNameUnsafe == NULL)
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      goto Exit; // Return 0
   }

   Status = IntSafeCopyUnicodeStringTerminateNULL(&SafeMessageName, MessageNameUnsafe);
   if(!NT_SUCCESS(Status))
   {
      SetLastNtError(Status);
      goto Exit; // Return 0
   }

   Ret = (UINT)IntAddAtom(SafeMessageName.Buffer);
   if (SafeMessageName.Buffer)
      ExFreePoolWithTag(SafeMessageName.Buffer, TAG_STRING);

Exit:
   TRACE("Leave NtUserRegisterWindowMessage, ret=%u\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserSetWindowFNID(HWND hWnd,
                    WORD fnID)
{
   PWND Wnd;
   BOOL Ret = FALSE;

   TRACE("Enter NtUserSetWindowFNID\n");
   UserEnterExclusive();

   if (!(Wnd = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return FALSE
   }

   if (Wnd->head.pti->ppi != PsGetCurrentProcessWin32Process())
   {
      EngSetLastError(ERROR_ACCESS_DENIED);
      goto Exit; // Return FALSE
   }

   // From user land we only set these.
   if (fnID != FNID_DESTROY)
   {
      /* HACK: The minimum should be FNID_BUTTON, but menu code relies on this */
      if (fnID < FNID_FIRST || fnID > FNID_GHOST ||
          Wnd->fnid != 0)
      {
         EngSetLastError(ERROR_INVALID_PARAMETER);
         goto Exit; // Return FALSE
      }

      /* SECURITY (ASTRA8-FU): a server-side fnID (FNID_FIRST..FNID_SWITCH) makes
         the window dispatch to a kernel server procedure that reads/writes
         class-specific state in the window extra bytes. Only allow it on a
         window whose class is the genuine kernel system class for that fnID
         (CSF_SYSTEMCLASS is set exclusively by UserRegisterSystemClasses and
         cannot be forged from user mode). Without this, user mode could flip its
         own window to FNID_MENU/FNID_DESKTOP and then plant a fake context
         pointer in the extra bytes via SetWindowLongPtr -> type-confusion /
         arbitrary kernel write. Control classes (FNID_BUTTON and above) are
         handled client-side and keep the historic behaviour.

         FNID_SCROLLBAR is exempt: ScrollBarWndProc (user32 client proc) sets it
         on whatever window the proc runs for, and a user class that subclasses
         or wraps the system SCROLLBAR proc (CallWindowProc on WM_CREATE) is a
         legitimate, documented path (user32 winetest scroll.c test_subclass).
         The server-side ScrollBarWndProc only toggles pSBInfo->WSBflags on
         WM_ENABLE, and every reader of the SBWND extra-byte tail
         (IntGetSBData) checks cbwndExtra first; the extra bytes are plain
         values, not a kernel-dereferenced pointer, so no type confusion is
         reachable. The pointer-carrying server classes (MENU/DESKTOP/
         MESSAGEWND) stay gated. */
      if (fnID <= FNID_SWITCH &&
          fnID != FNID_SCROLLBAR &&
          !(Wnd->pcls &&
            (Wnd->pcls->CSF_flags & CSF_SYSTEMCLASS) &&
            Wnd->pcls->fnid == fnID))
      {
         WARN("NtUserSetWindowFNID: rejected server-side fnID 0x%x on non-system class\n", fnID);
         EngSetLastError(ERROR_INVALID_PARAMETER);
         goto Exit; // Return FALSE
      }
   }

   Wnd->fnid |= fnID;
   Ret = TRUE;

Exit:
   TRACE("Leave NtUserSetWindowFNID\n");
   UserLeave();
   return Ret;
}

/* WM_SETTEXT of the default window procedure of the kernel. WindowText is a null-terminated buffer of the kernel
   (the copy of the caller's text): it belongs to the caller and is not freed here. A text longer than
   DEF_TEXT_MAX_CHARS is refused as in NtUserDefSetText: FALSE, the window is left without a text */
BOOL APIENTRY
DefSetText(PWND Wnd, PCWSTR WindowText)
{
   SIZE_T Chars = 0;
   ULONG Bytes;
   BOOL Ret = FALSE;

   if (WindowText)
      Chars = wcsnlen(WindowText, DEF_TEXT_MAX_CHARS + 1);
   if (Chars > DEF_TEXT_MAX_CHARS)
   {
      Wnd->strName.Length = 0;
      if (Wnd->strName.Buffer != NULL)
          Wnd->strName.Buffer[0] = L'\0';
      return FALSE;
   }
   Bytes = (ULONG)(Chars * sizeof(WCHAR));

   if (Bytes != 0)
   {
      if (Wnd->strName.MaximumLength > 0 &&
          Bytes <= Wnd->strName.MaximumLength - sizeof(UNICODE_NULL))
      {
         ASSERT(Wnd->strName.Buffer != NULL);

         Wnd->strName.Length = Bytes;
         Wnd->strName.Buffer[Bytes / sizeof(WCHAR)] = L'\0';
         RtlCopyMemory(Wnd->strName.Buffer,
                              WindowText,
                              Bytes);
      }
      else
      {
         PWCHAR buf;
         Wnd->strName.MaximumLength = Wnd->strName.Length = 0;
         buf = Wnd->strName.Buffer;
         Wnd->strName.Buffer = NULL;
         if (buf != NULL)
         {
            DesktopHeapFree(Wnd->head.rpdesk, buf);
         }

         Wnd->strName.Buffer = DesktopHeapAlloc(Wnd->head.rpdesk,
                                                   Bytes + sizeof(UNICODE_NULL));
         if (Wnd->strName.Buffer != NULL)
         {
            Wnd->strName.Buffer[Bytes / sizeof(WCHAR)] = L'\0';
            RtlCopyMemory(Wnd->strName.Buffer,
                                 WindowText,
                                 Bytes);
            Wnd->strName.MaximumLength = Bytes + sizeof(UNICODE_NULL);
            Wnd->strName.Length = Bytes;
         }
         else
         {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto Exit;
         }
      }
   }
   else
   {
      Wnd->strName.Length = 0;
      if (Wnd->strName.Buffer != NULL)
          Wnd->strName.Buffer[0] = L'\0';
   }

   // FIXME: HAX! Windows does not do this in here!
   // In User32, these are called after: NotifyWinEvent EVENT_OBJECT_NAMECHANGE than
   // RepaintButton, StaticRepaint, NtUserCallHwndLock HWNDLOCK_ROUTINE_REDRAWFRAMEANDHOOK, etc.
   /* Send shell notifications */
   if (!Wnd->spwndOwner && !IntGetParent(Wnd))
   {
      co_IntShellHookNotify(HSHELL_REDRAW, (WPARAM) UserHMGetHandle(Wnd), FALSE); // FIXME Flashing?
   }

   Ret = TRUE;
Exit:
   return Ret;
}

/*
 * NtUserDefSetText
 *
 * Undocumented function that is called from DefWindowProc to set
 * window text.
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserDefSetText(HWND hWnd, PLARGE_STRING WindowText)
{
   PWND Wnd;
   LARGE_STRING SafeText;
   PWSTR Text = NULL;
   ULONG Bytes = 0;
   BOOL TooLong = FALSE;
   BOOL Ret = TRUE;

   TRACE("Enter NtUserDefSetText\n");

   if (WindowText != NULL)
   {
      _SEH2_TRY
      {
         SafeText = ProbeForReadLargeString(WindowText);
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Ret = FALSE;
         SetLastNtError(_SEH2_GetExceptionCode());
      }
      _SEH2_END;

      if (!Ret)
         return FALSE;
   }
   else
      return TRUE;

   UserEnterExclusive();

   if(!(Wnd = UserGetWindowObject(hWnd)))
   {
      UserLeave();
      return FALSE;
   }

   // ReactOS uses Unicode and not mixed. Up/Down converting will take time.
   // Brought to you by: The Wine Project! Dysfunctional Thought Processes!
   // Now we know what the bAnsi is for.
   /* The text is the Length bytes of the caller's string (user32 counts them up to the terminating null), converted
      into a buffer of the kernel; its length is not limited to that of a UNICODE_STRING. The caller can change its
      memory meanwhile: the length is the one that was measured, and the buffer is only read under SEH */
   if (SafeText.Buffer && SafeText.Length)
   {
      _SEH2_TRY
      {
         if (SafeText.bAnsi)
         {
            ProbeForRead(SafeText.Buffer, SafeText.Length, sizeof(CHAR));
            /* A character of the code pages the kernel converts with is one byte, or a lead byte and a trail byte,
               and gives one WCHAR: more than twice the longest text is more than the longest text. It is refused
               before sizing, whose ULONG size (twice the length) would wrap above 2 GB */
            if (SafeText.Length > DEF_TEXT_MAX_CHARS * 2)
               TooLong = TRUE;
            else
               RtlMultiByteToUnicodeSize(&Bytes, SafeText.Buffer, SafeText.Length);
         }
         else
         {
            ProbeForRead(SafeText.Buffer, SafeText.Length, sizeof(WCHAR));
            Bytes = SafeText.Length & ~(ULONG)(sizeof(WCHAR) - 1);
         }
         if (TooLong || Bytes / sizeof(WCHAR) > DEF_TEXT_MAX_CHARS)
         {
            TooLong = TRUE;
         }
         else if (Bytes)
         {
            Text = ExAllocatePoolWithTag(PagedPool, Bytes, TAG_STRING);
            if (!Text)
            {
               EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
               Ret = FALSE;
            }
            else if (SafeText.bAnsi)
            {
               RtlMultiByteToUnicodeN(Text, Bytes, &Bytes, SafeText.Buffer, SafeText.Length);
            }
            else
            {
               RtlCopyMemory(Text, SafeText.Buffer, Bytes);
            }
         }
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Ret = FALSE;
         SetLastNtError(_SEH2_GetExceptionCode());
      }
      _SEH2_END;
      if (!Ret) goto Exit;
   }

   /* Too long: refused, and the window is left without a text (the last error stays as it was) */
   if (TooLong)
   {
      Wnd->strName.Length = 0;
      if (Wnd->strName.Buffer != NULL)
          Wnd->strName.Buffer[0] = L'\0';
      Ret = FALSE;
      goto Exit;
   }

   if (Bytes != 0)
   {
      if (Wnd->strName.MaximumLength > 0 &&
          Bytes <= Wnd->strName.MaximumLength - sizeof(UNICODE_NULL))
      {
         ASSERT(Wnd->strName.Buffer != NULL);

         Wnd->strName.Length = Bytes;
         Wnd->strName.Buffer[Bytes / sizeof(WCHAR)] = L'\0';
         RtlCopyMemory(Wnd->strName.Buffer,
                              Text,
                              Bytes);
      }
      else
      {
         PWCHAR buf;
         Wnd->strName.MaximumLength = Wnd->strName.Length = 0;
         buf = Wnd->strName.Buffer;
         Wnd->strName.Buffer = NULL;
         if (buf != NULL)
         {
            DesktopHeapFree(Wnd->head.rpdesk, buf);
         }

         Wnd->strName.Buffer = DesktopHeapAlloc(Wnd->head.rpdesk,
                                                   Bytes + sizeof(UNICODE_NULL));
         if (Wnd->strName.Buffer != NULL)
         {
            Wnd->strName.Buffer[Bytes / sizeof(WCHAR)] = L'\0';
            RtlCopyMemory(Wnd->strName.Buffer,
                                 Text,
                                 Bytes);
            Wnd->strName.MaximumLength = Bytes + sizeof(UNICODE_NULL);
            Wnd->strName.Length = Bytes;
         }
         else
         {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            Ret = FALSE;
            goto Exit;
         }
      }
   }
   else
   {
      Wnd->strName.Length = 0;
      if (Wnd->strName.Buffer != NULL)
          Wnd->strName.Buffer[0] = L'\0';
   }

   // FIXME: HAX! Windows does not do this in here!
   // In User32, these are called after: NotifyWinEvent EVENT_OBJECT_NAMECHANGE than
   // RepaintButton, StaticRepaint, NtUserCallHwndLock HWNDLOCK_ROUTINE_REDRAWFRAMEANDHOOK, etc.
   /* Send shell notifications */
   if (!Wnd->spwndOwner && !IntGetParent(Wnd))
   {
      co_IntShellHookNotify(HSHELL_REDRAW, (WPARAM) hWnd, FALSE); // FIXME Flashing?
   }

   Ret = TRUE;
Exit:
   if (Text) ExFreePoolWithTag(Text, TAG_STRING);
   TRACE("Leave NtUserDefSetText, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

/*
 * NtUserInternalGetWindowText
 *
 * Status
 *    @implemented
 */

INT APIENTRY
NtUserInternalGetWindowText(HWND hWnd, LPWSTR lpString, INT nMaxCount)
{
   PWND Wnd;
   NTSTATUS Status;
   INT Result = 0;

   TRACE("Enter NtUserInternalGetWindowText\n");
   UserEnterShared();

   if(lpString && (nMaxCount <= 1))
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
      goto Exit; // Return 0
   }

   if(!(Wnd = UserGetWindowObject(hWnd)))
   {
      goto Exit; // Return 0
   }

   Result = Wnd->strName.Length / sizeof(WCHAR);
   if(lpString)
   {
      const WCHAR Terminator = L'\0';
      INT Copy;
      WCHAR *Buffer = (WCHAR*)lpString;

      Copy = min(nMaxCount - 1, Result);
      if(Copy > 0)
      {
         Status = MmCopyToCaller(Buffer, Wnd->strName.Buffer, Copy * sizeof(WCHAR));
         if(!NT_SUCCESS(Status))
         {
            SetLastNtError(Status);
            Result = 0;
            goto Exit;
         }
         Buffer += Copy;
      }

      Status = MmCopyToCaller(Buffer, &Terminator, sizeof(WCHAR));
      if(!NT_SUCCESS(Status))
      {
         SetLastNtError(Status);
         Result = 0;
         goto Exit;
      }

      Result = Copy;
   }

Exit:
   TRACE("Leave NtUserInternalGetWindowText, ret=%i\n", Result);
   UserLeave();
   return Result;
}

/*
  API Call
*/
BOOL
FASTCALL
IntShowOwnedPopups(PWND OwnerWnd, BOOL fShow )
{
   int count = 0;
   PWND pWnd;
   HWND *win_array;
   USER_REFERENCE_ENTRY Ref;
   USER_HELD_POOL_ENTRY HeldList;

//   ASSERT(OwnerWnd);

   TRACE("Enter ShowOwnedPopups Show: %s\n", (fShow ? "TRUE" : "FALSE"));

   /* NOTE: Popups are not children */
   win_array = IntWinListOwnedPopups(OwnerWnd);

   if (!win_array)
      return TRUE;

   /* WM_SHOWWINDOW to each popup: the list goes with the thread if it ends in one */
   UserHoldPoolCo(win_array, USERTAG_WINDOWLIST, &HeldList);

   while (win_array[count])
      count++;
   while (--count >= 0)
   {
      if (!(pWnd = ValidateHwndNoErr( win_array[count] )))
         continue;
      /* The list was taken before the popups were called: one may have another owner by now */
      if (pWnd->spwndOwner != OwnerWnd)
         continue;

      /* Each popup is called and may destroy itself (or be destroyed) meanwhile */
      if (fShow)
      {
         if (pWnd->state & WNDS_HIDDENPOPUP)
         {
            /* In Windows, ShowOwnedPopups(TRUE) generates
             * WM_SHOWWINDOW messages with SW_PARENTOPENING,
             * regardless of the state of the owner
             */
            UserRefObjectCo(pWnd, &Ref);
            co_IntSendMessage(win_array[count], WM_SHOWWINDOW, SW_SHOWNORMAL, SW_PARENTOPENING);
            if (!(pWnd->state & WNDS_DESTROYED))
               pWnd->state &= ~WNDS_HIDDENPOPUP;
            UserDerefObjectCo(pWnd);
            continue;
         }
      }
      else
      {
         if (pWnd->style & WS_VISIBLE)
         {
            /* In Windows, ShowOwnedPopups(FALSE) generates
             * WM_SHOWWINDOW messages with SW_PARENTCLOSING,
             * regardless of the state of the owner
             */
            UserRefObjectCo(pWnd, &Ref);
            co_IntSendMessage(win_array[count], WM_SHOWWINDOW, SW_HIDE, SW_PARENTCLOSING);
            if (!(pWnd->state & WNDS_DESTROYED))
               pWnd->state |= WNDS_HIDDENPOPUP;
            UserDerefObjectCo(pWnd);
            continue;
         }
      }
   }
   UserFreePoolCo(&HeldList);
   TRACE("Leave ShowOwnedPopups\n");
   return TRUE;
}

/* EOF */

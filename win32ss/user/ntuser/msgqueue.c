/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Message queues
 * FILE:             win32ss/user/ntuser/msgqueue.c
 * PROGRAMER:        Casper S. Hornstrup (chorns@users.sourceforge.net)
                     Alexandre Julliard
                     Maarten Lankhorst
 */

#include <win32k.h>
#include <dde.h>
DBG_DEFAULT_CHANNEL(UserMsgQ);

/* GLOBALS *******************************************************************/

static PPAGED_LOOKASIDE_LIST pgMessageLookasideList;
static PPAGED_LOOKASIDE_LIST pgSendMsgLookasideList;
INT PostMsgCount = 0;
INT SendMsgCount = 0;
PUSER_MESSAGE_QUEUE gpqCursor;
ULONG_PTR gdwMouseMoveExtraInfo = 0;
DWORD gdwMouseMoveTimeStamp = 0;
/* The mouse buttons that are down after the last button event that was not dropped by a low-level hook: bit 1 << VK_xBUTTON */
static BYTE gfMouseButtonsDown = 0;
LIST_ENTRY usmList;

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
MsqInitializeImpl(VOID)
{
   // Setup Post Messages
   pgMessageLookasideList = ExAllocatePoolWithTag(NonPagedPool, sizeof(PAGED_LOOKASIDE_LIST), TAG_USRMSG);
   if (!pgMessageLookasideList)
      return STATUS_NO_MEMORY;
   ExInitializePagedLookasideList(pgMessageLookasideList,
                                  NULL,
                                  NULL,
                                  0,
                                  sizeof(USER_MESSAGE),
                                  TAG_USRMSG,
                                  256);
   // Setup Send Messages
   pgSendMsgLookasideList = ExAllocatePoolWithTag(NonPagedPool, sizeof(PAGED_LOOKASIDE_LIST), TAG_USRMSG);
   if (!pgSendMsgLookasideList)
      return STATUS_NO_MEMORY;
   ExInitializePagedLookasideList(pgSendMsgLookasideList,
                                  NULL,
                                  NULL,
                                  0,
                                  sizeof(USER_SENT_MESSAGE),
                                  TAG_USRMSG,
                                  16);

   InitializeListHead(&usmList);

   return(STATUS_SUCCESS);
}

PWND FASTCALL
IntTopLevelWindowFromPoint(INT x, INT y)
{
    PWND pWnd, pwndDesktop;

    /* Get the desktop window: the screen, i.e. the input desktop (cursor shape and
       hardware mouse messages); nothing below leaves the USER lock */
    pwndDesktop = UserGetDesktopWindow();
    if (!pwndDesktop)
        return NULL;

    /* Loop all top level windows */
    for (pWnd = pwndDesktop->spwndChild;
         pWnd != NULL;
         pWnd = pWnd->spwndNext)
    {
        if (pWnd->state2 & WNDS2_INDESTROY || pWnd->state & WNDS_DESTROYED)
        {
            TRACE("The Window is in DESTROY!\n");
            continue;
        }

        if ((pWnd->style & WS_VISIBLE) &&
            (pWnd->ExStyle & (WS_EX_LAYERED|WS_EX_TRANSPARENT)) != (WS_EX_LAYERED|WS_EX_TRANSPARENT) &&
            IntPtInWindow(pWnd, x, y))
            return pWnd;
    }

    /* Window has not been found */
    return pwndDesktop;
}

/* The thread of the deepest window at a point, from pwnd down through the visible, enabled children that hold the point.
   No message is sent (no WM_NCHITTEST), so this is where input ends up unless a window says otherwise; the thread that
   looks at the message routes it in any case. A window of a thread on another queue than pwnd's ends the walk */
static PTHREADINFO
IntThreadOfWindowAtPoint(PWND pwnd, INT x, INT y)
{
    PWND pwndChild;
    ULONG Depth;

    for (Depth = 0; Depth < 100 && !(pwnd->style & WS_MINIMIZE) && RECTL_bPointInRect(&pwnd->rcClient, x, y); Depth++)
    {
        for (pwndChild = pwnd->spwndChild; pwndChild; pwndChild = pwndChild->spwndNext)
        {
            if (!(pwndChild->state2 & WNDS2_INDESTROY || pwndChild->state & WNDS_DESTROYED) &&
                (pwndChild->style & WS_VISIBLE) && !(pwndChild->style & WS_DISABLED) &&
                (pwndChild->ExStyle & (WS_EX_LAYERED|WS_EX_TRANSPARENT)) != (WS_EX_LAYERED|WS_EX_TRANSPARENT) &&
                IntPtInWindow(pwndChild, x, y))
                break;
        }

        if (!pwndChild || pwndChild->head.pti->MessageQueue != pwnd->head.pti->MessageQueue)
            break;

        pwnd = pwndChild;
    }

    return pwnd->head.pti;
}

/* The highest level of the windows at a point (for a low-level mouse hook): the top-level window that IntTopLevelWindowFromPoint finds and
   EVERY visible child that holds the point, at every depth below it (not only the topmost one at each depth, as a disabled child or one that
   answers HTTRANSPARENT passes a click to the sibling below it), taken with the same tests of visibility and hit as the top-level walk. Nothing
   here leaves the USER lock or sends a message (no WM_NCHITTEST); only the level is kept, no window pointer. A window with no owner, or one that
   is going away, gives the highest level: no hook is called.
   The walk is iterative (no recursion, no stack of its own): it goes down through spwndChild, along a list of siblings through spwndNext and
   back up through spwndParent. It ends because a window has exactly one parent and cannot become a child of its own descendant, so the tree
   is finite and every window is entered once; besides, the depth is bounded (more than 100 levels gives the highest level) and so is the
   number of windows looked at (more than 1000 gives the highest level, no hook is called). */
ULONG FASTCALL
IntPointerChainLevel(INT x, INT y)
{
    PWND pWnd = IntTopLevelWindowFromPoint(x, y), pChild;
    ULONG Level = IntHookPointerWindowLevel(pWnd), This;
    ULONG Depth = 0, Visited = 0;

    if (!pWnd)
        return Level;

    /* pChild is the next sibling to look at below pWnd, which is at depth Depth */
    pChild = pWnd->spwndChild;
    while (Level != MAXULONG)
    {
        if (pChild)
        {
            if (++Visited > 1000)
                return MAXULONG;

            if (!(pChild->state2 & WNDS2_INDESTROY || pChild->state & WNDS_DESTROYED) &&
                (pChild->style & WS_VISIBLE) &&
                (pChild->ExStyle & (WS_EX_LAYERED|WS_EX_TRANSPARENT)) != (WS_EX_LAYERED|WS_EX_TRANSPARENT) &&
                IntPtInWindow(pChild, x, y))
            {
                This = IntHookPointerWindowLevel(pChild);
                if (This > Level)
                    Level = This;

                /* Enter it */
                if (++Depth > 100)
                    return MAXULONG;
                pWnd = pChild;
                pChild = pWnd->spwndChild;
            }
            else
            {
                pChild = pChild->spwndNext;
            }
        }
        else
        {
            /* No more children here: go on with the next sibling of pWnd below its parent */
            if (Depth == 0)
                break;
            Depth--;
            pChild = pWnd->spwndNext;
            pWnd = pWnd->spwndParent;
            if (!pWnd)
                return MAXULONG;
        }
    }

    return Level;
}

PCURICON_OBJECT
FASTCALL
UserSetCursor(
    PCURICON_OBJECT NewCursor,
    BOOL ForceChange)
{
    PCURICON_OBJECT OldCursor;
    HDC hdcScreen;
    PTHREADINFO pti;
    PUSER_MESSAGE_QUEUE MessageQueue;
    PWND pWnd;
    PCURICON_OBJECT CursorFrame;

    pti = PsGetCurrentThreadWin32Thread();
    MessageQueue = pti->MessageQueue;

    OldCursor = MessageQueue->CursorObject;

    /* Check if cursors are different */
    if (OldCursor == NewCursor)
        return OldCursor;

    /* Update cursor for this message queue */
    MessageQueue->CursorObject = NewCursor;

    /* The caller gives up the queue's reference to the old cursor, which may be destroyed by now: the
     * pointer information must not keep it */
    if (OldCursor && IntGetSysCursorInfo()->CurrentCursorObject == OldCursor)
        IntGetSysCursorInfo()->CurrentCursorObject = NULL;

    /* If cursor is not visible we have nothing to do */
    if (MessageQueue->iCursorLevel < 0)
        return OldCursor;

    // Fixes the error message "Not the same cursor!".
    if (gpqCursor == NULL)
    {
       gpqCursor = MessageQueue;
    }

    /* Update cursor if this message queue controls it */
    pWnd = IntTopLevelWindowFromPoint(gpsi->ptCursor.x, gpsi->ptCursor.y);
    if (pWnd && pWnd->head.pti->MessageQueue == MessageQueue)
    {
       /* Get the screen DC */
        if (!(hdcScreen = IntGetScreenDC()))
        {
            return NULL;
        }

        /* Call GDI to set the new screen cursor */
        CursorFrame = NewCursor;
        if (NewCursor && (NewCursor->CURSORF_flags & CURSORF_ACON))
        {
            FIXME("Should animate the cursor, using only the first frame now.\n");
            /* The bitmaps are the frame's: the animated cursor itself has none.
             * One without frames has no shape: it is shown as no pointer. */
            CursorFrame = IntGetAconFrame((PACON)NewCursor, 0);
        }

        if (CursorFrame)
        {
            GreSetPointerShape(hdcScreen,
                               CursorFrame->hbmAlpha ? NULL : CursorFrame->hbmMask,
                               CursorFrame->hbmAlpha ? CursorFrame->hbmAlpha : CursorFrame->hbmColor,
                               CursorFrame->xHotspot,
                               CursorFrame->yHotspot,
                               gpsi->ptCursor.x,
                               gpsi->ptCursor.y,
                               CursorFrame->hbmAlpha ? SPS_ALPHA : 0);
        }
        else /* Note: OldCursor != NewCursor so we have to hide cursor */
        {
            /* Remove the cursor */
            GreMovePointer(hdcScreen, -1, -1);
            TRACE("Removing pointer!\n");
        }
        IntGetSysCursorInfo()->CurrentCursorObject = CursorFrame ? NewCursor : NULL;
    }

    /* Return the old cursor */
    return OldCursor;
}

/* The data of the cursor that is on the screen changed (SetSystemCursor): the pointer takes the new shape. The
 * display keeps its own copy of the shape, so without this the old shape stays until the next cursor change. */
VOID
FASTCALL
UserRefreshPointerShape(PCURICON_OBJECT Cursor)
{
    HDC hdcScreen;

    if (!Cursor || IntGetSysCursorInfo()->CurrentCursorObject != Cursor ||
        (Cursor->CURSORF_flags & CURSORF_ACON))
        return;

    if (!(hdcScreen = IntGetScreenDC()))
        return;

    GreSetPointerShape(hdcScreen,
                       Cursor->hbmAlpha ? NULL : Cursor->hbmMask,
                       Cursor->hbmAlpha ? Cursor->hbmAlpha : Cursor->hbmColor,
                       Cursor->xHotspot,
                       Cursor->yHotspot,
                       gpsi->ptCursor.x,
                       gpsi->ptCursor.y,
                       Cursor->hbmAlpha ? SPS_ALPHA : 0);
}

/* Called from NtUserCallOneParam with Routine ONEPARAM_ROUTINE_SHOWCURSOR
 * User32 macro NtUserShowCursor */
int UserShowCursor(BOOL bShow)
{
    HDC hdcScreen;
    PTHREADINFO pti;
    PUSER_MESSAGE_QUEUE MessageQueue;
    PWND pWnd;

    if (!(hdcScreen = IntGetScreenDC()))
    {
        return -1; /* No mouse */
    }

    pti = PsGetCurrentThreadWin32Thread();
    MessageQueue = pti->MessageQueue;

    /* Update counter */
    MessageQueue->iCursorLevel += bShow ? 1 : -1;
    pti->iCursorLevel += bShow ? 1 : -1;

    /* Check for trivial cases */
    if ((bShow && MessageQueue->iCursorLevel != 0) ||
        (!bShow && MessageQueue->iCursorLevel != -1))
    {
        /* Note: w don't update global info here because it is used only
          internally to check if cursor is visible */
        return MessageQueue->iCursorLevel;
    }

    /* Check if cursor is above window owned by this MessageQueue */
    pWnd = IntTopLevelWindowFromPoint(gpsi->ptCursor.x, gpsi->ptCursor.y);
    if (pWnd && pWnd->head.pti->MessageQueue == MessageQueue)
    {
        if (bShow)
        {
            /* Show the pointer */
            GreMovePointer(hdcScreen, gpsi->ptCursor.x, gpsi->ptCursor.y);
            TRACE("Showing pointer!\n");
        }
        else
        {
            /* Remove the pointer */
            GreMovePointer(hdcScreen, -1, -1);
            TRACE("Removing pointer!\n");
        }

        /* Update global info */
        IntGetSysCursorInfo()->ShowingCursor = MessageQueue->iCursorLevel;
    }

    return MessageQueue->iCursorLevel;
}

DWORD FASTCALL
UserGetKeyState(DWORD dwKey)
{
   DWORD dwRet = 0;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE MessageQueue;

   pti = PsGetCurrentThreadWin32Thread();
   MessageQueue = pti->MessageQueue;

   if (dwKey < 0x100)
   {
       if (IS_KEY_DOWN(MessageQueue->afKeyState, dwKey))
           dwRet |= 0xFF80; // If down, windows returns 0xFF80.
       if (IS_KEY_LOCKED(MessageQueue->afKeyState, dwKey))
           dwRet |= 0x1;
   }
   else
   {
      EngSetLastError(ERROR_INVALID_PARAMETER);
   }
   return dwRet;
}

/* change the input key state for a given key */
static VOID
UpdateKeyState(PUSER_MESSAGE_QUEUE MessageQueue, WORD wVk, BOOL bIsDown)
{
    TRACE("UpdateKeyState wVk: %u, bIsDown: %d\n", wVk, bIsDown);

    if (bIsDown)
    {
        /* If it's first key down event, xor lock bit */
        if (!IS_KEY_DOWN(MessageQueue->afKeyState, wVk))
            SET_KEY_LOCKED(MessageQueue->afKeyState, wVk, !IS_KEY_LOCKED(MessageQueue->afKeyState, wVk));

        SET_KEY_DOWN(MessageQueue->afKeyState, wVk, TRUE);
        MessageQueue->afKeyRecentDown[wVk / 8] |= (1 << (wVk % 8));
    }
    else
        SET_KEY_DOWN(MessageQueue->afKeyState, wVk, FALSE);

    /* From now on the state of this button is that of the input again */
    if (wVk <= VK_XBUTTON2)
        MessageQueue->fButtonsSetByProgram &= ~(1 << wVk);
}

/* update the input key state for a keyboard message */
static VOID
UpdateKeyStateFromMsg(PUSER_MESSAGE_QUEUE MessageQueue, MSG* msg)
{
    UCHAR key;
    BOOL down = FALSE;

    TRACE("UpdateKeyStateFromMsg message:%u\n", msg->message);

    switch (msg->message)
    {
    case WM_LBUTTONDOWN:
        down = TRUE;
        /* fall through */
    case WM_LBUTTONUP:
        UpdateKeyState(MessageQueue, VK_LBUTTON, down);
        break;
    case WM_MBUTTONDOWN:
        down = TRUE;
        /* fall through */
    case WM_MBUTTONUP:
        UpdateKeyState(MessageQueue, VK_MBUTTON, down);
        break;
    case WM_RBUTTONDOWN:
        down = TRUE;
        /* fall through */
    case WM_RBUTTONUP:
        UpdateKeyState(MessageQueue, VK_RBUTTON, down);
        break;
    case WM_XBUTTONDOWN:
        down = TRUE;
        /* fall through */
    case WM_XBUTTONUP:
        if (msg->wParam == XBUTTON1)
            UpdateKeyState(MessageQueue, VK_XBUTTON1, down);
        else if (msg->wParam == XBUTTON2)
            UpdateKeyState(MessageQueue, VK_XBUTTON2, down);
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        down = TRUE;
        /* fall through */
    case WM_KEYUP:
    case WM_SYSKEYUP:
        key = (UCHAR)msg->wParam;
        UpdateKeyState(MessageQueue, key, down);
        switch(key)
        {
        case VK_LCONTROL:
        case VK_RCONTROL:
            down = IS_KEY_DOWN(MessageQueue->afKeyState, VK_LCONTROL) || IS_KEY_DOWN(MessageQueue->afKeyState, VK_RCONTROL);
            UpdateKeyState(MessageQueue, VK_CONTROL, down);
            break;
        case VK_LMENU:
        case VK_RMENU:
            down = IS_KEY_DOWN(MessageQueue->afKeyState, VK_LMENU) || IS_KEY_DOWN(MessageQueue->afKeyState, VK_RMENU);
            UpdateKeyState(MessageQueue, VK_MENU, down);
            break;
        case VK_LSHIFT:
        case VK_RSHIFT:
            down = IS_KEY_DOWN(MessageQueue->afKeyState, VK_LSHIFT) || IS_KEY_DOWN(MessageQueue->afKeyState, VK_RSHIFT);
            UpdateKeyState(MessageQueue, VK_SHIFT, down);
            break;
        }
        break;
    }
}

/* The virtual key of the button a mouse button message is about, 0 for every other message */
static WORD
MsqMouseButtonOfMsg(UINT message, WPARAM wParam, PBOOL pbDown)
{
    *pbDown = FALSE;
    switch (message)
    {
        case WM_LBUTTONDOWN:
            *pbDown = TRUE;
            /* fall through */
        case WM_LBUTTONUP:
            return VK_LBUTTON;
        case WM_RBUTTONDOWN:
            *pbDown = TRUE;
            /* fall through */
        case WM_RBUTTONUP:
            return VK_RBUTTON;
        case WM_MBUTTONDOWN:
            *pbDown = TRUE;
            /* fall through */
        case WM_MBUTTONUP:
            return VK_MBUTTON;
        case WM_XBUTTONDOWN:
            *pbDown = TRUE;
            /* fall through */
        case WM_XBUTTONUP:
            return (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
    }
    return 0;
}

/*
 * A button that was pressed over a window of this queue and released over a window of another one is up, but this queue
 * got no message that says so. Its key state follows with the next mouse move, so that the move does not come with the
 * flag of a button that is up ("MK_LBUTTON: The left mouse button is down", WM_MOUSEMOVE, Microsoft Learn).
 * While a button message waits in this queue, the state stays that of the messages taken. A button that the
 * program itself marked down with SetKeyboardState stays as it is.
 */
static VOID
MsqDropButtonsReleasedElsewhere(PUSER_MESSAGE_QUEUE MessageQueue)
{
    static const BYTE Buttons[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
    PLIST_ENTRY Entry;
    BYTE fReleased = 0;
    BOOL bDown;
    UINT i;

    for (i = 0; i < _countof(Buttons); i++)
    {
        if (IS_KEY_DOWN(MessageQueue->afKeyState, Buttons[i]))
            fReleased |= 1 << Buttons[i];
    }
    fReleased &= ~(gfMouseButtonsDown | MessageQueue->fButtonsSetByProgram);
    if (!fReleased)
        return;

    for (Entry = MessageQueue->HardwareMessagesListHead.Flink;
         Entry != &MessageQueue->HardwareMessagesListHead;
         Entry = Entry->Flink)
    {
        PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);

        if (MsqMouseButtonOfMsg(Message->Msg.message, Message->Msg.wParam, &bDown))
            return;
    }

    for (i = 0; i < _countof(Buttons); i++)
    {
        if (fReleased & (1 << Buttons[i]))
            SET_KEY_DOWN(MessageQueue->afKeyState, Buttons[i], FALSE);
    }
}

/*
    Get down key states from the queue of prior processed input message key states.

    This fixes the left button dragging on the desktop and release sticking outline issue.
    USB Tablet pointer seems to stick the most and leaves the box outline displayed.
 */
WPARAM FASTCALL
MsqGetDownKeyState(PUSER_MESSAGE_QUEUE MessageQueue)
{
    WPARAM ret = 0;

    if (gspv.bMouseBtnSwap)
    {
       if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_RBUTTON)) ret |= MK_LBUTTON;
       if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_LBUTTON)) ret |= MK_RBUTTON;
    }
    else
    {
       if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_LBUTTON)) ret |= MK_LBUTTON;
       if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_RBUTTON)) ret |= MK_RBUTTON;
    }

    if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_MBUTTON))  ret |= MK_MBUTTON;
    if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_SHIFT))    ret |= MK_SHIFT;
    if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_CONTROL))  ret |= MK_CONTROL;
    if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_XBUTTON1)) ret |= MK_XBUTTON1;
    if (IS_KEY_DOWN(MessageQueue->afKeyState, VK_XBUTTON2)) ret |= MK_XBUTTON2;
    return ret;
}

HANDLE FASTCALL
IntMsqSetWakeMask(DWORD WakeMask)
{
   PTHREADINFO Win32Thread;
   HANDLE MessageEventHandle;
   DWORD dwFlags = HIWORD(WakeMask);

   Win32Thread = PsGetCurrentThreadWin32Thread();
   if (Win32Thread == NULL || Win32Thread->MessageQueue == NULL)
      return 0;

// Win32Thread->pEventQueueServer; IntMsqSetWakeMask returns Win32Thread->hEventQueueClient
   MessageEventHandle = Win32Thread->hEventQueueClient;

   if (Win32Thread->pcti)
   {
      if ( (Win32Thread->pcti->fsChangeBits & LOWORD(WakeMask)) ||
           ( (dwFlags & MWMO_INPUTAVAILABLE) && (Win32Thread->pcti->fsWakeBits & LOWORD(WakeMask)) ) )
      {
         KeSetEvent(Win32Thread->pEventQueueServer, IO_NO_INCREMENT, FALSE); // Wake it up!
         return MessageEventHandle;
      }
   }

   IdlePing();

   /* The wait is done by the caller, out of reach of win32k: it gets no exemption (see co_MsqMsgWait) */
   if (Win32Thread->pcti && (LOWORD(WakeMask) & QS_INPUT))
      Win32Thread->pcti->timeLastRead = EngGetTickCount32();

   return MessageEventHandle;
}

BOOL FASTCALL
IntMsqClearWakeMask(VOID)
{
   PTHREADINFO Win32Thread;

   Win32Thread = PsGetCurrentThreadWin32Thread();
   if (Win32Thread == NULL || Win32Thread->MessageQueue == NULL)
      return FALSE;
   IdlePong();

   return TRUE;
}

/*
 * MsgWaitForMultipleObjectsEx: the wait for the caller's objects and the queue event. win32k does it so
 * that the "waiting for input" state of the thread (fsWakeMask, which keeps it from counting as hung)
 * lasts exactly as long as the wait: the foreground-idle hook runs before the state is set and before
 * anything is acquired, and the state is cleared, with the read time refreshed, before the thread
 * returns to user mode, so before an APC runs. The wait itself is NtWaitForMultipleObjects on the
 * caller's handle array, so handles, objects and status codes are those of WaitForMultipleObjectsEx.
 */
NTSTATUS FASTCALL
co_MsqMsgWait(PMSGWAITINFO pUserInfo)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    ULONG Count, Flags;
    UINT WakeMask;
    BOOLEAN HasTimeout, WaitForInput;
    NTSTATUS Status;
    LONGLONG Timeout = 0, Deadline = 0;

    if (pti == NULL || pti->MessageQueue == NULL || pti->pcti == NULL)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        ProbeForWrite(pUserInfo, sizeof(*pUserInfo), sizeof(ULONG));
        Count = pUserInfo->nCount;
        WakeMask = LOWORD(pUserInfo->dwWakeMask);
        Flags = pUserInfo->dwFlags;
        HasTimeout = (pUserInfo->bTimeout != FALSE);
        if (HasTimeout)
            Timeout = pUserInfo->Timeout.QuadPart;
        /* The queue event follows the caller's handles; a count that leaves no room fails in the wait */
        if (Count < MSGWAIT_MAX_OBJECTS)
            pUserInfo->Handles[Count] = pti->hEventQueueClient;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if ((pti->pcti->fsChangeBits & WakeMask) ||
        ((Flags & MWMO_INPUTAVAILABLE) && (pti->pcti->fsWakeBits & WakeMask)))
    {
        /* Input is already there: the queue event takes part signalled and the thread does not wait for input */
        KeSetEvent(pti->pEventQueueServer, IO_NO_INCREMENT, FALSE);
        WaitForInput = FALSE;
    }
    else
    {
        /* The queue event stays signalled after the input that it announced has been seen or taken. The wait is
           for new input, so it starts clear; a sent message that still awaits this thread keeps its signal.
           This comes before the hook below, during which input can arrive. */
        if (IsListEmpty(&pti->SentMessagesListHead))
            KeClearEvent(pti->pEventQueueServer);

        /* Nothing is held here, so a hook that ends the thread leaves nothing behind */
        IdlePing();
        WaitForInput = TRUE;
        if (WakeMask & QS_INPUT)
            pti->pcti->timeLastRead = EngGetTickCount32();
        pti->pcti->fsWakeMask = WakeMask;
    }

    /* A negative timeout is relative: a wait that is taken up again gets what is left of it */
    if (Timeout < 0)
    {
        LONGLONG Now = KeQueryInterruptTime();

        /* A system call can give any 64-bit value: a time that lies beyond the last one stays the last one */
        Deadline = (Timeout < Now - MAXLONGLONG) ? MAXLONGLONG : Now - Timeout;
    }

    for (;;)
    {
        UserLeaveCo();
        do
        {
            Status = NtWaitForMultipleObjects(Count + 1,
                                              (PHANDLE)pUserInfo->Handles,
                                              (Flags & MWMO_WAITALL) ? WaitAll : WaitAny,
                                              (Flags & MWMO_ALERTABLE) != 0,
                                              HasTimeout ? &pUserInfo->Timeout : NULL);
        }
        while (Status == STATUS_ALERTED && (Flags & MWMO_ALERTABLE));
        UserEnterCo();

        /* The queue event is signalled for input of every kind. Input that the wake mask does not ask for does
           not end the wait; a sent message that awaits this thread still does, and so does a wait for all. */
        if (!WaitForInput || (Flags & MWMO_WAITALL) || Status != STATUS_WAIT_0 + Count ||
            (pti->pcti->fsChangeBits & WakeMask) ||
            !(pti->pcti->fsChangeBits & (QS_ALLINPUT | QS_ALLPOSTMESSAGE)) ||
            !IsListEmpty(&pti->SentMessagesListHead))
        {
            break;
        }

        if (Timeout < 0)
        {
            LONGLONG Left = Deadline - (LONGLONG)KeQueryInterruptTime();

            _SEH2_TRY
            {
                pUserInfo->Timeout.QuadPart = Left > 0 ? -Left : 0;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            if (!NT_SUCCESS(Status))
                break;
        }
    }

    if (WaitForInput)
    {
        if (pti->pcti->fsWakeMask & QS_INPUT)
            pti->pcti->timeLastRead = EngGetTickCount32();
        pti->pcti->fsWakeMask = 0;
    }
    IdlePong();

    return Status;
}

/* Priority increment of a GUI thread woken by window activity (Windows: 2) */
#define MSQ_WAKE_INCREMENT 2

/*
   Due to the uncertainty of knowing what was set in our multilevel message queue,
   and even if the bits are all cleared. The same as cTimers/cPaintsReady.
   I think this is the best solution... (jt) */
VOID FASTCALL
MsqWakeQueue(PTHREADINFO pti, DWORD MessageBits, BOOL KeyEvent)
{
   PUSER_MESSAGE_QUEUE Queue;

   /* A wait clears the queue event under the lock before it looks for new input (co_MsqMsgWait): a wake from
      outside the lock could be lost */
   ASSERT(UserIsEnteredExclusive());

   Queue = pti->MessageQueue;

   if (Queue->QF_flags & QF_INDESTROY)
   {
      /* The queue is being torn down: its wake event (pEventQueueServer) may already
         be dereferenced and no thread is left to service it, so signalling it is a
         use-after-free (T131). Drop the wake. */
      ERR("This Message Queue is in Destroy!\n");
      return;
   }
   pti->pcti->fsWakeBits |= MessageBits;
   pti->pcti->fsChangeBits |= MessageBits;

   // Start bit accounting to help clear the main set of bits.
   if (MessageBits & QS_KEY)
   {
      pti->nCntsQBits[QSRosKey]++;
   }
   if (MessageBits & QS_MOUSE)
   {
      if (MessageBits & QS_MOUSEMOVE)   pti->nCntsQBits[QSRosMouseMove]++;
      if (MessageBits & QS_MOUSEBUTTON) pti->nCntsQBits[QSRosMouseButton]++;
   }
   if (MessageBits & QS_POSTMESSAGE) pti->nCntsQBits[QSRosPostMessage]++;
   if (MessageBits & QS_SENDMESSAGE) pti->nCntsQBits[QSRosSendMessage]++;
   if (MessageBits & QS_HOTKEY)      pti->nCntsQBits[QSRosHotKey]++;
   if (MessageBits & QS_EVENT)       pti->nCntsQBits[QSRosEvent]++;
   if (MessageBits & QS_RAWINPUT)    pti->nCntsQBits[QSRosRawInput]++;

   if (KeyEvent)
   {
      /* Input wakes the thread with the same priority increment the input
         class drivers use when they complete the request: keyboard or mouse.
         Other window activity (posted and sent messages, replies, paint,
         timers) gives the GUI thread the boost Windows gives it: without one
         a normal-priority receiver waits behind every CPU-bound thread of its
         priority for a quantum, which a sent message or a hook call to another
         thread (the WH_KEYBOARD hook of kbswitch) passes on to the sender. */
      KPRIORITY Increment = MSQ_WAKE_INCREMENT;
      if (MessageBits & QS_KEY)
         Increment = IO_KEYBOARD_INCREMENT;
      else if (MessageBits & QS_MOUSE)
         Increment = IO_MOUSE_INCREMENT;
      /* A thread whose exit cleanup is done has no wake event any more (ExitThreadCallback), while its
         queue can live on for other attached threads */
      if (pti->pEventQueueServer)
         KeSetEvent(pti->pEventQueueServer, Increment, FALSE);
   }
}

/*
 * A hardware message of a queue that several threads share is posted to the thread that created the queue (ptiMouse),
 * which is woken for it. The window it is for can be one of another thread (a child window made by another process
 * has its thread attached to the queue): that thread sleeps until something else wakes it, and the thread that was woken
 * leaves the message for it. Wake the thread of the window. Its wake count is raised only if its bit is not set yet: the
 * thread that takes the message gives one count back, and the woken thread can leave the message more than once.
 */
static VOID FASTCALL
MsqWakeHardwareTarget(PTHREADINFO ptiTarget, DWORD MessageBits)
{
   ASSERT(UserIsEnteredExclusive());

   if (ptiTarget->TIF_flags & TIF_INCLEANUP || !ptiTarget->pcti || !ptiTarget->pEventQueueServer)
      return;

   if (!(ptiTarget->pcti->fsWakeBits & MessageBits))
   {
      MsqWakeQueue(ptiTarget, MessageBits, TRUE);
      return;
   }
   ptiTarget->pcti->fsChangeBits |= MessageBits;
   KeSetEvent(ptiTarget->pEventQueueServer, IO_MOUSE_INCREMENT, FALSE);
}

/*
 * The thread of the window of a mouse message that was posted to the queue owner: it has new input before it looks, as
 * on Windows 10 (measured). One count for each message, so that a second one stays reported after the first is taken.
 * Another thread of the queue can take the message instead: the counts go when this thread leaves a message to another
 * one, or finds the queue without input (co_MsqPeekHardwareMessage).
 */
static VOID FASTCALL
MsqWakeWindowThread(PTHREADINFO ptiTarget, DWORD MessageBits)
{
   ASSERT(UserIsEnteredExclusive());

   if (ptiTarget->TIF_flags & TIF_INCLEANUP || !ptiTarget->pcti || !ptiTarget->pEventQueueServer)
      return;

   MsqWakeQueue(ptiTarget, MessageBits, TRUE);
}

/* The mouse input that a thread of a shared queue is reported to have, when none of it is for this thread */
static VOID FASTCALL
MsqDropMouseBits(PTHREADINFO pti)
{
   pti->nCntsQBits[QSRosMouseButton] = 0;
   ClearMsgBitsMask(pti, QS_MOUSEMOVE | QS_MOUSEBUTTON);
}

/*
 * A thread that does not own a shared queue took a mouse move, or passed it to a third one: the owner, which was woken
 * for it, is not reported to have it any more, as on Windows 10 (measured). Not while the queue holds another move
 * than the Staying one that was passed on, or a newer one waits to be queued, and not under a capture (not measured)
 */
static VOID FASTCALL
MsqReleaseOwnerMove(PUSER_MESSAGE_QUEUE Queue, ULONG Staying)
{
   PTHREADINFO ptiOwner = Queue->ptiMouse;
   PLIST_ENTRY Entry;

   if (Queue->cThreads <= 1 || Queue->spwndCapture || (Queue->QF_flags & QF_MOUSEMOVED))
      return;

   /* the one count stands for all the moves of the owner */
   for (Entry = Queue->HardwareMessagesListHead.Flink; Entry != &Queue->HardwareMessagesListHead; Entry = Entry->Flink)
   {
      if (CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry)->Msg.message == WM_MOUSEMOVE && Staying-- == 0)
         return;
   }

   if (ptiOwner && !(ptiOwner->TIF_flags & TIF_INCLEANUP) && ptiOwner->pcti)
      ClearMsgBitsMask(ptiOwner, QS_MOUSEMOVE);
}

/* A count that is already zero stays zero, so an extra clear cannot wrap it and leave the bit set for good */
static BOOL FASTCALL
DropQBitCount(DWORD *pCount)
{
   if (*pCount) --*pCount;
   return *pCount == 0;
}

VOID FASTCALL
ClearMsgBitsMask(PTHREADINFO pti, UINT MessageBits)
{
   UINT ClrMask = 0;

   if (MessageBits & QS_KEY)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosKey])) ClrMask |= QS_KEY;
   }
   if (MessageBits & QS_MOUSEMOVE)
   {  // Account for tracking mouse moves..
      if (pti->nCntsQBits[QSRosMouseMove])
      {
         pti->nCntsQBits[QSRosMouseMove] = 0; // Throttle down count. Up to > 3:1 entries are ignored.
         ClrMask |= QS_MOUSEMOVE;
      }
   }
   if (MessageBits & QS_MOUSEBUTTON)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosMouseButton])) ClrMask |= QS_MOUSEBUTTON;
   }
   if (MessageBits & QS_POSTMESSAGE)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosPostMessage])) ClrMask |= QS_POSTMESSAGE;
   }
   if (MessageBits & QS_TIMER) // ReactOS hard coded.
   {  // Handle timer bits here.
      if ( pti->cTimersReady )
      {
         if (--pti->cTimersReady == 0) ClrMask |= QS_TIMER;
      }
   }
   if (MessageBits & QS_PAINT) // ReactOS hard coded.
   {  // Handle paint bits here.
      if ( pti->cPaintsReady )
      {
         if (--pti->cPaintsReady == 0) ClrMask |= QS_PAINT;
      }
   }
   if (MessageBits & QS_SENDMESSAGE)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosSendMessage])) ClrMask |= QS_SENDMESSAGE;
   }
   if (MessageBits & QS_HOTKEY)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosHotKey])) ClrMask |= QS_HOTKEY;
   }
   if (MessageBits & QS_EVENT)
   {
      if (DropQBitCount(&pti->nCntsQBits[QSRosEvent])) ClrMask |= QS_EVENT;
   }
   if (MessageBits & QS_RAWINPUT)
   {
      if (pti->nCntsQBits[QSRosRawInput] == 0 || --pti->nCntsQBits[QSRosRawInput] == 0) ClrMask |= QS_RAWINPUT;
   }

   /* A posted message sets QS_POSTMESSAGE and QS_ALLPOSTMESSAGE together; the last one out clears both */
   if (ClrMask & QS_POSTMESSAGE) ClrMask |= QS_ALLPOSTMESSAGE;

   pti->pcti->fsWakeBits &= ~ClrMask;
   pti->pcti->fsChangeBits &= ~ClrMask;
}

VOID FASTCALL
MsqIncPaintCountQueue(PTHREADINFO pti)
{
   pti->cPaintsReady++;
   MsqWakeQueue(pti, QS_PAINT, TRUE);
}

VOID FASTCALL
MsqDecPaintCountQueue(PTHREADINFO pti)
{
   ClearMsgBitsMask(pti, QS_PAINT);
}

/*
    Post the move or update the message still pending to be processed.
    Do not overload the queue with mouse move messages.
 */
VOID FASTCALL
MsqPostMouseMove(PTHREADINFO pti, MSG* Msg, LONG_PTR ExtraInfo)
{
    PUSER_MESSAGE Message;
    PLIST_ENTRY ListHead;
    PUSER_MESSAGE_QUEUE MessageQueue = pti->MessageQueue;

    ListHead = &MessageQueue->HardwareMessagesListHead;

    // Do nothing if empty.
    if (!IsListEmpty(ListHead->Flink))
    {
       // Look at the end of the list,
       Message = CONTAINING_RECORD(ListHead->Blink, USER_MESSAGE, ListEntry);

       // If the mouse move message is existing on the list,
       if (Message->Msg.message == WM_MOUSEMOVE)
       {
          // Overwrite the message with updated data!
          RtlCopyMemory(&Message->Msg, Msg, sizeof(Message->Msg));

          MsqWakeQueue(pti, QS_MOUSEMOVE, TRUE);
          return;
       }
    }

    MsqPostMessage(pti, Msg, TRUE, QS_MOUSEMOVE, 0, ExtraInfo);
}

/*
    Bring together the mouse move message.
    Named "Coalesce" from Amine email ;^) (jt).
 */
VOID FASTCALL
IntCoalesceMouseMove(PTHREADINFO pti)
{
    MSG Msg;

    // Force time stamp to update, keeping message time in sync.
    if (gdwMouseMoveTimeStamp == 0)
    {
        gdwMouseMoveTimeStamp = EngGetTickCount32();
    }

    // Build mouse move message.
    RtlZeroMemory(&Msg, sizeof(Msg));
    Msg.hwnd    = NULL;
    Msg.message = WM_MOUSEMOVE;
    Msg.wParam  = 0;
    Msg.lParam  = MAKELONG(gpsi->ptCursor.x, gpsi->ptCursor.y);
    Msg.time    = gdwMouseMoveTimeStamp;
    Msg.pt      = gpsi->ptCursor;

    // Post the move.
    MsqPostMouseMove(pti, &Msg, gdwMouseMoveExtraInfo);

    // Zero the time stamp.
    gdwMouseMoveTimeStamp = 0;

    // Clear flag since the move was posted.
    pti->MessageQueue->QF_flags &= ~QF_MOUSEMOVED;
}

VOID FASTCALL
co_MsqInsertMouseMessage(MSG* Msg, DWORD flags, ULONG_PTR dwExtraInfo, BOOL Hook)
{
   co_MsqInsertMouseMessageEx(Msg, flags, dwExtraInfo, Hook, 0);
}

/* dwHookTime: the time SendInput or mouse_event supplied for the event, for the low-level hook; zero is the time of
   the event itself. FALSE: a low-level mouse hook dropped the event, nothing was done with it */
BOOL FASTCALL
co_MsqInsertMouseMessageEx(MSG* Msg, DWORD flags, ULONG_PTR dwExtraInfo, BOOL Hook, DWORD dwHookTime)
{
   MSLLHOOKSTRUCT MouseHookData;
//   PDESKTOP pDesk;
   PWND pwnd, pwndDesktop;
   WORD Button;
   BOOL bDown;
   HDC hdcScreen;
   PTHREADINFO pti;
   PTHREADINFO ptiWindow;
   PUSER_MESSAGE_QUEUE MessageQueue;
   PSYSTEM_CURSORINFO CurInfo;

   Msg->time = EngGetTickCount32();

   RtlZeroMemory(&MouseHookData, sizeof(MouseHookData));
   MouseHookData.pt.x = LOWORD(Msg->lParam);
   MouseHookData.pt.y = HIWORD(Msg->lParam);
   switch (Msg->message)
   {
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
         MouseHookData.mouseData = MAKELONG(0, GET_WHEEL_DELTA_WPARAM(Msg->wParam));
         break;
      case WM_XBUTTONDOWN:
      case WM_XBUTTONUP:
      case WM_XBUTTONDBLCLK:
      case WM_NCXBUTTONDOWN:
      case WM_NCXBUTTONUP:
      case WM_NCXBUTTONDBLCLK:
         MouseHookData.mouseData = MAKELONG(0, HIWORD(Msg->wParam));
         break;
      default:
         MouseHookData.mouseData = 0;
         break;
   }

   MouseHookData.flags = flags; // LLMHF_INJECTED
   MouseHookData.time = dwHookTime ? dwHookTime : Msg->time;
   MouseHookData.dwExtraInfo = dwExtraInfo;

   /* If the hook procedure returned non zero, dont send the message */
   if (Hook)
   {
      /* A hook is called when its level reaches the level of the foreground. For a button event (any button, client or
         non client, down, up or double click) it also has to reach the level of the windows under the pointer at the point
         of the event, whether the mouse is captured or not: the highest level among the top-level window and every visible
         child that holds the point (IntPointerChainLevel); the higher of that and the foreground's counts. Moves and wheel
         events follow the foreground only. The level is evaluated once, before the hooks of the chain are called. */
      ULONG TargetLevel = IntHookInputTargetLevel(TRUE);

      if ((Msg->message >= WM_LBUTTONDOWN && Msg->message <= WM_MBUTTONDBLCLK) ||
          (Msg->message >= WM_XBUTTONDOWN && Msg->message <= WM_XBUTTONDBLCLK) ||
          (Msg->message >= WM_NCLBUTTONDOWN && Msg->message <= WM_NCXBUTTONDBLCLK))
      {
         ULONG PointerLevel = IntPointerChainLevel(Msg->pt.x, Msg->pt.y);

         if (PointerLevel > TargetLevel)
            TargetLevel = PointerLevel;
      }
      if (co_HOOK_CallLowLevelHooks(WH_MOUSE_LL, HC_ACTION, Msg->message, (LPARAM) &MouseHookData, TargetLevel))
         return FALSE;
   }

   Button = MsqMouseButtonOfMsg(Msg->message, Msg->wParam, &bDown);
   if (Button && bDown)
      gfMouseButtonsDown |= 1 << Button;
   else if (Button)
      gfMouseButtonsDown &= ~(1 << Button);

   /* The window message carries the time SendInput or mouse_event supplied too (GetMessageTime) */
   if (dwHookTime)
      Msg->time = dwHookTime;

   /* Get the desktop window: hardware input goes to the input desktop (read after the
      low-level hook, which can leave the USER lock; not kept across another wait) */
   pwndDesktop = UserGetDesktopWindow();
   if (!pwndDesktop) return TRUE;
//   pDesk = pwndDesktop->head.rpdesk;

   /* Check if the mouse is captured */
   Msg->hwnd = IntGetCaptureWindow();
   if (Msg->hwnd != NULL)
   {
       pwnd = UserGetWindowObject(Msg->hwnd);
   }
   else
   {
       pwnd = IntTopLevelWindowFromPoint(Msg->pt.x, Msg->pt.y);
       if (pwnd) Msg->hwnd = UserHMGetHandle(pwnd);
   }

   hdcScreen = IntGetScreenDC();
   CurInfo = IntGetSysCursorInfo();

   /* Check if we found a window */
   if (Msg->hwnd != NULL && pwnd != NULL)
   {
       pti = pwnd->head.pti;
       MessageQueue = pti->MessageQueue;

       if (MessageQueue->QF_flags & QF_INDESTROY)
       {
          ERR("Mouse is over a Window with a Dead Message Queue!\n");
          return TRUE;
       }

       /* Mouse input goes only to a window of the desktop that has the input (the capture is
          the one of its foreground queue, hit testing walks its windows) */
       if (pwnd->head.rpdesk != pwndDesktop->head.rpdesk)
       {
          WARN("Mouse message not posted: window %p is not on the input desktop\n", Msg->hwnd);
          return TRUE;
       }

       /* A queue that several threads share: the message is posted to the thread that owns it (ptiMouse), and the
          thread of the window the input is for is signalled as well, as the owner may wait with a mask without input
          and not look. That window is the capture window, else a child at the point */
       ptiWindow = pti;
       if (MessageQueue->cThreads > 1 && !IntGetCaptureWindow())
          ptiWindow = IntThreadOfWindowAtPoint(pwnd, Msg->pt.x, Msg->pt.y);
       if ( pti != MessageQueue->ptiMouse &&
            MessageQueue->cThreads > 1 )
       {
          // Set the send pti to the message queue mouse pti.
          pti = MessageQueue->ptiMouse;
       }

       if (Msg->message == WM_MOUSEMOVE)
       {
          /* Check if cursor should be visible */
           /* An animated cursor has its bitmaps in the frames; one without frames shows no pointer */
           PCURICON_OBJECT CursorFrame = MessageQueue->CursorObject;
           if (CursorFrame && (CursorFrame->CURSORF_flags & CURSORF_ACON))
               CursorFrame = IntGetAconFrame((PACON)CursorFrame, 0);

           if(hdcScreen &&
              CursorFrame &&
              MessageQueue->iCursorLevel >= 0)
           {
               /* Check if shape has changed */
               if(CurInfo->CurrentCursorObject != MessageQueue->CursorObject)
               {
                   /* Call GDI to set the new screen cursor. The caller stores the new position in gpsi->ptCursor
                    * only after this returns, so the pointer takes its new shape at the position of the message:
                    * at ptCursor it would be drawn where the cursor was, and stay there until the next move. */
                    GreSetPointerShape(hdcScreen,
                                       CursorFrame->hbmAlpha ?
                                           NULL : CursorFrame->hbmMask,
                                       CursorFrame->hbmAlpha ?
                                           CursorFrame->hbmAlpha : CursorFrame->hbmColor,
                                       CursorFrame->xHotspot,
                                       CursorFrame->yHotspot,
                                       Msg->pt.x,
                                       Msg->pt.y,
                                       CursorFrame->hbmAlpha ? SPS_ALPHA : 0);

               } else
                   GreMovePointer(hdcScreen, Msg->pt.x, Msg->pt.y);
           }
           /* Check if we have to hide cursor */
           else if (CurInfo->ShowingCursor >= 0)
               GreMovePointer(hdcScreen, -1, -1);

           /* Update global cursor info */
           CurInfo->ShowingCursor = MessageQueue->iCursorLevel;
           CurInfo->CurrentCursorObject = CursorFrame ? MessageQueue->CursorObject : NULL;
           gpqCursor = MessageQueue;

           /* Mouse move is a special case */
           if (!UserRawInputNoLegacy(pwnd->head.pti->ppi, RIM_TYPEMOUSE))
           {
              MessageQueue->QF_flags |= QF_MOUSEMOVED;
              gdwMouseMoveExtraInfo = dwExtraInfo;
              gdwMouseMoveTimeStamp = Msg->time;
              MsqWakeQueue(pti, QS_MOUSEMOVE, TRUE);
              if (ptiWindow != pti)
                 MsqWakeWindowThread(ptiWindow, QS_MOUSEMOVE);
           }
       }
       else if (UserRawInputNoLegacy(pwnd->head.pti->ppi, RIM_TYPEMOUSE))
       {
           /* The process gets raw input instead of mouse messages */
       }
       else
       {
           if (!IntGetCaptureWindow())
           {
             // ERR("ptiLastInput is set\n");
             // ptiLastInput = pti; // Once this is set during Reboot or Shutdown, this prevents the exit window having foreground.
             // Find all the Move Mouse calls and fix mouse set active focus issues......
           }

           // Post mouse move before posting mouse buttons, keep it in sync.
           if (pti->MessageQueue->QF_flags & QF_MOUSEMOVED)
           {
              IntCoalesceMouseMove(pti);
           }

           TRACE("Posting mouse message to hwnd=%p!\n", UserHMGetHandle(pwnd));
           MsqPostMessage(pti, Msg, TRUE, QS_MOUSEBUTTON, 0, dwExtraInfo);
           if (ptiWindow != pti)
              MsqWakeWindowThread(ptiWindow, QS_MOUSEBUTTON);
       }
   }
   else if (hdcScreen)
   {
       /* always show cursor on background; FIXME: set default pointer */
       GreMovePointer(hdcScreen, Msg->pt.x, Msg->pt.y);
       CurInfo->ShowingCursor = 0;
   }

   return TRUE;
}

PUSER_MESSAGE FASTCALL
MsqCreateMessage(LPMSG Msg)
{
   PUSER_MESSAGE Message;

   Message = ExAllocateFromPagedLookasideList(pgMessageLookasideList);
   if (!Message)
   {
      return NULL;
   }

   RtlZeroMemory(Message, sizeof(*Message));
   /* Field by field: the padding of the queued message stays zero */
   Message->Msg.hwnd = Msg->hwnd;
   Message->Msg.message = Msg->message;
   Message->Msg.wParam = Msg->wParam;
   Message->Msg.lParam = Msg->lParam;
   Message->Msg.time = Msg->time;
   Message->Msg.pt = Msg->pt;
   PostMsgCount++;
   return Message;
}

/* A posted DDE message carrying the data the post hook made for the receiving process (dde.c) */
static BOOLEAN
MsqHasDdeData(PUSER_MESSAGE Message)
{
   return Message->ExtraInfo && !Message->dwQEvent && (Message->QS_Flags & QS_POSTMESSAGE) &&
          Message->Msg.message >= WM_DDE_FIRST && Message->Msg.message <= WM_DDE_LAST;
}

/*
 * The first PM_NOREMOVE peek of a posted DDE message unpacks its data for this thread, so that every later look and
 * the removal see the same lParam. Before the unpack (which calls back with the lock released) the data leaves the
 * queued message: its ExtraInfo goes to DdeUnpacking, so that nothing in the queue frees or unpacks it meanwhile.
 * FALSE: no queued message of this thread carries that data.
 */
BOOLEAN FASTCALL
MsqDdeTakeData(PTHREADINFO pti, LONG_PTR ExtraInfo)
{
   PLIST_ENTRY Entry;

   for (Entry = pti->PostedMessagesListHead.Flink; Entry != &pti->PostedMessagesListHead; Entry = Entry->Flink)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      if (Message->ExtraInfo == ExtraInfo && MsqHasDdeData(Message))
      {
         Message->DdeUnpacking = ExtraInfo;
         Message->ExtraInfo = 0;
         return TRUE;
      }
   }
   return FALSE;
}

/* After the unpack: the message, if it is still queued, carries the unpacked lParam from now on */
VOID FASTCALL
MsqDdeSetUnpacked(PTHREADINFO pti, LONG_PTR Data, LPARAM lParam)
{
   PLIST_ENTRY Entry;

   for (Entry = pti->PostedMessagesListHead.Flink; Entry != &pti->PostedMessagesListHead; Entry = Entry->Flink)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      if (Message->DdeUnpacking == Data)
      {
         Message->Msg.lParam = lParam;
         Message->DdeUnpacking = 0;
         return;
      }
   }
}

/* After an unpack that failed: the message, if it is still queued, leaves the queue undelivered, as it does when the
   unpack fails at its removal */
VOID FASTCALL
MsqDdeDropUnpacking(PTHREADINFO pti, LONG_PTR Data)
{
   PLIST_ENTRY Entry;

   for (Entry = pti->PostedMessagesListHead.Flink; Entry != &pti->PostedMessagesListHead; Entry = Entry->Flink)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      if (Message->DdeUnpacking == Data)
      {
         DWORD QS_Flags = Message->QS_Flags;

         Message->DdeUnpacking = 0;
         MsqDestroyMessage(Message);
         ClearMsgBitsMask(pti, QS_Flags);
         return;
      }
   }
}

VOID FASTCALL
MsqDestroyMessage(PUSER_MESSAGE Message)
{
   TRACE("Post Destroy %d\n",PostMsgCount);
   if (Message->pti == NULL)
   {
      ERR("Double Free Message\n");
      return;
   }
   RemoveEntryList(&Message->ListEntry);
   if (Message->Counted)
   {
      ASSERT(Message->pti->cPostedMessages != 0);
      Message->pti->cPostedMessages--;
      Message->Counted = FALSE;
   }
   if (Message->CountedEvent)
   {
      ASSERT(Message->pti->cPostedEvents != 0);
      Message->pti->cPostedEvents--;
      Message->CountedEvent = FALSE;
   }
   Message->pti = NULL;

   /* A win event that was not delivered (its window was destroyed, its thread exits):
      the message still owns the event pack */
   if (Message->dwQEvent == POSTEVENT_NWE && Message->ExtraInfo)
   {
      IntFreeEventPack((PVOID)Message->ExtraInfo);
      Message->ExtraInfo = 0;
   }

   /* A DDE message that is not taken (its window was destroyed, its thread exits): its data goes with it */
   if (MsqHasDdeData(Message))
   {
      IntDdeFreePostData(Message->ExtraInfo);
      Message->ExtraInfo = 0;
   }

   ExFreeToPagedLookasideList(pgMessageLookasideList, Message);
   PostMsgCount--;
}

PUSER_SENT_MESSAGE FASTCALL
AllocateUserMessage(BOOL KEvent)
{
   PUSER_SENT_MESSAGE Message;

   if(!(Message = ExAllocateFromPagedLookasideList(pgSendMsgLookasideList)))
   {
       ERR("AllocateUserMessage(): Not enough memory to allocate a message\n");
       return NULL;
   }
   RtlZeroMemory(Message, sizeof(USER_SENT_MESSAGE));

   if (KEvent)
   {
      Message->pkCompletionEvent = &Message->CompletionEvent;

      KeInitializeEvent(Message->pkCompletionEvent, NotificationEvent, FALSE);
   }
   SendMsgCount++;
   TRACE("AUM pti %p msg %p\n",PsGetCurrentThreadWin32Thread(),Message);
   return Message;
}

VOID FASTCALL
FreeUserMessage(PUSER_SENT_MESSAGE Message)
{
   Message->pkCompletionEvent = NULL;

   /* A hook call that was never dispatched (timed out and withdrawn, receiver or sender
      died): nobody else frees its hook pack */
   if (Message->HookMessage == MSQ_ISHOOK && Message->Msg.lParam)
   {
      IntFreeHookPack((PVOID)Message->Msg.lParam);
      Message->Msg.lParam = 0;
   }
   else if (Message->HookMessage == MSQ_UNLOADHOOKMODULE && Message->Msg.lParam)
   {
      IntFreeHookModulePack((PVOID)Message->Msg.lParam);
      Message->Msg.lParam = 0;
   }

   /* Remove it from the list */
   RemoveEntryList(&Message->ListEntry);

   ExFreeToPagedLookasideList(pgSendMsgLookasideList, Message);
   SendMsgCount--;
}

VOID APIENTRY
MsqRemoveWindowMessagesFromQueue(PWND Window)
{
   PTHREADINFO pti;
   PUSER_SENT_MESSAGE SentMessage;
   PUSER_MESSAGE PostedMessage;
   PLIST_ENTRY CurrentEntry, ListHead;

   ASSERT(Window);

   pti = Window->head.pti;

   /* remove the posted messages for this window */
   CurrentEntry = pti->PostedMessagesListHead.Flink;
   ListHead = &pti->PostedMessagesListHead;
   while (CurrentEntry != ListHead)
   {
      PostedMessage = CONTAINING_RECORD(CurrentEntry, USER_MESSAGE, ListEntry);

      if (PostedMessage->Msg.hwnd == UserHMGetHandle(Window))
      {
         if (PostedMessage->Msg.message == WM_QUIT && pti->QuitPosted == 0)
         {
            pti->QuitPosted = 1;
            pti->exitCode = PostedMessage->Msg.wParam;
         }
         ClearMsgBitsMask(pti, PostedMessage->QS_Flags);
         MsqDestroyMessage(PostedMessage);
         CurrentEntry = pti->PostedMessagesListHead.Flink;
      }
      else
      {
         CurrentEntry = CurrentEntry->Flink;
      }
   }

   /* remove the sent messages for this window */
   CurrentEntry = pti->SentMessagesListHead.Flink;
   ListHead = &pti->SentMessagesListHead;
   while (CurrentEntry != ListHead)
   {
      SentMessage = CONTAINING_RECORD(CurrentEntry, USER_SENT_MESSAGE, ListEntry);

      if(SentMessage->Msg.hwnd == UserHMGetHandle(Window))
      {
         ERR("Remove Window Messages %p From Sent Queue\n",SentMessage);
#if 0 // Should mark these as invalid and allow the rest clean up, so far no harm by just commenting out. See CORE-9210.
         ClearMsgBitsMask(pti, SentMessage->QS_Flags);

         /* wake the sender's thread */
         if (SentMessage->pkCompletionEvent != NULL)
         {
            KeSetEvent(SentMessage->pkCompletionEvent, IO_NO_INCREMENT, FALSE);
         }

         if (SentMessage->HasPackedLParam)
         {
            if (SentMessage->Msg.lParam)
               ExFreePool((PVOID)SentMessage->Msg.lParam);
         }

         /* free the message */
         FreeUserMessage(SentMessage);

         CurrentEntry = pti->SentMessagesListHead.Flink;
#endif
         CurrentEntry = CurrentEntry->Flink;
      }
      else
      {
         CurrentEntry = CurrentEntry->Flink;
      }
   }
}

BOOL FASTCALL IntCopySentMessageLParam(UINT Msg, WPARAM wParam, LPARAM lParam, LPARAM *pCopy);
VOID FASTCALL IntReturnSentMessageLParam(UINT Msg, WPARAM wParam, LPARAM lParam, LPARAM Copy, BOOL SenderWaits);

BOOLEAN FASTCALL
co_MsqDispatchOneSentMessage(
    _In_ PTHREADINFO pti)
{
   PUSER_SENT_MESSAGE SaveMsg, Message;
   PLIST_ENTRY Entry;
   BOOL Ret;
   LRESULT Result = 0;

   ASSERT(pti == PsGetCurrentThreadWin32Thread());

   if (IsListEmpty(&pti->SentMessagesListHead))
   {
      return(FALSE);
   }

   /* remove it from the list of pending messages */
   Entry = RemoveHeadList(&pti->SentMessagesListHead);
   Message = CONTAINING_RECORD(Entry, USER_SENT_MESSAGE, ListEntry);

   // Signal this message is being processed.
   Message->flags |= SMF_RECEIVERBUSY|SMF_RECEIVEDMESSAGE;

   SaveMsg = pti->pusmCurrent;
   pti->pusmCurrent = Message;

   // Processing a message sent to it from another thread.
   if ( ( Message->ptiSender && pti != Message->ptiSender) ||
        ( Message->ptiCallBackSender && pti != Message->ptiCallBackSender ))
   {  // most likely, but, to be sure.
      pti->pcti->CTI_flags |= CTI_INSENDMESSAGE; // Let the user know...
   }

   /* Now insert it to the global list of messages that can be removed Justin Case there's Trouble */
   InsertTailList(&usmList, &Message->ListEntry);

   ClearMsgBitsMask(pti, Message->QS_Flags);

   if (Message->HookMessage == MSQ_ISHOOK)
   {  // Direct Hook Call processor
      LPARAM HookPack = Message->Msg.lParam;

      /* co_CallHook frees the hook pack: the message does not own it any more */
      Message->Msg.lParam = 0;
      Result = co_CallHook( Message->Msg.message,           // HookId
                            HandleToLong(Message->Msg.hwnd), // Code
                            Message->Msg.wParam,
                            HookPack);
   }
   else if (Message->HookMessage == MSQ_UNLOADHOOKMODULE)
   {
      PVOID Pack = (PVOID)Message->Msg.lParam;

      /* IntUnloadHookModule frees the pack: the message does not own it any more */
      Message->Msg.lParam = 0;
      Result = Pack ? IntUnloadHookModule(Pack) : 0;
   }
   else if(Message->HookMessage == MSQ_INJECTMODULE)
   {
       Result = IntLoadHookModule(Message->Msg.message,
                                  (HHOOK)Message->Msg.lParam,
                                  Message->Msg.wParam);
   }
   else if ((Message->CompletionCallback) &&
            (Message->ptiCallBackSender == pti))
   {   /* Call the callback routine */
      if (Message->QS_Flags & QS_SMRESULT)
      {
         /* The receiver is done with it and may exit while the callback runs (the USER lock
            is dropped): its thread cleanup frees every message on the trouble list that it
            received, and this thread would free the message a second time after the callback.
            From here on this thread is the one that holds it. */
         Message->ptiReceiver = pti;
         co_IntCallSentMessageCallback(Message->CompletionCallback,
                                       Message->Msg.hwnd,
                                       Message->Msg.message,
                                       Message->CompletionCallbackContext,
                                       Message->lResult);
         /* Set callback to NULL to prevent reentry */
         Message->CompletionCallback = NULL;
      }
      else
      {
         /* The message has not been processed yet, reinsert it. */
         RemoveEntryList(&Message->ListEntry);
         InsertTailList(&Message->ptiCallBackSender->SentMessagesListHead, &Message->ListEntry);
         // List is occupied need to set the bit.
         MsqWakeQueue(Message->ptiCallBackSender, QS_SENDMESSAGE, TRUE);
         ERR("Callback Message not processed yet. Requeuing the message\n"); //// <---- Need to see if this happens.
         Ret = FALSE;
         goto Exit;
      }
   }
   else
   {  /* Call the window procedure. */
      LPARAM lParamCopy = 0;
      USER_HELD_POOL_ENTRY HeldCopy;
      BOOL bHaveCopy = TRUE;
      USER_MSG_MARSHAL Marshal;
      ULONG SavedLastError = EngGetLastError();

      /* The sender can be gone when the procedure returns (it ended, or its timeout expired): the window
         procedure writes to a copy, which goes back only to a sender that still waits */
      if (Message->MarshalSize)
      {
         /* A control message from another process: always a copy of this thread's own, which the window
            procedure and the hooks see in full (USER_MSG_MARSHAL below). The sender's buffer lives only while
            the sender waits. */
         if (!(Message->flags & SMF_RECEIVERFREE))
            lParamCopy = (LPARAM)ExAllocatePoolWithTag(PagedPool, Message->MarshalSize, TAG_MSG);
         if (lParamCopy)
            RtlCopyMemory((PVOID)lParamCopy, (PVOID)Message->Msg.lParam, Message->MarshalSize);
         else
            bHaveCopy = FALSE;
      }
      else if (Message->ptiSender && Message->ptiSender != pti && !Message->HasPackedLParam &&
               !(Message->flags & SMF_RECEIVERFREE))
      {
         bHaveCopy = IntCopySentMessageLParam(Message->Msg.message, Message->Msg.wParam, Message->Msg.lParam,
                                              &lParamCopy);
      }

      /* The copy is as large as the sender asked for (WM_GETTEXT): held across the window procedure, so that
         the cleanup of this thread frees it when the thread ends inside the procedure */
      if (lParamCopy)
         UserHoldPoolCo((PVOID)lParamCopy, TAG_MSG, &HeldCopy);

      if (!bHaveCopy)
      {
         /* No copy (short of memory): the procedure would write into the sender's buffer, which may be
            gone by then. The message is not delivered; the sender gets 0. */
         ERR("No copy of the lParam of message 0x%x from another thread: not delivered\n", Message->Msg.message);
         Result = 0;
      }
      else if (Message->Msg.hwnd && !UserGetWindowObject(Message->Msg.hwnd))
      {
         /* The window was destroyed after the message was queued: the sender gets 0, and the last error of this
            thread stays as it was (Windows leaves it alone; the lookup above set ERROR_INVALID_WINDOW_HANDLE). A
            control message from another process too: its copy is released below like after a call */
         EngSetLastError(SavedLastError);
         Result = 0;
      }
      else if (Message->MarshalSize)
      {
         Marshal.pPrevious = pti->pMsgMarshal;
         Marshal.Msg = Message->Msg.message;
         Marshal.lParam = lParamCopy;
         Marshal.Size = Message->MarshalSize;
         Marshal.Write = Message->MarshalWrite;
         pti->pMsgMarshal = &Marshal;
         Result = co_IntSendMessage(Message->Msg.hwnd, Message->Msg.message, Message->Msg.wParam, lParamCopy);
         pti->pMsgMarshal = Marshal.pPrevious;
      }
      else
      {
         Result = co_IntSendMessage( Message->Msg.hwnd,
                                     Message->Msg.message,
                                     Message->Msg.wParam,
                                     lParamCopy ? lParamCopy : Message->Msg.lParam);
      }

      if (lParamCopy && Message->MarshalSize)
      {
         /* The sender's buffer is there while the sender waits: the sender copies it out to its caller */
         if (Message->MarshalWrite && !(Message->flags & (SMF_SENDERDIED | SMF_RECEIVERFREE)))
            RtlCopyMemory((PVOID)Message->Msg.lParam, (PVOID)lParamCopy, Message->MarshalSize);
         UserFreePoolCo(&HeldCopy);
      }
      else if (lParamCopy)
      {
         IntReturnSentMessageLParam(Message->Msg.message, Message->Msg.wParam, Message->Msg.lParam, lParamCopy,
                                    !(Message->flags & (SMF_SENDERDIED | SMF_RECEIVERFREE)));
         UserFreePoolCo(&HeldCopy);
      }
   }

   /* If the message is a callback, insert it in the callback senders MessageQueue */
   if (Message->CompletionCallback)
   {
      /* The callback sender can be torn down while we run the receiver's window
         procedure, because that callout drops the USER lock. Its THREADINFO and its
         wake event (pEventQueueServer) are then freed, so requeuing the result to it
         and waking it is a use-after-free (T131). SMF_SENDERDIED is raised by the
         sender's own teardown while this in-flight message sits on the trouble list;
         once it is set there is no live sender left to hand the result to. */
      if (Message->ptiCallBackSender && !(Message->flags & SMF_SENDERDIED))
      {
         Message->lResult = Result;
         Message->QS_Flags |= QS_SMRESULT;

         /* The callback gets no lParam: free the packed copy now, so that a result the sender has not read yet
            does not hold it (and does not count against records sent to the sender's thread) */
         if (Message->HasPackedLParam)
         {
            if (Message->Msg.lParam)
               ExFreePool((PVOID)Message->Msg.lParam);
            Message->Msg.lParam = 0;
            Message->HasPackedLParam = FALSE;
         }

         /* insert it in the callers message queue */
         RemoveEntryList(&Message->ListEntry);
         InsertTailList(&Message->ptiCallBackSender->SentMessagesListHead, &Message->ListEntry);
         MsqWakeQueue(Message->ptiCallBackSender, QS_SENDMESSAGE, TRUE);
      }
      else if (Message->flags & SMF_RECEIVERFREE)
      {
         /* No live sender to collect the result: drop the message here. */
         if (Message->HasPackedLParam && Message->Msg.lParam)
            ExFreePool((PVOID)Message->Msg.lParam);
         FreeUserMessage(Message);
      }
      Ret = TRUE;
      goto Exit;
   }

   // Retrieve the result from callback.
   if (Message->QS_Flags & QS_SMRESULT)
   {
      Result = Message->lResult;
   }

   /* Let the sender know the result. */
   Message->lResult = Result;

   if (Message->HasPackedLParam)
   {
      if (Message->Msg.lParam)
         ExFreePool((PVOID)Message->Msg.lParam);
   }

   // Clear busy signal.
   Message->flags &= ~SMF_RECEIVERBUSY;

   /* Notify the sender, with the boost of a window message wake */
   if (Message->pkCompletionEvent != NULL)
   {
      KeSetEvent(Message->pkCompletionEvent, MSQ_WAKE_INCREMENT, FALSE);
   }

   /* free the message */
   if (Message->flags & SMF_RECEIVERFREE)
   {
      TRACE("Receiver Freeing Message %p\n",Message);
      FreeUserMessage(Message);
   }

   Ret = TRUE;
Exit:
   /* do not hangup on the user if this is reentering */
   if (!SaveMsg) pti->pcti->CTI_flags &= ~CTI_INSENDMESSAGE;
   pti->pusmCurrent = SaveMsg;

   return Ret;
}

BOOL FASTCALL IntMsgLParamIsBufferPointer(UINT Msg, WPARAM wParam);

BOOL FASTCALL
co_MsqSendMessageAsync(PTHREADINFO ptiReceiver,
                       HWND hwnd,
                       UINT Msg,
                       WPARAM wParam,
                       LPARAM lParam,
                       SENDASYNCPROC CompletionCallback,
                       ULONG_PTR CompletionCallbackContext,
                       BOOL HasPackedLParam,
                       INT HookMessage)
{
    PTHREADINFO ptiSender;
    PUSER_SENT_MESSAGE Message;

    if(!(Message = AllocateUserMessage(FALSE)))
    {
        ERR("MsqSendMessageAsync(): Not enough memory to allocate a message\n");
        return FALSE;
    }

    ptiSender = PsGetCurrentThreadWin32Thread();

    Message->Msg.hwnd = hwnd;
    Message->Msg.message = Msg;
    Message->Msg.wParam = wParam;
    Message->Msg.lParam = lParam;
    Message->pkCompletionEvent = NULL; // No event needed.
    Message->ptiReceiver = ptiReceiver;
    Message->ptiCallBackSender = ptiSender;
    Message->CompletionCallback = CompletionCallback;
    Message->CompletionCallbackContext = CompletionCallbackContext;
    Message->HookMessage = HookMessage;
    Message->HasPackedLParam = HasPackedLParam;
    Message->QS_Flags = QS_SENDMESSAGE;
    Message->flags = SMF_RECEIVERFREE;

    InsertTailList(&ptiReceiver->SentMessagesListHead, &Message->ListEntry);
    MsqWakeQueue(ptiReceiver, QS_SENDMESSAGE, TRUE);

    return TRUE;
}

/* Take a queued sent message back from its receiver: nobody may dispatch it or complete it */
static VOID
MsqUnqueueSentMessage(
    _In_ PTHREADINFO ptirec,
    _In_ PUSER_SENT_MESSAGE Message)
{
   Message->pkCompletionEvent = NULL;
   RemoveEntryList(&Message->ListEntry);
   ClearMsgBitsMask(ptirec, Message->QS_Flags);
   InsertTailList(&usmList, &Message->ListEntry);
}

/* Returns TRUE when the message was still queued: then nothing but the trouble list holds it */
static BOOLEAN
MsqWithdrawSentMessage(
    _In_ PTHREADINFO ptirec,
    _In_ PUSER_SENT_MESSAGE Message)
{
   PLIST_ENTRY Entry;

   for (Entry = ptirec->SentMessagesListHead.Flink;
        Entry != &ptirec->SentMessagesListHead;
        Entry = Entry->Flink)
   {
      if (CONTAINING_RECORD(Entry, USER_SENT_MESSAGE, ListEntry) == Message)
      {
         MsqUnqueueSentMessage(ptirec, Message);
         return TRUE;
      }
   }
   return FALSE;
}

/* A terminated thread can leave its message queued on a receiver without ever returning to
   co_MsqSendMessage, for instance when the termination lands inside a window procedure it
   called while it waited. The message's lParam can point into the dead thread's stack. */
VOID FASTCALL
MsqWithdrawSentMessagesOf(
    _In_ PTHREADINFO ptiSender)
{
   PPROCESSINFO ppi;
   PTHREADINFO pti;
   PLIST_ENTRY Entry, Next;
   PUSER_SENT_MESSAGE Message;

   for (ppi = gppiList; ppi; ppi = ppi->ppiNext)
   {
      for (pti = ppi->ptiList; pti; pti = pti->ptiSibling)
      {
         for (Entry = pti->SentMessagesListHead.Flink;
              Entry != &pti->SentMessagesListHead;
              Entry = Next)
         {
            Next = Entry->Flink;
            Message = CONTAINING_RECORD(Entry, USER_SENT_MESSAGE, ListEntry);
            /* T131 withdrew every message whose ptiCallBackSender was the dying thread,
               but SendMessageCallback and SendNotifyMessage share ptiCallBackSender and
               differ only in CompletionCallback. The UAF is dispatch-side and callback-only:
               co_MsqDispatchOneSentMessage requeues the result to ptiCallBackSender and wakes
               it ONLY under "if (Message->CompletionCallback)", so a genuine callback left on
               the receiver would touch the freed sender THREADINFO / wake event. A pure notify
               (CompletionCallback == NULL) has no result to hand back, no wake, and never
               dereferences ptiCallBackSender on dispatch, so it must stay queued and be
               delivered to the receiver even after its sender exits (T144). Withdraw a
               synchronous sender's message (ptiSender match) and a genuine callback message
               whose callback sender is dying; leave a pure notify for the receiver. */
            if (Message->ptiSender == ptiSender ||
                (Message->ptiCallBackSender == ptiSender &&
                 Message->CompletionCallback != NULL))
            {
               MsqUnqueueSentMessage(pti, Message);
               Message->flags |= SMF_SENDERDIED;

               if (Message->ptiSender == NULL)
               {
                  /* A withdrawn genuine callback message (no ptiSender, no completion event)
                     is now on no thread list and not in flight, and its only owner is the
                     dying sender. Neither the receiver cleanup nor the sender cleanup branches
                     free it (RECEIVERFREE is set from birth), so free it and its packed lParam
                     here instead of leaking it on the trouble list (P2-2). */
                  if (Message->HasPackedLParam && Message->Msg.lParam)
                     ExFreePool((PVOID)Message->Msg.lParam);
                  FreeUserMessage(Message);
               }
            }
         }
      }
   }

   /* A message of this thread that a receiver processes right now (on the trouble list) keeps its lParam
      pointing into this thread's stack, which goes when the thread is reaped, before the cleanup of the
      THREADINFO marks the message. Mark it now: the receiver then writes nothing back (the cleanup of the
      THREADINFO still decides who frees the message). */
   for (Entry = usmList.Flink; Entry != &usmList; Entry = Entry->Flink)
   {
      Message = CONTAINING_RECORD(Entry, USER_SENT_MESSAGE, ListEntry);
      if (Message->ptiSender == ptiSender)
         Message->flags |= SMF_SENDERDIED;
   }
}

NTSTATUS FASTCALL
co_MsqSendMessage(PTHREADINFO ptirec,
                  HWND Wnd,
                  UINT Msg,
                  WPARAM wParam,
                  LPARAM lParam,
                  UINT uTimeout,
                  BOOL Block,
                  INT HookMessage,
                  ULONG_PTR *uResult)
{
   PTHREADINFO pti;
   PUSER_SENT_MESSAGE SaveMsg, Message;
   NTSTATUS WaitStatus;
   LARGE_INTEGER Timeout;
   PWND pWnd;
   BOOLEAN SwapStateEnabled;
   ULONGLONG Deadline;
   LRESULT Result = 0;   //// Result could be trashed. ////

   pti = PsGetCurrentThreadWin32Thread();
   ASSERT(pti != ptirec);
   ASSERT(ptirec->pcti); // Send must have a client side to receive it!!!!

   /* Don't send from or to a dying thread */
   if (pti->TIF_flags & TIF_INCLEANUP || ptirec->TIF_flags & TIF_INCLEANUP)
   {
       // Unless we are dying and need to tell our parents.
       // Not a hook call: the caller frees its hook pack when this fails.
       if (pti->TIF_flags & TIF_INCLEANUP && !(ptirec->TIF_flags & TIF_INCLEANUP) &&
           HookMessage != MSQ_ISHOOK && !IntMsgLParamIsBufferPointer(Msg, wParam))
       {
           /* (a message whose lParam points into the dying sender's memory is dropped: the receiver would
              read it after it is freed) */
           // Parent notify is the big one. Fire and forget!
           TRACE("Send message from dying thread %u\n", Msg);
           co_MsqSendMessageAsync(ptirec, Wnd, Msg, wParam, lParam, NULL, 0, FALSE, HookMessage);
       }
       if (uResult) *uResult = -1;
       TRACE("MsqSM: Msg %u Current pti %lu or Rec pti %lu\n", Msg, pti->TIF_flags & TIF_INCLEANUP, ptirec->TIF_flags & TIF_INCLEANUP);
       return STATUS_UNSUCCESSFUL;
   }

   if (IsThreadSuspended(ptirec))
   {
      ERR("Sending to Suspended Thread Msg %lx\n",Msg);
      if (uResult) *uResult = -1;
      return STATUS_UNSUCCESSFUL;
   }

   // Should we do the same for No Wait?
   if ( HookMessage == MSQ_NORMAL )
   {
      pWnd = ValidateHwndNoErr(Wnd);

      // These can not cross International Border lines!
      if ( pti->ppi != ptirec->ppi && pWnd )
      {
         switch(Msg)
         {
             // Handle the special case when working with password transfers across bordering processes.
             case EM_GETLINE:
             case EM_SETPASSWORDCHAR:
             case WM_GETTEXT:
                // Look for edit controls setup for passwords.
                if ( gpsi->atomSysClass[ICLS_EDIT] == pWnd->pcls->atomClassName && // Use atomNVClassName.
                     pWnd->style & ES_PASSWORD )
                {
                   if (uResult) *uResult = -1;
                   ERR("Running across the border without a passport!\n");
                   EngSetLastError(ERROR_ACCESS_DENIED);
                   return STATUS_UNSUCCESSFUL;
                }
                break;
             case WM_NOTIFY:
                if (uResult) *uResult = -1;
                ERR("Running across the border without a passport!\n");
                return STATUS_UNSUCCESSFUL;
         }
      }

      // These can not cross State lines!
      if ( Msg == WM_CREATE || Msg == WM_NCCREATE )
      {
         if (uResult) *uResult = -1;
         ERR("Can not tell the other State we have Create!\n");
         return STATUS_UNSUCCESSFUL;
      }
   }

   if(!(Message = AllocateUserMessage(TRUE)))
   {
      ERR("MsqSendMessage(): Not enough memory to allocate a message\n");
      if (uResult) *uResult = -1;
      return STATUS_INSUFFICIENT_RESOURCES;
   }

   Timeout.QuadPart = Int32x32To64(-10000,uTimeout); // Pass SMTO test with a TO of 0x80000000.
   TRACE("Timeout val %lld\n",Timeout.QuadPart);

   Message->Msg.hwnd = Wnd;
   Message->Msg.message = Msg;
   Message->Msg.wParam = wParam;
   Message->Msg.lParam = lParam;
   Message->ptiReceiver = ptirec;
   Message->ptiSender = pti;
   Message->HookMessage = HookMessage;
   Message->QS_Flags = QS_SENDMESSAGE;
   /* A control message with a kernel copy of the sender's memory (another process): the receiver copies it */
   if (HookMessage == MSQ_NORMAL)
      Message->MarshalSize = IntMsgMarshalSize(Msg, lParam, &Message->MarshalWrite);

   SaveMsg = pti->pusmSent;
   pti->pusmSent = Message;

   /* Queue it in the destination's message queue */
   InsertTailList(&ptirec->SentMessagesListHead, &Message->ListEntry);

   MsqWakeQueue(ptirec, QS_SENDMESSAGE, TRUE);

   // First time in, turn off swapping of the stack.
   if (pti->cEnterCount == 0)
   {
      SwapStateEnabled = KeSetKernelStackSwapEnable(FALSE);
   }
   pti->cEnterCount++;

   if (Block)
   {
      PVOID WaitObjects[2];

      WaitObjects[0] = Message->pkCompletionEvent; // Wait 0
      WaitObjects[1] = ptirec->pEThread;           // Wait 1

      UserLeaveCo();

      WaitStatus = KeWaitForMultipleObjects( 2,
                                             WaitObjects,
                                             WaitAny,
                                             UserRequest,
                                             UserMode,
                                             FALSE,
                                            (uTimeout ? &Timeout : NULL),
                                             NULL );

      UserEnterCo();

      if (WaitStatus == STATUS_TIMEOUT)
      {
         /* If the message has not yet dispatched, make sure it can't pass a result
            and it must not set the completion event anymore */
         if (MsqWithdrawSentMessage(ptirec, Message))
         {
            /* Nobody can reach it any more: do not leave it to the receiver's cleanup */
            FreeUserMessage(Message);
            Message = NULL;
         }

         ERR("MsqSendMessage (blocked) timed out 1 Status %lx\n", WaitStatus);
      }
      // Receiving thread passed on and left us hanging with issues still pending.
      else if (WaitStatus == STATUS_WAIT_1)
      {
         ERR("Bk Receiving Thread woken up dead!\n");
         Message->flags |= SMF_RECEIVERDIED;
      }

      while (co_MsqDispatchOneSentMessage(pti))
         ;
   }
   else
   {
      PVOID WaitObjects[3];

      WaitObjects[0] = Message->pkCompletionEvent; // Wait 0
      WaitObjects[1] = pti->pEventQueueServer;     // Wait 1
      WaitObjects[2] = ptirec->pEThread;           // Wait 2

      /* The timeout covers the whole call. The queue event wakes this thread for any
         message (a timer, a posted message), not only for a sent one: a fresh relative
         timeout on every wake never expired for a sender that gets such wakes more often
         than its timeout, and the call waited for as long as the receiver hung. A timeout
         of 0x80000000 or more keeps the single value computed above, as before. */
      Deadline = KeQueryInterruptTime() + (ULONGLONG)uTimeout * 10000;
      do
      {
         if ((LONG)uTimeout > 0)
         {
            ULONGLONG Now = KeQueryInterruptTime();
            Timeout.QuadPart = (Now < Deadline) ? -(LONGLONG)(Deadline - Now) : 0;
         }

         UserLeaveCo();

         WaitStatus = KeWaitForMultipleObjects( 3,
                                                WaitObjects,
                                                WaitAny,
                                                UserRequest,
                                                UserMode,
                                                FALSE,
                                               (uTimeout ? &Timeout : NULL),
                                                NULL);

         UserEnterCo();

         /* Woken by the queue event after the deadline: the call has timed out (the
            completion event, index 0, takes precedence in the wait) */
         if (WaitStatus == STATUS_WAIT_1 && (LONG)uTimeout > 0 && KeQueryInterruptTime() >= Deadline)
            WaitStatus = STATUS_TIMEOUT;

         if (WaitStatus == STATUS_TIMEOUT)
         {
            /* If the message has not yet been dispatched, make sure it can't pass a result
               and it must not set the completion event anymore */
            if (MsqWithdrawSentMessage(ptirec, Message))
            {
               FreeUserMessage(Message);
               Message = NULL;
            }

            WARN("MsqSendMessage timed out 2 Status %lx\n", WaitStatus);
            break;
         }
         // Receiving thread passed on and left us hanging with issues still pending.
         else if (WaitStatus == STATUS_WAIT_2)
         {
            ERR("NB Receiving Thread woken up dead!\n");
            Message->flags |= SMF_RECEIVERDIED;
            break;
         }

         if (WaitStatus == STATUS_USER_APC) break;

         while (co_MsqDispatchOneSentMessage(pti))
            ;
      } while (WaitStatus == STATUS_WAIT_1);
   }

   // Count is nil, restore swapping of the stack.
   if (--pti->cEnterCount == 0 )
   {
      KeSetKernelStackSwapEnable(SwapStateEnabled);
   }

   // Handle User APC
   if (WaitStatus == STATUS_USER_APC)
   {
     // The current thread is dying!
     TRACE("User APC\n");

     // The Message will be on the Trouble list until Thread cleanup. An undispatched
     // message must leave the receiver's list: its lParam can point into this thread's stack.
     MsqWithdrawSentMessage(ptirec, Message);
     Message->flags |= SMF_SENDERDIED;

     co_IntDeliverUserAPC();
     ERR("User APC Returned\n"); // Should not see this message.
   }

   // Force this thread to wake up for the next go around.
   KeSetEvent(pti->pEventQueueServer, IO_NO_INCREMENT, FALSE);

   // A message withdrawn on timeout is already freed.
   if (Message)
   {
      Result = Message->lResult;

      // Determine whether this message is being processed or not.
      if ((Message->flags & (SMF_RECEIVERBUSY|SMF_RECEIVEDMESSAGE)) != SMF_RECEIVEDMESSAGE)
      {
         Message->flags |= SMF_RECEIVERFREE;
      }

      if (!(Message->flags & SMF_RECEIVERFREE))
      {
         TRACE("Sender Freeing Message %p ptirec %p bit %d list empty %d\n",Message,ptirec,!!(ptirec->pcti->fsChangeBits & QS_SENDMESSAGE),IsListEmpty(&ptirec->SentMessagesListHead));
         // Make it to this point, the message was received.
         FreeUserMessage(Message);
      }
   }

   pti->pusmSent = SaveMsg;

   TRACE("MSM Allocation Count %d Status %lx Result %d\n",SendMsgCount,WaitStatus,Result);

   if (WaitStatus != STATUS_TIMEOUT)
   {
      if (uResult)
      {
         *uResult = (STATUS_WAIT_0 == WaitStatus ? Result : 0);
      }
   }

   return WaitStatus;
}

BOOL FASTCALL
MsqPostMessage(PTHREADINFO pti,
               MSG* Msg,
               BOOLEAN HardwareMessage,
               DWORD MessageBits,
               DWORD dwQEvent,
               LONG_PTR ExtraInfo)
{
   PUSER_MESSAGE Message;
   PUSER_MESSAGE_QUEUE MessageQueue;

   MessageQueue = pti->MessageQueue;

   if ((pti->TIF_flags & TIF_INCLEANUP) || (MessageQueue->QF_flags & QF_INDESTROY))
   {
      ERR("Post Msg; Thread or Q is Dead!\n");
      return FALSE;
   }

   /*
    * A thread whose queue holds the limit of posted messages gets no more (PostMessage fails with
    * ERROR_NOT_ENOUGH_QUOTA, as measured on Windows Server 2022: 10000 messages, then the call fails
    * for both PostThreadMessage and PostMessage). Without it a thread that does not read its queue
    * (or reads it slower than the others post, as a shell does with shell hook messages) takes
    * paged pool without bound. The events of the system (activation, win events) are not counted.
    */
   if (!HardwareMessage && dwQEvent == 0 && pti->cPostedMessages >= gUserPostMessageLimit)
   {
      EngSetLastError(ERROR_NOT_ENOUGH_QUOTA);
      return FALSE;
   }

   /*
    * The out-of-context win events waiting for a hook thread have a limit of their own, the same number (measured on
    * Windows 10: a hook thread that does not read its queue holds 10000 of them, for all of its hooks together; later
    * ones are not queued, the first ones are delivered in order once it reads its queue, and posted messages are not
    * counted against it nor it against them). The caller sets the last error (NtUserNotifyWinEvent).
    */
   if (!HardwareMessage && dwQEvent == POSTEVENT_NWE && pti->cPostedEvents >= gUserPostMessageLimit)
   {
      return FALSE;
   }

   Message = MsqCreateMessage(Msg);
   if (!Message)
      return FALSE;

   if (Msg->message == WM_HOTKEY)
      MessageBits |= QS_HOTKEY;

   Message->dwQEvent = dwQEvent;
   Message->ExtraInfo = ExtraInfo;
   Message->QS_Flags = MessageBits;
   Message->pti = pti;

   if (!HardwareMessage)
   {
       InsertTailList(&pti->PostedMessagesListHead, &Message->ListEntry);
       if (dwQEvent == 0)
       {
          Message->Counted = TRUE;
          pti->cPostedMessages++;
       }
       else if (dwQEvent == POSTEVENT_NWE)
       {
          Message->CountedEvent = TRUE;
          pti->cPostedEvents++;
       }
   }
   else
   {
       InsertTailList(&MessageQueue->HardwareMessagesListHead, &Message->ListEntry);
   }

   /* A posted message is one for QS_ALLPOSTMESSAGE too: a wait that asks for that bit alone, as COM's modal
      loop does, ends for it */
   MsqWakeQueue(pti, MessageBits | ((MessageBits & QS_POSTMESSAGE) ? QS_ALLPOSTMESSAGE : 0), TRUE);
   TRACE("Post Message %d\n", PostMsgCount);
   return TRUE;
}

VOID FASTCALL
MsqPostQuitMessage(PTHREADINFO pti, ULONG ExitCode)
{
   BOOL WasPosted = pti->QuitPosted;

   pti->QuitPosted = TRUE;
   pti->exitCode = ExitCode;
   /* The flag holds one count; a repeated quit adds none but still refreshes the bits and signals */
   if (!WasPosted)
   {
      MsqWakeQueue(pti, QS_POSTMESSAGE|QS_ALLPOSTMESSAGE, TRUE);
   }
   else
   {
      pti->pcti->fsWakeBits |= QS_POSTMESSAGE|QS_ALLPOSTMESSAGE;
      pti->pcti->fsChangeBits |= QS_POSTMESSAGE|QS_ALLPOSTMESSAGE;
      KeSetEvent(pti->pEventQueueServer, IO_NO_INCREMENT, FALSE);
   }
}

/***********************************************************************
 *           MsqSendParentNotify
 *
 * Send a WM_PARENTNOTIFY to all ancestors of the given window, unless
 * the window has the WS_EX_NOPARENTNOTIFY style.
 */
static void MsqSendParentNotifyWalk( PWND pwnd, PWND pwndDesktop, WORD event, WORD idChild, POINT pt )
{
    PWND pwndParent;
    USER_REFERENCE_ENTRY Ref;

    if (!(pwnd->style & WS_CHILD)) return;
    if (pwnd->ExStyle & WS_EX_NOPARENTNOTIFY) return;
    if (!(pwndParent = IntGetParent(pwnd))) return;
    if (pwndParent == pwndDesktop) return;
    pt.x += pwnd->rcClient.left - pwndParent->rcClient.left;
    pt.y += pwnd->rcClient.top - pwndParent->rcClient.top;

    /* The parent is held across its own notification and the walk above it: the window procedures that run can
       destroy it, its parents, or the window the walk came from */
    UserRefObjectCo(pwndParent, &Ref);
    co_IntSendMessage( UserHMGetHandle(pwndParent), WM_PARENTNOTIFY,
                  MAKEWPARAM( event, idChild ), MAKELPARAM( pt.x, pt.y ) );

    /* Go on only if the parent and the window below it are still there and still related as they were */
    if (!(pwndParent->state & WNDS_DESTROYED) &&
        !(pwnd->state & WNDS_DESTROYED) &&
        IntGetParent(pwnd) == pwndParent)
    {
        MsqSendParentNotifyWalk( pwndParent, pwndDesktop, event, idChild, pt );
    }
    UserDerefObjectCo(pwndParent);
}

/* pwnd is held by the caller */
static void MsqSendParentNotify( PWND pwnd, WORD event, WORD idChild, POINT pt )
{
    /* The desktop window of pwnd's own desktop (the input desktop can change while
       WM_PARENTNOTIFY is sent below; only compared after that) */
    PWND pwndDesktop = co_GetDesktopWindow(pwnd);

    if (!pwndDesktop) return;

    /* pt has to be in the client coordinates of the parent window */
    pt.x += pwndDesktop->rcClient.left - pwnd->rcClient.left;
    pt.y += pwndDesktop->rcClient.top - pwnd->rcClient.top;

    MsqSendParentNotifyWalk( pwnd, pwndDesktop, event, idChild, pt );
}

VOID
FASTCALL
IntTrackMouseMove(PWND pwndTrack, PDESKTOP pDesk, PMSG msg, USHORT hittest)
{
//   PWND pwndTrack = IntChildrenWindowFromPoint(pwndMsg, msg->pt.x, msg->pt.y);
//   hittest = (USHORT)GetNCHitEx(pwndTrack, msg->pt); /// @todo WTF is this???

   if ( pDesk->spwndTrack != pwndTrack || // Change with tracking window or
        msg->message != WM_MOUSEMOVE   || // Mouse click changes or
        pDesk->htEx != hittest)           // Change in current hit test states.
   {
      TRACE("ITMM: Track Mouse Move!\n");

      /* Handle only the changing window track and mouse move across a border. */
      if ( pDesk->spwndTrack != pwndTrack ||
          (pDesk->htEx == HTCLIENT) ^ (hittest == HTCLIENT) )
      {
         TRACE("ITMM: Another Wnd %d or Across Border %d\n",
              pDesk->spwndTrack != pwndTrack,(pDesk->htEx == HTCLIENT) ^ (hittest == HTCLIENT));

         if ( pDesk->dwDTFlags & DF_TME_LEAVE )
            UserPostMessage( UserHMGetHandle(pDesk->spwndTrack),
                            (pDesk->htEx != HTCLIENT) ? WM_NCMOUSELEAVE : WM_MOUSELEAVE,
                             0, 0);

         if ( pDesk->dwDTFlags & DF_TME_HOVER )
            IntKillTimer(pDesk->spwndTrack, ID_EVENT_SYSTIMER_MOUSEHOVER, TRUE);

         /* Clear the flags to sign a change. */
         pDesk->dwDTFlags &= ~(DF_TME_LEAVE|DF_TME_HOVER);
      }
      /* Set the Track window and hit test. */
      pDesk->spwndTrack = pwndTrack;
      pDesk->htEx = hittest;
   }

   /* Reset, Same Track window, Hover set and Mouse Clicks or Clobbered Hover box. */
   if ( pDesk->spwndTrack == pwndTrack &&
       ( msg->message != WM_MOUSEMOVE || !RECTL_bPointInRect(&pDesk->rcMouseHover, msg->pt.x, msg->pt.y)) &&
        pDesk->dwDTFlags & DF_TME_HOVER )
   {
      TRACE("ITMM: Reset Hover points!\n");
      // Restart timer for the hover period.
      IntSetTimer(pDesk->spwndTrack, ID_EVENT_SYSTIMER_MOUSEHOVER, pDesk->dwMouseHoverTime, SystemTimerProc, TMRF_SYSTEM);
      // Reset desktop mouse hover from the system default hover rectangle.
      RECTL_vSetRect(&pDesk->rcMouseHover,
                      msg->pt.x - gspv.iMouseHoverWidth  / 2,
                      msg->pt.y - gspv.iMouseHoverHeight / 2,
                      msg->pt.x + gspv.iMouseHoverWidth  / 2,
                      msg->pt.y + gspv.iMouseHoverHeight / 2);
   }
}

BOOL co_IntProcessMouseMessage(MSG* msg, BOOL* RemoveMessages, BOOL* NotForUs, LONG_PTR ExtraInfo, UINT first, UINT last)
{
    MSG clk_msg;
    MSG msgInput = *msg; /* as it was queued: wParam of msg becomes the hit test in the non-client area */
    POINT pt;
    UINT message;
    USHORT hittest;
    EVENTMSG event;
    MOUSEHOOKSTRUCTEX hook;
    BOOL eatMsg = FALSE, bRet;
    USER_REFERENCE_ENTRY RefMsg;

    PWND pwndMsg, pwndDesktop;
    PUSER_MESSAGE_QUEUE MessageQueue;
    PTHREADINFO pti;
    PSYSTEM_CURSORINFO CurInfo;
    PDESKTOP pDesk;

    pti = PsGetCurrentThreadWin32Thread();
    /* The desktop of the thread that processes the message, which holds a reference on it:
       pDesk is used across messages sent below (WM_MOUSELEAVE, WM_SETCURSOR, hooks), while
       the input desktop can be switched away from and closed */
    pwndDesktop = UserGetThreadDesktopWindow();
    if (pwndDesktop == NULL)
    {
        ERR("No desktop window!\n");
        return FALSE;
    }

    MessageQueue = pti->MessageQueue;
    CurInfo = IntGetSysCursorInfo();
    pwndMsg = ValidateHwndNoErr(msg->hwnd);
    clk_msg = MessageQueue->msgDblClk;
    pDesk = pwndDesktop->head.rpdesk;

    /* find the window to dispatch this mouse message to */
    if (MessageQueue->spwndCapture)
    {
        hittest = HTCLIENT;
        pwndMsg = MessageQueue->spwndCapture;
    }
    else
    {
        /*
           Start with null window. See wine win.c:test_mouse_input:WM_COMMAND tests.
        */
        pwndMsg = co_WinPosWindowFromPoint( NULL, &msg->pt, &hittest, FALSE, TRUE);
    }

    TRACE("Got mouse message for %p, hittest: 0x%x\n", msg->hwnd, hittest);

    // Null window or not the same "Hardware" message queue.
    if (pwndMsg == NULL || pwndMsg->head.pti->MessageQueue != MessageQueue)
    {
        // Crossing a boundary, so set cursor. See default message queue cursor.
        IntSystemSetCursor(SYSTEMCUR(ARROW));
        /* Remove and ignore the message */
        if (*RemoveMessages) UpdateKeyStateFromMsg(MessageQueue, &msgInput);
        *RemoveMessages = TRUE;
        return FALSE;
    }

    // Check to see if this is attached,
    if ( pwndMsg->head.pti != pti &&  // window thread is not current,
         MessageQueue->cThreads > 1 ) // and is attached...
    {
        // This is not for us and we should leave so the other thread can check for messages!!!
        *NotForUs = TRUE;
        *RemoveMessages = FALSE;
        /* A thread that does not own the queue keeps no mouse wake bit when it has to leave a message: nothing would
           give it back. Both kinds: a move that this peek put into the queue can wait behind the button left here */
        if (pti != MessageQueue->ptiMouse)
        {
           MsqDropMouseBits(pti);
           if (msg->message == WM_MOUSEMOVE && pwndMsg->head.pti != MessageQueue->ptiMouse)
              MsqReleaseOwnerMove(MessageQueue, 1);
        }
        /* ... which sleeps, if nothing else wakes it: the message was posted to (and woke) another thread of the queue */
        MsqWakeHardwareTarget(pwndMsg->head.pti, msg->message == WM_MOUSEMOVE ? QS_MOUSEMOVE : QS_MOUSEBUTTON);
        return FALSE;
    }

    /* The window is used until the message is routed, across hooks and window procedures that can destroy it */
    UserRefObjectCo(pwndMsg, &RefMsg);

    if ( MessageQueue == gpqCursor ) // Cursor must use the same Queue!
    {
       IntTrackMouseMove(pwndMsg, pDesk, msg, hittest);
    }
    else
    {
       WARN("Not the same cursor!\n");
    }

    msg->hwnd = UserHMGetHandle(pwndMsg);

    pt = msg->pt;
    message = msg->message;

    /* Note: windows has no concept of a non-client wheel message */
    if (message != WM_MOUSEWHEEL && message != WM_MOUSEHWHEEL)
    {
        if (hittest != HTCLIENT)
        {
            message += WM_NCMOUSEMOVE - WM_MOUSEMOVE;
            msg->wParam = hittest; // Caution! This might break wParam check in DblClk.
        }
        else
        {
            /* coordinates don't get translated while tracking a menu */
            /* FIXME: should differentiate popups and top-level menus */
            if (!(MessageQueue->MenuOwner))
            {
                pt.x += pwndDesktop->rcClient.left - pwndMsg->rcClient.left;
                pt.y += pwndDesktop->rcClient.top - pwndMsg->rcClient.top;
            }
        }
    }
    msg->lParam = MAKELONG( pt.x, pt.y );

    /* translate double-clicks */

    if ((msg->message == WM_LBUTTONDOWN) ||
        (msg->message == WM_RBUTTONDOWN) ||
        (msg->message == WM_MBUTTONDOWN) ||
        (msg->message == WM_XBUTTONDOWN))
    {
        BOOL update = *RemoveMessages;

        /* translate double-clicks -
         * note that ...MOUSEMOVEs can slip in between
         * ...BUTTONDOWN and ...BUTTONDBLCLK messages */

        if ((MessageQueue->MenuOwner || MessageQueue->MoveSize) ||
            hittest != HTCLIENT ||
            (pwndMsg->pcls->style & CS_DBLCLKS))
        {
           if ((msg->message == clk_msg.message) &&
               (msg->hwnd == clk_msg.hwnd) &&
               // Only worry about XButton wParam.
               (msg->message != WM_XBUTTONDOWN || GET_XBUTTON_WPARAM(msg->wParam) == GET_XBUTTON_WPARAM(clk_msg.wParam)) &&
               ((msg->time - clk_msg.time) < (ULONG)gspv.iDblClickTime) &&
               (abs(msg->pt.x - clk_msg.pt.x) < UserGetSystemMetrics(SM_CXDOUBLECLK)/2) &&
               (abs(msg->pt.y - clk_msg.pt.y) < UserGetSystemMetrics(SM_CYDOUBLECLK)/2))
           {
               message += (WM_LBUTTONDBLCLK - WM_LBUTTONDOWN);
               if (update)
               {
                   MessageQueue->msgDblClk.message = 0;  /* clear the double-click conditions */
                   update = FALSE;
               }
           }
        }

        if (!((first ==  0 && last == 0) || (message >= first && message <= last)))
        {
            TRACE("Message out of range!!!\n");
            msg->message = message; /* the caller leaves it queued by this number */
            { bRet = FALSE; goto Exit; }
        }

        /* update static double-click conditions */
        if (update) MessageQueue->msgDblClk = *msg;
        if (*RemoveMessages) UpdateKeyStateFromMsg(MessageQueue, &msgInput);
    }
    else
    {
        if (!((first ==  0 && last == 0) || (message >= first && message <= last)))
        {
            TRACE("Message out of range!!!\n");
            msg->message = message; /* the caller leaves it queued by this number */
            { bRet = FALSE; goto Exit; }
        }

        if (*RemoveMessages) UpdateKeyStateFromMsg(MessageQueue, &msgInput);

        if (msg->message == WM_MOUSEMOVE)
            MsqDropButtonsReleasedElsewhere(MessageQueue);

        // Update mouse move down keys.
        if (message == WM_MOUSEMOVE)
        {
           msg->wParam = MsqGetDownKeyState(MessageQueue);
        }
    }

    if (gspv.bMouseClickLock)
    {
        BOOL IsClkLck = FALSE;

        if(msg->message == WM_LBUTTONUP)
        {
            IsClkLck = ((msg->time - CurInfo->ClickLockTime) >= gspv.dwMouseClickLockTime);
            if (IsClkLck && (!CurInfo->ClickLockActive))
            {
                CurInfo->ClickLockActive = TRUE;
            }
        }
        else if (msg->message == WM_LBUTTONDOWN)
        {
            if (CurInfo->ClickLockActive)
            {
                IsClkLck = TRUE;
                CurInfo->ClickLockActive = FALSE;
            }

            CurInfo->ClickLockTime = msg->time;
        }

        if(IsClkLck)
        {
            /* Remove and ignore the message */
            *RemoveMessages = TRUE;
            TRACE("Remove and ignore the message\n");
            { bRet = FALSE; goto Exit; }
        }
    }

    if (pti->TIF_flags & TIF_MSGPOSCHANGED)
    {
        pti->TIF_flags &= ~TIF_MSGPOSCHANGED;
        IntNotifyWinEvent(EVENT_OBJECT_LOCATIONCHANGE, NULL, OBJID_CURSOR, CHILDID_SELF, 0);
    }

    /* message is accepted now (but still get dropped) */

    event.message = msg->message;
    event.time    = msg->time;
    event.hwnd    = msg->hwnd;
    event.paramL  = msg->pt.x;
    event.paramH  = msg->pt.y;
    co_HOOK_CallHooks( WH_JOURNALRECORD, HC_ACTION, 0, (LPARAM)&event );

    if (pwndMsg->state & WNDS_DESTROYED)
    {
        /* destroyed by a hook or a window procedure: the message is for nobody */
        *RemoveMessages = TRUE;
        bRet = FALSE;
        goto Exit;
    }

    RtlZeroMemory(&hook, sizeof(hook));
    hook.MOUSEHOOKSTRUCT.pt           = msg->pt;
    hook.MOUSEHOOKSTRUCT.hwnd         = msg->hwnd;
    hook.MOUSEHOOKSTRUCT.wHitTestCode = hittest;
    hook.MOUSEHOOKSTRUCT.dwExtraInfo  = ExtraInfo;
    hook.mouseData    = 0;
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
    {
        /* A wheel is not tied to a window part */
        hook.MOUSEHOOKSTRUCT.wHitTestCode = 0;
        hook.mouseData = MAKELONG(0, GET_WHEEL_DELTA_WPARAM(msg->wParam));
    }
    else if (message == WM_XBUTTONDOWN || message == WM_XBUTTONUP || message == WM_XBUTTONDBLCLK ||
             message == WM_NCXBUTTONDOWN || message == WM_NCXBUTTONUP || message == WM_NCXBUTTONDBLCLK)
    {
        hook.mouseData = MAKELONG(0, GET_XBUTTON_WPARAM(msg->wParam));
    }
    if (co_HOOK_CallHooks( WH_MOUSE, *RemoveMessages ? HC_ACTION : HC_NOREMOVE,
                        message, (LPARAM)&hook ))
    {
        hook.MOUSEHOOKSTRUCT.pt           = msg->pt;
        hook.MOUSEHOOKSTRUCT.hwnd         = msg->hwnd;
        hook.MOUSEHOOKSTRUCT.wHitTestCode = hittest;
        hook.MOUSEHOOKSTRUCT.dwExtraInfo  = ExtraInfo;
        co_HOOK_CallHooks( WH_CBT, HCBT_CLICKSKIPPED, message, (LPARAM)&hook );

        ERR("WH_MOUSE dropped mouse message!\n");

        /* Remove and skip message */
        *RemoveMessages = TRUE;
        { bRet = FALSE; goto Exit; }
    }

    if (pwndMsg->state & WNDS_DESTROYED)
    {
        /* destroyed by a hook or a window procedure: the message is for nobody */
        *RemoveMessages = TRUE;
        bRet = FALSE;
        goto Exit;
    }

    if ((hittest == (USHORT)HTERROR) || (hittest == (USHORT)HTNOWHERE))
    {
        co_IntSendMessage( msg->hwnd, WM_SETCURSOR, (WPARAM)msg->hwnd, MAKELONG( hittest, msg->message ));

        /* Remove and skip message */
        *RemoveMessages = TRUE;
        { bRet = FALSE; goto Exit; }
    }

    if ((*RemoveMessages == FALSE) || MessageQueue->spwndCapture)
    {
        /* Accept the message */
        msg->message = message;
        { bRet = TRUE; goto Exit; }
    }

    if ((msg->message == WM_LBUTTONDOWN) ||
        (msg->message == WM_RBUTTONDOWN) ||
        (msg->message == WM_MBUTTONDOWN) ||
        (msg->message == WM_XBUTTONDOWN))
    {
        /* Send the WM_PARENTNOTIFY,
         * note that even for double/nonclient clicks
         * notification message is still WM_L/M/RBUTTONDOWN.
         */
        MsqSendParentNotify(pwndMsg, msg->message, 0, msg->pt );
        if (pwndMsg->state & WNDS_DESTROYED)
        {
            *RemoveMessages = TRUE;
            bRet = FALSE;
            goto Exit;
        }

        /* Activate the window if needed */

        if (pwndMsg != MessageQueue->spwndActive)
        {
            PWND pwndTop = pwndMsg;
            pwndTop = IntGetNonChildAncestor(pwndTop);

            /* NULL when the top-level window was destroyed (a child of another process that outlived
               its parent, with the capture) */
            TRACE("Mouse pti %p pwndMsg pti %p pwndTop pti %p\n",MessageQueue->ptiMouse,pwndMsg->head.pti,pwndTop ? pwndTop->head.pti : NULL);

            if (pwndTop && pwndTop != pwndDesktop)
            {
                USER_REFERENCE_ENTRY RefTop;
                LONG ret;

                /* held across the window procedure that answers WM_MOUSEACTIVATE and the activation */
                UserRefObjectCo(pwndTop, &RefTop);
                ret = co_IntSendMessage( msg->hwnd,
                                         WM_MOUSEACTIVATE,
                                         (WPARAM)UserHMGetHandle(pwndTop),
                                         MAKELONG( hittest, msg->message));
                if ((pwndMsg->state & WNDS_DESTROYED) || (pwndTop->state & WNDS_DESTROYED))
                {
                    /* the window or its top-level window is gone: nothing to activate, the click is for nobody */
                    UserDerefObjectCo(pwndTop);
                    *RemoveMessages = TRUE;
                    bRet = FALSE;
                    goto Exit;
                }
                switch(ret)
                {
                case MA_NOACTIVATEANDEAT:
                    eatMsg = TRUE;
                    /* fall through */
                case MA_NOACTIVATE:
                    break;
                case MA_ACTIVATEANDEAT:
                    eatMsg = TRUE;
                    /* fall through */
                case MA_ACTIVATE:
                case 0:
                    if (!co_IntMouseActivateWindow( pwndTop )) eatMsg = TRUE;
                    break;
                default:
                    ERR( "unknown WM_MOUSEACTIVATE code %d\n", ret );
                    break;
                }
                UserDerefObjectCo(pwndTop);
            }
        }
    }

    if (pwndMsg->state & WNDS_DESTROYED)
    {
        *RemoveMessages = TRUE;
        bRet = FALSE;
        goto Exit;
    }

    /* send the WM_SETCURSOR message */

    /* Windows sends the normal mouse message as the message parameter
       in the WM_SETCURSOR message even if it's non-client mouse message */
    co_IntSendMessage( msg->hwnd, WM_SETCURSOR, (WPARAM)msg->hwnd, MAKELONG( hittest, msg->message ));

    msg->message = message;
    bRet = !eatMsg;

Exit:
    UserDerefObjectCo(pwndMsg);
    return bRet;
}

BOOL co_IntProcessKeyboardMessage(MSG* Msg, BOOL* RemoveMessages)
{
    EVENTMSG Event;
    USER_REFERENCE_ENTRY Ref;
    PWND pWnd;
    UINT ImmRet;
    BOOL Ret = TRUE, bKeyUpDown = FALSE;
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    const UINT uMsg = Msg->message;

    if (uMsg == VK_PACKET)
        pti->wchInjected = HIWORD(Msg->wParam);

    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP)
    {
        bKeyUpDown = TRUE;
        switch (Msg->wParam)
        {
            case VK_LSHIFT: case VK_RSHIFT:
                Msg->wParam = VK_SHIFT;
                break;
            case VK_LCONTROL: case VK_RCONTROL:
                Msg->wParam = VK_CONTROL;
                break;
            case VK_LMENU: case VK_RMENU:
                Msg->wParam = VK_MENU;
                break;
        }
    }

    pWnd = ValidateHwndNoErr(Msg->hwnd);
    if (pWnd) UserRefObjectCo(pWnd, &Ref);

    Event.message = uMsg;
    Event.hwnd    = Msg->hwnd;
    Event.time    = Msg->time;
    Event.paramL  = (Msg->wParam & 0xFF) | (HIWORD(Msg->lParam) << 8);
    Event.paramH  = Msg->lParam & 0x7FFF;
    if (HIWORD(Msg->lParam) & 0x0100) Event.paramH |= 0x8000;
    co_HOOK_CallHooks( WH_JOURNALRECORD, HC_ACTION, 0, (LPARAM)&Event);

    if (*RemoveMessages)
    {
        if ((uMsg == WM_KEYDOWN) &&
            !UserIsDesktopWindow(pWnd)) /* not to a desktop window (of any desktop) */
        {
            /* Handle F1 key by sending out WM_HELP message */
            if (Msg->wParam == VK_F1)
            {
                UserPostMessage( Msg->hwnd, WM_KEYF1, 0, 0 );
            }
            else if (Msg->wParam >= VK_BROWSER_BACK &&
                     Msg->wParam <= VK_LAUNCH_APP2)
            {
                /* FIXME: Process keystate */
                co_IntSendMessage(Msg->hwnd, WM_APPCOMMAND, (WPARAM)Msg->hwnd, MAKELPARAM(0, (FAPPCOMMAND_KEY | (Msg->wParam - VK_BROWSER_BACK + 1))));
            }
        }
        else if (uMsg == WM_KEYUP)
        {
            /* Handle VK_APPS key by posting a WM_CONTEXTMENU message */
            if (Msg->wParam == VK_APPS && pti->MessageQueue->MenuOwner == NULL)
                UserPostMessage( Msg->hwnd, WM_CONTEXTMENU, (WPARAM)Msg->hwnd, -1 );
        }
    }

    //// Key Down!
    if (*RemoveMessages && uMsg == WM_SYSKEYDOWN)
    {
        if ( HIWORD(Msg->lParam) & KF_ALTDOWN )
        {
            if ( Msg->wParam == VK_ESCAPE || Msg->wParam == VK_TAB ) // Alt-Tab/ESC Alt-Shift-Tab/ESC
            {
                WPARAM wParamTmp;

                wParamTmp = UserGetKeyState(VK_SHIFT) & 0x8000 ? SC_PREVWINDOW : SC_NEXTWINDOW;
                TRACE("Alt-Tab/ESC Alt-Shift-Tab/ESC\n");
                co_IntSwitchWindow(Msg->hwnd, wParamTmp, Msg->wParam);

                //// Keep looping.
                Ret = FALSE;
                //// Skip the rest.
                goto Exit;
            }
        }
    }

    if (co_HOOK_CallHooks( WH_KEYBOARD,
                          *RemoveMessages ? HC_ACTION : HC_NOREMOVE,
                           LOWORD(Msg->wParam),
                           Msg->lParam))
    {
        /* skip this message */
        co_HOOK_CallHooks( WH_CBT,
                           HCBT_KEYSKIPPED,
                           LOWORD(Msg->wParam),
                           Msg->lParam );

        ERR("KeyboardMessage WH_KEYBOARD Call Hook return!\n");

        *RemoveMessages = TRUE;

        Ret = FALSE;
    }

    if (pWnd && Ret && *RemoveMessages && bKeyUpDown && !(pti->TIF_flags & TIF_DISABLEIME))
    {
        ImmRet = IntImmProcessKey(pti->MessageQueue, pWnd, uMsg, Msg->wParam, Msg->lParam);
        if (ImmRet)
        {
            if ( ImmRet & (IPHK_HOTKEY|IPHK_SKIPTHISKEY) )
            {
               ImmRet = 0;
            }
            if ( ImmRet & IPHK_PROCESSBYIME )
            {
               Msg->wParam = VK_PROCESSKEY;
            }
        }
    }
Exit:
    if (pWnd) UserDerefObjectCo(pWnd);
    return Ret;
}

BOOL co_IntProcessHardwareMessage(MSG* Msg, BOOL* RemoveMessages, BOOL* NotForUs, LONG_PTR ExtraInfo, UINT first, UINT last)
{
    if ( IS_MOUSE_MESSAGE(Msg->message))
    {
        return co_IntProcessMouseMessage(Msg, RemoveMessages, NotForUs, ExtraInfo, first, last);
    }
    else if ( IS_KBD_MESSAGE(Msg->message))
    {
        return co_IntProcessKeyboardMessage(Msg, RemoveMessages);
    }

    return TRUE;
}

/* check whether a message filter contains at least one potential hardware message */
static INT FASTCALL
filter_contains_hw_range( UINT first, UINT last )
{
   /* hardware message ranges are (in numerical order):
    *   WM_NCMOUSEFIRST .. WM_NCMOUSELAST
    *   WM_INPUT .. WM_KEYLAST
    *   WM_MOUSEFIRST .. WM_MOUSELAST
    */
    if (!last) --last;
    if (last < WM_NCMOUSEFIRST) return 0;
    if (first > WM_NCMOUSELAST && last < WM_INPUT) return 0;
    if (first > WM_KEYLAST && last < WM_MOUSEFIRST) return 0;
    if (first > WM_MOUSELAST) return 0;
    return 1;
}

/* check whether message is in the range of mouse messages */
static inline BOOL is_mouse_message( UINT message )
{
    return ( //( message >= WM_NCMOUSEFIRST && message <= WM_NCMOUSELAST )   || This seems to break tests...
             ( message >= WM_MOUSEFIRST   && message <= WM_MOUSELAST )     ||
             ( message >= WM_XBUTTONDOWN  && message <= WM_XBUTTONDBLCLK ) ||
             ( message >= WM_MBUTTONDOWN  && message <= WM_MBUTTONDBLCLK ) ||
             ( message >= WM_LBUTTONDOWN  && message <= WM_RBUTTONDBLCLK ) );
}

static VOID
MsqBeginHardwareWalk(PTHREADINFO pti, PUSER_MESSAGE_QUEUE MessageQueue, PMSQ_HW_WALK Walk)
{
   /* The queue outlives the walk even if the thread attaches away and the queue is destroyed */
   IntReferenceMessageQueue(MessageQueue);
   Walk->MessageQueue = MessageQueue;
   Walk->pNext = MessageQueue->HardwareMessagesListHead.Flink;
   Walk->pCurrent = NULL;
   InsertHeadList(&MessageQueue->HwWalkListHead, &Walk->QueueLink);
   Walk->pPrevOfThread = pti->pHwWalks;
   pti->pHwWalks = Walk;
}

static VOID
MsqEndHardwareWalk(PTHREADINFO pti, PMSQ_HW_WALK Walk)
{
   PUSER_MESSAGE_QUEUE MessageQueue = Walk->MessageQueue;

   ASSERT(pti->pHwWalks == Walk);
   pti->pHwWalks = Walk->pPrevOfThread;
   RemoveEntryList(&Walk->QueueLink);
   IntDereferenceMessageQueue(MessageQueue);
}

/* A thread that ends inside a callout of a peek leaves its walks behind on its stack
   (thread cleanup resets cEnterCount and the stack swap state itself) */
VOID FASTCALL
MsqRundownHardwareWalks(PTHREADINFO pti)
{
   PMSQ_HW_WALK Walk;

   while ((Walk = pti->pHwWalks) != NULL)
   {
      PUSER_MESSAGE_QUEUE MessageQueue = Walk->MessageQueue;

      pti->pHwWalks = Walk->pPrevOfThread;
      if (MessageQueue->ptiSysLock == pti)
         MessageQueue->ptiSysLock = NULL;
      RemoveEntryList(&Walk->QueueLink);
      IntDereferenceMessageQueue(MessageQueue);
   }
}

/* Is the message held by a walk (any thread, any nesting level) while it calls out? */
BOOL FASTCALL
MsqHardwareMessageInPlay(PUSER_MESSAGE_QUEUE MessageQueue, PUSER_MESSAGE Message)
{
   PLIST_ENTRY Entry;

   for (Entry = MessageQueue->HwWalkListHead.Flink;
        Entry != &MessageQueue->HwWalkListHead;
        Entry = Entry->Flink)
   {
      if (CONTAINING_RECORD(Entry, MSQ_HW_WALK, QueueLink)->pCurrent == Message)
         return TRUE;
   }
   return FALSE;
}

/* The only way a node leaves a hardware message list: the walks step over it first */
VOID FASTCALL
MsqDestroyHardwareMessage(PUSER_MESSAGE_QUEUE MessageQueue, PUSER_MESSAGE Message)
{
   PLIST_ENTRY Entry;

   for (Entry = MessageQueue->HwWalkListHead.Flink;
        Entry != &MessageQueue->HwWalkListHead;
        Entry = Entry->Flink)
   {
      PMSQ_HW_WALK Walk = CONTAINING_RECORD(Entry, MSQ_HW_WALK, QueueLink);

      if (Walk->pNext == &Message->ListEntry)
         Walk->pNext = Message->ListEntry.Flink;
      if (Walk->pCurrent == Message)
         Walk->pCurrent = NULL;
   }
   MsqDestroyMessage(Message);
}

/* Takes a hardware message out of a queue for another one: the walks over the queue step over it (not one that
   is held by a walk, which calls out with it: that one stays where it is) */
static VOID
MsqUnlinkHardwareMessage(PUSER_MESSAGE_QUEUE MessageQueue, PUSER_MESSAGE Message)
{
   PLIST_ENTRY Entry;

   for (Entry = MessageQueue->HwWalkListHead.Flink;
        Entry != &MessageQueue->HwWalkListHead;
        Entry = Entry->Flink)
   {
      PMSQ_HW_WALK Walk = CONTAINING_RECORD(Entry, MSQ_HW_WALK, QueueLink);

      if (Walk->pNext == &Message->ListEntry)
         Walk->pNext = Message->ListEntry.Flink;
   }
   RemoveEntryList(&Message->ListEntry);
}

/* A hardware message of a thread that stays posted to another thread: the count and the wake bit that the thread it was
   posted to holds for it go to the new one, which is woken. Every hardware message names a thread of its queue that is
   alive (a thread that leaves a queue other threads keep hands its messages on: MsqRetargetHardwareMessagesOfThread), so
   the pointer is never looked up. A thread that ends has nothing to count and nothing to wake (TIF_INCLEANUP) */
static VOID
MsqRetargetHardwareMessage(PUSER_MESSAGE Message, PTHREADINFO ptiNew)
{
   PTHREADINFO ptiOld = Message->pti;
   DWORD Bits = Message->QS_Flags & ~QS_RAWINPUT;

   if (ptiOld == ptiNew)
      return;
   if (ptiOld && !(ptiOld->TIF_flags & TIF_INCLEANUP) && ptiOld->pcti)
      ClearMsgBitsMask(ptiOld, Bits);
   Message->pti = ptiNew;
   if (!(ptiNew->TIF_flags & TIF_INCLEANUP) && ptiNew->pcti)
      MsqWakeQueue(ptiNew, Bits, TRUE);
}

/*
 * The thread pti leaves the queue, which other threads keep (it attaches to another thread, or it ends while attached):
 * what is queued for it goes to the thread that gets the keyboard and mouse input of the queue now, so that no
 * message names a thread that is not on the queue (or not alive any more). A message with no thread left to take it is
 * dropped.
 */
VOID FASTCALL
MsqRetargetHardwareMessagesOfThread(_In_ PUSER_MESSAGE_QUEUE Queue, _In_ PTHREADINFO pti)
{
   PLIST_ENTRY Entry, Next;

   for (Entry = Queue->HardwareMessagesListHead.Flink; Entry != &Queue->HardwareMessagesListHead; Entry = Next)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      PTHREADINFO ptiNew, ptiFirst, ptiSecond;

      Next = Entry->Flink;
      if (Message->pti != pti)
         continue;
      ptiFirst = (Message->QS_Flags & QS_KEY) ? Queue->ptiKeyboard : Queue->ptiMouse;
      ptiSecond = (Message->QS_Flags & QS_KEY) ? Queue->ptiMouse : Queue->ptiKeyboard;
      ptiNew = (ptiFirst && ptiFirst != pti) ? ptiFirst : ((ptiSecond && ptiSecond != pti) ? ptiSecond : NULL);
      if (!ptiNew)
      {
         /* nobody is left that can read it (or it is raw input, which MsqPurgeRawInputOfThread took before) */
         if (Message->Msg.message == WM_INPUT && (Message->QS_Flags & QS_RAWINPUT))
            MsqRetireRawInputMessage(Queue, Message);
         else
            MsqDestroyHardwareMessage(Queue, Message);
         continue;
      }
      MsqRetargetHardwareMessage(Message, ptiNew);
   }
}

/* Puts a hardware message of another queue into the list of this one before the first message that was queued later
   (after those of the same time); *ppPos is where the last one went in, so a list of messages that arrive in order costs
   one pass over both lists. Times that a program set itself (SendInput) can be out of order: the merge is still one pass,
   stable, and puts such a message where the pass is (a message later than its neighbours goes behind them, an earlier one
   before the one that follows it), never searching back */
static VOID
MsqMergeHardwareMessage(PUSER_MESSAGE_QUEUE MessageQueue, PLIST_ENTRY *ppPos, PUSER_MESSAGE Message)
{
   PLIST_ENTRY Pos = *ppPos;

   while (Pos != &MessageQueue->HardwareMessagesListHead &&
          (LONG)(CONTAINING_RECORD(Pos, USER_MESSAGE, ListEntry)->Msg.time - Message->Msg.time) <= 0)
   {
      Pos = Pos->Flink;
   }
   InsertTailList(Pos, &Message->ListEntry);
   *ppPos = Pos;
}

/*
 * The queue From goes away because all of its threads go to the queue To: the input that waits in it goes to To, in the
 * order the input was queued (Msg.time) among what To holds already, in one pass over both lists. A message stays posted
 * to the thread it was posted to (that thread is now on To, with the wake bit and the count it holds for the message).
 * Walks over From (a thread of it is in a hook or a sent message of a peek) end at its end: after the call out they find
 * their thread on another queue and stop. Called with the raw input of the threads purged. Nothing calls out here.
 */
VOID FASTCALL
MsqMoveHardwareMessages(_In_ PUSER_MESSAGE_QUEUE From, _In_ PUSER_MESSAGE_QUEUE To)
{
   PLIST_ENTRY Entry, Pos;

   ASSERT(From != To);

   /* The message a walk is calling out with (a hook, a sent message of a peek: the thread that attaches can be that
      one) is not input that waits: it was taken by that peek, which ends without it, as it does when the queue is
      destroyed. It is not moved (it would be taken, and hooked, a second time); the count it holds goes back */
   for (Entry = From->HwWalkListHead.Flink; Entry != &From->HwWalkListHead; Entry = Entry->Flink)
   {
      PMSQ_HW_WALK Walk = CONTAINING_RECORD(Entry, MSQ_HW_WALK, QueueLink);
      PUSER_MESSAGE InPlay = Walk->pCurrent;

      if (InPlay)
      {
         PTHREADINFO ptiCount = InPlay->pti;
         DWORD CountBits = InPlay->QS_Flags & ~QS_RAWINPUT;

         MsqDestroyHardwareMessage(From, InPlay);   /* also clears Walk->pCurrent of every walk of it */
         if (ptiCount && !(ptiCount->TIF_flags & TIF_INCLEANUP) && ptiCount->pcti)
            ClearMsgBitsMask(ptiCount, CountBits);
      }
   }
   for (Entry = From->HwWalkListHead.Flink; Entry != &From->HwWalkListHead; Entry = Entry->Flink)
   {
      PMSQ_HW_WALK Walk = CONTAINING_RECORD(Entry, MSQ_HW_WALK, QueueLink);

      Walk->pNext = &From->HardwareMessagesListHead;
      Walk->pCurrent = NULL;
   }

   Pos = To->HardwareMessagesListHead.Flink;
   while (!IsListEmpty(&From->HardwareMessagesListHead))
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(From->HardwareMessagesListHead.Flink, USER_MESSAGE, ListEntry);

      if (Message->Msg.message == WM_INPUT && (Message->QS_Flags & QS_RAWINPUT))
      {
         /* The raw input of the threads was purged; one left has its block freed and its count given back like the
            others (MsqRetireRawInputMessage) and always leaves the list */
         if (Message->pti)
         {
            MsqRetireRawInputMessage(From, Message);
         }
         else
         {
            RemoveEntryList(&Message->ListEntry);
            ExFreeToPagedLookasideList(pgMessageLookasideList, Message);
            PostMsgCount--;
         }
         continue;
      }
      RemoveEntryList(&Message->ListEntry);
      MsqMergeHardwareMessage(To, &Pos, Message);
   }
}

/*
 * Threads leave the queue From, which the others stay on, for the new queue To (a detach): the input for the windows
 * of those threads (the window is named in the message; the input for the window that has the focus or is under the
 * pointer) goes with them, in order. The message is posted to the thread of its window now: the wake bit and the count
 * that the thread it was posted to holds for it are given back, and the thread of the window is woken. What is left in
 * From that was posted to one of the leaving threads goes to ptiStay, a thread that stays (the leaving thread keeps no
 * count for input that is not in its queue). To is empty.
 */
VOID FASTCALL
MsqMoveHardwareMessagesOfThreads(_In_ PUSER_MESSAGE_QUEUE From, _In_ PUSER_MESSAGE_QUEUE To,
                                 _In_reads_(cThreads) PTHREADINFO *ppti, _In_ ULONG cThreads,
                                 _In_ PTHREADINFO ptiStay)
{
   PLIST_ENTRY Entry, Next, Pos;
   ULONG i;

   ASSERT(From != To);

   Pos = To->HardwareMessagesListHead.Flink;
   for (Entry = From->HardwareMessagesListHead.Flink; Entry != &From->HardwareMessagesListHead; Entry = Next)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
      PTHREADINFO ptiWnd = NULL;
      PWND pWnd;

      Next = Entry->Flink;

      if (!Message->Msg.hwnd || MsqHardwareMessageInPlay(From, Message))
         continue;
      if (Message->Msg.message == WM_INPUT && (Message->QS_Flags & QS_RAWINPUT))
         continue;
      pWnd = ValidateHwndNoErr(Message->Msg.hwnd);
      if (!pWnd)
         continue;
      for (i = 0; i < cThreads; i++)
      {
         if (ppti[i] == pWnd->head.pti)
         {
            ptiWnd = ppti[i];
            break;
         }
      }
      if (!ptiWnd)
         continue;

      MsqUnlinkHardwareMessage(From, Message);
      MsqMergeHardwareMessage(To, &Pos, Message);
      MsqRetargetHardwareMessage(Message, ptiWnd);
   }

   /* What is left: not for a window of the leaving threads. If it was posted to one of them it goes to ptiStay */
   for (Entry = From->HardwareMessagesListHead.Flink; Entry != &From->HardwareMessagesListHead; Entry = Next)
   {
      PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);

      Next = Entry->Flink;
      if (Message->Msg.message == WM_INPUT && (Message->QS_Flags & QS_RAWINPUT))
         continue;
      for (i = 0; i < cThreads; i++)
      {
         if (ppti[i] == Message->pti)
         {
            MsqRetargetHardwareMessage(Message, ptiStay);
            break;
         }
      }
   }
}

/*
 * A key names the window it was typed to. When that window is gone before the key is read, the key is for the window
 * that has the focus at the time of the peek, else for the active one: a peek never returns a window that does not
 * exist, so a program that asks for the key by the window it was shown finds it. The window is worked out for each peek
 * and not stored. Only the thread of that window gets the key; the key is posted to that thread. With no such window
 * the key stays queued.
 * Returns FALSE if the peek of pti steps over the message, else *phWnd is the window the message is for.
 */
static BOOL
MsqGetHardwareMessageWindow(PTHREADINFO pti, PUSER_MESSAGE_QUEUE MessageQueue, PUSER_MESSAGE Message, HWND *phWnd)
{
   PWND pWnd;

   *phWnd = Message->Msg.hwnd;
   if (!(Message->QS_Flags & QS_KEY) || !Message->Msg.hwnd || ValidateHwndNoJob(Message->Msg.hwnd))
      return TRUE;

   pWnd = MessageQueue->spwndFocus ? MessageQueue->spwndFocus : MessageQueue->spwndActive;
   if (!pWnd || (pWnd->state & WNDS_DESTROYED) || pWnd->head.pti->MessageQueue != MessageQueue)
      return FALSE;

   MsqRetargetHardwareMessage(Message, pWnd->head.pti);
   *phWnd = UserHMGetHandle(pWnd);
   return pWnd->head.pti == pti;
}

BOOL APIENTRY
co_MsqPeekHardwareMessage(IN PTHREADINFO pti,
                         IN BOOL Remove,
                         IN PWND Window,
                         IN UINT MsgFilterLow,
                         IN UINT MsgFilterHigh,
                         IN UINT QSflags,
                         OUT MSG* pMsg)
{
   BOOL AcceptMessage, NotForUs;
   PUSER_MESSAGE CurrentMessage;
   MSG msg;
   DWORD QS_Flags;
   LONG_PTR ExtraInfo;
   MSG clk_msg;
   BOOL Ret = FALSE;
   PTHREADINFO ptiOwner;
   MSQ_HW_WALK Walk;
   HWND hWndMsg;
   PUSER_MESSAGE_QUEUE MessageQueue = pti->MessageQueue;
   const BOOL RemoveAll = Remove;

   if (!filter_contains_hw_range( MsgFilterLow, MsgFilterHigh )) return FALSE;

   if (IsListEmpty(&MessageQueue->HardwareMessagesListHead))
   {
       /* No input waits for any thread of the queue: mouse input that this thread of a shared queue is still
          reported to have was taken by another one */
       if (MessageQueue->cThreads > 1 && !(MessageQueue->QF_flags & QF_MOUSEMOVED))
          MsqDropMouseBits(pti);
       return FALSE;
   }

   /* A key message is raw input too: PeekMessage with PM_QS_INPUT's QS_RAWINPUT bit alone returns it */
   if (QSflags & QS_RAWINPUT)
      QSflags |= QS_KEY;

   if (!MessageQueue->ptiSysLock)
   {
      MessageQueue->ptiSysLock = pti;
      pti->pcti->CTI_flags |= CTI_THREADSYSLOCK;
   }

   if (MessageQueue->ptiSysLock != pti)
   {
      ERR("Thread Q is locked to ptiSysLock 0x%p pti 0x%p\n",MessageQueue->ptiSysLock,pti);
      return FALSE;
   }

   MsqBeginHardwareWalk(pti, MessageQueue, &Walk);

   while (Walk.pNext != &MessageQueue->HardwareMessagesListHead)
   {
      CurrentMessage = CONTAINING_RECORD(Walk.pNext, USER_MESSAGE, ListEntry);
      Walk.pNext = Walk.pNext->Flink;

      /* An outer peek (or another thread's) is processing it */
      if (MsqHardwareMessageInPlay(MessageQueue, CurrentMessage))
      {
         TRACE("Skip this message due to it is in play!\n");
         continue;
      }

      if (!MsqGetHardwareMessageWindow(pti, MessageQueue, CurrentMessage, &hWndMsg))
         continue;
/*
 MSDN:
 1: any window that belongs to the current thread, and any messages on the current thread's message queue whose hwnd value is NULL.
 2: retrieves only messages on the current thread's message queue whose hwnd value is NULL.
 3: handle to the window whose messages are to be retrieved.
 */
      if ( ( !Window || // 1
            ( Window == PWND_BOTTOM && hWndMsg == NULL ) || // 2
            ( Window != PWND_BOTTOM && UserHMGetHandle(Window) == hWndMsg ) || // 3
            ( is_mouse_message(CurrentMessage->Msg.message) ) ) && // Null window for anything mouse.
            ( CurrentMessage->QS_Flags & QSflags ) )
      {
         Walk.pCurrent = CurrentMessage;

         /* The hooks get the whole structure, padding included */
         RtlCopyMemory(&msg, &CurrentMessage->Msg, sizeof(msg));
         msg.hwnd = hWndMsg;
         ExtraInfo = CurrentMessage->ExtraInfo;
         QS_Flags = CurrentMessage->QS_Flags;
         clk_msg = MessageQueue->msgDblClk;

         /* A key outside the range stays queued as if it was not there: no hook sees it and the key state does not
            follow it. A mouse message gets its number only with the hit test (co_IntProcessMouseMessage) */
         if (IS_KBD_MESSAGE(msg.message) && (MsgFilterLow != 0 || MsgFilterHigh != 0) &&
             (msg.message < MsgFilterLow || msg.message > MsgFilterHigh))
         {
            Walk.pCurrent = NULL;
            continue;
         }

         NotForUs = FALSE;
         /* What becomes of this message (a hook can drop it) says nothing about the next one */
         Remove = RemoveAll;

         /* The key state is that of the messages the thread has taken, not of those still queued behind them.
            The hooks of a message see the state with it */
         if (Remove && IS_KBD_MESSAGE(msg.message))
            UpdateKeyStateFromMsg(MessageQueue, &msg);
         /* Hooks and sent messages run here: nested peeks, retirements, attaching and the
            thread's end can all remove nodes, this one included */
         AcceptMessage = co_IntProcessHardwareMessage(&msg, &Remove, &NotForUs, ExtraInfo, MsgFilterLow, MsgFilterHigh);

         CurrentMessage = Walk.pCurrent;
         Walk.pCurrent = NULL;

         if (pti->MessageQueue != MessageQueue)
         {
            /* The thread attached to or detached from another queue meanwhile: what is
               left in this one is no longer its input */
            Ret = FALSE;
            break;
         }

         if (!CurrentMessage)
         {
            /* Taken by a nested peek or dropped: whoever removed it did its accounting */
            continue;
         }

         if (!NotForUs && (MsgFilterLow != 0 || MsgFilterHigh != 0))
         {
             /* Don't return message if not in range */
             if (msg.message < MsgFilterLow || msg.message > MsgFilterHigh)
             {
                 MessageQueue->msgDblClk = clk_msg;
                 continue;
             }
         }

         if (Remove)
         {
             /* The raw input wake bit was counted for the thread the message was posted to,
                which differs from the reader when threads share an attached queue */
             ptiOwner = CurrentMessage->pti ? CurrentMessage->pti : pti;
             /* Dropped by a peek that was to leave it queued: it does not come again, so the key state takes it here */
             if (!RemoveAll)
                UpdateKeyStateFromMsg(MessageQueue, &CurrentMessage->Msg);
             MsqDestroyHardwareMessage(MessageQueue, CurrentMessage);
             ClearMsgBitsMask(pti, QS_Flags & ~QS_RAWINPUT);
             if (AcceptMessage && (QS_Flags & QS_MOUSEMOVE) && pti != MessageQueue->ptiMouse)
                MsqReleaseOwnerMove(MessageQueue, 0);
             if (QS_Flags & QS_RAWINPUT)
                ClearMsgBitsMask(ptiOwner, QS_RAWINPUT);
         }

         if (NotForUs)
         {
            Ret = FALSE;
            break;
         }

         if (AcceptMessage)
         {
            RtlCopyMemory(pMsg, &msg, sizeof(*pMsg));
            // Fix all but one wine win:test_GetMessagePos WM_TIMER tests. See PostTimerMessages.
            if (!RtlEqualMemory(&pti->ptLast, &msg.pt, sizeof(POINT)))
            {
               pti->TIF_flags |= TIF_MSGPOSCHANGED;
            }
            pti->timeLast = msg.time;
            pti->ptLast   = msg.pt;
            MessageQueue->ExtraInfo = ExtraInfo;
            Ret = TRUE;
            break;
         }
      }
   }

   if (MessageQueue->ptiSysLock == pti)
      MessageQueue->ptiSysLock = NULL;
   pti->pcti->CTI_flags &= ~CTI_THREADSYSLOCK;

   MsqEndHardwareWalk(pti, &Walk);

   return Ret;
}

BOOLEAN APIENTRY
MsqPeekMessage(IN PTHREADINFO pti,
                  IN BOOLEAN Remove,
                  IN PWND Window,
                  IN UINT MsgFilterLow,
                  IN UINT MsgFilterHigh,
                  IN UINT QSflags,
                  OUT LONG_PTR *ExtraInfo,
                  OUT DWORD *dwQEvent,
                  OUT PMSG Message)
{
   PUSER_MESSAGE CurrentMessage;
   PLIST_ENTRY ListHead;
   DWORD QS_Flags;
   BOOL Ret = FALSE;

   ListHead = pti->PostedMessagesListHead.Flink;

   if (IsListEmpty(ListHead)) return FALSE;

   while(ListHead != &pti->PostedMessagesListHead)
   {
      CurrentMessage = CONTAINING_RECORD(ListHead, USER_MESSAGE, ListEntry);
      ListHead = ListHead->Flink;

      /* Internal events (win events, async activation) are for the event dispatch only,
         never an application message: its ExtraInfo can be a kernel pointer */
      if (!dwQEvent && CurrentMessage->dwQEvent)
         continue;
/*
 MSDN:
 1: any window that belongs to the current thread, and any messages on the current thread's message queue whose hwnd value is NULL.
 2: retrieves only messages on the current thread's message queue whose hwnd value is NULL.
 3: handle to the window whose messages are to be retrieved.
 */
      if ( ( !Window || // 1
            ( Window == PWND_BOTTOM && CurrentMessage->Msg.hwnd == NULL ) || // 2
            ( Window != PWND_BOTTOM && UserHMGetHandle(Window) == CurrentMessage->Msg.hwnd ) ) && // 3
            ( ( ( MsgFilterLow == 0 && MsgFilterHigh == 0 ) && CurrentMessage->QS_Flags & QSflags ) ||
              ( MsgFilterLow <= CurrentMessage->Msg.message && MsgFilterHigh >= CurrentMessage->Msg.message ) ) )
      {
         RtlCopyMemory(Message, &CurrentMessage->Msg, sizeof(*Message));
         *ExtraInfo = CurrentMessage->ExtraInfo;
         QS_Flags   = CurrentMessage->QS_Flags;
         if (dwQEvent) *dwQEvent = CurrentMessage->dwQEvent;

         if (Remove)
         {
             if (CurrentMessage->pti != NULL)
             {
                /* The event dispatch takes over (and frees) the win event pack */
                if (CurrentMessage->dwQEvent == POSTEVENT_NWE)
                   CurrentMessage->ExtraInfo = 0;
                /* The caller's DDE get hook takes over (and frees) the DDE data */
                else if (MsqHasDdeData(CurrentMessage))
                   CurrentMessage->ExtraInfo = 0;
                MsqDestroyMessage(CurrentMessage);
             }
             ClearMsgBitsMask(pti, QS_Flags);
         }
         Ret = TRUE;
         break;
      }
   }

   return Ret;
}

NTSTATUS FASTCALL
co_MsqWaitForNewMessages(PTHREADINFO pti, PWND WndFilter,
                         UINT MsgFilterMin, UINT MsgFilterMax)
{
   NTSTATUS ret = STATUS_SUCCESS;

   // Post mouse moves before waiting for messages.
   if (pti->MessageQueue->QF_flags & QF_MOUSEMOVED)
   {
      IntCoalesceMouseMove(pti);
   }

   /* The queue has nothing for the caller and the thread is about to wait for input: the foreground
    * idle hook runs now, before the wait state is set, as it does in MsgWaitForMultipleObjectsEx */
   IdlePing();

   /* The thread waits for input from here until it owns the lock again */
   pti->pcti->fsWakeMask = GetWakeMask(MsgFilterMin, MsgFilterMax);

   UserLeaveCo();

   /* No yield before the wait (the wait gives the processor away): a yield
      queued the thread behind a CPU-bound thread of lower priority on this
      processor until that one's quantum ended, and a message that came
      meanwhile waited for it */
   ret = KeWaitForSingleObject( pti->pEventQueueServer,
                                UserRequest,
                                UserMode,
                                FALSE,
                                NULL );
   UserEnterCo();

   if (pti->pcti->fsWakeMask & QS_INPUT)
      pti->pcti->timeLastRead = EngGetTickCount32();
   pti->pcti->fsWakeMask = 0;
   if ( ret == STATUS_USER_APC )
   {
      TRACE("MWFNW User APC\n");
      co_IntDeliverUserAPC();
   }
   return ret;
}

BOOL FASTCALL
MsqIsHung(PTHREADINFO pti, DWORD TimeOut)
{
    DWORD dwTimeStamp = EngGetTickCount32();
    if (dwTimeStamp - pti->pcti->timeLastRead > TimeOut &&
       !(pti->pcti->fsWakeMask & QS_INPUT) &&
       !PsGetThreadFreezeCount(pti->pEThread))
    {
        TRACE("\nMsqIsHung(pti %p, TimeOut %lu)\n"
            "pEThread %p, ThreadsProcess %p, ImageFileName '%s'\n"
            "dwTimeStamp = %lu\n"
            "pti->pcti->timeLastRead = %lu\n"
            "pti->timeLast = %lu\n"
            "PsGetThreadFreezeCount(pti->pEThread) = %lu\n",
            pti, TimeOut,
            pti->pEThread,
            pti->pEThread ? pti->pEThread->ThreadsProcess : NULL,
            (pti->pEThread && pti->pEThread->ThreadsProcess)
                ? pti->pEThread->ThreadsProcess->ImageFileName : "(None)",
            dwTimeStamp,
            pti->pcti->timeLastRead,
            pti->timeLast,
            PsGetThreadFreezeCount(pti->pEThread));

        return TRUE;
    }

   return FALSE;
}

/*
 * SMTO_ABORTIFHUNG and SMTO_NOTIMEOUTIFNOTHUNG give a starting process the first
 * MSQ_APPSTARTING_TIMEOUT ms. After that its clock runs from the end of that
 * time at the earliest, as MsqIsHung does from then on. IsHungAppWindow does not
 * make this exception. Elapsed times are unsigned so that a tick count wrap is harmless.
 */
BOOL FASTCALL
MsqIsHungForSend(PTHREADINFO pti, DWORD TimeOut)
{
    PPROCESSINFO ppi = pti->ppi;
    DWORD dwNow = EngGetTickCount32();
    DWORD dwSinceRead = dwNow - pti->pcti->timeLastRead;

    if (ppi->W32PF_flags & W32PF_APPSTARTING)
    {
        DWORD dwAge = dwNow - ppi->AppStartTick;

        if (dwAge < MSQ_APPSTARTING_TIMEOUT)
            return FALSE;

        /* Time since the end of the startup time, if that is shorter */
        if (dwAge - MSQ_APPSTARTING_TIMEOUT < dwSinceRead)
            dwSinceRead = dwAge - MSQ_APPSTARTING_TIMEOUT;

        /* From here on the startup time makes no difference for any thread */
        if (dwAge - MSQ_APPSTARTING_TIMEOUT > MSQ_HUNG)
            ppi->W32PF_flags &= ~W32PF_APPSTARTING;
    }

    return (dwSinceRead > TimeOut) &&
           !(pti->pcti->fsWakeMask & QS_INPUT) &&
           !PsGetThreadFreezeCount(pti->pEThread);
}

BOOL FASTCALL
IsThreadSuspended(PTHREADINFO pti)
{
   if (pti->pEThread)
   {
      BOOL Ret = TRUE;
      if (!(pti->pEThread->Tcb.SuspendCount) && !PsGetThreadFreezeCount(pti->pEThread)) Ret = FALSE;
      return Ret;
   }
   return FALSE;
}

VOID
CALLBACK
HungAppSysTimerProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
   DoTheScreenSaver();
   TRACE("HungAppSysTimerProc\n");
   // Process list of windows that are hung and waiting.
}

BOOLEAN FASTCALL
MsqInitializeMessageQueue(PTHREADINFO pti, PUSER_MESSAGE_QUEUE MessageQueue)
{
   InitializeListHead(&MessageQueue->HardwareMessagesListHead); // Keep here!
   InitializeListHead(&MessageQueue->HwWalkListHead);
   InitializeListHead(&MessageQueue->RawInputListHead);
   MessageQueue->cRawInput = 0;
   MessageQueue->spwndFocus = NULL;
   MessageQueue->iCursorLevel = 0;
   MessageQueue->CursorObject = SYSTEMCUR(WAIT); // See test_initial_cursor.
   if (MessageQueue->CursorObject)
   {
      TRACE("Default cursor hcur %p\n",UserHMGetHandle(MessageQueue->CursorObject));
      UserReferenceObject(MessageQueue->CursorObject);
   }
   /* A thread not on a desktop yet is checked again when it gets one (IntSetThreadDesktop) */
   UserCopyAsyncKeyState(MessageQueue->afKeyState, !pti->rpdesk || IntIsThreadOnInputDesktop(pti));
   MessageQueue->ptiMouse = pti;
   MessageQueue->ptiKeyboard = pti;
   MessageQueue->cThreads++;

   return TRUE;
}

/* The packs of the win events that are still queued for a thread that ends. Each pack holds the hook of its event,
   and the hook holds the THREADINFO of its thread: the messages are freed (MsqCleanupThreadMsgs) when the THREADINFO
   is deleted, which the packs themselves would keep from happening */
VOID FASTCALL
MsqFreeEventPacks(PTHREADINFO pti)
{
   PLIST_ENTRY CurrentEntry;
   PUSER_MESSAGE CurrentMessage;

   for (CurrentEntry = pti->PostedMessagesListHead.Flink;
        CurrentEntry != &pti->PostedMessagesListHead;
        CurrentEntry = CurrentEntry->Flink)
   {
      CurrentMessage = CONTAINING_RECORD(CurrentEntry, USER_MESSAGE, ListEntry);
      if (CurrentMessage->dwQEvent == POSTEVENT_NWE && CurrentMessage->ExtraInfo)
      {
         PVOID pPack = (PVOID)CurrentMessage->ExtraInfo;

         CurrentMessage->ExtraInfo = 0;
         IntFreeEventPack(pPack);
      }
   }
}

VOID FASTCALL
MsqCleanupThreadMsgs(PTHREADINFO pti)
{
   PLIST_ENTRY CurrentEntry;
   PUSER_MESSAGE CurrentMessage;
   PUSER_SENT_MESSAGE CurrentSentMessage;

   TRACE("MsqCleanupThreadMsgs %p\n",pti);

   // Clear it all out.
   if (pti->pcti)
   {
       pti->pcti->fsWakeBits = 0;
       pti->pcti->fsChangeBits = 0;
   }

   pti->nCntsQBits[QSRosKey] = 0;
   pti->nCntsQBits[QSRosMouseMove] = 0;
   pti->nCntsQBits[QSRosMouseButton] = 0;
   pti->nCntsQBits[QSRosPostMessage] = 0;
   pti->nCntsQBits[QSRosSendMessage] = 0;
   pti->nCntsQBits[QSRosHotKey] = 0;
   pti->nCntsQBits[QSRosEvent] = 0;

   /* cleanup posted messages */
   while (!IsListEmpty(&pti->PostedMessagesListHead))
   {
      CurrentEntry = pti->PostedMessagesListHead.Flink;
      CurrentMessage = CONTAINING_RECORD(CurrentEntry, USER_MESSAGE, ListEntry);
      ERR("Thread Cleanup Post Messages %p\n",CurrentMessage);
      /* MsqDestroyMessage frees a win event pack */
      MsqDestroyMessage(CurrentMessage);
   }

   /* remove the messages that have not yet been dispatched */
   while (!IsListEmpty(&pti->SentMessagesListHead))
   {
      CurrentEntry = pti->SentMessagesListHead.Flink;
      CurrentSentMessage = CONTAINING_RECORD(CurrentEntry, USER_SENT_MESSAGE, ListEntry);

      ERR("Thread Cleanup Sent Messages %p\n",CurrentSentMessage);

      /* wake the sender's thread */
      if (CurrentSentMessage->pkCompletionEvent != NULL)
      {
         KeSetEvent(CurrentSentMessage->pkCompletionEvent, IO_NO_INCREMENT, FALSE);
      }

      if (CurrentSentMessage->HasPackedLParam)
      {
         if (CurrentSentMessage->Msg.lParam)
            ExFreePool((PVOID)CurrentSentMessage->Msg.lParam);
      }

      /* free the message */
      FreeUserMessage(CurrentSentMessage);
   }

   // Process Trouble Message List
   if (!IsListEmpty(&usmList))
   {
      CurrentEntry = usmList.Flink;
      while (CurrentEntry != &usmList)
      {
         CurrentSentMessage = CONTAINING_RECORD(CurrentEntry, USER_SENT_MESSAGE, ListEntry);
         CurrentEntry = CurrentEntry->Flink;

         TRACE("Found troubled messages %p on the list\n",CurrentSentMessage);

         if ( pti == CurrentSentMessage->ptiReceiver )
         {
            if (CurrentSentMessage->HasPackedLParam)
            {
               if (CurrentSentMessage->Msg.lParam)
                  ExFreePool((PVOID)CurrentSentMessage->Msg.lParam);
            }

            /* free the message */
            FreeUserMessage(CurrentSentMessage);
         }
         else if ( pti == CurrentSentMessage->ptiSender &&
                   !(CurrentSentMessage->flags & SMF_RECEIVEDMESSAGE) )
         {
            /* Withdrawn before the receiver took it (timeout or sender death): it is on no
               receiver's list, so only this list still knows it. Do not leave it to the
               receiver's own cleanup, a long-lived receiver would collect them. */
            FreeUserMessage(CurrentSentMessage);
         }
         else if ( pti == CurrentSentMessage->ptiSender ||
                   pti == CurrentSentMessage->ptiCallBackSender )
         {
            /* This thread sent the message and is dying while the receiver still holds
               it in flight. Mark it so the receiver does not hand the result back to a
               thread that no longer exists (T131). */
            CurrentSentMessage->flags |= SMF_SENDERDIED;

            // Determine whether this message is being processed or not.
            if ((CurrentSentMessage->flags & (SMF_RECEIVERBUSY|SMF_RECEIVEDMESSAGE)) != SMF_RECEIVEDMESSAGE)
            {
               CurrentSentMessage->flags |= SMF_RECEIVERFREE;
            }

            if (!(CurrentSentMessage->flags & SMF_RECEIVERFREE))
            {

               if (CurrentSentMessage->HasPackedLParam)
               {
                  if (CurrentSentMessage->Msg.lParam)
                     ExFreePool((PVOID)CurrentSentMessage->Msg.lParam);
               }

               /* free the message */
               FreeUserMessage(CurrentSentMessage);
            }
         }
      }
   }
}

/*
   Retire one WM_INPUT message of a queue: free its packet, give its wake bit back to the
   thread it was posted to, and drop the message (walks in progress step over it).
   Called under the USER lock.
 */
VOID FASTCALL
MsqRetireRawInputMessage(PUSER_MESSAGE_QUEUE MessageQueue, PUSER_MESSAGE Message)
{
   ClearMsgBitsMask(Message->pti, QS_RAWINPUT);
   UserFreeRawInput(MessageQueue, (HRAWINPUT)Message->Msg.lParam);
   MsqDestroyHardwareMessage(MessageQueue, Message);
}

/* Drop the WM_INPUT messages posted to a thread from the queue it leaves */
VOID FASTCALL
MsqPurgeRawInputOfThread(PTHREADINFO pti)
{
   PUSER_MESSAGE_QUEUE MessageQueue = pti->MessageQueue;
   PLIST_ENTRY CurrentEntry = MessageQueue->HardwareMessagesListHead.Flink;
   PUSER_MESSAGE CurrentMessage;

   if (pti->hPrevRawInput)
   {
      UserFreeRawInput(MessageQueue, pti->hPrevRawInput);
      pti->hPrevRawInput = NULL;
   }

   while (CurrentEntry != &MessageQueue->HardwareMessagesListHead)
   {
      CurrentMessage = CONTAINING_RECORD(CurrentEntry, USER_MESSAGE, ListEntry);
      CurrentEntry = CurrentEntry->Flink;

      if (CurrentMessage->pti == pti && CurrentMessage->Msg.message == WM_INPUT &&
          (CurrentMessage->QS_Flags & QS_RAWINPUT))
      {
         MsqRetireRawInputMessage(MessageQueue, CurrentMessage);
      }
   }
}

VOID FASTCALL
MsqCleanupMessageQueue(PTHREADINFO pti)
{
   PUSER_MESSAGE_QUEUE MessageQueue;
   PLIST_ENTRY CurrentEntry;
   PUSER_MESSAGE CurrentMessage;

   MessageQueue = pti->MessageQueue;
   MessageQueue->cThreads--;

   if (pti->hPrevRawInput)
   {
      UserFreeRawInput(MessageQueue, pti->hPrevRawInput);
      pti->hPrevRawInput = NULL;
   }

   if (MessageQueue->cThreads)
   {
      if (MessageQueue->ptiSysLock == pti) MessageQueue->ptiSysLock = NULL;

      /* Raw input messages keep a pointer to the thread they were posted to
         (wake bit accounting), so none may outlive that thread */
      MsqPurgeRawInputOfThread(pti);

      /* The others keep the queue: what is queued for pti goes to a thread that stays on it */
      MsqRetargetHardwareMessagesOfThread(MessageQueue, pti);
   }

   if (MessageQueue->cThreads == 0) //// Fix a crash related to CORE-10471 testing.
   {
      /* cleanup posted messages */
      while (!IsListEmpty(&MessageQueue->HardwareMessagesListHead))
      {
         CurrentEntry = MessageQueue->HardwareMessagesListHead.Flink;
         CurrentMessage = CONTAINING_RECORD(CurrentEntry, USER_MESSAGE, ListEntry);
         ERR("MQ Cleanup Post Messages %p\n",CurrentMessage);
         MsqDestroyHardwareMessage(MessageQueue, CurrentMessage);
      }

      UserCleanupRawInput(MessageQueue);
   } ////

   /* The queue's reference on its cursor goes with the queue: not while other threads (attached to this
      thread) keep the queue, which still names the cursor (UserAttachThreadInput) */
   if (MessageQueue->cThreads == 0 && MessageQueue->CursorObject)
   {
       PCURICON_OBJECT pCursor = MessageQueue->CursorObject;

       /* Change to another cursor if we going to dereference current one
          Note: we can't use UserSetCursor because it uses current thread
                message queue instead of queue given for cleanup */
       if (IntGetSysCursorInfo()->CurrentCursorObject == pCursor)
       {
           HDC hdcScreen;

           /* Get the screen DC */
           hdcScreen = IntGetScreenDC();
           if (hdcScreen)
               GreMovePointer(hdcScreen, -1, -1);
           IntGetSysCursorInfo()->CurrentCursorObject = NULL;
       }

       TRACE("DereferenceObject pCursor\n");
       UserDereferenceObject(pCursor);
   }

   /* MsqDestroyMessageQueue took the queue off its desktop already. What is left is the global
      foreground: cleared, never the foreground queue of the input desktop when that is another
      queue (this one was the foreground of a desktop switched away from) */
   if (gpqForeground == MessageQueue)
   {
      IntRemoveFocusMessageQueue(MessageQueue);
   }
   if (gpqForegroundPrev == MessageQueue)
   {
      gpqForegroundPrev = NULL;
   }
   if (gpqCursor == MessageQueue)
   {
      gpqCursor = NULL;
   }
}

PUSER_MESSAGE_QUEUE FASTCALL
MsqCreateMessageQueue(PTHREADINFO pti)
{
   PUSER_MESSAGE_QUEUE MessageQueue;

   MessageQueue = ExAllocatePoolWithTag(NonPagedPool,
                                        sizeof(*MessageQueue),
                                        USERTAG_Q);

   if (!MessageQueue)
   {
      return NULL;
   }

   RtlZeroMemory(MessageQueue, sizeof(*MessageQueue));
   /* hold at least one reference until it'll be destroyed */
   IntReferenceMessageQueue(MessageQueue);
   /* initialize the queue */
   if (!MsqInitializeMessageQueue(pti, MessageQueue))
   {
      IntDereferenceMessageQueue(MessageQueue);
      return NULL;
   }

   return MessageQueue;
}

VOID FASTCALL
MsqDestroyMessageQueue(_In_ PTHREADINFO pti)
{
   PDESKTOP desk;
   PUSER_MESSAGE_QUEUE MessageQueue = pti->MessageQueue;

   NT_ASSERT(MessageQueue != NULL);
   /* Other threads attached through AttachThreadInput stay on the queue when this one leaves it (it attaches
      to another thread, or it ends while still attached): the queue lives on for them, and is not in
      destroy. Marked so, it took no more posted messages, mouse input or wakes for them (MsqPostMessage,
      MsqWakeQueue): a thread waiting on it for the answer of a message it sent, or for input, waited for
      good. */
   if (MessageQueue->cThreads <= 1)
      MessageQueue->QF_flags |= QF_INDESTROY;
   else
      IntQueueForgetThreadWindows(MessageQueue, pti);

   /* remove the message queue from any desktops */
   if ((desk = InterlockedExchangePointer((PVOID*)&MessageQueue->Desktop, 0)))
   {
      (void)InterlockedExchangePointer((PVOID*)&desk->ActiveMessageQueue, 0);
      IntDereferenceMessageQueue(MessageQueue);
   }

   /* clean it up */
   MsqCleanupMessageQueue(pti);

   /* decrease the reference counter, if it hits zero, the queue will be freed */
   _PRAGMA_WARNING_SUPPRESS(__WARNING_USING_UNINIT_VAR);
   IntDereferenceMessageQueue(MessageQueue);
}

LPARAM FASTCALL
MsqSetMessageExtraInfo(LPARAM lParam)
{
   LPARAM Ret;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE MessageQueue;

   pti = PsGetCurrentThreadWin32Thread();
   MessageQueue = pti->MessageQueue;
   if(!MessageQueue)
   {
      return 0;
   }

   Ret = MessageQueue->ExtraInfo;
   MessageQueue->ExtraInfo = lParam;

   return Ret;
}

LPARAM FASTCALL
MsqGetMessageExtraInfo(VOID)
{
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE MessageQueue;

   pti = PsGetCurrentThreadWin32Thread();
   MessageQueue = pti->MessageQueue;
   if(!MessageQueue)
   {
      return 0;
   }

   return MessageQueue->ExtraInfo;
}

// ReplyMessage is called by the thread receiving the window message.
BOOL FASTCALL
co_MsqReplyMessage( LRESULT lResult )
{
   PUSER_SENT_MESSAGE Message;
   PTHREADINFO pti;

   pti = PsGetCurrentThreadWin32Thread();
   Message = pti->pusmCurrent;

   if (!Message) return FALSE;

   if (Message->QS_Flags & QS_SMRESULT) return FALSE;

   //     SendMessageXxx  || Callback msg and not a notify msg
   if (Message->ptiSender || Message->CompletionCallback)
   {
      Message->lResult = lResult;
      Message->QS_Flags |= QS_SMRESULT;
   // See co_MsqDispatchOneSentMessage, change bits already accounted for and cleared and this msg is going away..
   }
   return TRUE;
}

HWND FASTCALL
MsqSetStateWindow(PTHREADINFO pti, ULONG Type, HWND hWnd)
{
   HWND Prev;
   PUSER_MESSAGE_QUEUE MessageQueue;

   MessageQueue = pti->MessageQueue;

   switch(Type)
   {
      case MSQ_STATE_CAPTURE:
         Prev = MessageQueue->spwndCapture ? UserHMGetHandle(MessageQueue->spwndCapture) : 0;
         MessageQueue->spwndCapture = ValidateHwndNoErr(hWnd);
         return Prev;
      case MSQ_STATE_ACTIVE:
         Prev = MessageQueue->spwndActive ? UserHMGetHandle(MessageQueue->spwndActive) : 0;
         MessageQueue->spwndActive = ValidateHwndNoErr(hWnd);
         return Prev;
      case MSQ_STATE_FOCUS:
         Prev = MessageQueue->spwndFocus ? UserHMGetHandle(MessageQueue->spwndFocus) : 0;
         MessageQueue->spwndFocus = ValidateHwndNoErr(hWnd);
         return Prev;
      case MSQ_STATE_MENUOWNER:
         Prev = MessageQueue->MenuOwner;
         MessageQueue->MenuOwner = hWnd;
         return Prev;
      case MSQ_STATE_MOVESIZE:
         Prev = MessageQueue->MoveSize;
         MessageQueue->MoveSize = hWnd;
         return Prev;
      case MSQ_STATE_CARET:
         Prev = MessageQueue->CaretInfo.hWnd;
         MessageQueue->CaretInfo.hWnd = hWnd;
         return Prev;
   }

   return NULL;
}

VOID FASTCALL
MsqReleaseModifierKeys(PUSER_MESSAGE_QUEUE MessageQueue)
{
    WORD ModifierKeys[] = { VK_LCONTROL, VK_RCONTROL, VK_CONTROL,
                            VK_LMENU,    VK_RMENU,    VK_MENU,
                            VK_LSHIFT,   VK_RSHIFT,   VK_SHIFT };
    UINT i;

    for (i = 0; i < _countof(ModifierKeys); ++i)
    {
        if (IS_KEY_DOWN(MessageQueue->afKeyState, ModifierKeys[i]))
            SET_KEY_DOWN(MessageQueue->afKeyState, ModifierKeys[i], FALSE);
    }
}

SHORT
APIENTRY
NtUserGetKeyState(INT key)
{
   DWORD Ret;

   UserEnterShared();

   Ret = UserGetKeyState(key);

   UserLeave();

   return (SHORT)Ret;
}


DWORD
APIENTRY
NtUserGetKeyboardState(LPBYTE lpKeyState)
{
   DWORD i, ret = TRUE;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE MessageQueue;

   UserEnterShared();

   pti = PsGetCurrentThreadWin32Thread();
   MessageQueue = pti->MessageQueue;

   _SEH2_TRY
   {
       /* Probe and copy key state to an array */
       ProbeForWrite(lpKeyState, 256 * sizeof(BYTE), 1);
       for (i = 0; i < 256; ++i)
       {
           lpKeyState[i] = 0;
           if (IS_KEY_DOWN(MessageQueue->afKeyState, i))
               lpKeyState[i] |= KS_DOWN_BIT;
           if (IS_KEY_LOCKED(MessageQueue->afKeyState, i))
               lpKeyState[i] |= KS_LOCK_BIT;
       }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       SetLastNtError(_SEH2_GetExceptionCode());
       ret = FALSE;
   }
   _SEH2_END;

   UserLeave();

   return ret;
}

BOOL
APIENTRY
NtUserSetKeyboardState(LPBYTE pKeyState)
{
   UINT i;
   BOOL bRet = TRUE;
   PTHREADINFO pti;
   PUSER_MESSAGE_QUEUE MessageQueue;

   UserEnterExclusive();

   pti = PsGetCurrentThreadWin32Thread();
   MessageQueue = pti->MessageQueue;

   _SEH2_TRY
   {
       ProbeForRead(pKeyState, 256 * sizeof(BYTE), 1);
       for (i = 0; i < 256; ++i)
       {
            /* A mouse button that was up and is marked down here (3 is VK_CANCEL, which no mouse button has) */
            if (i >= VK_LBUTTON && i <= VK_XBUTTON2)
            {
                if (!(pKeyState[i] & KS_DOWN_BIT))
                    MessageQueue->fButtonsSetByProgram &= ~(1 << i);
                else if (!IS_KEY_DOWN(MessageQueue->afKeyState, i))
                    MessageQueue->fButtonsSetByProgram |= 1 << i;
            }
            SET_KEY_DOWN(MessageQueue->afKeyState, i, pKeyState[i] & KS_DOWN_BIT);
            SET_KEY_LOCKED(MessageQueue->afKeyState, i, pKeyState[i] & KS_LOCK_BIT);
       }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       SetLastNtError(_SEH2_GetExceptionCode());
       bRet = FALSE;
   }
   _SEH2_END;

   UserLeave();

   return bRet;
}

/* EOF */

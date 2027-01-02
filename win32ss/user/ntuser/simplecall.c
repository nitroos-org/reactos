/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          NtUserCallXxx call stubs
 * FILE:             win32ss/user/ntuser/simplecall.c
 * PROGRAMERS:       Ge van Geldorp (ge@gse.nl)
 *                   Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include <win32k.h>

DBG_DEFAULT_CHANNEL(UserMisc);

/* Registered logon process ID */
HANDLE gpidLogon = 0;

/* The caller runs as LocalSystem and has the TCB privilege enabled */
static BOOLEAN
IntCallerIsTrustedSystem(VOID)
{
    PTOKEN_USER TokenUser = NULL;
    BOOLEAN System;

    if (!SeSinglePrivilegeCheck(SeExports->SeTcbPrivilege, UserMode))
        return FALSE;

    IntQueryUserSecurityIdentification(&TokenUser);
    if (!TokenUser)
        return FALSE;

    System = RtlEqualSid(TokenUser->User.Sid, SeExports->SeLocalSystemSid);
    IntFreeSecurityBuffer(TokenUser);
    return System;
}

/*
 * Registers or unregisters the logon process of the session. The registered process is the one the window
 * station and desktop code lets lock and unlock the window station, leave a locked one and read a desktop
 * that has no input, so who may set it is decided here and not by the caller:
 *
 * - register: the subsystem process of the session for any process of the session, or a process that runs as
 *   LocalSystem with the TCB privilege enabled for itself only. The registered process is a process that has
 *   its window manager state: when it ends, that state is destroyed and the registration is cleared with it
 *   (UserProcessDestroy), so the stored id never names a later process.
 * - unregister: the registered process itself, or the subsystem process.
 *
 * Anyone else gets ERROR_ACCESS_DENIED and nothing changes.
 */
BOOL FASTCALL
co_IntRegisterLogonProcess(HANDLE ProcessId, BOOL Register)
{
    NTSTATUS Status;
    PEPROCESS Process;
    BOOLEAN Subsystem = (gpepCSRSS != NULL && PsGetCurrentProcess() == gpepCSRSS);
    BOOLEAN HasUserState;

    if (Register)
    {
        if (!Subsystem &&
            (ProcessId != PsGetCurrentProcessId() || !IntCallerIsTrustedSystem()))
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }

        Status = PsLookupProcessByProcessId(ProcessId, &Process);
        if (!NT_SUCCESS(Status))
        {
            EngSetLastError(RtlNtStatusToDosError(Status));
            return FALSE;
        }
        ProcessId = Process->UniqueProcessId;
        HasUserState = (PsGetProcessWin32Process(Process) != NULL) &&
                       (PsGetProcessSessionId(Process) == PsGetCurrentProcessSessionId());
        ObDereferenceObject(Process);
        if (!HasUserState)
        {
            /* Its end would not clear the registration */
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        /* Register the logon process */
        if (gpidLogon != 0)
            return FALSE;

        gpidLogon = ProcessId;
    }
    else
    {
        if (!Subsystem && (gpidLogon == 0 || PsGetCurrentProcessId() != gpidLogon))
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }

        /* Deregister the logon process */
        if (gpidLogon == 0 || gpidLogon != ProcessId)
            return FALSE;

        gpidLogon = 0;
    }

    return TRUE;
}

/*
 * @unimplemented
 */
DWORD_PTR
APIENTRY
NtUserCallNoParam(DWORD Routine)
{
    DWORD_PTR Result = 0;

    TRACE("Enter NtUserCallNoParam\n");

    /* The power callout worker takes the USER lock itself */
    if (Routine == NOPARAM_ROUTINE_USERPWRCALLOUTWORKER)
        return IntUserPowerCalloutWorker();

    /* Read-only routines only need a shared lock; the rest stay exclusive */
    switch (Routine)
    {
        case NOPARAM_ROUTINE_GETMSESSAGEPOS:
        case NOPARAM_ROUTINE_GETIMESHOWSTATUS:
        case NOPARAM_ROUTINE_ISCONSOLEMODE:
            UserEnterShared();
            break;
        default:
            UserEnterExclusive();
            break;
    }

    switch (Routine)
    {
        case NOPARAM_ROUTINE_CREATEMENU:
            Result = (DWORD_PTR)UserCreateMenu(GetW32ThreadInfo()->rpdesk, FALSE);
            break;

        case NOPARAM_ROUTINE_CREATEMENUPOPUP:
            Result = (DWORD_PTR)UserCreateMenu(GetW32ThreadInfo()->rpdesk, TRUE);
            break;

        case NOPARAM_ROUTINE_DESTROY_CARET:
            Result = (DWORD_PTR)co_IntDestroyCaret(PsGetCurrentThread()->Tcb.Win32Thread);
            if (!Result)
            {
                /* The thread has no caret */
                EngSetLastError(ERROR_ACCESS_DENIED);
            }
            break;

        case NOPARAM_ROUTINE_INIT_MESSAGE_PUMP:
            Result = (DWORD_PTR)IntInitMessagePumpHook();
            break;

        case NOPARAM_ROUTINE_UNINIT_MESSAGE_PUMP:
            Result = (DWORD_PTR)IntUninitMessagePumpHook();
            break;

        case NOPARAM_ROUTINE_MSQCLEARWAKEMASK:
            Result = (DWORD_PTR)IntMsqClearWakeMask();
            break;

        case NOPARAM_ROUTINE_GETMSESSAGEPOS:
        {
            PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
            Result = (DWORD_PTR)MAKELONG(pti->ptLast.x, pti->ptLast.y);
            break;
        }

        case NOPARAM_ROUTINE_RELEASECAPTURE:
            Result = (DWORD_PTR)IntReleaseCapture();
            break;

        case NOPARAM_ROUTINE_LOADUSERAPIHOOK:
            Result = UserLoadApiHook();
            break;

        case NOPARAM_ROUTINE_ZAPACTIVEANDFOUS:
        {
            PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
            TRACE("Zapping the Active and Focus window out of the Queue!\n");
            pti->MessageQueue->spwndFocus = NULL;
            pti->MessageQueue->spwndActive = NULL;
            Result = 0;
            break;
        }

        case NOPARAM_ROUTINE_GETIMESHOWSTATUS:
            Result = !!gfIMEShowStatus;
            break;

        /* this is a ReactOS only case and is needed for gui-on-demand */
        case NOPARAM_ROUTINE_ISCONSOLEMODE:
            Result = (ScreenDeviceContext == NULL);
            break;

        case NOPARAM_ROUTINE_UPDATEPERUSERIMMENABLING:
            if (UserIsIMMEnabled())
                gpsi->dwSRVIFlags |= SRVINFO_IMM32;
            else
                gpsi->dwSRVIFlags &= ~SRVINFO_IMM32;

            Result = TRUE; // Always return TRUE.
            break;

        default:
            ERR("Calling invalid routine number 0x%x in NtUserCallNoParam\n", Routine);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            break;
    }

    TRACE("Leave NtUserCallNoParam, ret=%p\n",(PVOID)Result);
    UserLeave();

    return Result;
}


/*
 * @implemented
 */
DWORD_PTR
APIENTRY
NtUserCallOneParam(
    DWORD_PTR Param,
    DWORD Routine)
{
    DWORD_PTR Result;

    TRACE("Enter NtUserCallOneParam\n");

    /* Read-only routines only need a shared lock; the rest stay exclusive */
    switch (Routine)
    {
        case ONEPARAM_ROUTINE_GETDESKTOPMAPPING:
        case ONEPARAM_ROUTINE_WINDOWFROMDC:
        case ONEPARAM_ROUTINE_GETKEYBOARDTYPE:
        case ONEPARAM_ROUTINE_GETKEYBOARDLAYOUT:
        case ONEPARAM_ROUTINE_ENUMCLIPBOARDFORMATS:
        case ONEPARAM_ROUTINE_GETCURSORPOS:
        case ONEPARAM_ROUTINE_GETPROCDEFLAYOUT:
            UserEnterShared();
            break;
        default:
            UserEnterExclusive();
            break;
    }

    switch (Routine)
    {
        case ONEPARAM_ROUTINE_POSTQUITMESSAGE:
        {
            PTHREADINFO pti;
            pti = PsGetCurrentThreadWin32Thread();
            MsqPostQuitMessage(pti, Param);
            Result = TRUE;
            break;
        }

        case ONEPARAM_ROUTINE_BEGINDEFERWNDPOS:
        {
            PSMWP psmwp;
            HDWP hDwp = NULL;
            INT count = (INT)Param;
            SIZE_T cbList;

            if (count < 0)
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                Result = 0;
                break;
            }

            /* Windows allows zero count, in which case it allocates context for 8 moves */
            if (count == 0) count = 8;

            /* The size of the list in bytes has to be a size: a count for which it is not gets no list */
            if (!NT_SUCCESS(RtlSIZETMult((SIZE_T)count, sizeof(CVR), &cbList)))
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                Result = 0;
                break;
            }

            /* The list belongs to this process: it counts as one of its user objects and
               goes with the process if it is never ended (UserDestroyDeferWindowPos) */
            psmwp = (PSMWP)UserCreateObject(gHandleTable,
                                            NULL,
                                            PsGetCurrentThreadWin32Thread(),
                                            (PHANDLE)&hDwp,
                                            TYPE_SETWINDOWPOS,
                                            sizeof(SMWP));
            if (!psmwp)
            {
                Result = 0;
                break;
            }

            psmwp->acvr = ExAllocatePoolWithTag(PagedPool, cbList, USERTAG_SWP);
            if (!psmwp->acvr)
            {
                /* Both references go: the one of this call and the one of the handle */
                UserDereferenceObject(psmwp);
                UserDeleteObject(hDwp, TYPE_SETWINDOWPOS);
                Result = 0;
                break;
            }

            RtlZeroMemory(psmwp->acvr, cbList);
            psmwp->bHandle = TRUE;
            psmwp->ccvr = 0;          // actualCount
            psmwp->ccvrAlloc = count; // suggestedCount
            Result = (DWORD_PTR)hDwp;
            break;
        }

        case ONEPARAM_ROUTINE_SHOWCURSOR:
            Result = (DWORD_PTR)UserShowCursor((BOOL)Param);
            break;

        case ONEPARAM_ROUTINE_GETDESKTOPMAPPING:
        {
            PTHREADINFO ti;
            ti = GetW32ThreadInfo();
            if (ti != NULL)
            {
                /* Try convert the pointer to a user mode pointer if the desktop is
                   mapped into the process */
                Result = (DWORD_PTR)DesktopHeapAddressToUser((PVOID)Param);
            }
            else
            {
                Result = 0;
            }
            break;
        }

        case ONEPARAM_ROUTINE_WINDOWFROMDC:
            Result = (DWORD_PTR)IntWindowFromDC((HDC)Param);
            break;

        case ONEPARAM_ROUTINE_SWAPMOUSEBUTTON:
        {
            Result = gspv.bMouseBtnSwap;
            gspv.bMouseBtnSwap = Param ? TRUE : FALSE;
            gpsi->aiSysMet[SM_SWAPBUTTON] = gspv.bMouseBtnSwap;
            break;
        }

        case ONEPARAM_ROUTINE_SETCARETBLINKTIME:
            Result = (DWORD_PTR)IntSetCaretBlinkTime((UINT)Param);
            break;

        case ONEPARAM_ROUTINE_SETMESSAGEEXTRAINFO:
            Result = (DWORD_PTR)MsqSetMessageExtraInfo((LPARAM)Param);
            break;

        case ONEPARAM_ROUTINE_CREATEEMPTYCUROBJECT:
        {
            if (!(Result = (DWORD_PTR)IntCreateCurIconHandle((DWORD)Param)))
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                Result = 0;
            }
            break;
        }

#if DBG
        case ONEPARAM_ROUTINE_SETRAWINPUTSERIAL:
            /* Test hook of checked builds only: puts the raw input handle counter near its wrap */
            Result = UserRawInputSetSerial((ULONG)Param);
            break;
#endif

        case ONEPARAM_ROUTINE_ENABLEPROCWNDGHSTING:
        {
            BOOL Enable;
            PPROCESSINFO Process = PsGetCurrentProcessWin32Process();

            if (Process != NULL)
            {
                Enable = (BOOL)(Param != 0);

                if (Enable)
                {
                    Process->W32PF_flags &= ~W32PF_NOWINDOWGHOSTING;
                }
                else
                {
                    Process->W32PF_flags |= W32PF_NOWINDOWGHOSTING;
                }

                Result = TRUE;
                break;
            }

            Result = FALSE;
            break;
        }

        case ONEPARAM_ROUTINE_GETINPUTEVENT:
            Result = (DWORD_PTR)IntMsqSetWakeMask(Param);
            break;

        case ONEPARAM_ROUTINE_ROS_MSGWAIT:
            Result = (DWORD_PTR)co_MsqMsgWait((PMSGWAITINFO)Param);
            break;

        case ONEPARAM_ROUTINE_GETKEYBOARDTYPE:
            Result = UserGetKeyboardType(Param);
            break;

        case ONEPARAM_ROUTINE_GETKEYBOARDLAYOUT:
            Result = (DWORD_PTR)UserGetKeyboardLayout(Param);
            break;

        case ONEPARAM_ROUTINE_RELEASEDC:
            Result = UserReleaseDC(NULL, (HDC) Param, FALSE);
            break;

        case ONEPARAM_ROUTINE_REALIZEPALETTE:
            Result = UserRealizePalette((HDC) Param);
            break;

        case ONEPARAM_ROUTINE_GETQUEUESTATUS:
        {
            Result = IntGetQueueStatus((DWORD)Param);
            break;
        }

        case ONEPARAM_ROUTINE_ENUMCLIPBOARDFORMATS:
            Result = UserEnumClipboardFormats(Param);
            break;

        case ONEPARAM_ROUTINE_GETCURSORPOS:
        {
            PPOINTL pptl;
            PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
            Result = TRUE;
            /* "The input desktop must be the current desktop when you call GetCursorPos" (learn.microsoft.com):
               Windows Server 2022 fails with ERROR_ACCESS_DENIED and leaves the point untouched (row W-C1) */
            if (!IntIsThreadOnInputDesktop(pti))
            {
                EngSetLastError(ERROR_ACCESS_DENIED);
                Result = FALSE;
                break;
            }
            _SEH2_TRY
            {
                ProbeForWrite((POINT*)Param,sizeof(POINT),1);
               pptl = (PPOINTL)Param;
               *pptl = gpsi->ptCursor;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Result = FALSE;
            }
            _SEH2_END;
            break;
        }

        case ONEPARAM_ROUTINE_SETPROCDEFLAYOUT:
        {
            PPROCESSINFO ppi;
            if (Param & LAYOUT_ORIENTATIONMASK || Param == LAYOUT_LTR)
            {
                ppi = PsGetCurrentProcessWin32Process();
                ppi->dwLayout = Param;
                Result = TRUE;
                break;
            }
            EngSetLastError(ERROR_INVALID_PARAMETER);
            Result = FALSE;
            break;
        }

        case ONEPARAM_ROUTINE_GETPROCDEFLAYOUT:
        {
            PPROCESSINFO ppi;
            PDWORD pdwLayout;
            Result = TRUE;

            if (PsGetCurrentProcess() == gpepCSRSS)
            {
                EngSetLastError(ERROR_INVALID_ACCESS);
                Result = FALSE;
                break;
            }

            ppi = PsGetCurrentProcessWin32Process();
            _SEH2_TRY
            {
               pdwLayout = (PDWORD)Param;
               ProbeForWrite(pdwLayout, sizeof(*pdwLayout), 1);
               *pdwLayout = ppi->dwLayout;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastNtError(_SEH2_GetExceptionCode());
                Result = FALSE;
            }
            _SEH2_END;
            break;
        }

        case ONEPARAM_ROUTINE_REPLYMESSAGE:
            Result = co_MsqReplyMessage((LRESULT)Param);
            break;

        case ONEPARAM_ROUTINE_MESSAGEBEEP:
            /* TODO: Implement sound sentry */
            Result = UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_MESSAGE_BEEP, Param);
           break;

        case ONEPARAM_ROUTINE_CREATESYSTEMTHREADS:
            /* A thread becomes the raw input thread, the desktop thread or the ghost thread of the session
               here: only a thread of the subsystem process, which is the one asked to make it
               (UserCreateSystemThread). Anyone else is refused before the pending threads are looked at. */
            if (gpepCSRSS == NULL || PsGetCurrentProcess() != gpepCSRSS)
            {
                EngSetLastError(ERROR_ACCESS_DENIED);
                Result = 0;
                break;
            }
            Result = UserSystemThreadProc(Param);
            break;

        case ONEPARAM_ROUTINE_LOCKFOREGNDWINDOW:
            Result = (DWORD_PTR)IntLockSetForegroundWindow(Param);
            break;

        case ONEPARAM_ROUTINE_ALLOWSETFOREGND:
            Result = (DWORD_PTR)IntAllowSetForegroundWindow(Param);
            break;

        default:
            ERR("Calling invalid routine number 0x%x in NtUserCallOneParam(), Param=0x%x\n",
                Routine, Param);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            Result = 0;
            break;
    }

   TRACE("Leave NtUserCallOneParam, ret=%p\n", (PVOID)Result);
   UserLeave();

   return Result;
}


/*
 * @implemented
 */
DWORD_PTR
APIENTRY
NtUserCallTwoParam(
    DWORD_PTR Param1,
    DWORD_PTR Param2,
    DWORD Routine)
{
    PWND Window;
    DWORD_PTR Ret;
    TRACE("Enter NtUserCallTwoParam\n");
    UserEnterExclusive();

    switch (Routine)
    {
        case TWOPARAM_ROUTINE_REDRAWTITLE:
        {
            Window = UserGetWindowObject((HWND)Param1);
            /* An invalid handle (the frame of an MDI client that went, for one) */
            if (!Window)
            {
                Ret = 0;
                break;
            }
            Ret = (DWORD_PTR)UserPaintCaption(Window, (INT)Param2);
            break;
        }

        case TWOPARAM_ROUTINE_SETMENUBARHEIGHT:
        {
            PMENU MenuObject = IntGetMenuObject((HMENU)Param1);
            if (!MenuObject)
            {
                Ret = 0;
                break;
            }

            if (Param2 > 0)
            {
                Ret = (MenuObject->cyMenu == (int)Param2);
                MenuObject->cyMenu = (int)Param2;
            }
            else
                Ret = (DWORD_PTR)MenuObject->cyMenu;
            IntReleaseMenuObject(MenuObject);
            break;
        }

        case TWOPARAM_ROUTINE_SETGUITHRDHANDLE:
            /* The capture, active, focus, menu owner, move/size and caret windows of a queue are set by the
               window manager alone (SetCapture, SetFocus, SetActiveWindow, the menu and move/size loops, the
               caret calls), each with its own checks. Nothing in the system uses this request: it is
               refused and changes nothing. */
            EngSetLastError(ERROR_ACCESS_DENIED);
            Ret = 0;
            break;

        case TWOPARAM_ROUTINE_ENABLEWINDOW:
            Ret = IntEnableWindow((HWND)Param1, (BOOL)Param2);
            break;

        case TWOPARAM_ROUTINE_SHOWOWNEDPOPUPS:
        {
            Window = UserGetWindowObject((HWND)Param1);
            if (!Window)
            {
                Ret = 0;
                break;
            }

            Ret = (DWORD_PTR)IntShowOwnedPopups(Window, (BOOL)Param2);
            break;
        }

        case TWOPARAM_ROUTINE_ROS_UPDATEUISTATE:
        {
            WPARAM wParam;
            Window = UserGetWindowObject((HWND)Param1);
            if (!Window)
            {
                Ret = 0;
                break;
            }

            /* Unpack wParam */
            wParam = MAKEWPARAM((Param2 >> 3) & 0x3,
                                Param2 & (UISF_HIDEFOCUS | UISF_HIDEACCEL | UISF_ACTIVE));

            Ret = UserUpdateUiState(Window, wParam);
            break;
        }

        case TWOPARAM_ROUTINE_SWITCHTOTHISWINDOW:
        {
            HWND hwnd = (HWND)Param1;
            BOOL fAltTab = (BOOL)Param2;
            USER_REFERENCE_ENTRY Ref;

            Ret = 0;
            Window = UserGetWindowObject(hwnd);
            if (!Window)
                break;

            /* Activation sends messages to the window's thread, which may destroy it meanwhile */
            UserRefObjectCo(Window, &Ref);
            if (gpqForeground && !fAltTab)
            {
                PWND pwndActive = gpqForeground->spwndActive;
                if (pwndActive && !(pwndActive->ExStyle & WS_EX_TOPMOST))
                {
                    USER_REFERENCE_ENTRY RefActive;

                    UserRefObjectCo(pwndActive, &RefActive);
                    co_WinPosSetWindowPos(pwndActive, HWND_BOTTOM, 0, 0, 0, 0,
                                          SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                                          SWP_ASYNCWINDOWPOS);
                    UserDerefObjectCo(pwndActive);
                }

                UserSetActiveWindow(Window);
            }
            else
            {
                co_IntSetForegroundWindowMouse(Window);

                if (fAltTab && (Window->style & WS_MINIMIZE) && !(Window->state & WNDS_DESTROYED))
                {
                    MSG msg = { UserHMGetHandle(Window), WM_SYSCOMMAND, SC_RESTORE, 0 };
                    MsqPostMessage(Window->head.pti, &msg, FALSE, QS_POSTMESSAGE, 0, 0);
                }
            }
            UserDerefObjectCo(Window);
            break;
        }

        case TWOPARAM_ROUTINE_SETCARETPOS:
            Ret = (DWORD_PTR)co_IntSetCaretPos((int)Param1, (int)Param2);
            if (!Ret)
            {
                /* The thread has no caret */
                EngSetLastError(ERROR_ACCESS_DENIED);
            }
            break;

        case TWOPARAM_ROUTINE_REGISTERLOGONPROCESS:
            Ret = (DWORD_PTR)co_IntRegisterLogonProcess((HANDLE)Param1, (BOOL)Param2);
            break;

        case TWOPARAM_ROUTINE_SETCURSORPOS:
            /* Only from the desktop that has the input: Windows Server 2022 returns FALSE without a last
               error and does not move the cursor (row W-C2) */
            if (!IntIsThreadOnInputDesktop(PsGetCurrentThreadWin32Thread()))
            {
                Ret = FALSE;
                break;
            }
            Ret = (DWORD_PTR)UserSetCursorPos((int)Param1, (int)Param2, 0, 0, FALSE);
            break;

        case TWOPARAM_ROUTINE_UNHOOKWINDOWSHOOK:
            Ret = IntUnhookWindowsHook((int)Param1, (HOOKPROC)Param2);
            break;

        default:
            ERR("Calling invalid routine number 0x%x in NtUserCallTwoParam(), Param1=0x%x Parm2=0x%x\n",
                Routine, Param1, Param2);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            Ret = 0;
    }


    TRACE("Leave NtUserCallTwoParam, ret=%p\n", (PVOID)Ret);
    UserLeave();

    return Ret;
}


/*
 * @unimplemented
 */
BOOL
APIENTRY
NtUserCallHwndLock(
    HWND hWnd,
    DWORD Routine)
{
    BOOL Ret = FALSE;
    PWND Window;
    USER_REFERENCE_ENTRY Ref;

    TRACE("Enter NtUserCallHwndLock\n");
    UserEnterExclusive();

    if (!(Window = UserGetWindowObject(hWnd)))
    {
        Ret = FALSE;
        goto Exit;
    }

    UserRefObjectCo(Window, &Ref);

    /* FIXME: Routine can be 0x53 - 0x5E */
    switch (Routine)
    {
        case HWNDLOCK_ROUTINE_ARRANGEICONICWINDOWS:
            co_WinPosArrangeIconicWindows(Window);
            break;

        case HWNDLOCK_ROUTINE_DRAWMENUBAR:
        {
            TRACE("HWNDLOCK_ROUTINE_DRAWMENUBAR\n");
            Ret = TRUE;
            if ((Window->style & (WS_CHILD | WS_POPUP)) != WS_CHILD)
                co_WinPosSetWindowPos(Window,
                                      HWND_DESKTOP,
                                      0, 0, 0, 0,
                                      SWP_NOSIZE |
                                      SWP_NOMOVE |
                                      SWP_NOZORDER |
                                      SWP_NOACTIVATE |
                                      SWP_FRAMECHANGED);
            break;
        }

        case HWNDLOCK_ROUTINE_REDRAWFRAME:
            co_WinPosSetWindowPos(Window,
                                  HWND_DESKTOP,
                                  0, 0, 0, 0,
                                  SWP_NOSIZE |
                                  SWP_NOMOVE |
                                  SWP_NOZORDER |
                                  SWP_NOACTIVATE |
                                  SWP_FRAMECHANGED);
            Ret = TRUE;
            break;

        case HWNDLOCK_ROUTINE_REDRAWFRAMEANDHOOK:
            co_WinPosSetWindowPos(Window,
                                  HWND_DESKTOP,
                                  0, 0, 0, 0,
                                  SWP_NOSIZE |
                                  SWP_NOMOVE |
                                  SWP_NOZORDER |
                                  SWP_NOACTIVATE |
                                  SWP_FRAMECHANGED);
            if (!Window->spwndOwner && !IntGetParent(Window))
            {
                co_IntShellHookNotify(HSHELL_REDRAW, (WPARAM)hWnd, FALSE); // FIXME Flashing?
            }
            Ret = TRUE;
            break;

        case HWNDLOCK_ROUTINE_SETFOREGROUNDWINDOW:
            TRACE("co_IntSetForegroundWindow 1 0x%p\n", hWnd);
            UserEndAppStarting(Window);
            Ret = co_IntSetForegroundWindow(Window);
            TRACE("co_IntSetForegroundWindow 2 0x%p\n", hWnd);
            break;

        case HWNDLOCK_ROUTINE_SETFOREGROUNDWINDOWMOUSE:
            TRACE("co_IntSetForegroundWindow M 1 0x%p\n", hWnd);
            Ret = co_IntSetForegroundWindowMouse(Window);
            TRACE("co_IntSetForegroundWindow M 2 0x%p\n", hWnd);
            break;

        case HWNDLOCK_ROUTINE_UPDATEWINDOW:
            co_IntUpdateWindows(Window, RDW_ALLCHILDREN, FALSE);
            Ret = TRUE;
            break;

        case HWNDLOCK_ROUTINE_CHECKIMESHOWSTATUSINTHRD:
            IntCheckImeShowStatusInThread(Window);
            break;
    }

    UserDerefObjectCo(Window);

Exit:
    TRACE("Leave NtUserCallHwndLock, ret=%u\n", Ret);
    UserLeave();

    return Ret;
}

/*
 * @unimplemented
 */
HWND
APIENTRY
NtUserCallHwndOpt(
    HWND hWnd,
    DWORD Routine)
{
    switch (Routine)
    {
        case HWNDOPT_ROUTINE_SETPROGMANWINDOW:
            GetW32ThreadInfo()->pDeskInfo->hProgmanWindow = hWnd;
            break;

        case HWNDOPT_ROUTINE_SETTASKMANWINDOW:
            GetW32ThreadInfo()->pDeskInfo->hTaskManWindow = hWnd;
            break;
    }

    return hWnd;
}

DWORD_PTR
APIENTRY
NtUserCallHwnd(
    HWND hWnd,
    DWORD Routine)
{
    switch (Routine)
    {
        case HWND_ROUTINE_GETWNDCONTEXTHLPID:
        {
            PWND Window;
            DWORD HelpId;

            UserEnterShared();

            if (!(Window = UserGetWindowObject(hWnd)))
            {
                UserLeave();
                return 0;
            }

            HelpId = HandleToUlong(UserGetProp(Window, gpsi->atomContextHelpIdProp, TRUE));

            UserLeave();
            return HelpId;
        }

        /* The shell hook lists are walked, changed and freed under the exclusive USER lock: an
           entry inserted or freed without it can be freed while another processor walks the list */
        case HWND_ROUTINE_REGISTERSHELLHOOKWINDOW:
        {
            PWND Window;
            BOOL Ret = FALSE;

            UserEnterExclusive();
            if ((Window = UserGetWindowObject(hWnd)))
                Ret = IntRegisterShellHookWindow(Window);
            UserLeave();
            return Ret;
        }

        case HWND_ROUTINE_DEREGISTERSHELLHOOKWINDOW:
        {
            PWND Window;
            BOOL Ret = FALSE;

            UserEnterExclusive();
            if ((Window = UserGetWindowObject(hWnd)))
                Ret = IntDeRegisterShellHookWindow(Window);
            UserLeave();
            return Ret;
        }

        case HWND_ROUTINE_SETMSGBOX:
        {
            PWND Window;
            UserEnterExclusive();
            if ((Window = UserGetWindowObject(hWnd)))
            {
                Window->state |= WNDS_MSGBOX;
            }
            UserLeave();
            return FALSE;
        }

        case HWND_ROUTINE_DWP_GETENABLEDPOPUP:
        {
            PWND pWnd;
            UserEnterShared();
            pWnd = UserGetWindowObject(hWnd);
            if (pWnd)
                pWnd = DWP_GetEnabledPopup(pWnd);
            UserLeave();
            return (DWORD_PTR)pWnd;
        }
    }

    STUB;

    return 0;
}

DWORD
APIENTRY
NtUserCallHwndParam(
    HWND hWnd,
    DWORD_PTR Param,
    DWORD Routine)
{

    switch (Routine)
    {
        case HWNDPARAM_ROUTINE_KILLSYSTEMTIMER:
        {
            DWORD ret;

            UserEnterExclusive();
            ret = IntKillTimer(UserGetWindowObject(hWnd), (UINT_PTR)Param, TRUE);
            UserLeave();
            return ret;
        }

        case HWNDPARAM_ROUTINE_SETWNDCONTEXTHLPID:
        {
            PWND Window;

            UserEnterExclusive();
            if (!(Window = UserGetWindowObject(hWnd)))
            {
                UserLeave();
                return FALSE;
            }

            if (Param)
                UserSetProp(Window, gpsi->atomContextHelpIdProp, (HANDLE)Param, TRUE);
            else
                UserRemoveProp(Window, gpsi->atomContextHelpIdProp, TRUE);

            UserLeave();
            return TRUE;
        }

        case HWNDPARAM_ROUTINE_SETDIALOGPOINTER:
        {
            PWND pWnd;
            USER_REFERENCE_ENTRY Ref;

            UserEnterExclusive();

            if (!(pWnd = UserGetWindowObject(hWnd)))
            {
                UserLeave();
                return 0;
            }
            UserRefObjectCo(pWnd, &Ref);

            if (pWnd->head.pti->ppi == PsGetCurrentProcessWin32Process() &&
                pWnd->cbwndExtra >= DLGWINDOWEXTRA &&
                !(pWnd->state & WNDS_SERVERSIDEWINDOWPROC))
            {
                pWnd->DialogPointer = (PVOID)Param;
                if (Param)
                {
                    if (!pWnd->fnid) pWnd->fnid = FNID_DIALOG;
                    pWnd->state |= WNDS_DIALOGWINDOW;
                }
                else
                {
                    pWnd->fnid |= FNID_DESTROY;
                    pWnd->state &= ~WNDS_DIALOGWINDOW;
                }
            }

            UserDerefObjectCo(pWnd);
            UserLeave();
            return 0;
        }

        case HWNDPARAM_ROUTINE_ROS_NOTIFYWINEVENT:
        {
            PWND pWnd;
            NOTIFYEVENT ne;

            /* The event is in the memory of the caller: copy it once */
            _SEH2_TRY
            {
                ProbeForRead((PVOID)Param, sizeof(ne), 1);
                ne = *(PNOTIFYEVENT)Param;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastNtError(_SEH2_GetExceptionCode());
                _SEH2_YIELD(return 0);
            }
            _SEH2_END;

            UserEnterExclusive();
            if (hWnd)
                pWnd = UserGetWindowObject(hWnd);
            else
                pWnd = NULL;
            IntNotifyWinEvent(ne.event, pWnd, ne.idObject, ne.idChild, ne.flags);
            UserLeave();
            return 0;
        }

        case HWNDPARAM_ROUTINE_ROS_SETGLASS:
        {
            PWND pWnd;
            BOOL ret = FALSE;

            /* 0: off, 1: the sheet, above 1: the strip of Param - 1 pixels, at most 0x7FFF high (user32 checks the same) */
            if (Param > 0x8000)
                return FALSE;
            UserEnterExclusive();
            pWnd = UserGetWindowObject(hWnd);
            /* Only a window of the calling process: the property changes how its pixels are drawn */
            if (pWnd && pWnd->head.pti->ppi == PsGetCurrentProcessWin32Process())
            {
                /* 0: not glass, 1: the whole window, above 1: the top strip of the client area, Param - 1 pixels high */
                HANDLE hWasGlass = UserGetProp(pWnd, gpsi->atomFrostedWindowProp, TRUE);

                if (Param)
                    ret = UserSetProp(pWnd, gpsi->atomFrostedWindowProp, (HANDLE)Param, TRUE);
                else
                {
                    UserRemoveProp(pWnd, gpsi->atomFrostedWindowProp, TRUE);
                    ret = TRUE;
                }
                if (hWasGlass != (HANDLE)Param)
                    GlassDecorDrop(hWnd);
                GlassBackdropDrop(hWnd);
                /*
                 * Glass or not any more: a redirection surface does not hold what the window shows now. A call
                 * that changes nothing (DwmExtendFrameIntoClientArea is called again and again, Firefox) leaves
                 * the surface and what the window drew into it: it was dropped and drawn again empty, and a
                 * window that was covered at the time stayed black when it came up, nothing asks it to paint.
                 */
                if (hWasGlass != (HANDLE)Param)
                    UserRedirDetachWindow(pWnd);
            }
            UserLeave();
            return ret;
        }

        case HWNDPARAM_ROUTINE_ROS_SETGLASSIMAGE:
        {
            PWND pWnd;
            BOOL ret = FALSE;

            UserEnterExclusive();
            pWnd = UserGetWindowObject(hWnd);
            /* Only the strip of a window of the calling process, with the pixels of a bitmap of the calling process */
            if (pWnd && pWnd->head.pti->ppi == PsGetCurrentProcessWin32Process() &&
                (UINT_PTR)UserGetProp(pWnd, gpsi->atomFrostedWindowProp, TRUE) > 1)
            {
                HANDLE hStrip = UserGetProp(pWnd, gpsi->atomFrostedWindowProp, TRUE);
                LONG cxStrip = pWnd->rcClient.right - pWnd->rcClient.left;
                LONG cyStrip = min((LONG)((ULONG_PTR)hStrip - 1), pWnd->rcClient.bottom - pWnd->rcClient.top);

                ret = GlassDecorSet(hWnd, (HBITMAP)Param, cxStrip, cyStrip);
            }
            UserLeave();
            return ret;
        }

        /*
         * The non-client rendering policy of a window (DWMWA_NCRENDERING_POLICY), for dwmapi. A system property:
         * GetProp, SetProp, RemoveProp and EnumProps do not reach it, whatever atom they are given. Any window
         * can be given a policy, as any window can be given a property by NtUserSetProp.
         */
        case HWNDPARAM_ROUTINE_ROS_SETNCPOLICY:
        {
            PWND pWnd;
            BOOL ret = FALSE;

            /* 0: the window style decides, 1: disabled, 2: enabled */
            if (Param > 2)
                return FALSE;
            UserEnterExclusive();
            pWnd = UserGetWindowObject(hWnd);
            /* No atom, no property to keep it in (the atom could not be added at startup) */
            if (pWnd && AtomDwmNc)
                ret = UserSetProp(pWnd, AtomDwmNc, (HANDLE)Param, TRUE);
            UserLeave();
            return ret;
        }

        case HWNDPARAM_ROUTINE_ROS_GETNCPOLICY:
        {
            PWND pWnd;
            DWORD ret = 0;

            UserEnterShared();
            pWnd = UserGetWindowObject(hWnd);
            if (pWnd && AtomDwmNc)
                ret = PtrToUlong(UserGetProp(pWnd, AtomDwmNc, TRUE));
            UserLeave();
            return ret;
        }

        case HWNDPARAM_ROUTINE_CLEARWINDOWSTATE:
        case HWNDPARAM_ROUTINE_SETWINDOWSTATE:
        {
            /* The state bits of a window are kept by win32k: user mode sets or clears none of them through this
               call (user32 has no caller), so every request is refused and the window is left as it is */
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
    }

    STUB;

    return 0;
}

DWORD
APIENTRY
NtUserCallHwndParamLock(
    HWND hWnd,
    DWORD_PTR Param,
    DWORD Routine)
{
    DWORD Ret = FALSE;
    PWND Window;
    USER_REFERENCE_ENTRY Ref;

    TRACE("Enter NtUserCallHwndParamLock\n");
    UserEnterExclusive();

    if (!(Window = UserGetWindowObject(hWnd)))
    {
        Ret = FALSE;
        goto Exit;
    }

    UserRefObjectCo(Window, &Ref);

    switch (Routine)
    {
        case TWOPARAM_ROUTINE_IMESHOWSTATUSCHANGE:
            Ret = IntBroadcastImeShowStatusChange(Window, !!Param);
            break;

        case TWOPARAM_ROUTINE_VALIDATERGN:
        {
            PREGION Rgn = NULL;
            USER_HELD_POOL_ENTRY HeldRgn;

            /* Without a region, and with a handle that is not one of a region, the whole client area is validated */
            if (Param && UserCopyRegionCo((HRGN)Param, &Rgn, &HeldRgn) == STATUS_NO_MEMORY)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                Ret = FALSE;
                break;
            }
            Ret = (DWORD)co_UserRedrawWindow(Window, NULL, Rgn, RDW_VALIDATE);
            UserFreeRegionCo(&Rgn, &HeldRgn);
            break;
        }
    }

    UserDerefObjectCo(Window);

Exit:

    TRACE("Leave NtUserCallHwndParamLock, ret=%lu\n", Ret);
    UserLeave();

    return Ret;
}

/* EOF */

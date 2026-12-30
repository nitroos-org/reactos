/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Window hooks
 * PROGRAMER:        Casper S. Hornstrup <chorns@users.sourceforge.net>
 *                   James Tabor <james.tabor@reactos.org>
 *                   Rafal Harabien <rafalh@reactos.org>
  * NOTE:            Most of this code was adapted from Wine,
 *                   Copyright (C) 2002 Alexandre Julliard
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserHook);

typedef struct _HOOKPACK
{
  PHOOK pHk;
  LPARAM lParam;
  PVOID pHookStructs;
} HOOKPACK, *PHOOKPACK;

UNICODE_STRING strUahModule;
UNICODE_STRING strUahInitFunc;
PPROCESSINFO ppiUahServer;

/* PRIVATE FUNCTIONS *********************************************************/

/* A hook pack belongs to the sent message that carries it until the receiver runs the
   hook (co_CallHook frees it); a message dropped without being dispatched frees it here */
VOID
FASTCALL
IntFreeHookPack(PVOID Pack)
{
    PHOOKPACK pHP = Pack;

    /* The pack holds a reference on its hook (taken in co_IntCallLowLevelHook): the hook may be
       unhooked while the call is still queued, and the receiver reads it when it dispatches */
    if (pHP->pHk) UserDereferenceObject(pHP->pHk);
    if (pHP->pHookStructs) ExFreePoolWithTag(pHP->pHookStructs, TAG_HOOK);
    ExFreePoolWithTag(pHP, TAG_HOOK);
}

/* Calls ClientLoadLibrary in user32 in order to load or unload a module */
BOOL
IntLoadHookModule(int iHookID, HHOOK hHook, BOOL Unload)
{
   PPROCESSINFO ppi;
   BOOL bResult;

   ppi = PsGetCurrentProcessWin32Process();

   TRACE("IntLoadHookModule. Client PID: %p\n", PsGetProcessId(ppi->peProcess));

    /* Check if this is the api hook */
    if(iHookID == WH_APIHOOK)
    {
        /* An unload callback of this process is running: no load or second unload until it returns */
        if (ppi->W32PF_flags & W32PF_APIHOOKUNLOADING)
            return Unload;

        if(!Unload && !(ppi->W32PF_flags & W32PF_APIHOOKLOADED))
        {
            /* A load message sent at registration can arrive after the hook was unregistered */
            if (!(gpsi->dwSRVIFlags & SRVINFO_APIHOOK))
                return FALSE;

            /* A callback in user mode can trigger UserLoadApiHook to be called and
               as a result IntLoadHookModule will be called recursively.
               To solve this we set the flag that means that the application has
               loaded the api hook before the callback and in case of error we remove it */
            ppi->W32PF_flags |= W32PF_APIHOOKLOADED;

            /* Call ClientLoadLibrary in user32 */
            bResult = co_IntClientLoadLibrary(&strUahModule, &strUahInitFunc, Unload, TRUE);
            TRACE("co_IntClientLoadLibrary returned %d\n", bResult );
            if (!bResult)
            {
                /* Remove the flag we set before */
                ppi->W32PF_flags &= ~W32PF_APIHOOKLOADED;
            }
            return bResult;
        }
        else if(Unload && (ppi->W32PF_flags & W32PF_APIHOOKLOADED))
        {
            /* Every thread of the process gets its own unload message, and the callback
               leaves the user lock: clear the flag first, so that only one thread unloads */
            ppi->W32PF_flags &= ~W32PF_APIHOOKLOADED;
            ppi->W32PF_flags |= W32PF_APIHOOKUNLOADING;

            /* Call ClientLoadLibrary in user32 */
            bResult = co_IntClientLoadLibrary(NULL, NULL, Unload, TRUE);
            ppi->W32PF_flags &= ~W32PF_APIHOOKUNLOADING;
            if (!bResult)
            {
                /* The module was not unloaded: keep the process marked as loaded */
                ppi->W32PF_flags |= W32PF_APIHOOKLOADED;
            }
            return bResult;
        }

        return TRUE;
    }

    STUB;

    return FALSE;
}

/*
IntHookModuleUnloaded:
Sends a internal message to all threads of the requested desktop
and notifies them that a global hook was destroyed
and an injected module must be unloaded.
As a result, IntLoadHookModule will be called for all the threads that
will receive the special purpose internal message.
*/
BOOL
IntHookModuleUnloaded(PDESKTOP pdesk, int iHookID, HHOOK hHook)
{
    PTHREADINFO ptiCurrent;
    PLIST_ENTRY ListEntry;
    PPROCESSINFO ppiCsr;

    TRACE("IntHookModuleUnloaded: iHookID=%d\n", iHookID);

    /* The caller's thread may have no desktop (it can be the thread of a process that is
       going away): there is no thread list to notify */
    if (!pdesk)
        return FALSE;

    ppiCsr = PsGetProcessWin32Process(gpepCSRSS);

    ListEntry = pdesk->PtiList.Flink;
    while(ListEntry != &pdesk->PtiList)
    {
        ptiCurrent = CONTAINING_RECORD(ListEntry, THREADINFO, PtiLink);

        /* FIXME: Do some more security checks here */

        /* FIXME: HACK: The first check is a reactos specific hack for system threads */
        if(!PsIsSystemProcess(ptiCurrent->ppi->peProcess) &&
           ptiCurrent->ppi != ppiCsr)
        {
            if(ptiCurrent->ppi->W32PF_flags & W32PF_APIHOOKLOADED)
            {
                TRACE("IntHookModuleUnloaded: sending message to PID %p, ppi=%p\n", PsGetProcessId(ptiCurrent->ppi->peProcess), ptiCurrent->ppi);
                co_MsqSendMessageAsync( ptiCurrent,
                                        0,
                                        iHookID,
                                        TRUE,
                                        (LPARAM)hHook,
                                        NULL,
                                        0,
                                        FALSE,
                                        MSQ_INJECTMODULE);
            }
        }
        ListEntry = ListEntry->Flink;
    }

    return TRUE;
}

BOOL
FASTCALL
UserLoadApiHook(VOID)
{
    return IntLoadHookModule(WH_APIHOOK, 0, FALSE);
}

BOOL
FASTCALL
UserRegisterUserApiHook(
    PUNICODE_STRING pstrDllName,
    PUNICODE_STRING pstrFuncName)
{
    PTHREADINFO pti, ptiCurrent;
    HWND *List;
    PWND DesktopWindow, pwndCurrent;
    ULONG i;
    PPROCESSINFO ppiCsr;

    pti = PsGetCurrentThreadWin32Thread();
    ppiCsr = PsGetProcessWin32Process(gpepCSRSS);

    /* Fail if the api hook is already registered */
    if(gpsi->dwSRVIFlags & SRVINFO_APIHOOK)
    {
        return FALSE;
    }

    TRACE("UserRegisterUserApiHook. Server PID: %p\n", PsGetProcessId(pti->ppi->peProcess));

    /* Register the api hook */
    gpsi->dwSRVIFlags |= SRVINFO_APIHOOK;

    strUahModule = *pstrDllName;
    strUahInitFunc = *pstrFuncName;
    ppiUahServer = pti->ppi;

    /* Broadcast an internal message to every top level window */
    DesktopWindow = UserGetWindowObject(IntGetDesktopWindow());
    List = IntWinListChildren(DesktopWindow);

    if (List != NULL)
    {
        for (i = 0; List[i]; i++)
        {
            pwndCurrent = UserGetWindowObject(List[i]);
            if(pwndCurrent == NULL)
            {
                continue;
            }
            ptiCurrent = pwndCurrent->head.pti;

           /* FIXME: The first check is a reactos specific hack for system threads */
            if(PsIsSystemProcess(ptiCurrent->ppi->peProcess) ||
                ptiCurrent->ppi == ppiCsr)
            {
                continue;
            }

            co_MsqSendMessageAsync( ptiCurrent,
                                    0,
                                    WH_APIHOOK,
                                    FALSE,   /* Load the module */
                                    0,
                                    NULL,
                                    0,
                                    FALSE,
                                    MSQ_INJECTMODULE);
        }
        ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
    }

    return TRUE;
}

BOOL
FASTCALL
UserUnregisterUserApiHook(VOID)
{
    PTHREADINFO pti;

    pti = PsGetCurrentThreadWin32Thread();

    /* Fail if the api hook is not registered */
    if(!(gpsi->dwSRVIFlags & SRVINFO_APIHOOK))
    {
        return FALSE;
    }

    /* Only the process that registered the api hook can uregister it */
    if(ppiUahServer != PsGetCurrentProcessWin32Process())
    {
        return FALSE;
    }

    TRACE("UserUnregisterUserApiHook. Server PID: %p\n", PsGetProcessId(pti->ppi->peProcess));

    /* Unregister the api hook */
    gpsi->dwSRVIFlags &= ~SRVINFO_APIHOOK;
    ppiUahServer = NULL;
    ReleaseCapturedUnicodeString(&strUahModule, UserMode);
    ReleaseCapturedUnicodeString(&strUahInitFunc, UserMode);

    /* Notify all applications that the api hook module must be unloaded */
    return IntHookModuleUnloaded(pti->rpdesk, WH_APIHOOK, 0);
}

static
LRESULT
FASTCALL
co_IntCallLowLevelHook(PHOOK Hook,
                     INT Code,
                     WPARAM wParam,
                     LPARAM lParam)
{
    NTSTATUS Status;
    PTHREADINFO pti;
    PHOOKPACK pHP;
    INT Size = 0;
    UINT uTimeout = 300;
    BOOL Block = FALSE;
    ULONG_PTR uResult = 0;

    if (Hook->ptiHooked)
       pti = Hook->ptiHooked;
    else
       pti = Hook->head.pti;

    pHP = ExAllocatePoolWithTag(NonPagedPool, sizeof(HOOKPACK), TAG_HOOK);
    if (!pHP) return 0;

    pHP->pHk = Hook;
    UserReferenceObject(Hook);
    pHP->lParam = lParam;
    pHP->pHookStructs = NULL;

// This prevents stack corruption from the caller.
    switch(Hook->HookId)
    {
       /* journal hooks cannot be set: not reached */
       case WH_JOURNALPLAYBACK:
       case WH_JOURNALRECORD:
          uTimeout = 0;
          Size = sizeof(EVENTMSG);
          break;
       case WH_KEYBOARD_LL:
          Size = sizeof(KBDLLHOOKSTRUCT);
          break;
       case WH_MOUSE_LL:
          Size = sizeof(MSLLHOOKSTRUCT);
          break;
       case WH_MOUSE:
          uTimeout = 200;
          Block = TRUE;
          Size = sizeof(MOUSEHOOKSTRUCTEX);
          break;
       case WH_KEYBOARD:
          uTimeout = 200;
          Block = TRUE;
          break;
    }

    if (Size)
    {
       pHP->pHookStructs = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_HOOK);
       if (!pHP->pHookStructs)
       {
          IntFreeHookPack(pHP);
          return 0;
       }
       /* the buffer goes to user mode: padding included, nothing stale */
       RtlZeroMemory(pHP->pHookStructs, Size);
       RtlCopyMemory(pHP->pHookStructs, (PVOID)lParam, Size);
    }

    /* FIXME: Should get timeout from
     * HKEY_CURRENT_USER\Control Panel\Desktop\LowLevelHooksTimeout */
    Status = co_MsqSendMessage( pti,
                                IntToPtr(Code), // hWnd
                                Hook->HookId,   // Msg
                                wParam,
                               (LPARAM)pHP,
                                uTimeout,
                                Block,
                                MSQ_ISHOOK,
                               &uResult);
    if (!NT_SUCCESS(Status))
    {
       /* Failures come before the message is queued: the pack is still ours. Once queued
          (also on a timeout, STATUS_TIMEOUT is a success code) the message owns it. */
       ERR("Error Hook Call SendMsg. %d Status: 0x%x\n", Hook->HookId, Status);
       IntFreeHookPack(pHP);
    }
    return NT_SUCCESS(Status) ? uResult : 0;
}


//
// Dispatch MsgQueue Hook Call processor!
//
LRESULT
APIENTRY
co_CallHook( INT HookId,
             INT Code,
             WPARAM wParam,
             LPARAM lParam)
{
    LRESULT Result = 0;
    PHOOK phk;
    PHOOKPACK pHP = (PHOOKPACK)lParam;

    phk = pHP->pHk;
    lParam = pHP->lParam;

    switch(HookId)
    {
       /* journal hooks cannot be set: not reached */
       case WH_JOURNALPLAYBACK:
       case WH_JOURNALRECORD:
       case WH_KEYBOARD_LL:
       case WH_MOUSE_LL:
       case WH_MOUSE:
          lParam = (LPARAM)pHP->pHookStructs;
       case WH_KEYBOARD:
          break;
    }

    if (!UserObjectInDestroy(UserHMGetHandle(phk)) && !IntHookModuleGone(phk)) //// Fix CORE-10549.
    {
    /* The odds are high for this to be a Global call. */
    Result = co_IntCallHookProc( HookId,
                                 Code,
                                 wParam,
                                 lParam,
                                 phk->Proc,
                                 phk->ihmod,
                                 phk->offPfn,
                                 phk->Ansi,
                                &phk->ModuleName);
    }
    /* The odds so high, no one is waiting for the results. */
    IntFreeHookPack(pHP);
    return Result;
}

BOOL
FASTCALL
co_HOOK_DebugBlocks(PTHREADINFO pti,
                    PDESKTOP pdo,
                    PHOOK Hook,
                    INT HookId,
                    INT Code,
                    WPARAM wParam,
                    LPARAM lParam);

/*
 * Calls the hook reached through CallNextHookEx. lParam is what the hook gets: a kernel copy of the record or a plain
 * value. The WH_DEBUG hooks see this call as they see the first one of a chain; if they block it *pBlocked is set
 * and the hook is not called, the caller goes on with the hook after it.
 */
static
LRESULT
APIENTRY
co_HOOK_CallHookNext( PHOOK Hook,
                      INT Code,
                      WPARAM wParam,
                      LPARAM lParam,
                      PBOOL pBlocked)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    TRACE("Calling Next HOOK %d\n", Hook->HookId);

    /*
     * CallNextHookEx reaches the hooks after the first one of the chain: the ones that must not run in this process
     * (set by a process of a lower level, ...) are skipped here as they are at the first dispatch. Hooks of a thread
     * and the global hooks of the types that are called in other processes; the other global types keep their way.
     */
    if (!IntHookMayRunIn(Hook, pti))
    {
        if (pBlocked)
            *pBlocked = TRUE;
        return 0;
    }

    if (pBlocked)
    {
        if (pti && pti->rpdesk && pti->rpdesk->pDeskInfo &&
            co_HOOK_DebugBlocks(pti, pti->rpdesk, Hook, Hook->HookId, Code, wParam, lParam))
        {
            *pBlocked = TRUE;
            return 0;
        }
    }

    /* A hook of a module unhooked meanwhile is not called: the chain goes on as if it were not there */
    if (IntHookModuleGone(Hook))
    {
        if (pBlocked)
            *pBlocked = TRUE;
        return 0;
    }

    return co_IntCallHookProc( Hook->HookId,
                               Code,
                               wParam,
                               lParam,
                               Hook->Proc,
                               Hook->ihmod,
                               Hook->offPfn,
                               Hook->Ansi,
                              &Hook->ModuleName);
}

/* The WH_DEBUG hook reached through CallNextHookEx of a WH_DEBUG hook: Debug is the kernel's copy of what the
   caller passes, and the record it points to is a flat copy whose pointers are the caller's values */
static
LRESULT
co_HOOK_CallDebugHookNext(PHOOK Hook, INT Code, WPARAM wParam, PDEBUGHOOKINFO Debug)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!IntHookMayRunIn(Hook, pti) || IntHookModuleGone(Hook))
        return 0;

    return co_IntCallHookProcEx(Hook->HookId,
                                Code,
                                wParam,
                                (LPARAM)Debug,
                                Hook->Proc,
                                Hook->ihmod,
                                Hook->offPfn,
                                Hook->Ansi,
                               &Hook->ModuleName,
                                TRUE);
}

static
LRESULT
FASTCALL
co_IntCallDebugHook(PHOOK Hook,
                  int Code,
                  WPARAM wParam,
                  LPARAM lParam,
                  BOOL Ansi)
{
    LRESULT lResult = 0;
    ULONG Size, RecordSize;
    DEBUGHOOKINFO Debug;
    PVOID HooklParam = NULL;
    USER_HELD_POOL_ENTRY HeldParam;
    BOOL BadChk = FALSE;
    INT HookType = (INT)wParam;

    /* wParam is the type of the hook the record is for. It is taken as one INT, here and in the callback code
       (co_IntCallHookProcEx), so that both choose the same record for it. A value that is not a hook type is
       refused and the next hook is not called: outside the range of the types, or with an upper half that is
       neither empty nor the sign of the lower half. */
    if ((wParam != (WPARAM)(LONG_PTR)HookType && wParam != (WPARAM)(ULONG)HookType) ||
        HookType < WH_MINHOOK || HookType > WH_MAXHOOK)
    {
        return lResult;
    }

    if (lParam)
    {
        _SEH2_TRY
        {
            ProbeForRead((PVOID)lParam,
                         sizeof(DEBUGHOOKINFO),
                         1);

            RtlCopyMemory(&Debug,
                          (PVOID)lParam,
                          sizeof(DEBUGHOOKINFO));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            BadChk = TRUE;
        }
        _SEH2_END;

        if (BadChk)
        {
            ERR("HOOK WH_DEBUG read from lParam ERROR!\n");
            return lResult;
        }
    }
    else
        return lResult; /* Need lParam! */

    /* The record the caller passes is its own memory: what goes on is a copy of the kernel, read under probes. The
       pointers in a CWPSTRUCT or CWPRETSTRUCT go on as values, as on Windows (measured: the next debug hook gets
       the caller's lParam as it is, also a pointer); win32k does not follow them (co_HOOK_CallDebugHookNext). The
       CBT_CREATEWND goes with a copy of its CREATESTRUCT, which the debug call carries as for the first hook */
    switch (HookType)
    {
        case WH_CBT:
        {
            switch (Debug.code)
            {
                case HCBT_CLICKSKIPPED:
                    Size = sizeof(MOUSEHOOKSTRUCTEX);
                    break;

                case HCBT_MOVESIZE:
                    Size = sizeof(RECT);
                    break;

                case HCBT_ACTIVATE:
                    Size = sizeof(CBTACTIVATESTRUCT);
                    break;

                case HCBT_CREATEWND: /* the CREATESTRUCT behind the CBT_CREATEWND (A and W have the same layout) */
                    Size = sizeof(CBT_CREATEWNDW) + sizeof(CREATESTRUCTW);
                    break;

                default:
                    Size = sizeof(LPARAM);
            }
        }
        break;

        case WH_CALLWNDPROC:
            Size = sizeof(CWPSTRUCT);
            break;

        case WH_CALLWNDPROCRET:
            Size = sizeof(CWPRETSTRUCT);
            break;

        case WH_MOUSE:
            Size = sizeof(MOUSEHOOKSTRUCTEX);
            break;

        case WH_MOUSE_LL:
            Size = sizeof(MSLLHOOKSTRUCT);
            break;

        case WH_KEYBOARD_LL:
            Size = sizeof(KBDLLHOOKSTRUCT);
            break;

        case WH_MSGFILTER:
        case WH_SYSMSGFILTER:
        case WH_GETMESSAGE:
            Size = sizeof(MSG);
            break;

        /* journal hooks cannot be set: not reached */
        case WH_JOURNALPLAYBACK:
        case WH_JOURNALRECORD:
            Size = sizeof(EVENTMSG);
            break;

        case WH_FOREGROUNDIDLE:
        case WH_KEYBOARD:
        case WH_SHELL:
        default:
            Size = sizeof(LPARAM);
    }

    /* The callback code copies a record from Debug.lParam for some types, without a probe: it is given the copy
       made below and nothing else. Should it ever want a record where no copy is made here, or a longer one,
       the call ends here. (The record of HCBT_CREATEWND is read in two parts, both in the copy.) */
    RecordSize = IntDebugHookRecordSize(HookType, Debug.code, Debug.lParam);
    if (RecordSize != 0 &&
        (Size <= sizeof(LPARAM) ||
         (RecordSize > Size && !(HookType == WH_CBT && Debug.code == HCBT_CREATEWND))))
    {
        ERR("HOOK WH_DEBUG: no captured record for hook type %d code %d\n", HookType, Debug.code);
        return lResult;
    }

    if (Size > sizeof(LPARAM) && Debug.lParam)
    {
        HooklParam = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_HOOK);
        if (!HooklParam)
            return lResult;
    }

    if (HooklParam)
    {
        _SEH2_TRY
        {
            if (HookType == WH_CBT && Debug.code == HCBT_CREATEWND)
            {
                CBT_CREATEWNDW *Cbt = HooklParam;
                CREATESTRUCTW *Cs = (CREATESTRUCTW *)(Cbt + 1);

                ProbeForRead((PVOID)Debug.lParam, sizeof(CBT_CREATEWNDW), 1);
                RtlCopyMemory(Cbt, (PVOID)Debug.lParam, sizeof(CBT_CREATEWNDW));
                if (Cbt->lpcs)
                {
                    ProbeForRead(Cbt->lpcs, sizeof(CREATESTRUCTW), 1);
                    RtlCopyMemory(Cs, Cbt->lpcs, sizeof(CREATESTRUCTW));
                    Cbt->lpcs = Cs;
                }
            }
            else
            {
                ProbeForRead((PVOID)Debug.lParam,
                             Size,
                             1);

                RtlCopyMemory(HooklParam,
                              (PVOID)Debug.lParam,
                              Size);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            BadChk = TRUE;
        }
        _SEH2_END;

        if (BadChk)
        {
            ERR("HOOK WH_DEBUG read from Debug.lParam ERROR!\n");
            ExFreePoolWithTag(HooklParam, TAG_HOOK);
            return lResult;
        }
    }

    if (HooklParam)
    {
        /* The copy is kept across the hook procedure: the exit cleanup frees it if this thread ends inside it */
        UserHoldPoolCo(HooklParam, TAG_HOOK, &HeldParam);
        Debug.lParam = (LPARAM)HooklParam;
    }
    lResult = co_HOOK_CallDebugHookNext(Hook, Code, wParam, &Debug);
    if (HooklParam) UserFreePoolCo(&HeldParam);

    return lResult;
}

static
LRESULT
APIENTRY
co_UserCallNextHookEx(PHOOK Hook,
                    int Code,
                    WPARAM wParam,
                    LPARAM lParam,
                    BOOL Ansi,
                    PBOOL pBlocked)
{
    LRESULT lResult = 0;
    BOOL BadChk = FALSE;

    /* Handle this one first. */
    if ((Hook->HookId == WH_MOUSE) ||
        (Hook->HookId == WH_CBT && Code == HCBT_CLICKSKIPPED))
    {
        MOUSEHOOKSTRUCTEX Mouse;

        RtlZeroMemory(&Mouse, sizeof(Mouse));
        if (lParam)
        {
            /* A hook procedure may pass the plain structure; mouseData stays zero then */
            _SEH2_TRY
            {
                ProbeForRead((PVOID)lParam,
                             sizeof(MOUSEHOOKSTRUCTEX),
                             1);

                RtlCopyMemory(&Mouse,
                              (PVOID)lParam,
                              sizeof(MOUSEHOOKSTRUCTEX));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_TRY
                {
                    ProbeForRead((PVOID)lParam,
                                 sizeof(MOUSEHOOKSTRUCT),
                                 1);

                    RtlCopyMemory(&Mouse,
                                  (PVOID)lParam,
                                  sizeof(MOUSEHOOKSTRUCT));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    BadChk = TRUE;
                }
                _SEH2_END;
            }
            _SEH2_END;

            if (BadChk)
            {
                ERR("HOOK WH_MOUSE read from lParam ERROR!\n");
            }
        }

        if (!BadChk)
        {
            lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&Mouse, pBlocked);
        }

        return lResult;
    }

    switch(Hook->HookId)
    {
        case WH_MOUSE_LL:
        {
            MSLLHOOKSTRUCT Mouse;

            /* SECURITY: when lParam==0 this struct is passed to the
               hook procedure uninitialized -> kernel-stack info-leak. Zero it. */
            RtlZeroMemory(&Mouse, sizeof(Mouse));

            if (lParam)
            {
                _SEH2_TRY
                {
                    ProbeForRead((PVOID)lParam,
                                 sizeof(MSLLHOOKSTRUCT),
                                 1);

                    RtlCopyMemory(&Mouse,
                                  (PVOID)lParam,
                                  sizeof(MSLLHOOKSTRUCT));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    BadChk = TRUE;
                }
                _SEH2_END;

                if (BadChk)
                {
                    ERR("HOOK WH_MOUSE_LL read from lParam ERROR!\n");
                }
            }

            if (!BadChk)
            {
                lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&Mouse, pBlocked);
            }
            break;
        }

        case WH_KEYBOARD_LL:
        {
            KBDLLHOOKSTRUCT Keyboard;

            /* SECURITY: avoid kernel-stack info-leak when lParam==0. */
            RtlZeroMemory(&Keyboard, sizeof(Keyboard));

            if (lParam)
            {
                _SEH2_TRY
                {
                    ProbeForRead((PVOID)lParam,
                                 sizeof(KBDLLHOOKSTRUCT),
                                 1);

                    RtlCopyMemory(&Keyboard,
                                  (PVOID)lParam,
                                  sizeof(KBDLLHOOKSTRUCT));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    BadChk = TRUE;
                }
                _SEH2_END;

                if (BadChk)
                {
                    ERR("HOOK WH_KEYBORD_LL read from lParam ERROR!\n");
                }
            }

            if (!BadChk)
            {
                lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&Keyboard, pBlocked);
            }
            break;
        }

        case WH_MSGFILTER:
        case WH_SYSMSGFILTER:
        case WH_GETMESSAGE:
        {
            MSG Msg;

            /* SECURITY: avoid kernel-stack info-leak when lParam==0. */
            RtlZeroMemory(&Msg, sizeof(Msg));

            if (lParam)
            {
                _SEH2_TRY
                {
                    ProbeForRead((PVOID)lParam,
                                 sizeof(MSG),
                                 1);

                    RtlCopyMemory(&Msg,
                                  (PVOID)lParam,
                                  sizeof(MSG));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    BadChk = TRUE;
                }
                _SEH2_END;

                if (BadChk)
                {
                    ERR("HOOK WH_XMESSAGEX read from lParam ERROR!\n");
                }
            }

            if (!BadChk)
            {
                lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&Msg, pBlocked);

                /* SECURITY: this reads Hook after the
                 * user-mode callback, which may have unhooked it. Safe because
                 * the sole caller (NtUserCallNextHookEx) holds a co_ reference on
                 * Hook across this whole function. */
                if (lParam && (Hook->HookId == WH_GETMESSAGE))
                {
                    _SEH2_TRY
                    {
                        ProbeForWrite((PVOID)lParam,
                                      sizeof(MSG),
                                      1);

                        RtlCopyMemory((PVOID)lParam,
                                      &Msg,
                                      sizeof(MSG));
                    }
                    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                    {
                        BadChk = TRUE;
                    }
                    _SEH2_END;

                    if (BadChk)
                    {
                        ERR("HOOK WH_GETMESSAGE write to lParam ERROR!\n");
                    }
                }
            }
            break;
        }

        case WH_CBT:
            TRACE("HOOK WH_CBT!\n");
            switch (Code)
            {
                case HCBT_CREATEWND:
                {
                    LPCBT_CREATEWNDW pcbtcww = (LPCBT_CREATEWNDW)lParam;

                    TRACE("HOOK HCBT_CREATEWND\n");
                    _SEH2_TRY
                    {
                        if (Ansi)
                        {
                            ProbeForRead( pcbtcww,
                                          sizeof(CBT_CREATEWNDA),
                                          1);
                            ProbeForWrite(pcbtcww->lpcs,
                                          sizeof(CREATESTRUCTA),
                                          1);
                            ProbeForRead( pcbtcww->lpcs->lpszName,
                                          sizeof(CHAR),
                                          1);

                            if (!IS_ATOM(pcbtcww->lpcs->lpszClass))
                            {
                                _Analysis_assume_(pcbtcww->lpcs->lpszClass != NULL);
                                ProbeForRead(pcbtcww->lpcs->lpszClass,
                                             sizeof(CHAR),
                                             1);
                            }
                        }
                        else
                        {
                            ProbeForRead( pcbtcww,
                                          sizeof(CBT_CREATEWNDW),
                                          1);
                            ProbeForWrite(pcbtcww->lpcs,
                                          sizeof(CREATESTRUCTW),
                                          1);
                            ProbeForRead( pcbtcww->lpcs->lpszName,
                                          sizeof(WCHAR),
                                          1);

                            if (!IS_ATOM(pcbtcww->lpcs->lpszClass))
                            {
                                _Analysis_assume_(pcbtcww->lpcs->lpszClass != NULL);
                                ProbeForRead(pcbtcww->lpcs->lpszClass,
                                             sizeof(WCHAR),
                                             1);
                            }
                        }
                    }
                    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                    {
                        BadChk = TRUE;
                    }
                    _SEH2_END;

                    if (BadChk)
                    {
                        ERR("HOOK HCBT_CREATEWND write ERROR!\n");
                    }
                    /* The next hook gets copies of the kernel of the two records (A and W have the same layout), and
                       what it changes of them goes back to the caller's ones, under probes: the caller's memory can
                       change while the next hook runs */
                    if (!BadChk && Hook->Proc)
                    {
                       CBT_CREATEWNDW Cbt;
                       CREATESTRUCTW Cs;
                       CREATESTRUCTW *UserCs = NULL;

                       _SEH2_TRY
                       {
                           RtlCopyMemory(&Cbt, pcbtcww, sizeof(Cbt));
                           UserCs = Cbt.lpcs;
                           ProbeForRead(UserCs, sizeof(Cs), 1);
                           RtlCopyMemory(&Cs, UserCs, sizeof(Cs));
                       }
                       _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                       {
                           BadChk = TRUE;
                       }
                       _SEH2_END;
                       if (BadChk)
                       {
                           ERR("HOOK HCBT_CREATEWND read ERROR!\n");
                           break;
                       }
                       Cbt.lpcs = &Cs;

                       lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&Cbt, pBlocked);

                       _SEH2_TRY
                       {
                           ProbeForWrite(pcbtcww, sizeof(CBT_CREATEWNDW), 1);
                           pcbtcww->hwndInsertAfter = Cbt.hwndInsertAfter;
                           ProbeForWrite(UserCs, sizeof(CREATESTRUCTW), 1);
                           UserCs->x = Cs.x;
                           UserCs->y = Cs.y;
                           UserCs->cx = Cs.cx;
                           UserCs->cy = Cs.cy;
                       }
                       _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                       {
                           ERR("HOOK HCBT_CREATEWND write back ERROR!\n");
                       }
                       _SEH2_END;
                    }
                    break;
                }

                case HCBT_MOVESIZE:
                {
                    RECTL rt;

                    /* SECURITY: avoid kernel-stack info-leak when lParam==0. */
                    RtlZeroMemory(&rt, sizeof(rt));

                    TRACE("HOOK HCBT_MOVESIZE\n");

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
                            BadChk = TRUE;
                        }
                        _SEH2_END;

                        if (BadChk)
                        {
                            ERR("HOOK HCBT_MOVESIZE read from lParam ERROR!\n");
                        }
                    }

                    if (!BadChk)
                    {
                        lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&rt, pBlocked);
                    }
                    break;
                }

                case HCBT_ACTIVATE:
                {
                    CBTACTIVATESTRUCT CbAs;

                    /* SECURITY: avoid kernel-stack info-leak when lParam==0. */
                    RtlZeroMemory(&CbAs, sizeof(CbAs));

                    TRACE("HOOK HCBT_ACTIVATE\n");
                    if (lParam)
                    {
                        _SEH2_TRY
                        {
                            ProbeForRead((PVOID)lParam,
                                         sizeof(CBTACTIVATESTRUCT),
                                         1);

                            RtlCopyMemory(&CbAs,
                                          (PVOID)lParam,
                                          sizeof(CBTACTIVATESTRUCT));
                        }
                        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                        {
                            BadChk = TRUE;
                        }
                        _SEH2_END;

                        if (BadChk)
                        {
                            ERR("HOOK HCBT_ACTIVATE read from lParam ERROR!\n");
                        }
                    }

                    if (!BadChk)
                    {
                        lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)&CbAs, pBlocked);
                    }
                    break;
                }

                /* The rest just use default. */
                default:
                    TRACE("HOOK HCBT_ %d\n",Code);
                    lResult = co_HOOK_CallHookNext(Hook, Code, wParam, lParam, pBlocked);
                    break;
            }
            break;
/*
 Note WH_JOURNALPLAYBACK,
    "To have the system wait before processing the message, the return value
     must be the amount of time, in clock ticks, that the system should wait."
 */
        /* journal hooks cannot be set: not reached */
        case WH_JOURNALPLAYBACK:
        case WH_JOURNALRECORD:
        {
            EVENTMSG EventMsg;

            if (lParam)
            {
                _SEH2_TRY
                {
                    ProbeForRead((PVOID)lParam,
                                 sizeof(EVENTMSG),
                                 1);

                    RtlCopyMemory(&EventMsg,
                                  (PVOID)lParam,
                                  sizeof(EVENTMSG));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    BadChk = TRUE;
                }
                _SEH2_END;

                if (BadChk)
                {
                    ERR("HOOK WH_JOURNAL read from lParam ERROR!\n");
                }
            }

            if (!BadChk)
            {
                lResult = co_HOOK_CallHookNext(Hook, Code, wParam, (LPARAM)(lParam ? &EventMsg : NULL), pBlocked);

                if (lParam)
                {
                    _SEH2_TRY
                    {
                        ProbeForWrite((PVOID)lParam,
                                      sizeof(EVENTMSG),
                                      1);

                        RtlCopyMemory((PVOID)lParam,
                                      &EventMsg,
                                      sizeof(EVENTMSG));
                    }
                    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                    {
                        BadChk = TRUE;
                    }
                    _SEH2_END;

                    if (BadChk)
                    {
                        ERR("HOOK WH_JOURNAL write to lParam ERROR!\n");
                    }
                }
            }
            break;
        }

        case WH_DEBUG:
            lResult = co_IntCallDebugHook(Hook, Code, wParam, lParam, Ansi);
            break;

        /*
         * Default the rest like, WH_FOREGROUNDIDLE, WH_KEYBOARD and WH_SHELL.
         */
        case WH_FOREGROUNDIDLE:
        case WH_KEYBOARD:
        case WH_SHELL:
            lResult = co_HOOK_CallHookNext(Hook, Code, wParam, lParam, pBlocked);
            break;

        default:
            ERR("Unsupported HOOK Id -> %d\n",Hook->HookId);
            break;
    }
    return lResult;
}

PHOOK
FASTCALL
IntGetHookObject(HHOOK hHook)
{
    PHOOK Hook;

    if (!hHook)
    {
       EngSetLastError(ERROR_INVALID_HOOK_HANDLE);
       return NULL;
    }

    Hook = (PHOOK)UserGetObject(gHandleTable, hHook, TYPE_HOOK);
    /* A hook that was unhooked has no valid handle any more, also while it is still held (for example while its own
       procedure runs): its handle entry stays until the last holder lets go, but it names no hook */
    if (!Hook || (Hook->flags & HOOK_FLAG_REMOVED) || UserObjectInDestroy(hHook))
    {
       EngSetLastError(ERROR_INVALID_HOOK_HANDLE);
       return NULL;
    }

    UserReferenceObject(Hook);

    return Hook;
}

static
HHOOK*
FASTCALL
IntGetGlobalHookHandles(PDESKTOP pdo, int HookId)
{
    PLIST_ENTRY pLastHead, pElem;
    unsigned i = 0;
    unsigned cHooks = 0;
    HHOOK *pList;
    PHOOK pHook;

    pLastHead = &pdo->pDeskInfo->aphkStart[HOOKID_TO_INDEX(HookId)];
    for (pElem = pLastHead->Flink; pElem != pLastHead; pElem = pElem->Flink)
      ++cHooks;

    pList = ExAllocatePoolWithTag(PagedPool, (cHooks + 1) * sizeof(HHOOK), TAG_HOOK);
    if (!pList)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    for (pElem = pLastHead->Flink; pElem != pLastHead; pElem = pElem->Flink)
    {
        pHook = CONTAINING_RECORD(pElem, HOOK, Chain);
        NT_ASSERT(i < cHooks);
        pList[i++] = UserHMGetHandle(pHook);
    }
    pList[i] = NULL;

    return pList;
}

/* Find the next hook in the chain  */
PHOOK
FASTCALL
IntGetNextHook(PHOOK Hook)
{
    int HookId = Hook->HookId;
    PLIST_ENTRY pLastHead, pElem;
    PTHREADINFO pti;

    if (Hook->ptiHooked)
    {
       pti = Hook->ptiHooked;
       pLastHead = &pti->aphkStart[HOOKID_TO_INDEX(HookId)];
    }
    else
    {
       pti = PsGetCurrentThreadWin32Thread();
       pLastHead = &pti->rpdesk->pDeskInfo->aphkStart[HOOKID_TO_INDEX(HookId)];
    }

    pElem = Hook->Chain.Flink;
    if (pElem != pLastHead)
    {
       PHOOK next = CONTAINING_RECORD(pElem, HOOK, Chain);
       /* SECURITY: never hand back a hook that is being
        * torn down. Removed hooks are unlinked from the live chain, so this
        * should not normally trigger, but it keeps the walk from ever returning
        * a hook whose storage is about to go away. */
       if (next->flags & HOOK_FLAG_REMOVED)
          return NULL;
       return next;
    }
    return NULL;
}

/*
 * The hook that came after Removed (a hook unhooked meanwhile, still held by the caller) when it was unhooked, if that
 * hook is still in the chain. Unlinking leaves Removed's own forward link as it was, but the hook it names may have
 * been unhooked and freed since: the link is only compared with the entries of the live chain, never followed, and a
 * hook is returned only when it is found there (so it is linked, not removed). A hook after it that was unhooked as
 * well is not found: the walk ends there.
 */
static
PHOOK
FASTCALL
IntHookLiveAfterRemoved(PHOOK Removed)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PLIST_ENTRY pLastHead, pElem, Stale = Removed->Chain.Flink;

    if (!pti)
       return NULL;
    if (Removed->ptiHooked)
    {
       /* The chain of a thread runs in that thread */
       if (Removed->ptiHooked != pti)
          return NULL;
       pLastHead = &pti->aphkStart[HOOKID_TO_INDEX(Removed->HookId)];
    }
    else
    {
       if (!pti->rpdesk || !pti->rpdesk->pDeskInfo)
          return NULL;
       pLastHead = &pti->rpdesk->pDeskInfo->aphkStart[HOOKID_TO_INDEX(Removed->HookId)];
    }

    for (pElem = pLastHead->Flink; pElem != pLastHead; pElem = pElem->Flink)
    {
       if (pElem == Stale)
       {
          PHOOK next = CONTAINING_RECORD(pElem, HOOK, Chain);
          return (next->flags & HOOK_FLAG_REMOVED) ? NULL : next;
       }
    }
    return NULL;
}

/* Pick the next hook to dispatch after Hook during a CallNextHookEx walk, safe
 * against Hook (or its immediate successor) having been unhooked mid-walk.
 *
 * SECURITY: Hook is the hook whose proc is driving the
 * walk; the dispatching frame holds a reference on Hook AND on its cached
 * successor, so both are guaranteed allocated here (even under a concurrent or
 * self unhook). If Hook is still linked we read the live chain. If Hook was
 * removed (self-unhook, cross-thread unhook, or a nested-dispatch restore) its
 * Chain links are stale, so we fall back to the successor snapshot captured in
 * phkNext when Hook was dispatched. We never follow a chain of removed hooks:
 * only the immediate successor is guaranteed referenced. If it too was removed,
 * the hook that followed it is taken only when it is found in the live chain
 * (IntHookLiveAfterRemoved: compared, not dereferenced); otherwise the walk
 * stops. */
PHOOK
FASTCALL
IntGetNextHookToCall(PHOOK Hook)
{
    PHOOK next;

    if (Hook->flags & HOOK_FLAG_REMOVED)
       next = Hook->phkNext;     /* Chain links are stale; use the snapshot. */
    else
       next = IntGetNextHook(Hook);

    /* The successor was unhooked as well (a procedure unhooked itself and the hook after it): the walk goes on with
       the hook that followed that one, if it is still in the chain. A removed hook is never returned. */
    if (next && (next->flags & HOOK_FLAG_REMOVED))
       next = IntHookLiveAfterRemoved(next);

    return next;
}

/* A hook of a module that was unhooked while it is still held, and has no module name, is not called: the procedure
   could not be found in the process that would run it. The name stays with the hook until its object is freed
   (IntHookFreeObjectData), so an unhooked hook that is still held is called as before its unhook; this only keeps a
   hook whose module came without a name from being sent to user mode. */
BOOL
FASTCALL
IntHookModuleGone(PHOOK Hook)
{
    return (Hook->flags & HOOK_FLAG_REMOVED) && Hook->ihmod && Hook->offPfn && !Hook->ModuleName.Buffer;
}

/*
 * The modules of hooks that other processes set are kept loaded by user32, once per process, while a hook of the module
 * is set. When the last hook of a module is gone from its desktop, every process that was called with a module (the
 * flag HookModuleSent) is told to let go of it: a message to each of its threads that carries the module's path, the
 * first thread that runs it releases the module (the others find nothing to release).
 */
typedef struct _HOOKMODULEPACK
{
    ULONG cbName;           /* bytes of Name without the terminator */
    WCHAR Name[1];
} HOOKMODULEPACK, *PHOOKMODULEPACK;

VOID
FASTCALL
IntFreeHookModulePack(PVOID Pack)
{
    ExFreePoolWithTag(Pack, TAG_HOOK);
}

/* Runs in the thread that got the message: tells user32 to release the module, frees the pack */
BOOL
FASTCALL
IntUnloadHookModule(PVOID Pack)
{
    PHOOKMODULEPACK pPack = Pack;
    UNICODE_STRING Name;
    BOOL Ret;

    Name.Buffer = pPack->Name;
    Name.Length = (USHORT)pPack->cbName;
    Name.MaximumLength = (USHORT)(pPack->cbName + sizeof(WCHAR));

    /* (the callback copies the name before it leaves the user lock) */
    Ret = co_IntClientLoadLibrary(&Name, NULL, TRUE, FALSE);

    IntFreeHookModulePack(pPack);
    return Ret;
}

static
BOOL
FASTCALL
IntHookModuleInChain(PLIST_ENTRY pHead, PUNICODE_STRING Name)
{
    PLIST_ENTRY pElem;

    for (pElem = pHead->Flink; pElem != pHead; pElem = pElem->Flink)
    {
        PHOOK phk = CONTAINING_RECORD(pElem, HOOK, Chain);

        if (!(phk->flags & HOOK_FLAG_REMOVED) && phk->ihmod && phk->ModuleName.Buffer &&
            RtlEqualUnicodeString(&phk->ModuleName, Name, TRUE))
            return TRUE;
    }
    return FALSE;
}

/* TRUE when a hook of the desktop (a global one, or one of a thread of the desktop) is from the module */
static
BOOL
FASTCALL
IntHookModuleInUse(PDESKTOP pdesk, PUNICODE_STRING Name)
{
    PLIST_ENTRY ListEntry;
    INT i;

    for (i = 0; i < NB_HOOKS; i++)
    {
        if (pdesk->pDeskInfo && IntHookModuleInChain(&pdesk->pDeskInfo->aphkStart[i], Name))
            return TRUE;
    }
    for (ListEntry = pdesk->PtiList.Flink; ListEntry != &pdesk->PtiList; ListEntry = ListEntry->Flink)
    {
        PTHREADINFO pti = CONTAINING_RECORD(ListEntry, THREADINFO, PtiLink);

        for (i = 0; i < NB_HOOKS; i++)
        {
            if (IntHookModuleInChain(&pti->aphkStart[i], Name))
                return TRUE;
        }
    }
    return FALSE;
}

/* The last hook of the module is gone from the desktop: the processes that load it for their calls let go of it */
static
VOID
FASTCALL
IntHookModuleUnused(PDESKTOP pdesk, PUNICODE_STRING Name)
{
    PLIST_ENTRY ListEntry;
    PPROCESSINFO ppiCsr;

    if (!pdesk || !Name->Buffer || !Name->Length || Name->Length > 2 * MAX_PATH * sizeof(WCHAR))
        return;
    if (IntHookModuleInUse(pdesk, Name))
        return;

    ppiCsr = PsGetProcessWin32Process(gpepCSRSS);

    for (ListEntry = pdesk->PtiList.Flink; ListEntry != &pdesk->PtiList; ListEntry = ListEntry->Flink)
    {
        PTHREADINFO ptiTarget = CONTAINING_RECORD(ListEntry, THREADINFO, PtiLink);
        PHOOKMODULEPACK pPack;

        if (!ptiTarget->ppi->HookModuleSent || ptiTarget->ppi == ppiCsr ||
            PsIsSystemProcess(ptiTarget->ppi->peProcess) ||
            (ptiTarget->TIF_flags & (TIF_INCLEANUP | TIF_CSRSSTHREAD | TIF_SYSTEMTHREAD)) ||
            ptiTarget == gptiDesktopThread)
            continue;

        pPack = ExAllocatePoolWithTag(PagedPool, sizeof(HOOKMODULEPACK) + Name->Length, TAG_HOOK);
        if (!pPack)
            return;
        pPack->cbName = Name->Length;
        RtlCopyMemory(pPack->Name, Name->Buffer, Name->Length);
        pPack->Name[Name->Length / sizeof(WCHAR)] = UNICODE_NULL;

        if (!co_MsqSendMessageAsync(ptiTarget, 0, 0, 0, (LPARAM)pPack, NULL, 0, FALSE, MSQ_UNLOADHOOKMODULE))
            IntFreeHookModulePack(pPack);
    }
}

/* The object of a hook is freed (its last reference is gone; object.c): what it still owns goes with it */
VOID
FASTCALL
IntHookFreeObjectData(PHOOK Hook)
{
    if (Hook->ModuleName.Buffer)
    {
       ExFreePoolWithTag(Hook->ModuleName.Buffer, TAG_HOOK);
       Hook->ModuleName.Buffer = NULL;
       Hook->ModuleName.Length = 0;
       Hook->ModuleName.MaximumLength = 0;
    }
}

/* Free a hook, removing it from its chain */
static
VOID
FASTCALL
IntFreeHook(PHOOK Hook)
{
    /* SECURITY: mark the hook removed BEFORE unlinking
     * it, so an in-progress CallNextHookEx walk (which may be keeping this hook
     * alive by a reference held across a user-mode callback, on this or another
     * thread) can detect it and fall back to the successor snapshot in phkNext
     * instead of following now-stale Chain links.
     *
     * We deliberately do NOT clear pti->sphkCurrent / ClientInfo->phkCurrent or
     * Hook->phkNext here: a hook proc that unhooks itself and then calls
     * CallNextHookEx must still run the rest of the chain (clearing sphkCurrent
     * would truncate it), and phkNext is the snapshot the walk falls back to. */
    /* Freed once: a second call finds the hook unlinked and its handle closed, and does nothing */
    if (Hook->flags & HOOK_FLAG_REMOVED)
        return;
    Hook->flags |= HOOK_FLAG_REMOVED;

    RemoveEntryList(&Hook->Chain);
    /* The name of the module stays with the hook until the object is freed (IntHookFreeObjectData): a call that holds
       the hook (a WH_DEBUG procedure unhooked it while it was being called for, a CallNextHookEx walk) still calls it,
       and the process that runs it loads the module by this name. Unlinked and marked removed, the hook no longer
       counts as a user of the module. */
    if (Hook->ModuleName.Buffer && Hook->ihmod)
       IntHookModuleUnused(Hook->ptiHooked ? Hook->ptiHooked->rpdesk : Hook->rpdesk, &Hook->ModuleName);
    if (Hook->InstallerSid)
    {
       ExFreePoolWithTag(Hook->InstallerSid, TAG_HOOK);
       Hook->InstallerSid = NULL;
    }
    /* Close handle */
    UserDeleteObject(UserHMGetHandle(Hook), TYPE_HOOK);
}

/* Remove a hook, freeing it from the chain */
BOOLEAN
IntRemoveHook(PVOID Object)
{
    INT HookId;
    PTHREADINFO ptiHook, pti;
    PDESKTOP pdo;
    PHOOK Hook = Object;

    NT_ASSERT(UserIsEnteredExclusive());

    /* Already removed (its holder keeps the object until it lets go): nothing to do */
    if (Hook->flags & HOOK_FLAG_REMOVED)
        return TRUE;

    HookId = Hook->HookId;
    pti = PsGetCurrentThreadWin32Thread();

    if (Hook->ptiHooked) // Local
    {
        ptiHook = Hook->ptiHooked;

        IntFreeHook(Hook);

        if (IsListEmpty(&ptiHook->aphkStart[HOOKID_TO_INDEX(HookId)]))
        {
            BOOL bOtherProcess;
            KAPC_STATE ApcState;

            ptiHook->fsHooks &= ~HOOKID_TO_FLAG(HookId);
            /* A hook freed while its owner is cleaned up can be removed by a thread that has
               no win32k thread info (then it is certainly another process' client info) */
            bOtherProcess = (!pti || ptiHook->ppi != pti->ppi);

            if (bOtherProcess)
                KeStackAttachProcess(&ptiHook->ppi->peProcess->Pcb, &ApcState);

            _SEH2_TRY
            {
                if (ptiHook->pClientInfo)
                    ptiHook->pClientInfo->fsHooks = ptiHook->fsHooks;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                /* Do nothing */
                (void)0;
            }
            _SEH2_END;

            if (bOtherProcess)
                KeUnstackDetachProcess(&ApcState);
       }
    }
    else // Global
    {
        /* A global hook is in the list of the desktop it was set on (SetWindowsHookEx
           links it into ptiHook->rpdesk), not necessarily the input desktop */
        pdo = Hook->rpdesk;

        IntFreeHook(Hook);

        if (pdo &&
             pdo->pDeskInfo &&
             IsListEmpty(&pdo->pDeskInfo->aphkStart[HOOKID_TO_INDEX(HookId)]))
        {
            pdo->pDeskInfo->fsHooks &= ~HOOKID_TO_FLAG(HookId);
        }
    }

    return TRUE;
}

/*
 * The WH_DEBUG hooks run before every other hook: wParam is the id of the hook that is about to run and lParam
 * points to a DEBUGHOOKINFO with the code, wParam and lParam it gets. A nonzero result keeps that hook from running.
 * Windows does not call them for the low-level and journal hooks, nor for themselves. The record lParam points to
 * (and the plain lParams) is marshaled by co_IntCallHookProc.
 */
BOOL
FASTCALL
co_HOOK_DebugBlocks(PTHREADINFO pti,
                    PDESKTOP pdo,
                    PHOOK Hook,
                    INT HookId,
                    INT Code,
                    WPARAM wParam,
                    LPARAM lParam)
{
    DEBUGHOOKINFO Debug;

    switch (HookId)
    {
        case WH_DEBUG:
        case WH_KEYBOARD_LL:
        case WH_MOUSE_LL:
        case WH_JOURNALRECORD:
        /* journal hooks cannot be set: not reached */
        case WH_JOURNALPLAYBACK:
            return FALSE;
    }

    if (!(pti->fsHooks & HOOKID_TO_FLAG(WH_DEBUG)) &&
        !(pdo->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_DEBUG)))
        return FALSE;

    /* A debug hook procedure that causes hooks of its own is not debugged again */
    if (pti->sphkCurrent && pti->sphkCurrent->HookId == WH_DEBUG)
        return FALSE;

    /* The thread the hook is about to run in, whoever set the hook (as measured on Windows: the same for a hook of a
       thread and for a global one); the installer is never reported */
    RtlZeroMemory(&Debug, sizeof(Debug));
    Debug.idThread = PtrToUint(pti->pEThread->Cid.UniqueThread);
    Debug.idThreadInstaller = 0;
    Debug.lParam = lParam;
    Debug.wParam = wParam;
    Debug.code = Code;

    return co_HOOK_CallHooks(WH_DEBUG, HC_ACTION, (WPARAM)(INT_PTR)HookId, (LPARAM)&Debug) != 0;
}

/* The mandatory level (RID) of the primary token of a process; 0 when it has none */
ULONG
FASTCALL
IntHookProcessLevel(PEPROCESS Process)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    ULONG Level = 0;

    if (Token)
    {
        Level = ((PTOKEN)Token)->IntegrityLevel;
        ObDereferenceObject(Token);
    }
    return Level;
}

/* The level of the process that a window belongs to as far as input is concerned. A console window is owned by a thread of the
   subsystem process, but it stands for the process the console was made for: the console server names that process when it first
   names a leader (NitroConsoleWindowCreator) and win32k keeps its level, where no program can change it. The level does not change
   when the leader of the console changes. If none is named yet, the level of the window's own process is taken. A window of a
   subsystem thread that is not a console (a message box of the system, the desktop window) counts for no level, as before.
   Called with the USER lock held; no call into user mode. */
static
ULONG
IntHookWindowLevel(PWND Window)
{
    PTHREADINFO pti = Window->head.pti;
    ULONG Level;

    if (!pti || !pti->ppi || !pti->ppi->peProcess)
        return 0;

    if (pti->TIF_flags & TIF_CSRSSTHREAD)
    {
        if (Window->pcls->atomClassName != gaGuiConsoleWndClass)
            return 0;

        Level = IntConsoleWindowLevel(Window);
        if (Level)
            return Level;
    }
    return IntHookProcessLevel(pti->ppi->peProcess);
}

/* The level that a low-level keyboard or mouse hook must reach to be called: the level of the process of the foreground
   window. The foreground queue gives it as the highest level among the threads of its active window, its focus window and
   its keyboard thread, and for the mouse also of its capture window; these are the foreground process in every measured
   case, and with the threads of several processes attached to one queue the highest level is the safer one. The window
   under the pointer does not count here (a button event adds it: IntHookPointerWindowLevel, IntPointerChainLevel).
   With no foreground queue there is no level (0): the hooks are called. That case, a queue that several processes share, hardware input and keys sent by a hook's own process are not measured on Windows.
   Called with the USER lock held; no call into user mode. */
ULONG
FASTCALL
IntHookInputTargetLevel(BOOL Mouse)
{
    PUSER_MESSAGE_QUEUE Queue = IntGetFocusMessageQueue();
    ULONG Level = 0, This;

    if (!Queue)
        return 0;

    if (Queue->spwndActive && (This = IntHookWindowLevel(Queue->spwndActive)) > Level)
        Level = This;
    if (Queue->spwndFocus && (This = IntHookWindowLevel(Queue->spwndFocus)) > Level)
        Level = This;
    if (Mouse && Queue->spwndCapture && (This = IntHookWindowLevel(Queue->spwndCapture)) > Level)
        Level = This;
    if (Queue->ptiKeyboard && Queue->ptiKeyboard->ppi && Queue->ptiKeyboard->ppi->peProcess &&
        !(Queue->ptiKeyboard->TIF_flags & TIF_CSRSSTHREAD) &&
        (This = IntHookProcessLevel(Queue->ptiKeyboard->ppi->peProcess)) > Level)
        Level = This;
    return Level;
}

/* The level that counts for a mouse BUTTON event of the window under the pointer (the window at the point of the event, not the
   capture window): the level of its process, as IntHookWindowLevel gives it. No window, or a window whose thread or process is
   gone or going, counts for the highest level, so that no hook below it is called (not measured on Windows). The desktop window
   and the windows of the subsystem process that are not consoles count for no level, as in IntHookWindowLevel.
   Called with the USER lock held; no call into user mode. */
ULONG
FASTCALL
IntHookPointerWindowLevel(PWND Window)
{
    PTHREADINFO pti;

    if (!Window)
        return MAXULONG;

    pti = Window->head.pti;
    if (!pti || !pti->ppi || !pti->ppi->peProcess ||
        (pti->MessageQueue && (pti->MessageQueue->QF_flags & QF_INDESTROY)))
        return MAXULONG;

    return IntHookWindowLevel(Window);
}

/* Was Hook set by the current process (its id and its creation time, so not by an earlier process of the same id)? */
static
BOOL
IntHookSetByCurrentProcess(PHOOK Hook)
{
    ULONGLONG CreateTime = (ULONGLONG)PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess());

    return (Hook->InstallerProcessId == PsGetCurrentProcessId()) &&
           (Hook->InstallerCreateTimeLow == (ULONG)CreateTime) &&
           (Hook->InstallerCreateTimeHigh == (ULONG)(CreateTime >> 32));
}

/*
 * May the current thread unhook Hook (UnhookWindowsHookEx)? Not when its process is of a lower integrity level than
 * the process that set the hook: measured on Windows with UAC on (a Low process, the hooks of a Medium one, a thread hook
 * on the Medium process's own thread and a global one alike: the call fails with ERROR_INVALID_HOOK_HANDLE and the hooks
 * stay); another process of the same level may (measured as well). The rule is the one the hooks are called by (a
 * process of a lower level never gets its code run in one of a higher level), with the level recorded when the hook was
 * set. Windows with UAC off let the Low process unhook the hooks of a High one; there is no such mode here, the rule
 * always holds.
 * The process of the hooked thread goes by the same rule: a Low process does not take off its own thread a hook that a
 * Medium one set there (measured with UAC on: ERROR_INVALID_HOOK_HANDLE, the hook stays).
 * Always allowed: the process that set the hook, whatever its level is now (measured: a process that lowered itself to
 * Low after setting a hook on a thread of another process removes it), and for a global hook the process of the thread
 * that set it.
 */
static
BOOL
IntHookMayUnhook(PHOOK Hook, PTHREADINFO pti)
{
    PEPROCESS Process = PsGetCurrentProcess();

    if (IntHookSetByCurrentProcess(Hook))
        return TRUE;
    if (!Hook->ptiHooked && Hook->head.pti && Hook->head.pti->ppi == pti->ppi)
        return TRUE;
    return IntHookProcessLevel(Process) >= Hook->InstallerLevel;
}

/*
 * TRUE when the primary token of a process is that of a sandbox: an AppContainer (lowbox) token or a restricted one.
 * The code of such a process is not run in other processes: its level and user do not say what it may reach.
 */
BOOL
FASTCALL
IntHookProcessSandboxed(PEPROCESS Process)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    BOOL Sandboxed = FALSE;

    if (Token)
    {
        Sandboxed = (((PTOKEN)Token)->TokenFlags & (TOKEN_LOWBOX | TOKEN_IS_RESTRICTED)) != 0;
        ObDereferenceObject(Token);
    }
    return Sandboxed;
}

/* A copy (pool, TAG_HOOK) of the user SID of the primary token of a process, NULL if there is none or no memory */
static
PSID
IntHookCopyUserSid(PEPROCESS Process)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    PTOKEN_USER User = NULL;
    PSID Sid = NULL;

    if (Token && NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID*)&User)))
    {
        ULONG Length = RtlLengthSid(User->User.Sid);

        Sid = ExAllocatePoolWithTag(PagedPool, Length, TAG_HOOK);
        if (Sid && !NT_SUCCESS(RtlCopySid(Length, Sid, User->User.Sid)))
        {
            ExFreePoolWithTag(Sid, TAG_HOOK);
            Sid = NULL;
        }
    }
    if (User)
        ExFreePool(User);
    if (Token)
        ObDereferenceObject(Token);
    return Sid;
}

/* TRUE when the primary token of a process is of the user Sid */
static
BOOL
IntHookProcessUserIs(PEPROCESS Process, PSID Sid)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    PTOKEN_USER User = NULL;
    BOOL Same = FALSE;

    if (Token && NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID*)&User)))
        Same = RtlEqualSid(User->User.Sid, Sid);
    if (User)
        ExFreePool(User);
    if (Token)
        ObDereferenceObject(Token);
    return Same;
}

/* TRUE when the primary tokens of the two processes are of the same user */
static
BOOL
IntHookSameUser(PEPROCESS Process1, PEPROCESS Process2)
{
    PACCESS_TOKEN Token1 = PsReferencePrimaryToken(Process1);
    PACCESS_TOKEN Token2 = PsReferencePrimaryToken(Process2);
    PTOKEN_USER User1 = NULL, User2 = NULL;
    BOOL Same = FALSE;

    if (Token1 && Token2 &&
        NT_SUCCESS(SeQueryInformationToken(Token1, TokenUser, (PVOID*)&User1)) &&
        NT_SUCCESS(SeQueryInformationToken(Token2, TokenUser, (PVOID*)&User2)))
    {
        Same = RtlEqualSid(User1->User.Sid, User2->User.Sid);
    }
    if (User1)
        ExFreePool(User1);
    if (User2)
        ExFreePool(User2);
    if (Token1)
        ObDereferenceObject(Token1);
    if (Token2)
        ObDereferenceObject(Token2);
    return Same;
}

/*
 * May the hook that a thread of another process set run in the thread pti (a thread of a process of the hook's desktop)?
 *
 * Measured on Windows (integrity levels as UIPI has them, same user, same session): a hook of a process whose level
 * is not lower than that of the target is loaded into it and called; one of a lower level is accepted by
 * SetWindowsHookEx but never called there, for a global hook and a thread hook alike. That is the rule for both here
 * (the check is at the call, the hook is always accepted).
 *
 * A global hook is called in threads of other processes, which is new: for it only the hook types the DLL of which was
 * measured to be loaded into the other processes are taken (WH_GETMESSAGE, WH_CALLWNDPROC, WH_CBT, WH_SHELL), into
 * processes of the same user, session and bitness, not csrss, system or protected ones. Windows also loads the DLL of
 * another user at the same level: not done (no decision for it yet). A hook of a thread set by another process takes
 * the same rules (see IntHookMayRunIn).
 */
static
BOOL
IntHookCrossProcessAllowed(PHOOK Hook, PTHREADINFO ptiInstaller, PTHREADINFO pti, INT HookId, BOOL bGlobal)
{
    PEPROCESS peHook = ptiInstaller->ppi->peProcess;
    PEPROCESS peCur = pti->ppi->peProcess;

    if (ptiInstaller->ppi == pti->ppi)
        return TRUE;

    if (bGlobal)
    {
        switch (HookId)
        {
            case WH_GETMESSAGE:
            case WH_CALLWNDPROC:
            case WH_CBT:
            case WH_SHELL:
                break;
            default:
                return FALSE;
        }

        /* The module has to be there to be loaded (SetWindowsHookEx refuses a global hook without it) */
        if (!Hook->ihmod || !Hook->offPfn || !Hook->ModuleName.Buffer)
            return FALSE;

        if (PsIsSystemProcess(peCur) || pti->ppi == PsGetProcessWin32Process(gpepCSRSS) || peCur->Protection != 0)
            return FALSE;
        if ((pti->TIF_flags & (TIF_CSRSSTHREAD | TIF_SYSTEMTHREAD)))
            return FALSE;
        if (PsGetProcessSessionId(peCur) != PsGetProcessSessionId(peHook))
            return FALSE;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        /* The DLL is that of the process that set the hook: a 32-bit process takes only a 32-bit one and the other
           way round */
        if ((peCur->Wow64Process != NULL) != (peHook->Wow64Process != NULL))
            return FALSE;
#endif
        if (!IntHookSameUser(peCur, peHook))
            return FALSE;
    }

    /* A sandboxed process (AppContainer, restricted token) gets its code run in no other process */
    if (IntHookProcessSandboxed(peHook))
        return FALSE;

    /* A process of a lower level never gets its code run in a process of a higher one */
    return IntHookProcessLevel(peHook) >= IntHookProcessLevel(peCur);
}

/*
 * TRUE when the procedure of a hook may run in the thread pti, whichever way it is reached (the first hook of a chain,
 * CallNextHookEx). A global hook: the rules above with the thread that set it. A hook of a thread: its owner is the
 * hooked thread and it only ever runs in that thread; the process that set it is described by what was recorded
 * when it was set (it may be gone): set by the process of the thread itself, the hook runs; set by another process,
 * the same rules as for a global hook: that process was not sandboxed, of the same user, session and bitness, of a
 * level not below this one (measured on Windows: a lower one is accepted, never called), and this is not a system,
 * csrss or protected process nor a csrss or system thread. Windows also calls the hook of another user at the same
 * level: refused here as for a global hook.
 */
BOOL
FASTCALL
IntHookMayRunIn(PHOOK Hook, PTHREADINFO pti)
{
    if (!pti || !pti->ppi)
        return TRUE;

    if (Hook->ptiHooked)
    {
        PEPROCESS peCur = pti->ppi->peProcess;

        if (Hook->InstallerFlags & HOOK_INSTALLER_SAME_PROCESS)
            return TRUE;
        if (Hook->InstallerFlags & HOOK_INSTALLER_SANDBOXED)
            return FALSE;
        if (PsIsSystemProcess(peCur) || pti->ppi == PsGetProcessWin32Process(gpepCSRSS) || peCur->Protection != 0)
            return FALSE;
        if (pti->TIF_flags & (TIF_CSRSSTHREAD | TIF_SYSTEMTHREAD))
            return FALSE;
        if (PsGetProcessSessionId(peCur) != Hook->InstallerSession)
            return FALSE;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if ((peCur->Wow64Process != NULL) != !!(Hook->InstallerFlags & HOOK_INSTALLER_WOW64))
            return FALSE;
#endif
        if (!Hook->InstallerSid || !IntHookProcessUserIs(peCur, Hook->InstallerSid))
            return FALSE;
        return Hook->InstallerLevel >= IntHookProcessLevel(peCur);
    }

    if (!Hook->head.pti || Hook->head.pti->ppi == pti->ppi)
        return TRUE;

    switch (Hook->HookId)
    {
        case WH_GETMESSAGE:
        case WH_CALLWNDPROC:
        case WH_CBT:
        case WH_SHELL:
            /* called in the processes of the desktop: the rules of the first dispatch */
            return IntHookCrossProcessAllowed(Hook, Hook->head.pti, pti, Hook->HookId, TRUE);
        default:
            /* the other global types run in the installer: low-level hooks follow the level of the foreground (see
               co_HOOK_CallGlobalHooks), journal hooks cannot be set */
            return TRUE;
    }
}

/* The global hooks of the desktop for a hook call of the thread pti: the ones of the process that set them run in this
   thread, the other ones (low-level hooks, hooks of other processes) as their types and the rules allow. A low-level
   keyboard or mouse hook is called only when the level of its process reaches TargetLevel (0: every level). Journal
   hooks cannot be set (NtUserSetWindowsHookEx refuses them), so none is found here. Returns the result of the last one. */
static
LRESULT
FASTCALL
co_HOOK_CallGlobalHooks(PTHREADINFO pti,
                        PDESKTOP pdo,
                        INT HookId,
                        INT Code,
                        WPARAM wParam,
                        LPARAM lParam,
                        ULONG TargetLevel)
{
    PHOOK Hook;
    LRESULT Result = 0;
    USER_REFERENCE_ENTRY Ref;
    PTHREADINFO ptiHook;
    HHOOK *pHookHandles;
    unsigned i;
    USER_HELD_POOL_ENTRY HeldHandles;

    /* Keep hooks in array because hooks can be destroyed in user world */
    pHookHandles = IntGetGlobalHookHandles(pdo, HookId);
    if(!pHookHandles)
       return 0;
    /* Held across the hook procedures: the thread can end inside one of them */
    UserHoldPoolCo(pHookHandles, TAG_HOOK, &HeldHandles);

   /* Performance goes down the drain. If more hooks are associated to this
    * hook ID, this will have to post to each of the thread message queues
    * or make a direct call.
    */
    for(i = 0; pHookHandles[i]; ++i)
    {
       Hook = (PHOOK)UserGetObject(gHandleTable, pHookHandles[i], TYPE_HOOK);
       if(!Hook)
       {
           ERR("Invalid hook!\n");
           continue;
       }

       /* Unhooked since the handles were taken (by a procedure of this walk) but still held by someone: its
          module name is gone, it is not called */
       if (Hook->flags & HOOK_FLAG_REMOVED)
           continue;

      /* Hook->Thread is null, we hax around this with Hook->head.pti. */
       ptiHook = Hook->head.pti;

       if ( (pti->TIF_flags & TIF_DISABLEHOOKS) || (ptiHook->TIF_flags & TIF_INCLEANUP))
       {
          TRACE("Next Hook %p, %p\n", ptiHook->rpdesk, pdo);
          continue;
       }

       /* A low-level keyboard or mouse hook is called only when the level of its process reaches the level that the
          input is for; a hook below it is not there for this event (no call, no filtered event), the event goes on and
          the result stays that of the hooks before it. The level of the process now, which can only have been lowered
          since the hook was set */
       if (TargetLevel &&
           (HookId == WH_KEYBOARD_LL || HookId == WH_MOUSE_LL) &&
           IntHookProcessLevel(ptiHook->ppi->peProcess) < TargetLevel)
       {
          continue;
       }
       UserRefObjectCo(Hook, &Ref);

       if (ptiHook != pti )
       {
                                               // Block | TimeOut
          /* the journal entries are not reached: journal hooks cannot be set */
          if ( HookId == WH_JOURNALPLAYBACK || //   1   |    0
               HookId == WH_JOURNALRECORD   || //   1   |    0
               HookId == WH_KEYBOARD        || //   1   |   200
               HookId == WH_MOUSE           || //   1   |   200
               HookId == WH_KEYBOARD_LL     || //   0   |   300
               HookId == WH_MOUSE_LL )         //   0   |   300
          {
             TRACE("\nGlobal Hook posting to another Thread! %d\n",HookId );
             /* A hook of a module unhooked meanwhile is passed over as if it were not there: the result stays that
                of the hook before it */
             if (co_HOOK_DebugBlocks(pti, pdo, Hook, HookId, Code, wParam, lParam))
                Result = 0;
             else if (!IntHookModuleGone(Hook))
                Result = co_IntCallLowLevelHook(Hook, Code, wParam, lParam);
          }
          else if (IntHookCrossProcessAllowed(Hook, ptiHook, pti, HookId, TRUE))
          {
             TRACE("\nGlobal Hook calling to another Thread! %d\n",HookId );
             /* ptiHook is kept by the held hook (a hook references the THREADINFO of its thread), and
                is not used after the call; a reference of its own would never be given back when this
                thread ends inside the hook procedure. A hook of a module unhooked meanwhile: as above */
             if (co_HOOK_DebugBlocks(pti, pdo, Hook, HookId, Code, wParam, lParam))
                Result = 0;
             else if (!IntHookModuleGone(Hook))
                Result = co_IntCallHookProc( HookId,
                                             Code,
                                             wParam,
                                             lParam,
                                             Hook->Proc,
                                             Hook->ihmod,
                                             Hook->offPfn,
                                             Hook->Ansi,
                                            &Hook->ModuleName);
          }
       }
       else
       { /* Make the direct call. */
          TRACE("Global going Local Hook calling to Thread! %d\n",HookId );
          /* No reference on the running thread: see the local hooks above. A hook of a module unhooked meanwhile:
             as above */
          if (co_HOOK_DebugBlocks(pti, pdo, Hook, HookId, Code, wParam, lParam))
             Result = 0;
          else if (!IntHookModuleGone(Hook))
             Result = co_IntCallHookProc( HookId,
                                          Code,
                                          wParam,
                                          lParam,
                                          Hook->Proc,
                                          Hook->ihmod,
                                          Hook->offPfn,
                                          Hook->Ansi,
                                         &Hook->ModuleName);
       }
       UserDerefObjectCo(Hook);
    }
    UserFreePoolCo(&HeldHandles);
    TRACE("Ret: Global HookId %d Result 0x%x\n", HookId,Result);

    return Result;
}

/*
  Win32k Kernel Space Hook Caller.
 */
static
LRESULT
co_HOOK_CallHooksLevel( INT HookId,
                        INT Code,
                        WPARAM wParam,
                        LPARAM lParam,
                        ULONG TargetLevel)
{
    PHOOK Hook, SaveHook, NextHook = NULL;
    PTHREADINFO pti;
    PCLIENTINFO ClientInfo;
    PLIST_ENTRY pLastHead;
    PDESKTOP pdo;
    BOOL Local = FALSE, Global = FALSE;
    LRESULT Result = 0;
    USER_REFERENCE_ENTRY Ref, RefNext;
    BOOLEAN SaveChainEnded = FALSE;

    ASSERT(WH_MINHOOK <= HookId && HookId <= WH_MAXHOOK);

    pti = PsGetCurrentThreadWin32Thread();
    if (!pti || !pti->rpdesk || !pti->rpdesk->pDeskInfo)
    {
       pdo = IntGetActiveDesktop();
    /* If KeyboardThread|MouseThread|(RawInputThread or RIT) aka system threads,
       pti->fsHooks most likely, is zero. So process KbT & MsT to "send" the message.
     */
       if ( !pti || !pdo || (!(HookId == WH_KEYBOARD_LL) && !(HookId == WH_MOUSE_LL)) )
       {
          TRACE("No PDO %d\n", HookId);
          goto Exit;
       }
    }
    else
    {
       pdo = pti->rpdesk;
    }

    if ( pti->TIF_flags & (TIF_INCLEANUP|TIF_DISABLEHOOKS))
    {
       TRACE("Hook Thread dead %d\n", HookId);
       goto Exit;
    }

    if ( ISITHOOKED(HookId) )
    {
       TRACE("Local Hooker %d\n", HookId);
       Local = TRUE;
    }

    if ( pdo->pDeskInfo->fsHooks & HOOKID_TO_FLAG(HookId) )
    {
       TRACE("Global Hooker %d\n", HookId);
       Global = TRUE;
    }

    if ( !Local && !Global ) goto Exit; // No work!

    Hook = NULL;

    /* SetWindowHookEx sorts out the Thread issue by placing the Hook to
       the correct Thread if not NULL.
     */
    if ( Local )
    {
       PHOOK NextToTry;

       /* The chain of the thread goes on into the global hooks only when its last hook calls CallNextHookEx
          (measured on Windows); the result of the call is that of the first hook of the thread */
       SaveChainEnded = pti->fHookChainEnded;
       pti->fHookChainEnded = FALSE;

       pLastHead = &pti->aphkStart[HOOKID_TO_INDEX(HookId)];
       if (IsListEmpty(pLastHead))
       {
          ERR("No Local Hook Found!\n");
          pti->fHookChainEnded = SaveChainEnded;
          goto Exit;
       }

       Hook = CONTAINING_RECORD(pLastHead->Flink, HOOK, Chain);
       /* No reference on pti (nor its ETHREAD) across the hook procedures: it is the running thread, whose
          THREADINFO is freed only after its exit cleanup, and a thread that ends inside a hook procedure
          never comes back here to give such a reference back (its THREADINFO, queue, ETHREAD and process
          were kept for good) */

       ClientInfo = pti->pClientInfo;
       SaveHook = pti->sphkCurrent;

       for (;;)
       {
          BOOL Blocked = FALSE;
          PHOOK SavePhkNext;

          UserRefObjectCo(Hook, &Ref);
          /* The same hook can be running further out (its proc caused this call): its
             successor snapshot is theirs, put it back when this call is done */
          SavePhkNext = Hook->phkNext;

          /* Note: Setting pti->sphkCurrent will also lock the next hook to this
           *       hook ID. So, the CallNextHookEx will only call to that hook ID
           *       chain anyway. For Thread Hooks....
           */

          /* Load it for the next call. */
          pti->sphkCurrent = Hook;
          Hook->phkNext = IntGetNextHook(Hook);
          /* SECURITY: keep both this hook and its cached
           * successor alive across the user-mode callback. The hook proc may call
           * CallNextHookEx (which reads sphkCurrent and its phkNext snapshot) and
           * may unhook this hook or the next one; the references guarantee neither
           * pointer is dangling when the walk inspects it. */
          NextHook = Hook->phkNext;
          if (NextHook)
             UserRefObjectCo(NextHook, &RefNext);
          if (ClientInfo)
          {
             _SEH2_TRY
             {
                ClientInfo->phkCurrent = Hook;
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                ClientInfo = NULL; // Don't bother next run.
             }
             _SEH2_END;
          }
          if (!IntHookMayRunIn(Hook, pti))
          {
             /* Set by a process of a lower level than this one: never called here, the chain goes on */
             Blocked = TRUE;
             Result = 0;
          }
          else if (co_HOOK_DebugBlocks(pti, pdo, Hook, HookId, Code, wParam, lParam))
          {
             /* A debug hook keeps this hook from running: the next hook of the chain is tried, and debugged */
             Blocked = TRUE;
             Result = 0;
          }
          else if (IntHookModuleGone(Hook))
          {
             /* A hook of a module unhooked meanwhile is not called: the chain goes on as if it were not there */
             Blocked = TRUE;
             Result = 0;
          }
          else
             Result = co_IntCallHookProc( HookId,
                                          Code,
                                          wParam,
                                          lParam,
                                          Hook->Proc,
                                          Hook->ihmod,
                                          Hook->offPfn,
                                          Hook->Ansi,
                                         &Hook->ModuleName);
          if (ClientInfo)
          {
             _SEH2_TRY
             {
                ClientInfo->phkCurrent = SaveHook;
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                 /* Do nothing */
                 (void)0;
             }
             _SEH2_END;
          }
          pti->sphkCurrent = SaveHook;
          /* The user lock is held from here to the next hook: the releases below cannot free NextToTry */
          NextToTry = Blocked ? IntGetNextHookToCall(Hook) : NULL;
          Hook->phkNext = SavePhkNext;
          /* Release in reverse order of acquisition (UserDerefObjectCo is LIFO). */
          if (NextHook)
             UserDerefObjectCo(NextHook);
          UserDerefObjectCo(Hook);

          if (!Blocked || !NextToTry)
          {
             /* no hook left to run: the chain is at its end (all of them were skipped) */
             if (Blocked)
                pti->fHookChainEnded = TRUE;
             break;
          }
          Hook = NextToTry;
       }

       if (Global)
       {
          BOOLEAN Ended = pti->fHookChainEnded;

          pti->fHookChainEnded = SaveChainEnded;
          if (!Ended)
             Global = FALSE;      /* a hook of the thread kept the chain from going on */
          else
          {
             /* the global hooks run, but what they return is not the result: the first hook of the thread
                returns it (a hook that wants the global result returns that of CallNextHookEx) */
             co_HOOK_CallGlobalHooks(pti, pdo, HookId, Code, wParam, lParam, TargetLevel);
             Global = FALSE;
          }
       }
       else
          pti->fHookChainEnded = SaveChainEnded;
    }

    if ( Global )
       Result = co_HOOK_CallGlobalHooks(pti, pdo, HookId, Code, wParam, lParam, TargetLevel);

Exit:
    return Result;
}

LRESULT
APIENTRY
co_HOOK_CallHooks( INT HookId,
                   INT Code,
                   WPARAM wParam,
                   LPARAM lParam)
{
    return co_HOOK_CallHooksLevel(HookId, Code, wParam, lParam, 0);
}

/* The low-level keyboard and mouse hooks: a hook is called only when the level of its process reaches TargetLevel
   (IntHookInputTargetLevel), as the hooks of the other types are called when they are set. */
LRESULT
APIENTRY
co_HOOK_CallLowLevelHooks( INT HookId,
                           INT Code,
                           WPARAM wParam,
                           LPARAM lParam,
                           ULONG TargetLevel)
{
    ASSERT(HookId == WH_KEYBOARD_LL || HookId == WH_MOUSE_LL);
    return co_HOOK_CallHooksLevel(HookId, Code, wParam, lParam, TargetLevel);
}

BOOL
FASTCALL
IntUnhookWindowsHook(int HookId, HOOKPROC pfnFilterProc)
{
    PHOOK Hook;
    PLIST_ENTRY pLastHead, pElement;
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    BOOL SetByOther = FALSE;

    if (HookId < WH_MINHOOK || WH_MAXHOOK < HookId )
    {
       EngSetLastError(ERROR_INVALID_HOOK_FILTER);
       return FALSE;
    }

    if (pti->fsHooks)
    {
       pLastHead = &pti->aphkStart[HOOKID_TO_INDEX(HookId)];

       pElement = pLastHead->Flink;
       while (pElement != pLastHead)
       {
          Hook = CONTAINING_RECORD(pElement, HOOK, Chain);

          /* Get the next element now, we might free the hook in what follows */
          pElement = Hook->Chain.Flink;

          if (Hook->Proc == pfnFilterProc)
          {
             /* Only a hook this process set: one another process set on this thread is not found by its procedure
                (measured on Windows, UAC on and off: ERROR_HOOK_NOT_INSTALLED, the hook stays) */
             if (!IntHookSetByCurrentProcess(Hook))
             {
                SetByOther = TRUE;
                continue;
             }
             if (Hook->head.pti == pti)
             {
                IntRemoveHook(Hook);
                return TRUE;
             }
             else
             {
                EngSetLastError(ERROR_ACCESS_DENIED);
                return FALSE;
             }
          }
       }
    }
    if (SetByOther)
       EngSetLastError(ERROR_HOOK_NOT_INSTALLED);
    return FALSE;
}

/*
 *  Support for compatibility only? Global hooks are processed in kernel space.
 *  This is very thread specific! Never seeing applications with more than one
 *  hook per thread installed. Most of the applications are Global hookers and
 *  associated with just one hook Id. Maybe it's for diagnostic testing or a
 *  throw back to 3.11?
 */
LRESULT
APIENTRY
NtUserCallNextHookEx( int Code,
                      WPARAM wParam,
                      LPARAM lParam,
                      BOOL Ansi)
{
    PTHREADINFO pti;
    PHOOK HookObj, NextObj, SaveHook, NextNext;
    PCLIENTINFO ClientInfo;
    LRESULT lResult = 0;
    BOOL bThreadChain;

    TRACE("Enter NtUserCallNextHookEx\n");
    UserEnterExclusive();

    pti = GetW32ThreadInfo();

    HookObj = pti->sphkCurrent;

    if (!HookObj)
       goto Exit; // Return 0

    /* A creation hook passes on the class name and window name in its own form (the frame of the creation that is running) */
    if (pti->pCreateHookFrames)
    {
       UINT Event = 0;
       HWND hwndEvent = NULL;
       BOOL bCreation = FALSE;

       if (HookObj->HookId == WH_CBT)
       {
          bCreation = Code == HCBT_CREATEWND;
          Event = HCBT_CREATEWND;
          hwndEvent = (HWND)wParam;
       }
       else if (HookObj->HookId == WH_CALLWNDPROC || HookObj->HookId == WH_CALLWNDPROCRET)
       {
          /* the record the hook passes on is its own memory: read once, under probes */
          _SEH2_TRY
          {
             if (HookObj->HookId == WH_CALLWNDPROC)
             {
                CWPSTRUCT Cwp;

                ProbeForRead((PVOID)lParam, sizeof(Cwp), 1);
                RtlCopyMemory(&Cwp, (PVOID)lParam, sizeof(Cwp));
                Event = Cwp.message;
                hwndEvent = Cwp.hwnd;
             }
             else
             {
                CWPRETSTRUCT Cwpr;

                ProbeForRead((PVOID)lParam, sizeof(Cwpr), 1);
                RtlCopyMemory(&Cwpr, (PVOID)lParam, sizeof(Cwpr));
                Event = Cwpr.message;
                hwndEvent = Cwpr.hwnd;
             }
             bCreation = TRUE;
          }
          _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
          {
             bCreation = FALSE;
          }
          _SEH2_END;
       }
       if (bCreation)
          IntCreateHookFrameNoteForm(HookObj->HookId, HookObj->Ansi, Event, hwndEvent);
    }

    /* SECURITY: HookObj is the hook whose proc is
     * calling us. The dispatching frame (co_HOOK_CallHooks for the first hook,
     * or an outer NtUserCallNextHookEx for a later one) holds a reference on
     * HookObj and on its cached successor, so both are guaranteed allocated here
     * even if HookObj (or its successor) was just unhooked -- by this proc or by
     * another thread while the user lock was dropped for the callback.
     *
     * Derive the successor with IntGetNextHookToCall(): the live chain when
     * HookObj is still linked, else the phkNext snapshot captured when HookObj
     * was dispatched. We do NOT return 0 just because HookObj was unhooked: a
     * hook that unhooks itself and then calls CallNextHookEx must still run the
     * rest of the chain, matching Windows/base behaviour. */
    NextObj = IntGetNextHookToCall(HookObj);
    bThreadChain = HookObj->ptiHooked != NULL;

    SaveHook = pti->sphkCurrent;
    pti->sphkCurrent = NextObj;
    ClientInfo = pti->pClientInfo;
    _SEH2_TRY
    {
       ClientInfo->phkCurrent = NextObj;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
       ClientInfo = NULL;
    }
    _SEH2_END;

    /* Now in List run down. A hook the debug hooks block is skipped: the one after it is tried, and debugged */
    while (ClientInfo && NextObj)
    {
       USER_REFERENCE_ENTRY Ref, RefNext;
       BOOL Blocked = FALSE;
       PHOOK Following, SavePhkNext;

       /* Snapshot the hook after NextObj, and keep BOTH NextObj and that
        * successor alive across the user-mode callback. co_UserCallNextHookEx
        * dereferences NextObj after the callback (e.g. Hook->HookId on the
        * WH_GETMESSAGE path), and a nested CallNextHookEx will fall back to this
        * snapshot if NextObj unhooks itself -- neither pointer may dangle. */
       SavePhkNext = NextObj->phkNext;
       NextObj->phkNext = IntGetNextHook(NextObj);
       NextNext = NextObj->phkNext;
       UserRefObjectCo(NextObj, &Ref);
       if (NextNext)
          UserRefObjectCo(NextNext, &RefNext);

       lResult = co_UserCallNextHookEx( NextObj, Code, wParam, lParam, NextObj->Ansi, &Blocked);

       /* Under the user lock until the references are released: Following cannot be freed meanwhile */
       Following = Blocked ? IntGetNextHookToCall(NextObj) : NULL;

       /* The snapshot is only good while NextNext is referenced: leave what was there before
          (a snapshot of an outer dispatch of this hook, which holds its own reference), not a
          pointer that is about to be released */
       NextObj->phkNext = SavePhkNext;

       /* Release in reverse order of acquisition (UserDerefObjectCo is LIFO). */
       if (NextNext)
          UserDerefObjectCo(NextNext);
       UserDerefObjectCo(NextObj);

       if (!Blocked)
          break;

       lResult = 0;
       NextObj = Following;
       if (NextObj)
       {
          pti->sphkCurrent = NextObj;
          _SEH2_TRY
          {
             ClientInfo->phkCurrent = NextObj;
          }
          _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
          {
             ClientInfo = NULL;
          }
          _SEH2_END;
       }
    }

    /* The chain of the thread ends here: the global hooks of the type go on from it (co_HOOK_CallHooks) */
    if (bThreadChain && ClientInfo && !NextObj)
       pti->fHookChainEnded = TRUE;

    /* SECURITY: restore sphkCurrent / phkCurrent so
     * that, after this hop returns, they again name this proc's (still
     * referenced) hook rather than a deeper hook that is about to be
     * dereferenced and freed. Without this a second CallNextHookEx from the same
     * proc would read a dangling sphkCurrent. */
    pti->sphkCurrent = SaveHook;
    _SEH2_TRY
    {
       if (pti->pClientInfo)
          pti->pClientInfo->phkCurrent = SaveHook;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
       /* Do nothing */
       (void)0;
    }
    _SEH2_END;

Exit:
    TRACE("Leave NtUserCallNextHookEx, ret=%i\n", lResult);
    UserLeave();
    return lResult;
}

HHOOK
APIENTRY
NtUserSetWindowsHookAW( int idHook,
                        HOOKPROC lpfn,
                        BOOL Ansi)
{
    DWORD ThreadId;
    UNICODE_STRING USModuleName;

    RtlInitUnicodeString(&USModuleName, NULL);
    ThreadId = PtrToUint(PsGetCurrentThreadId());

    return NtUserSetWindowsHookEx( NULL,
                                  &USModuleName,
                                   ThreadId,
                                   idHook,
                                   lpfn,
                                   Ansi);
}

HHOOK
APIENTRY
NtUserSetWindowsHookEx( HINSTANCE Mod,
                        PUNICODE_STRING UnsafeModuleName,
                        DWORD ThreadId,
                        int HookId,
                        HOOKPROC HookProc,
                        BOOL Ansi)
{
    PWINSTATION_OBJECT WinStaObj;
    PHOOK Hook = NULL;
    UNICODE_STRING ModuleName;
    NTSTATUS Status;
    HHOOK Handle;
    PTHREADINFO pti, ptiHook = NULL;
    HHOOK Ret = NULL;

    TRACE("Enter NtUserSetWindowsHookEx\n");
    UserEnterExclusive();

    pti = PsGetCurrentThreadWin32Thread();

    if (HookId < WH_MINHOOK || WH_MAXHOOK < HookId )
    {
        EngSetLastError(ERROR_INVALID_HOOK_FILTER);
        goto Cleanup; // Return NULL
    }

    if (!HookProc)
    {
        EngSetLastError(ERROR_INVALID_FILTER_PROC);
        goto Cleanup; // Return NULL
    }

    if (ThreadId)  /* thread-local hook */
    {
       if ( HookId == WH_JOURNALRECORD ||
            HookId == WH_JOURNALPLAYBACK ||
            HookId == WH_KEYBOARD_LL ||
            HookId == WH_MOUSE_LL ||
            HookId == WH_SYSMSGFILTER)
       {
           TRACE("Local hook installing Global HookId: %d\n",HookId);
           /* these can only be global */
           EngSetLastError(ERROR_GLOBAL_ONLY_HOOK);
           goto Cleanup; // Return NULL
       }

       if ( !(ptiHook = IntTID2PTI( UlongToHandle(ThreadId) )))
       {
          ERR("Invalid thread id 0x%x\n", ThreadId);
          EngSetLastError(ERROR_INVALID_PARAMETER);
          goto Cleanup; // Return NULL
       }

       if ( ptiHook->rpdesk != pti->rpdesk) // gptiCurrent->rpdesk)
       {
          ERR("Local hook wrong desktop HookId: %d\n",HookId);
          EngSetLastError(ERROR_ACCESS_DENIED);
          goto Cleanup; // Return NULL
       }

       if (ptiHook->ppi != pti->ppi)
       {
          /* MSDN (JOBOBJECT_BASIC_UI_RESTRICTIONS): under JOB_OBJECT_UILIMIT_HANDLES,
             hooks can be installed only on threads of processes in the job */
          if (!UserJobCanUseObject(ptiHook->ppi, NULL))
          {
             EngSetLastError(ERROR_ACCESS_DENIED);
             goto Cleanup; // Return NULL
          }

          /* Windows 10 (measured for all eleven types that can be set on a thread, a 32-bit and a 64-bit caller, a
             target of the same or the other bitness): the procedure of a hook of a thread of another process has
             to live in a DLL. Without a module, and with the image of the program itself as the module, the
             answer is ERROR_HOOK_NEEDS_HMOD. (The types that can only be global were answered above.) */
          if ( (!Mod || (PVOID)Mod == PsGetCurrentProcess()->SectionBaseAddress) &&
               (HookId == WH_MSGFILTER ||
                HookId == WH_KEYBOARD ||
                HookId == WH_GETMESSAGE ||
                HookId == WH_CALLWNDPROC ||
                HookId == WH_CBT ||
                HookId == WH_MOUSE ||
                HookId == WH_HARDWARE ||
                HookId == WH_DEBUG ||
                HookId == WH_SHELL ||
                HookId == WH_FOREGROUNDIDLE ||
                HookId == WH_CALLWNDPROCRET) )
          {
             ERR("Local hook needs hMod HookId: %d\n",HookId);
             EngSetLastError(ERROR_HOOK_NEEDS_HMOD);
             goto Cleanup; // Return NULL
          }

          if ( (ptiHook->TIF_flags & (TIF_CSRSSTHREAD|TIF_SYSTEMTHREAD)) &&
               (HookId == WH_GETMESSAGE ||
                HookId == WH_CALLWNDPROC ||
                HookId == WH_CBT ||
                HookId == WH_HARDWARE ||
                HookId == WH_DEBUG ||
                HookId == WH_SHELL ||
                HookId == WH_FOREGROUNDIDLE ||
                HookId == WH_CALLWNDPROCRET) )
          {
             EngSetLastError(ERROR_HOOK_TYPE_NOT_ALLOWED);
             goto Cleanup; // Return NULL
          }
       }
    }
    else  /* System-global hook */
    {
       /* A journal playback hook cannot be set by any caller */
       if (HookId == WH_JOURNALPLAYBACK)
       {
          EngSetLastError(ERROR_ACCESS_DENIED);
          goto Cleanup; // Return NULL
       }

       /* It would reach threads outside the job (see above) */
       if (UserJobDenies(JOB_OBJECT_UILIMIT_HANDLES))
          goto Cleanup; // Return NULL

       ptiHook = pti; // gptiCurrent;
       /* The hook is linked into the chains of the thread's desktop: without one there is nothing to link it to */
       if (!ptiHook->rpdesk || !ptiHook->rpdesk->pDeskInfo)
       {
          ERR("Global hook without a desktop HookId: %d\n",HookId);
          EngSetLastError(ERROR_ACCESS_DENIED);
          goto Cleanup; // Return NULL
       }
       /* WH_KEYBOARD measured on Windows Server 2022: thread 0 without a module, ERROR_HOOK_NEEDS_HMOD */
       if ( !Mod &&
            (HookId == WH_GETMESSAGE ||
             HookId == WH_CALLWNDPROC ||
             HookId == WH_CBT ||
             HookId == WH_SYSMSGFILTER ||
             HookId == WH_HARDWARE ||
             HookId == WH_DEBUG ||
             HookId == WH_SHELL ||
             HookId == WH_FOREGROUNDIDLE ||
             HookId == WH_CALLWNDPROCRET ||
             HookId == WH_KEYBOARD ||
             HookId == WH_MOUSE) )
       {
          ERR("Global hook needs hMod HookId: %d\n",HookId);
          EngSetLastError(ERROR_HOOK_NEEDS_HMOD);
          goto Cleanup; // Return NULL
       }
    }

    Status = IntValidateWindowStationHandle( PsGetCurrentProcess()->Win32WindowStation,
                                             UserMode,
                                             0,
                                            &WinStaObj,
                                             0);

    if (!NT_SUCCESS(Status))
    {
       SetLastNtError(Status);
       goto Cleanup; // Return NULL
    }
    ObDereferenceObject(WinStaObj);

    /* The desktop handle of the calling thread has to grant DESKTOP_HOOKCONTROL for any hook:
       Windows 10 answers ERROR_ACCESS_DENIED without it, for thread hooks too (measured) */
    if (pti->hdesk)
    {
       PDESKTOP pdeskCheck;
       BOOL Same;

       Status = IntValidateDesktopHandle(pti->hdesk, UserMode, DESKTOP_HOOKCONTROL, &pdeskCheck);
       if (!NT_SUCCESS(Status))
       {
          /* the last error is set */
          goto Cleanup; // Return NULL
       }
       /* The thread desktop handle cannot be closed while the thread has it (IntDesktopOkToClose); checked all
          the same, a handle value that names another desktop sets no hook */
       Same = (pdeskCheck == pti->rpdesk);
       ObDereferenceObject(pdeskCheck);
       if (!Same)
       {
          EngSetLastError(ERROR_ACCESS_DENIED);
          goto Cleanup; // Return NULL
       }
    }

    Hook = UserCreateObject(gHandleTable, NULL, ptiHook, (PHANDLE)&Handle, TYPE_HOOK, sizeof(HOOK));

    if (!Hook)
    {
       goto Cleanup; // Return NULL
    }

    Hook->ihmod   = (INT_PTR)Mod; // Module Index from atom table, Do this for now.
    Hook->HookId  = HookId;
    Hook->InstallerSid = NULL;
    Hook->InstallerSession = PsGetCurrentProcessSessionId();
    Hook->InstallerLevel = IntHookProcessLevel(PsGetCurrentProcess());
    Hook->InstallerProcessId = PsGetCurrentProcessId();
    {
        ULONGLONG CreateTime = (ULONGLONG)PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess());
        Hook->InstallerCreateTimeLow = (ULONG)CreateTime;
        Hook->InstallerCreateTimeHigh = (ULONG)(CreateTime >> 32);
    }
    Hook->InstallerFlags = IntHookProcessSandboxed(PsGetCurrentProcess()) ? HOOK_INSTALLER_SANDBOXED : 0;
    if (ptiHook->ppi == pti->ppi)
        Hook->InstallerFlags |= HOOK_INSTALLER_SAME_PROCESS;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (PsGetCurrentProcess()->Wow64Process != NULL)
        Hook->InstallerFlags |= HOOK_INSTALLER_WOW64;
#endif
    Hook->rpdesk  = ptiHook->rpdesk;
    Hook->phkNext = NULL; /* Dont use as a chain! Use link lists for chaining. */
    Hook->Proc    = HookProc;
    Hook->Ansi    = Ansi;

    TRACE("Set Hook Desk %p DeskInfo %p Handle Desk %p\n", pti->rpdesk, pti->pDeskInfo, Hook->head.rpdesk);

    if (ThreadId)  /* Thread-local hook */
    {
       InsertHeadList(&ptiHook->aphkStart[HOOKID_TO_INDEX(HookId)], &Hook->Chain);
       ptiHook->sphkCurrent = NULL;
       Hook->ptiHooked = ptiHook;
       Hook->flags |= HOOK_FLAG_THREAD;
       ptiHook->fsHooks |= HOOKID_TO_FLAG(HookId);

       if (ptiHook->pClientInfo)
       {
          if ( ptiHook->ppi == pti->ppi) /* gptiCurrent->ppi) */
          {
             _SEH2_TRY
             {
                ptiHook->pClientInfo->fsHooks = ptiHook->fsHooks;
                ptiHook->pClientInfo->phkCurrent = NULL;
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                ERR("Problem writing to Local ClientInfo!\n");
             }
             _SEH2_END;
          }
          else
          {
             KAPC_STATE ApcState;

             KeStackAttachProcess(&ptiHook->ppi->peProcess->Pcb, &ApcState);
             _SEH2_TRY
             {
                ptiHook->pClientInfo->fsHooks = ptiHook->fsHooks;
                ptiHook->pClientInfo->phkCurrent = NULL;
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                ERR("Problem writing to Remote ClientInfo!\n");
             }
             _SEH2_END;
             KeUnstackDetachProcess(&ApcState);
          }
       }
    }
    else
    {
       InsertHeadList(&ptiHook->rpdesk->pDeskInfo->aphkStart[HOOKID_TO_INDEX(HookId)], &Hook->Chain);
       Hook->ptiHooked = NULL;
       //gptiCurrent->pDeskInfo->fsHooks |= HOOKID_TO_FLAG(HookId);
       ptiHook->rpdesk->pDeskInfo->fsHooks |= HOOKID_TO_FLAG(HookId);
       ptiHook->sphkCurrent = NULL;
       /* The client info is user memory (the TEB): it may be absent, and writing it may fault */
       if (ptiHook->pClientInfo)
       {
          _SEH2_TRY
          {
             ptiHook->pClientInfo->phkCurrent = NULL;
          }
          _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
          {
             ERR("Problem writing to ClientInfo!\n");
          }
          _SEH2_END;
       }
    }

    RtlInitUnicodeString(&Hook->ModuleName, NULL);

    /* A hook of a thread of another process outlives the process that set it: its user is kept for the calls (a hook
       without it is never called in that thread, see IntHookMayRunIn) */
    if (ThreadId && ptiHook->ppi != pti->ppi)
    {
       Hook->InstallerSid = IntHookCopyUserSid(PsGetCurrentProcess());
       if (!Hook->InstallerSid)
       {
          IntRemoveHook(Hook);
          EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
          goto Cleanup; // Return NULL
       }
    }

    if (Mod)
    {
       Status = MmCopyFromCaller(&ModuleName,
                                  UnsafeModuleName,
                                  sizeof(UNICODE_STRING));
       if (!NT_SUCCESS(Status))
       {
          IntRemoveHook(Hook);
          SetLastNtError(Status);
          goto Cleanup; // Return NULL
       }

       /* The captured counted string is fully caller-controlled. We allocate
        * and copy exactly MaximumLength bytes below, so a Length greater than
        * MaximumLength would make Hook->ModuleName.Length exceed its backing
        * buffer and cause later counted-string uses to over-read kernel pool
        * (up to ~64KB). Reject such a descriptor. */
       if (ModuleName.Length > ModuleName.MaximumLength)
       {
          IntRemoveHook(Hook);
          EngSetLastError(ERROR_INVALID_PARAMETER);
          goto Cleanup; // Return NULL
       }

       /* The module name is later copied into the fixed-size ModuleName[]
        * array of HOOKPROC_CALLBACK_ARGUMENTS (see co_IntCallHookProc).
        * Reject names that do not fit there together with a terminating
        * NUL, otherwise that copy overflows the callback allocation. */
       if (ModuleName.Length > sizeof(((PHOOKPROC_CALLBACK_ARGUMENTS)0)->ModuleName) - sizeof(WCHAR))
       {
          IntRemoveHook(Hook);
          EngSetLastError(ERROR_INVALID_PARAMETER);
          goto Cleanup; // Return NULL
       }

       Hook->ModuleName.Buffer = ExAllocatePoolWithTag( PagedPool,
                                                        ModuleName.MaximumLength,
                                                        TAG_HOOK);
       if (NULL == Hook->ModuleName.Buffer)
       {
          IntRemoveHook(Hook);
          EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
          goto Cleanup; // Return NULL
       }

       Hook->ModuleName.MaximumLength = ModuleName.MaximumLength;
       Status = MmCopyFromCaller( Hook->ModuleName.Buffer,
                                  ModuleName.Buffer,
                                  ModuleName.MaximumLength);
       if (!NT_SUCCESS(Status))
       {
          ExFreePoolWithTag(Hook->ModuleName.Buffer, TAG_HOOK);
          Hook->ModuleName.Buffer = NULL;
          IntRemoveHook(Hook);
          SetLastNtError(Status);
          goto Cleanup; // Return NULL
       }

       Hook->ModuleName.Length = ModuleName.Length;
       //// FIXME: Need to load from user32 to verify hMod before calling hook with hMod set!!!!
       //// Mod + offPfn == new HookProc Justin Case module is from another process.
       FIXME("NtUserSetWindowsHookEx Setting process hMod instance addressing.\n");
       /* Make proc relative to the module base */
       Hook->offPfn = (ULONG_PTR)((char *)HookProc - (char *)Mod);
    }
    else
       Hook->offPfn = 0;

    TRACE("Installing: HookId %d Global %s\n", HookId, !ThreadId ? "TRUE" : "FALSE");
    Ret = Handle;

Cleanup:
    if (Hook)
        UserDereferenceObject(Hook);
    TRACE("Leave NtUserSetWindowsHookEx, ret=%p\n", Ret);
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserUnhookWindowsHookEx(HHOOK Hook)
{
    PHOOK HookObj;
    BOOL Ret = FALSE;

    TRACE("Enter NtUserUnhookWindowsHookEx\n");
    UserEnterExclusive();

    if (!(HookObj = IntGetHookObject(Hook)))
    {
        ERR("Invalid handle passed to NtUserUnhookWindowsHookEx\n");
        /* SetLastNtError(Status); */
        goto Exit; // Return FALSE
    }

    ASSERT(Hook == UserHMGetHandle(HookObj));

    /* A process of a lower level than the one that set the hook: as an invalid handle, the hook stays */
    if (!IntHookMayUnhook(HookObj, PsGetCurrentThreadWin32Thread()))
    {
        EngSetLastError(ERROR_INVALID_HOOK_HANDLE);
        UserDereferenceObject(HookObj);
        goto Exit; // Return FALSE
    }

    IntRemoveHook(HookObj);

    UserDereferenceObject(HookObj);

    Ret = TRUE;

Exit:
    TRACE("Leave NtUserUnhookWindowsHookEx, ret=%i\n", Ret);
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserRegisterUserApiHook(
    PUNICODE_STRING m_dllname1,
    PUNICODE_STRING m_funname1,
    DWORD dwUnknown3,
    DWORD dwUnknown4)
{
    BOOL ret;
    UNICODE_STRING strDllNameSafe;
    UNICODE_STRING strFuncNameSafe;
    NTSTATUS Status;

    /* SECURITY: registering a user-api hook makes win32k inject the
       named module (MSQ_INJECTMODULE) into every non-system, non-CSRSS process
       on the current desktop. That is a privileged, desktop-wide operation; on
       Windows it is driven by the trusted theme/console server, never by an
       ordinary process. With no gate, any caller could force a DLL into other
       processes -> cross-process code injection / EoP. Require SeTcbPrivilege,
       which the LocalSystem theme service (the legitimate caller) holds and
       unprivileged user processes do not. */
    if (!SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_TCB_PRIVILEGE), UserMode))
    {
        ERR("NtUserRegisterUserApiHook: caller lacks SeTcbPrivilege, denying\n");
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    /* Probe and capture parameters */
    Status = ProbeAndCaptureUnicodeString(&strDllNameSafe, UserMode, m_dllname1);
    if(!NT_SUCCESS(Status))
    {
        EngSetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    Status = ProbeAndCaptureUnicodeString(&strFuncNameSafe, UserMode, m_funname1);
    if(!NT_SUCCESS(Status))
    {
        ReleaseCapturedUnicodeString(&strDllNameSafe, UserMode);
        EngSetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    UserEnterExclusive();

    /* Call internal function */
    ret = UserRegisterUserApiHook(&strDllNameSafe, &strFuncNameSafe);

    UserLeave();

    /* Cleanup only in case of failure */
    if(ret == FALSE)
    {
        ReleaseCapturedUnicodeString(&strDllNameSafe, UserMode);
        ReleaseCapturedUnicodeString(&strFuncNameSafe, UserMode);
    }

    return ret;
}

BOOL
APIENTRY
NtUserUnregisterUserApiHook(VOID)
{
    BOOL ret;

    UserEnterExclusive();
    ret = UserUnregisterUserApiHook();
    UserLeave();

    return ret;
}

/* EOF */

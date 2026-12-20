/*
 *  ReactOS kernel
 *  Copyright (C) 1998, 1999, 2000, 2001 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
/*
 *
 * PROJECT:         ReactOS user32.dll
 * FILE:            win32ss/user/user32/windows/hook.c
 * PURPOSE:         Hooks
 * PROGRAMMER:      Casper S. Hornstrup (chorns@users.sourceforge.net)
 * UPDATE HISTORY:
 *      09-05-2001  CSH  Created
 */

#include <user32.h>

WINE_DEFAULT_DEBUG_CHANNEL(user32);

typedef struct _NOTIFYEVENT
{
   DWORD event;
   LONG  idObject;
   LONG  idChild;
   DWORD flags;
} NOTIFYEVENT, *PNOTIFYEVENT;

/* PRIVATE FUNCTIONS *********************************************************/

static
DWORD
FASTCALL
GetMaskFromEvent(DWORD Event)
{
  DWORD Ret = 0;

  if ( Event > EVENT_OBJECT_STATECHANGE )
  {
    if ( Event == EVENT_OBJECT_LOCATIONCHANGE ) return SRV_EVENT_LOCATIONCHANGE;
    if ( Event == EVENT_OBJECT_NAMECHANGE )     return SRV_EVENT_NAMECHANGE;
    if ( Event == EVENT_OBJECT_VALUECHANGE )    return SRV_EVENT_VALUECHANGE;
    return SRV_EVENT_CREATE;
  }

  if ( Event == EVENT_OBJECT_STATECHANGE ) return SRV_EVENT_STATECHANGE;

  Ret = SRV_EVENT_RUNNING;

  if ( Event < EVENT_SYSTEM_MENUSTART )    return SRV_EVENT_CREATE;

  if ( Event <= EVENT_SYSTEM_MENUPOPUPEND )
  {
    Ret = SRV_EVENT_MENU;
  }
  else
  {
    if ( Event <= EVENT_CONSOLE_CARET-1 )         return SRV_EVENT_CREATE;
    if ( Event <= EVENT_CONSOLE_END_APPLICATION ) return SRV_EVENT_END_APPLICATION;
    if ( Event != EVENT_OBJECT_FOCUS )            return SRV_EVENT_CREATE;
  }
  return Ret;
}

static
HHOOK
FASTCALL
IntSetWindowsHook(
    int idHook,
    HOOKPROC lpfn,
    HINSTANCE hMod,
    DWORD dwThreadId,
    BOOL bAnsi)
{
  WCHAR ModuleName[MAX_PATH];
  UNICODE_STRING USModuleName;

  /* A system-wide hook of the measured types cannot live in the program that sets it */
  if (0 == dwThreadId && NULL != hMod && hMod == GetModuleHandleW(NULL) &&
      (idHook == WH_MOUSE || idHook == WH_KEYBOARD ||
       idHook == WH_GETMESSAGE || idHook == WH_CALLWNDPROC))
    {
      SetLastError(ERROR_HOOK_NEEDS_HMOD);
      return NULL;
    }

  if (NULL != hMod)
    {
      if (0 == GetModuleFileNameW(hMod, ModuleName, MAX_PATH))
        {
          return NULL;
        }
      RtlInitUnicodeString(&USModuleName, ModuleName);
    }
  else
    {
      RtlInitUnicodeString(&USModuleName, NULL);
    }

  return NtUserSetWindowsHookEx(hMod, &USModuleName, dwThreadId, idHook, lpfn, bAnsi);
}

/*
   Since ReactOS uses User32 as the main message source this was needed.
   Base on the funny rules from the wine tests it left it with this option.
   8^(
 */
VOID
FASTCALL
IntNotifyWinEvent(
                 DWORD event,
                 HWND  hwnd,
                 LONG  idObject,
                 LONG  idChild,
                 DWORD flags
                 )
{
  NOTIFYEVENT ne;
  ne.event    = event;
  ne.idObject = idObject;
  ne.idChild  = idChild;
  ne.flags    = flags;
  if (gpsi->dwInstalledEventHooks & GetMaskFromEvent(event))
  NtUserxNotifyWinEvent(hwnd, &ne);
}

/* FUNCTIONS *****************************************************************/

#if 0
BOOL
WINAPI
CallMsgFilter(
  LPMSG lpMsg,
  int nCode)
{
  UNIMPLEMENTED;
  return FALSE;
}
#endif

/*
 * @implemented
 */
BOOL
WINAPI
CallMsgFilterA(
  LPMSG lpMsg,
  int nCode)
{
  MSG Msg;
  if ( W32GetCurrentThreadInfo() &&
      (ISITHOOKED(WH_MSGFILTER) || ISITHOOKED(WH_SYSMSGFILTER)) )
  {
     if ( lpMsg->message & ~WM_MAXIMUM )
     {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
     }
     RtlCopyMemory(&Msg, lpMsg, sizeof(MSG));
     return NtUserCallMsgFilter( &Msg, nCode);
  }
  return FALSE;
}


/*
 * @implemented
 */
BOOL
WINAPI
CallMsgFilterW(
  LPMSG lpMsg,
  int nCode)
{
  MSG Msg;
  if ( W32GetCurrentThreadInfo() &&
      (ISITHOOKED(WH_MSGFILTER) || ISITHOOKED(WH_SYSMSGFILTER)) )
  {
     if ( lpMsg->message & ~WM_MAXIMUM )
     {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
     }
     RtlCopyMemory(&Msg, lpMsg, sizeof(MSG));
     return  NtUserCallMsgFilter( &Msg, nCode);
  }
  return FALSE;
}


/*
 * @implemented
 */
LRESULT
WINAPI
CallNextHookEx(
  HHOOK Hook,  // Windows NT/XP/2003: Ignored.
  int Code,
  WPARAM wParam,
  LPARAM lParam)
{
  PCLIENTINFO ClientInfo;
  DWORD Flags; KCOPYOF(DWORD) Save;
  PHOOK pHook, phkNext;
  LRESULT lResult = 0;

  ClientInfo = GetWin32ClientInfo();

  if (!ClientInfo->phkCurrent) return 0;

  pHook = DesktopPtrToUser(ClientInfo->phkCurrent);

  if (!pHook->phkNext)
  {
     /* Nothing after it in its chain; but the last hook of a thread goes on into the global hooks (win32k) */
     if (!(pHook->flags & HOOK_FLAG_THREAD)) return 0;
     return NtUserCallNextHookEx(Code, wParam, lParam, pHook->Ansi);
  }

  phkNext = DesktopPtrToUser(pHook->phkNext);

  if ( phkNext->HookId == WH_CALLWNDPROC ||
       phkNext->HookId == WH_CALLWNDPROCRET)
  {
     Save = KGET(ClientInfo, dwHookData);
     Flags = ClientInfo->CI_flags & CI_CURTHPRHOOK;
// wParam: If the message was sent by the current thread/process, it is
// nonzero; otherwise, it is zero.
     if (wParam) KOR(ClientInfo, CI_flags, CI_CURTHPRHOOK);
     else        KCLR(ClientInfo, CI_flags, CI_CURTHPRHOOK);

     if (phkNext->HookId == WH_CALLWNDPROC)
     {
        PCWPSTRUCT pCWP = (PCWPSTRUCT)lParam;

        NtUserMessageCall( pCWP->hwnd,
                           pCWP->message,
                           pCWP->wParam,
                           pCWP->lParam,
                          (ULONG_PTR)&lResult,
                           FNID_CALLWNDPROC,
                           phkNext->Ansi);
     }
     else
     {
        PCWPRETSTRUCT pCWPR = (PCWPRETSTRUCT)lParam;

        KSETSX(ClientInfo, dwHookData, pCWPR->lResult);

        NtUserMessageCall( pCWPR->hwnd,
                           pCWPR->message,
                           pCWPR->wParam,
                           pCWPR->lParam,
                          (ULONG_PTR)&lResult,
                           FNID_CALLWNDPROCRET,
                           phkNext->Ansi);
     }
     KXOR(ClientInfo, CI_flags, (ClientInfo->CI_flags ^ Flags) & CI_CURTHPRHOOK);
     KPUT(ClientInfo, dwHookData, Save);
  }
  else
     lResult = NtUserCallNextHookEx(Code, wParam, lParam, pHook->Ansi);

  return lResult;
}


/*
 * @implemented
 */
HHOOK
WINAPI
SetWindowsHookW(int idHook, HOOKPROC lpfn)
{
  DWORD ThreadId = PtrToUint(NtCurrentTeb()->ClientId.UniqueThread);
  return IntSetWindowsHook(idHook, lpfn, NULL, ThreadId, FALSE);
//  return NtUserSetWindowsHookAW(idHook, lpfn, FALSE);
}

/*
 * @implemented
 */
HHOOK
WINAPI
SetWindowsHookA(int idHook, HOOKPROC lpfn)
{
  DWORD ThreadId = PtrToUint(NtCurrentTeb()->ClientId.UniqueThread);
  return IntSetWindowsHook(idHook, lpfn, NULL, ThreadId, TRUE);
//  return NtUserSetWindowsHookAW(idHook, lpfn, TRUE);
}

/*
 * @unimplemented
 */
BOOL
WINAPI
DeregisterShellHookWindow(HWND hWnd)
{
  return NtUserxDeregisterShellHookWindow(hWnd);
}

/*
 * @unimplemented
 */
BOOL
WINAPI
RegisterShellHookWindow(HWND hWnd)
{
  return NtUserxRegisterShellHookWindow(hWnd);
}

/*
 * @implemented
 */
BOOL
WINAPI
UnhookWindowsHook ( int nCode, HOOKPROC pfnFilterProc )
{
  return NtUserxUnhookWindowsHook(nCode, pfnFilterProc);
}

/*
 * @implemented
 */
VOID
WINAPI
NotifyWinEvent(
	       DWORD event,
	       HWND  hwnd,
	       LONG  idObject,
	       LONG  idChild
	       )
{
// "Servers call NotifyWinEvent to announce the event to the system after the
// event has occurred; they must never notify the system of an event before
// the event has occurred." msdn on NotifyWinEvent.
  if (gpsi->dwInstalledEventHooks & GetMaskFromEvent(event)) // Check to see.
      NtUserNotifyWinEvent(event, hwnd, idObject, idChild);
}

/*
 * @implemented
 */
HWINEVENTHOOK
WINAPI
SetWinEventHook(
		UINT         eventMin,
		UINT         eventMax,
		HMODULE      hmodWinEventProc,
		WINEVENTPROC pfnWinEventProc,
		DWORD        idProcess,
		DWORD        idThread,
		UINT         dwFlags
		)
{
  WCHAR ModuleName[MAX_PATH];
  UNICODE_STRING USModuleName;
  PUNICODE_STRING pusmodName;

  RtlInitUnicodeString(&USModuleName, NULL);

  if ((hmodWinEventProc != NULL) && (dwFlags & WINEVENT_INCONTEXT))
  {
      if (0 == GetModuleFileNameW(hmodWinEventProc, ModuleName, MAX_PATH))
      {
          return NULL;
      }
      RtlInitUnicodeString(&USModuleName, ModuleName);
      pusmodName = &USModuleName;
  }
  else
  {
      pusmodName = NULL;
  }

  return NtUserSetWinEventHook(eventMin,
                               eventMax,
                       hmodWinEventProc,
                             pusmodName,
                        pfnWinEventProc,
                              idProcess,
                               idThread,
                                dwFlags);
}

/*
 * @implemented
 */
BOOL
WINAPI
IsWinEventHookInstalled(
    DWORD event)
{
  /* The mask is shared by the whole session: a thread that is not a GUI thread (a server thread of csrss,
     which raises console events with NotifyWinEvent from its input thread but decides on its writer
     threads whether to record them) reads it as well, once this process is connected to USER */
  if ((PTHREADINFO)(ULONG_PTR)W32GetCurrentThreadInfo() || gpsi)
  {
     return (gpsi->dwInstalledEventHooks & GetMaskFromEvent(event)) != 0;
  }
  return FALSE;
}

/*
 * @implemented
 */
HHOOK
WINAPI
SetWindowsHookExA(
    int idHook,
    HOOKPROC lpfn,
    HINSTANCE hMod,
    DWORD dwThreadId)
{
  return IntSetWindowsHook(idHook, lpfn, hMod, dwThreadId, TRUE);
}


/*
 * @implemented
 */
HHOOK
WINAPI
SetWindowsHookExW(
    int idHook,
    HOOKPROC lpfn,
    HINSTANCE hMod,
    DWORD dwThreadId)
{
  return IntSetWindowsHook(idHook, lpfn, hMod, dwThreadId, FALSE);
}

/*
 * The modules this process loaded for hooks that other processes set: one reference per module, kept from the first
 * call that needed it until the kernel says that no hook of that module is left (ClientLoadLibrary, unload of a
 * module that is not the user api hook), or until the process ends. A call does not load or free anything.
 */
typedef struct _HOOKMODULE
{
    struct _HOOKMODULE *Next;
    HMODULE hMod;
    LONG Calls;     /* hook calls that run code of the module right now */
    BOOL Dying;     /* the kernel let go of it while a call was running: the last call frees it */
    WCHAR Path[1];
} HOOKMODULE, *PHOOKMODULE;

static PHOOKMODULE g_HookModules = NULL;
static RTL_SRWLOCK g_HookModulesLock = RTL_SRWLOCK_INIT;

/* Called with the lock held */
static PHOOKMODULE
User32FindHookModule(LPCWSTR Path)
{
    PHOOKMODULE p;

    for (p = g_HookModules; p; p = p->Next)
    {
        if (!_wcsicmp(p->Path, Path))
            return p;
    }
    return NULL;
}

/* Called with the lock held, the entry is not used: out of the list, and the reference goes (after the lock) */
static HMODULE
User32UnlinkHookModule(PHOOKMODULE Entry)
{
    PHOOKMODULE p, *pp;
    HMODULE hMod = Entry->hMod;

    for (pp = &g_HookModules; (p = *pp) != NULL; pp = &p->Next)
    {
        if (p == Entry)
        {
            *pp = p->Next;
            break;
        }
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Entry);
    return hMod;
}

/*
 * The module of a hook that another process set, loaded here (once), with a call counted on it: *phm is the entry to
 * hand to User32EndHookModuleCall (NULL when the process had the module loaded itself, then nothing is ours). Returns
 * NULL when the module cannot be loaded.
 */
static HMODULE
User32AcquireHookModule(LPCWSTR Path, PHOOKMODULE *phm)
{
    PHOOKMODULE p;
    HMODULE hMod;
    SIZE_T cb;

    *phm = NULL;

    RtlAcquireSRWLockExclusive(&g_HookModulesLock);
    p = User32FindHookModule(Path);
    if (p)
    {
        p->Calls++;
        p->Dying = FALSE;       /* a call: a hook of the module is set again */
        *phm = p;
        hMod = p->hMod;
    }
    RtlReleaseSRWLockExclusive(&g_HookModulesLock);
    if (p)
        return hMod;

    /* The process has it loaded for its own reasons: that reference is not ours to free */
    if ((hMod = GetModuleHandleW(Path)) != NULL)
        return hMod;

    if (!(hMod = LoadLibraryExW(Path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH)))
    {
        ERR("Failed to load Hook Module.\n");
        return NULL;
    }

    cb = FIELD_OFFSET(HOOKMODULE, Path) + (wcslen(Path) + 1) * sizeof(WCHAR);
    p = RtlAllocateHeap(RtlGetProcessHeap(), 0, cb);
    if (!p)
    {
        /* No memory to remember it: the call is not made */
        FreeLibrary(hMod);
        return NULL;
    }
    p->hMod = hMod;
    p->Calls = 1;
    p->Dying = FALSE;
    wcscpy(p->Path, Path);

    RtlAcquireSRWLockExclusive(&g_HookModulesLock);
    {
        PHOOKMODULE other = User32FindHookModule(Path);

        if (other)
        {
            /* another thread was first: its entry stands, this load is the extra reference */
            other->Calls++;
            other->Dying = FALSE;
            *phm = other;
            RtlReleaseSRWLockExclusive(&g_HookModulesLock);
            RtlFreeHeap(RtlGetProcessHeap(), 0, p);
            FreeLibrary(hMod);
            return other->hMod;
        }
        p->Next = g_HookModules;
        g_HookModules = p;
        *phm = p;
    }
    RtlReleaseSRWLockExclusive(&g_HookModulesLock);
    return hMod;
}

/* The call is over (nothing of the module runs for it any more) */
static VOID
User32EndHookModuleCall(PHOOKMODULE Entry)
{
    HMODULE hMod = NULL;

    if (!Entry)
        return;

    RtlAcquireSRWLockExclusive(&g_HookModulesLock);
    if (--Entry->Calls == 0 && Entry->Dying)
        hMod = User32UnlinkHookModule(Entry);
    RtlReleaseSRWLockExclusive(&g_HookModulesLock);

    if (hMod)
        FreeLibrary(hMod);
}

/* The kernel has no hook left that uses the module: let go of our reference (after a running call) */
static BOOL
User32ReleaseHookModule(LPCWSTR Path)
{
    PHOOKMODULE p;
    HMODULE hMod = NULL;

    RtlAcquireSRWLockExclusive(&g_HookModulesLock);
    p = User32FindHookModule(Path);
    if (p)
    {
        if (p->Calls == 0)
            hMod = User32UnlinkHookModule(p);
        else
            p->Dying = TRUE;
    }
    RtlReleaseSRWLockExclusive(&g_HookModulesLock);

    return hMod ? FreeLibrary(hMod) : TRUE;
}

static
BOOL
ClientLoadLibrary(
    PUNICODE_STRING pstrLibName,
    PUNICODE_STRING pstrInitFunc,
    BOOL bUnload,
    BOOL bApiHook)
{
    HINSTANCE hLibrary;
    PVOID pInitFunction;
    NTSTATUS Status;
    ANSI_STRING InitFuncName;
    BOOL bResult = FALSE;

    TRACE("ClientLoadLibrary: pid: %d, strLibraryName: %S, "
          "strInitFuncName: %S, bUnload: %d, bApiHook:%d\n",
          GetCurrentProcessId(),
          pstrLibName ? pstrLibName->Buffer : NULL,
          pstrInitFunc ? pstrInitFunc->Buffer : NULL,
          bUnload,
          bApiHook);

    /* Check if we have to load the module */
    if (bUnload == FALSE)
    {
        ASSERT(pstrLibName->Buffer != NULL);

        /* Load it */
        hLibrary = LoadLibrary(pstrLibName->Buffer);
        if (hLibrary == 0)
        {
            return FALSE;
        }

        if (!bApiHook)
        {
            /* There is nothing more to do for a global hook*/
            return TRUE;
        }

        /* Initialize the user api hook */
        ASSERT(pstrInitFunc->Buffer);
        Status = RtlUnicodeStringToAnsiString(&InitFuncName,
                                              pstrInitFunc,
                                              TRUE);
        if (!NT_SUCCESS(Status))
        {
            FreeLibrary(hLibrary);
            return FALSE;
        }

        /* Get the address of the initialization routine */
        pInitFunction = GetProcAddress(hLibrary, InitFuncName.Buffer);
        if (pInitFunction)
        {
            /* Call the initialization routine */
            bResult = InitUserApiHook(hLibrary, (USERAPIHOOKPROC)pInitFunction);
        }

        RtlFreeAnsiString(&InitFuncName);

        /* In case of error unload the library */
        if (bResult == FALSE)
        {
            FreeLibrary(hLibrary);
        }
    }
    else
    {
        /* Cleanup user api hook before unloading */
        if (bApiHook)
        {
            hLibrary = ghmodUserApiHook;
            bResult = ClearUserApiHook(ghmodUserApiHook);

            /* Check if we can we unload it now */
            if (!bResult)
            {
                /* Return success because we are going to free
                   the library in EndUserApiHook*/
                return TRUE;
            }
        }
        else
        {
            /* The kernel has no hook left that uses this module: our reference goes */
            if (!pstrLibName || !pstrLibName->Buffer)
                return FALSE;
            return User32ReleaseHookModule(pstrLibName->Buffer);
        }

        bResult = FreeLibrary(hLibrary);
    }

    return bResult;
}

NTSTATUS WINAPI
User32CallClientLoadLibraryFromKernel(PVOID Arguments, ULONG ArgumentLength)
{
    BOOL bResult;
    PCLIENT_LOAD_LIBRARY_ARGUMENTS Argument;

    /* Retireve the callback parameters */
    Argument = (PCLIENT_LOAD_LIBRARY_ARGUMENTS)Arguments;
    if(Argument->strLibraryName.Buffer != NULL)
    {
        Argument->strLibraryName.Buffer = (PWCHAR)((ULONG_PTR)Argument->strLibraryName.Buffer + (ULONG_PTR)Argument);
    }
    if(Argument->strInitFuncName.Buffer != NULL)
    {
        Argument->strInitFuncName.Buffer = (PWCHAR)((ULONG_PTR)Argument->strInitFuncName.Buffer + (ULONG_PTR)Argument);
    }

    /* Call the implementation of the callback */
    bResult = ClientLoadLibrary(&Argument->strLibraryName,
                                &Argument->strInitFuncName,
                                Argument->Unload,
                                Argument->ApiHook);

    return ZwCallbackReturn(&bResult, sizeof(HINSTANCE), STATUS_SUCCESS);
}

/*
 * TRUE when Proc already lies in the image the hook was installed from, mapped here at the
 * address the kernel computed it for (Proc == base + offPfn) and under the same path.
 *
 * Resolving the module by its path costs the loader a round of file system probes (the SxS
 * redirection checks) on every call, even when the DLL is mapped in this process. A global hook
 * that runs in the thread of the process that installed it (WH_KEYBOARD, WH_MOUSE) is called for
 * every key and mouse event, and every probe is an open that waits its turn at the file system:
 * with a disk-heavy background job the keyboard waited tens of milliseconds for them.
 */
static BOOL
User32HookProcIsInModule(PHOOKPROC_CALLBACK_ARGUMENTS Common)
{
    HMODULE hMod;
    WCHAR szPath[MAX_PATH];
    DWORD cch;

    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)Common->Proc, &hMod))
        return FALSE;

    if ((ULONG_PTR)hMod + Common->offPfn != (ULONG_PTR)Common->Proc)
        return FALSE;

    cch = GetModuleFileNameW(hMod, szPath, _countof(szPath));
    if (!cch || cch >= _countof(szPath))
        return FALSE;

    return (_wcsicmp(szPath, (LPCWSTR)Common->ModuleName) == 0);
}

/*
 * Calls a hook procedure of a type whose fault ends the process (WH_CALLWNDPROC, WH_CALLWNDPROCRET, WH_CBT,
 * WH_GETMESSAGE, WH_MSGFILTER, WH_SHELL, WH_KEYBOARD, WH_MOUSE, WH_KEYBOARD_LL, WH_MOUSE_LL, WH_DEBUG,
 * WH_FOREGROUNDIDLE): the fault reaches the unhandled-exception filter, not the handlers of the code that was running,
 * and the process ends with STATUS_FATAL_USER_CALLBACK_EXCEPTION. WH_SYSMSGFILTER keeps its old handling.
 */
static LRESULT
User32CallHookProcFatal(HOOKPROC Proc, INT HookId, INT Code, WPARAM wParam, LPARAM lParam)
{
  LRESULT Result = 0;

  _SEH2_TRY
  {
     Result = Proc(Code, wParam, lParam);
  }
  _SEH2_EXCEPT(IntCallbackFaultFilter("hookproc", HookId, _SEH2_GetExceptionInformation()))
  {
     /* not reached: the filter never accepts the exception */
  }
  _SEH2_END;

  return Result;
}

/*
 * The WM_COPYDATA record of a CALLWNDPROC or CALLWNDPROCRET hook call (in this call's copy of Size bytes, or in
 * win32k's block when InBlock) has its data right behind it, as for the window procedure (MsgiKMToUMMessage): its
 * lpData still holds the sender's address. The sender's NULL lpData stays NULL.
 */
static VOID
HookCopyDataPointer(UINT Message, LPARAM lParam, UINT Size, BOOL InBlock)
{
  PCOPYDATASTRUCT Record = (PCOPYDATASTRUCT)lParam;

  if (Message != WM_COPYDATA || !Record || (!InBlock && Size < sizeof(*Record)))
     return;
  if (Record->lpData)
     Record->lpData = Record + 1;
}

/*
 * WM_MDICREATE sent from another process: win32k's copy of the record has the class and the title as offsets into
 * the copy (bit 30 set); a class given as an atom and a NULL title stay as they are.
 */
static VOID
HookMdiCreatePointers(UINT Message, LPARAM lParam, UINT Size)
{
  MDICREATESTRUCTW *Cs = (MDICREATESTRUCTW *)lParam;
  ULONG_PTR Class, Title;

  if (Message != WM_MDICREATE || !Cs || Size < sizeof(*Cs))
     return;
  Class = (ULONG_PTR)Cs->szClass;
  Title = (ULONG_PTR)Cs->szTitle;
  if (Class & 0x40000000)
  {
     Class &= ~(ULONG_PTR)0x40000000;
     Cs->szClass = (Class >= sizeof(*Cs) && Class < Size) ? (LPCWSTR)((PCHAR)Cs + Class) : NULL;
  }
  if (Title & 0x40000000)
  {
     Title &= ~(ULONG_PTR)0x40000000;
     Cs->szTitle = (Title >= sizeof(*Cs) && Title < Size) ? (LPCWSTR)((PCHAR)Cs + Title) : NULL;
  }
}

NTSTATUS WINAPI
User32CallHookProcFromKernel(PVOID Arguments, ULONG ArgumentLength)
{
  PHOOKPROC_CALLBACK_ARGUMENTS Common;
  CREATESTRUCTW *pCsw = NULL;
  CBT_CREATEWNDW *pCbtCreatewndw = NULL;
  PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS CbtCreatewndExtra = NULL;
  KBDLLHOOKSTRUCT KeyboardLlData, *pKeyboardLlData;
  MSLLHOOKSTRUCT MouseLlData, *pMouseLlData;
  MSG *pcMsg, *pMsg;
  PMOUSEHOOKSTRUCT pMHook;
  CWPSTRUCT *pCWP;
  CWPRETSTRUCT *pCWPR;
  PRECTL prl;
  LPCBTACTIVATESTRUCT pcbtas;
  HOOKPROC Proc;
  WPARAM wParam = 0;
  LPARAM lParam = 0;
  LRESULT Result = 0;
  BOOL Hit = FALSE;
  HMODULE mod = NULL;
  PHOOKMODULE phm = NULL;
  NTSTATUS Status = STATUS_SUCCESS;

  Common = (PHOOKPROC_CALLBACK_ARGUMENTS) Arguments;

  Proc = Common->Proc;
  // HookProc Justin Case module is from another process.
  if (Common->offPfn && Common->Mod && !User32HookProcIsInModule(Common))
  {
     /* The module stays loaded here while a hook of it is set (User32AcquireHookModule), nothing is freed after the call */
     if ((mod = User32AcquireHookModule((LPCWSTR)Common->ModuleName, &phm)))
     {
        TRACE("Loading Hook Module. %S\n",Common->ModuleName);
        Proc = (HOOKPROC)((char *)mod + Common->offPfn);
     }
     else
     {
        /* The address means nothing in this process (e.g. a DLL of another bitness): no call */
        Common->Result = 0;
        return ZwCallbackReturn(Arguments, ArgumentLength, STATUS_SUCCESS);
     }
  }

  switch(Common->HookId)
  {
    case WH_CBT:
    {
      //ERR("WH_CBT: Code %d\n", Common->Code);
      switch(Common->Code)
      {
        case HCBT_CREATEWND:
          CbtCreatewndExtra = (PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS)
                              ((PCHAR) Common + Common->lParam);

          pCbtCreatewndw = (CBT_CREATEWNDW*)HeapAlloc(GetProcessHeap(), 0, sizeof(CBT_CREATEWNDW));
          RtlCopyMemory(pCbtCreatewndw, CbtCreatewndExtra, sizeof(CBT_CREATEWNDW));

          pCsw = (CREATESTRUCTW*)HeapAlloc(GetProcessHeap(), 0, sizeof(CREATESTRUCTW));
          RtlCopyMemory(pCsw, &CbtCreatewndExtra->Cs, sizeof(CREATESTRUCTW));

          pCbtCreatewndw->lpcs = pCsw;
          pCbtCreatewndw->hwndInsertAfter = CbtCreatewndExtra->WndInsertAfter;
          wParam = Common->wParam;
          lParam = (LPARAM) pCbtCreatewndw;
          //ERR("HCBT_CREATEWND: hWnd %p Csw %p Name %p Class %p\n", Common->wParam, pCsw, pCsw->lpszName, pCsw->lpszClass);
          break;
        case HCBT_CLICKSKIPPED:
            pMHook = (PMOUSEHOOKSTRUCT)((PCHAR) Common + Common->lParam);
            lParam = (LPARAM) pMHook;
            wParam = Common->wParam;
            break;
        case HCBT_MOVESIZE:
            prl = (PRECTL)((PCHAR) Common + Common->lParam);
            lParam = (LPARAM) prl;
            wParam = Common->wParam;
            break;
        case HCBT_ACTIVATE:
            //ERR("HCBT_ACTIVATE: hwnd %p\n",Common->wParam);
            pcbtas = (LPCBTACTIVATESTRUCT)((PCHAR) Common + Common->lParam);
            lParam = (LPARAM) pcbtas;
            wParam = Common->wParam;
            break;
        case HCBT_KEYSKIPPED: /* The rest SEH support */
        case HCBT_MINMAX:
        case HCBT_SETFOCUS:
        case HCBT_SYSCOMMAND:
        case HCBT_DESTROYWND:
        case HCBT_QS:
            wParam = Common->wParam;
            lParam = Common->lParam;
            break;
        default:
          ERR("HCBT_ not supported = %d\n", Common->Code);
          User32EndHookModuleCall(phm);
          return ZwCallbackReturn(NULL, 0, STATUS_NOT_SUPPORTED);
      }

      if (Proc)
      {
         Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, wParam, lParam);
      }
      else
      {
         ERR("Null Proc! Common = 0x%x, Proc = 0x%x\n",Common,Proc);
      }
      switch(Common->Code)
      {
        case HCBT_CREATEWND:
          CbtCreatewndExtra->WndInsertAfter = pCbtCreatewndw->hwndInsertAfter;
          CbtCreatewndExtra->Cs.x  = pCbtCreatewndw->lpcs->x;
          CbtCreatewndExtra->Cs.y  = pCbtCreatewndw->lpcs->y;
          CbtCreatewndExtra->Cs.cx = pCbtCreatewndw->lpcs->cx;
          CbtCreatewndExtra->Cs.cy = pCbtCreatewndw->lpcs->cy;
          HeapFree(GetProcessHeap(), 0, pCsw);
          HeapFree(GetProcessHeap(), 0, pCbtCreatewndw);
          break;
      }
      break;
    }
    case WH_KEYBOARD_LL:
      //ERR("WH_KEYBOARD_LL: Code %d, wParam %d\n",Common->Code,Common->wParam);
      pKeyboardLlData = (PKBDLLHOOKSTRUCT)((PCHAR) Common + Common->lParam);
      RtlCopyMemory(&KeyboardLlData, pKeyboardLlData, sizeof(KBDLLHOOKSTRUCT));
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) &KeyboardLlData);
      break;
    case WH_MOUSE_LL:
      //ERR("WH_MOUSE_LL: Code %d, wParam %d\n",Common->Code,Common->wParam);
      pMouseLlData = (PMSLLHOOKSTRUCT)((PCHAR) Common + Common->lParam);
      RtlCopyMemory(&MouseLlData, pMouseLlData, sizeof(MSLLHOOKSTRUCT));
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) &MouseLlData);
      break;
    case WH_MOUSE:
      pMHook = (PMOUSEHOOKSTRUCT)((PCHAR) Common + Common->lParam);
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) pMHook);
      break;
    case WH_CALLWNDPROC:
    {
      PCWP_Struct pcwps = (PCWP_Struct)Common;
      CWPSTRUCT *pCWPT = &pcwps->cwps;
      /* lParamSize -2: the buffer is in win32k's block, whose address is in lParam */
      UINT Size = Common->lParamSize == (UINT)-2 ? 0 : Common->lParamSize;
      pCWP = HeapAlloc(GetProcessHeap(), 0, Size + sizeof(CWPSTRUCT));
      if (!pCWP) break;
      RtlCopyMemory(pCWP, pCWPT, sizeof(CWPSTRUCT));
      //ERR("WH_CALLWNDPROC: Code %d, wParam %d hwnd %p msg %d\n",Common->Code,Common->wParam,pCWP->hwnd,pCWP->message);
      /* If more memory is reserved, then lParam is a pointer.
       * Size of the buffer is stocked in the lParam member, and its content
       * is at the end of the argument buffer */
      if ( Size )
      {
         pCWP->lParam = (LPARAM)((PCHAR)pCWP + sizeof(CWPSTRUCT));
         RtlCopyMemory( (PCHAR)pCWP + sizeof(CWPSTRUCT), &pcwps->Extra, Size );
      }
      HookCopyDataPointer(pCWP->message, pCWP->lParam, Size, Common->lParamSize == (UINT)-2);
      HookMdiCreatePointers(pCWP->message, pCWP->lParam, Size);
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) pCWP);
      HeapFree(GetProcessHeap(), 0, pCWP);
    }
      break;
    case WH_CALLWNDPROCRET:
      /* Almost the same as WH_CALLWNDPROC */
    {
      PCWPR_Struct pcwprs = (PCWPR_Struct)Common;
      CWPRETSTRUCT *pCWPRT = &pcwprs->cwprs;
      UINT Size = Common->lParamSize == (UINT)-2 ? 0 : Common->lParamSize;
      pCWPR = HeapAlloc(GetProcessHeap(), 0, Size + sizeof(CWPRETSTRUCT));
      if (!pCWPR) break;
      RtlCopyMemory(pCWPR, pCWPRT, sizeof(CWPRETSTRUCT));
      //ERR("WH_CALLWNDPROCRET: Code %d, wParam %d hwnd %p msg %d\n",Common->Code,Common->wParam,pCWPRT->hwnd,pCWPRT->message);
      if ( Size )
      {
         pCWPR->lParam = (LPARAM)((PCHAR)pCWPR + sizeof(CWPRETSTRUCT));
         RtlCopyMemory( (PCHAR)pCWPR + sizeof(CWPRETSTRUCT), &pcwprs->Extra, Size );
      }
      HookCopyDataPointer(pCWPR->message, pCWPR->lParam, Size, Common->lParamSize == (UINT)-2);
      HookMdiCreatePointers(pCWPR->message, pCWPR->lParam, Size);
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) pCWPR);
      HeapFree(GetProcessHeap(), 0, pCWPR);
    }
      break;
    case WH_MSGFILTER: /* All SEH support */
    case WH_SYSMSGFILTER:
    case WH_GETMESSAGE:
      pMsg = (PMSG)((PCHAR) Common + Common->lParam);
      pcMsg = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MSG));
      RtlCopyMemory(pcMsg, pMsg, sizeof(MSG));
//      ERR("pMsg %d  pcMsg %d\n",pMsg->message, pcMsg->message);
      if (Common->HookId == WH_SYSMSGFILTER)
      {
         _SEH2_TRY
         {
            Result = Proc(Common->Code, Common->wParam, (LPARAM) pcMsg);
         }
         _SEH2_EXCEPT(IntSwallowedFaultFilter("hookproc", Common->HookId, _SEH2_GetExceptionInformation()))
         {
            Hit = TRUE;
         }
         _SEH2_END;
      }
      else
      {
         Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) pcMsg);
      }
      if (!Hit && Common->HookId == WH_GETMESSAGE)
         RtlCopyMemory(pMsg, pcMsg, sizeof(MSG));
      HeapFree( GetProcessHeap(), 0, pcMsg );
      break;
    case WH_DEBUG: /* SEH support */
    {
      /* wParam: the hook that is about to run, lParam: its DEBUGHOOKINFO. When a record came with it,
       * the lParam in that is the record's offset from the header */
      DEBUGHOOKINFO DebugInfo = *(PDEBUGHOOKINFO)((PCHAR) Common + Common->lParam);
      CBT_CREATEWNDW DebugCbtCreate;

      if (Common->lParamSize)
      {
         DebugInfo.lParam = (LPARAM)((PCHAR) Common + DebugInfo.lParam);
         /* The records of CALLWNDPROC(RET) and CBT_CREATEWND carry what they point to behind them */
         if (Common->wParam == WH_CALLWNDPROC && Common->lParamSize > sizeof(CWPSTRUCT))
         {
            pCWP = (CWPSTRUCT *)DebugInfo.lParam;
            pCWP->lParam = (LPARAM)(pCWP + 1);
         }
         else if (Common->wParam == WH_CALLWNDPROCRET && Common->lParamSize > sizeof(CWPRETSTRUCT))
         {
            pCWPR = (CWPRETSTRUCT *)DebugInfo.lParam;
            pCWPR->lParam = (LPARAM)(pCWPR + 1);
         }
         else if (Common->wParam == WH_CBT && DebugInfo.code == HCBT_CREATEWND)
         {
            CbtCreatewndExtra = (PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS)DebugInfo.lParam;
            DebugCbtCreate.lpcs = (LPCREATESTRUCTW)&CbtCreatewndExtra->Cs;
            DebugCbtCreate.hwndInsertAfter = CbtCreatewndExtra->WndInsertAfter;
            DebugInfo.lParam = (LPARAM)&DebugCbtCreate;
         }
      }
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, (LPARAM) &DebugInfo);
      break;
    }
    case WH_KEYBOARD:
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, Common->lParam);
      break;
    case WH_SHELL:
    case WH_FOREGROUNDIDLE:
      Result = User32CallHookProcFatal(Proc, Common->HookId, Common->Code, Common->wParam, Common->lParam);
      break;
    default:
          ERR("WH_ not supported = %d\n", Common->HookId);
      User32EndHookModuleCall(phm);
      return ZwCallbackReturn(NULL, 0, STATUS_NOT_SUPPORTED);
  }
  if (Hit)
  {
     ERR("Hook Exception! Id: %d, Code %d, Proc 0x%x\n",Common->HookId,Common->Code,Proc);
     Status = STATUS_UNSUCCESSFUL;
  }
  User32EndHookModuleCall(phm);
  Common->Result = Result;
  return ZwCallbackReturn(Arguments, ArgumentLength, Status);
}

/* TRUE when Proc is Mod's offPfn into the module loaded here under the path the hook was set with */
static BOOL
User32EventProcIsInModule(PEVENTPROC_CALLBACK_ARGUMENTS Common, LPCWSTR ModuleName)
{
    HMODULE hMod;
    WCHAR szPath[MAX_PATH];
    DWORD cch;

    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)Common->Proc, &hMod))
        return FALSE;

    if ((ULONG_PTR)hMod + Common->offPfn != (ULONG_PTR)Common->Proc)
        return FALSE;

    cch = GetModuleFileNameW(hMod, szPath, _countof(szPath));
    if (!cch || cch >= _countof(szPath))
        return FALSE;

    return (_wcsicmp(szPath, ModuleName) == 0);
}

NTSTATUS WINAPI
User32CallEventProcFromKernel(PVOID Arguments, ULONG ArgumentLength)
{
  PEVENTPROC_CALLBACK_ARGUMENTS Common;
  WINEVENTPROC Proc;
  LPCWSTR ModuleName = NULL;
  HMODULE mod = NULL;
  BOOL Skip = FALSE;

  Common = (PEVENTPROC_CALLBACK_ARGUMENTS) Arguments;

  Proc = Common->Proc;

  /* The kernel sends the path of the hook's DLL after the arguments (NUL terminated) */
  if (ArgumentLength > sizeof(*Common))
  {
     ULONG Chars = (ArgumentLength - sizeof(*Common)) / sizeof(WCHAR), n = 0;
     LPCWSTR Name = (LPCWSTR)(Common + 1);

     while (n < Chars && Name[n]) n++;
     if (n && n < Chars)
        ModuleName = Name;
  }

  if (ModuleName || (Common->offPfn && Common->Mod))
  {
     if (!ModuleName)
     {
        /* No path: only a hook procedure of this process can be called */
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                (LPCWSTR)Common->Proc, &mod))
        {
           ERR("WinEvent procedure %p is in no module of this process\n", Common->Proc);
           Skip = TRUE;
        }
     }
     else if (!User32EventProcIsInModule(Common, ModuleName))
     {
        /* The hook was set by another process: the address means nothing here. Load the DLL by its path (it
           stays mapped, as it does on Windows), and call the procedure at the same offset in it. */
        if (!(mod = GetModuleHandleW(ModuleName)) &&
            !(mod = LoadLibraryExW(ModuleName, NULL, LOAD_WITH_ALTERED_SEARCH_PATH)))
        {
           /* e.g. the DLL has another bitness than this process: no event for this process */
           ERR("Failed to load WinEvent module %S: %lu\n", ModuleName, GetLastError());
           Skip = TRUE;
        }
        else
        {
           Proc = (WINEVENTPROC)((char *)mod + Common->offPfn);
        }
     }
  }

  if (!Skip)
  {
     _SEH2_TRY
     {
        Proc(Common->hook,
             Common->event,
             Common->hwnd,
             Common->idObject,
             Common->idChild,
             Common->dwEventThread,
             Common->dwmsEventTime);
     }
     _SEH2_EXCEPT(IntCallbackFaultFilter("wineventproc", Common->event, _SEH2_GetExceptionInformation()))
     {
        /* not reached: the filter never accepts the exception */
     }
     _SEH2_END;
  }

  return ZwCallbackReturn(NULL, 0, STATUS_SUCCESS);
}




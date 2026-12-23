/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS kernel
 * PURPOSE:           Window event handlers
 * PROGRAMER:         James Tabor <james.tabor@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserEvent);

typedef struct _EVENTPACK
{
  PEVENTHOOK pEH;
  LONG idObject;
  LONG idChild;
  LONG idThread;
} EVENTPACK, *PEVENTPACK;

static PEVENTTABLE GlobalEvents = NULL;
/* Counts the notifications (IntNotifyWinEvent), under the USER lock */
static ULONG gulWinEventNotification = 0;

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
VOID
FASTCALL
IntSetSrvEventMask( UINT EventMin, UINT EventMax)
{
   UINT event;
   TRACE("SetSrvEventMask 1\n");
   for ( event = EventMin; event <= EventMax; event++)
   {
      if ((event >= EVENT_SYSTEM_SOUND && event <= EVENT_SYSTEM_MINIMIZEEND) ||
          (event >= EVENT_CONSOLE_CARET && event <= EVENT_CONSOLE_END_APPLICATION) ||
          (event >= EVENT_OBJECT_CREATE && event <= EVENT_OBJECT_ACCELERATORCHANGE))
      {
         gpsi->dwInstalledEventHooks |= GetMaskFromEvent(event);
      }
      if (event > EVENT_SYSTEM_MINIMIZEEND && event < EVENT_CONSOLE_CARET)
      {
          event = EVENT_CONSOLE_CARET-1;
          gpsi->dwInstalledEventHooks |= GetMaskFromEvent(event);
      }
      if (event > EVENT_CONSOLE_END_APPLICATION && event < EVENT_OBJECT_CREATE )
      {
          event = EVENT_OBJECT_CREATE-1;
          gpsi->dwInstalledEventHooks |= GetMaskFromEvent(event);
      }
      if (event > EVENT_OBJECT_ACCELERATORCHANGE && event < EVENT_MAX)
      {
          event = EVENT_MAX-1;
          gpsi->dwInstalledEventHooks |= GetMaskFromEvent(event);
          break;
      }
   }
   if (!gpsi->dwInstalledEventHooks)
      gpsi->dwInstalledEventHooks |= SRV_EVENT_RUNNING; // Set something.
   TRACE("SetSrvEventMask 2 : %x\n", gpsi->dwInstalledEventHooks);
}

/* The pack of a notification for an out-of-context hook: gives back the hook it kept, and frees the pack */
VOID
FASTCALL
IntFreeEventPack(PVOID pPack)
{
   PEVENTPACK pEP = pPack;

   UserDereferenceObject(pEP->pEH);
   ExFreePoolWithTag(pEP, TAG_HOOK);
}

static
LRESULT
FASTCALL
IntCallLowLevelEvent( PEVENTHOOK pEH,
                         DWORD event,
                           HWND hwnd,
                       LONG idObject,
                        LONG idChild,
                       LONG idThread)
{
   PEVENTPACK pEP;
   MSG Msg;

   pEP = ExAllocatePoolWithTag(NonPagedPool, sizeof(EVENTPACK), TAG_HOOK);
   if (!pEP) return 0;

   /* The hook can be unhooked (by any process) before its thread takes the event: the pack keeps it, and the
      reference goes where the pack is freed (IntFreeEventPack) */
   UserReferenceObject(pEH);
   pEP->pEH = pEH;
   pEP->idObject = idObject;
   pEP->idChild = idChild;
   pEP->idThread = idThread;

   Msg.message = event;
   Msg.hwnd = hwnd;
   Msg.wParam = 0;
   Msg.lParam = POSTEVENT_NWE;
   Msg.time = 0;

   /* Once posted the message owns the pack; a dying target thread, or one that holds the limit of events, refuses it */
   if (!MsqPostMessage(pEH->head.pti, &Msg, FALSE, QS_EVENT, POSTEVENT_NWE, (LONG_PTR)pEP))
   {
      IntFreeEventPack(pEP);
      return 1;
   }
   return 0;
}

BOOLEAN
IntRemoveEvent(PVOID Object)
{
   PEVENTHOOK pEH = Object;
   if (pEH)
   {
      TRACE("IntRemoveEvent pEH %p\n", pEH);
      KeEnterCriticalRegion();
      RemoveEntryList(&pEH->Chain);
      /* Off the list: its links name itself, not the neighbours it had */
      InitializeListHead(&pEH->Chain);
      GlobalEvents->Counts--;
      if (!GlobalEvents->Counts) gpsi->dwInstalledEventHooks = 0;
      if (pEH->ModuleName.Buffer)
      {
         ExFreePoolWithTag(pEH->ModuleName.Buffer, TAG_HOOK);
         pEH->ModuleName.Buffer = NULL;
      }
      UserDeleteObject(UserHMGetHandle(pEH), TYPE_WINEVENTHOOK);
      KeLeaveCriticalRegion();
      return TRUE;
   }
   return FALSE;
}

/* FUNCTIONS *****************************************************************/

//
// Dispatch MsgQueue Event Call processor!
//
LRESULT
APIENTRY
co_EVENT_CallEvents( DWORD event,
                     HWND hwnd,
                     UINT_PTR idObject,
                     LONG_PTR idChild)
{
   PEVENTHOOK pEH;
   LRESULT Result;
   PEVENTPACK pEP = (PEVENTPACK)idChild;

   pEH = pEP->pEH;
   TRACE("Dispatch Event 0x%lx, idObject %uI hwnd %p\n", event, idObject, hwnd);
   /* The hook is held by the pack; one that was unhooked since the post is not called */
   if (UserObjectInDestroy(UserHMGetHandle(pEH)))
   {
      IntFreeEventPack(pEP);
      return 0;
   }
   Result = co_IntCallEventProc( UserHMGetHandle(pEH),
                                 event,
                                 hwnd,
                                 pEP->idObject,
                                 pEP->idChild,
                                 pEP->idThread,
                                 EngGetTickCount32(),
                                 pEH->Proc,
                                 pEH->ihmod,
                                 pEH->offPfn,
                                 NULL);

   IntFreeEventPack(pEP);
   return Result;
}

/* In-context hooks run the hook procedure, and so load the hook DLL, in the thread that raises the event. Windows
   never does that in csrss or in a protected process, nor in a process of another session than the hook's owner.
   (Same rule as the hook DLL injection of IntHookModuleUnloaded: system processes and csrss are skipped.) */
static
BOOL
FASTCALL
IntEventInContextAllowed(PEVENTHOOK pEH, PTHREADINFO ptiCurrent)
{
   PPROCESSINFO ppiCsr = PsGetProcessWin32Process(gpepCSRSS);
   PEPROCESS peCur = ptiCurrent->ppi->peProcess;

   /* a hook on the events of its own process loads nothing anywhere */
   if (pEH->head.pti->ppi == ptiCurrent->ppi)
      return TRUE;

   if (PsIsSystemProcess(peCur) || ptiCurrent->ppi == ppiCsr || ((PEPROCESS)peCur)->Protection != 0)
      return FALSE;
   if (PsGetProcessSessionId(peCur) != PsGetProcessSessionId(pEH->head.pti->ppi->peProcess))
      return FALSE;
   /* The hook of a process of a lower integrity level is accepted but never called in a process of a higher one
      (measured on Windows, as for the window hooks) */
   if (IntHookProcessLevel(pEH->head.pti->ppi->peProcess) < IntHookProcessLevel(peCur))
      return FALSE;
   /* nor is the hook of a sandboxed process (AppContainer, restricted token) */
   if (IntHookProcessSandboxed(pEH->head.pti->ppi->peProcess))
      return FALSE;
   return TRUE;
}

/* TRUE when an event for an out-of-context hook was not queued (its thread holds the limit, or ends) */
BOOL
FASTCALL
IntNotifyWinEvent(
   DWORD Event,
   PWND  pWnd,
   LONG  idObject,
   LONG  idChild,
   DWORD flags)
{
   PEVENTHOOK pEH, pEHNext;
   PLIST_ENTRY ListEntry;
   PTHREADINFO pti, ptiCurrent;
   PPROCESSINFO ppi;
   ULONG idProcess, idThread, ulNotification;
   BOOL Dropped = FALSE;
   HWND hWnd;
   USER_REFERENCE_ENTRY Ref, RefNext;

   TRACE("IntNotifyWinEvent GlobalEvents = %p pWnd %p\n", GlobalEvents, pWnd);

   if (!GlobalEvents || !GlobalEvents->Counts) return FALSE;

   if (pWnd && pWnd->state & WNDS_DESTROYED) return FALSE;

   ptiCurrent = PsGetCurrentThreadWin32Thread();

   if (pWnd && flags & WEF_SETBYWNDPTI)
      pti = pWnd->head.pti;
   else
      pti = ptiCurrent;

   /* In-context event procedures run in this thread, with the USER lock released: they can destroy pWnd
      (and with it the last reference on its THREADINFO, pti) and unhook any event hook. What is needed of
      pWnd and pti is taken here, once; pti itself is only compared after the first call */
   hWnd = pWnd ? UserHMGetHandle(pWnd) : NULL;
   ppi = pti->ppi;
   idProcess = PtrToUint(pti->pEThread->Cid.UniqueProcess);
   idThread = PtrToUint(pti->pEThread->Cid.UniqueThread);

   /* Marks the hooks this notification calls (never 0: the value of a new hook) */
   ulNotification = ++gulWinEventNotification;
   if (!ulNotification)
      ulNotification = ++gulWinEventNotification;

   ListEntry = GlobalEvents->Events.Flink;
   ASSERT(ListEntry != &GlobalEvents->Events);
   while (ListEntry != &GlobalEvents->Events)
   {
     pEH = CONTAINING_RECORD(ListEntry, EVENTHOOK, Chain);
     ListEntry = ListEntry->Flink;

     /* Called by this notification already (the walk started again at the head) */
     if (pEH->ulNotified == ulNotification)
        continue;

     // Must be inside the event window.
     if ( Event >= pEH->eventMin && Event <= pEH->eventMax )
     {
     // if all process || all thread || other thread same process
     // if ^skip own thread && ((Pid && CPid == Pid && ^skip own process) || all process)
        if (!( (pEH->idProcess && pEH->idProcess != idProcess) ||
               (pEH->Flags & WINEVENT_SKIPOWNPROCESS && pEH->head.pti->ppi == ppi) ||
               (pEH->idThread && pEH->idThread != idThread) ||
               (pEH->Flags & WINEVENT_SKIPOWNTHREAD && pEH->head.pti == pti) ||
                pEH->head.pti->rpdesk != ptiCurrent->rpdesk ) ) // Same as hooks.
        {
           UserRefObjectCo(pEH, &Ref);
           pEH->ulNotified = ulNotification;
           if (pEH->Flags & WINEVENT_INCONTEXT)
           {
              if (!IntEventInContextAllowed(pEH, ptiCurrent))
              {
                 UserDerefObjectCo(pEH);
                 continue;
              }

              /* The next hook is held across the call too: the procedure can unhook it (or this one),
                 which takes it off the list and frees it once it is no longer referenced */
              pEHNext = (ListEntry != &GlobalEvents->Events) ? CONTAINING_RECORD(ListEntry, EVENTHOOK, Chain) : NULL;
              if (pEHNext)
                 UserRefObjectCo(pEHNext, &RefNext);

              TRACE("In       Event 0x%x, idObject %d hwnd %p\n", Event, idObject, hWnd);
              co_IntCallEventProc( UserHMGetHandle(pEH),
                                   Event,
                                   hWnd,
                                   idObject,
                                   idChild,
                                   PtrToUint(NtCurrentTeb()->ClientId.UniqueThread),
                                   EngGetTickCount32(),
                                   pEH->Proc,
                                   pEH->ihmod,
                                   pEH->offPfn,
                                   &pEH->ModuleName);

              /* Go on after the hook that was called if it is still hooked (its links are those of the
                 list now), else at the next one if that is still hooked; with both unhooked, at the head
                 of the list again, past the hooks this notification called already */
              if (!UserObjectInDestroy(UserHMGetHandle(pEH)))
                 ListEntry = pEH->Chain.Flink;
              else if (pEHNext && !UserObjectInDestroy(UserHMGetHandle(pEHNext)))
                 ListEntry = &pEHNext->Chain;
              else
                 ListEntry = GlobalEvents->Events.Flink;

              if (pEHNext)
                 UserDerefObjectCo(pEHNext);
           }
           else
           {
              TRACE("Out      Event 0x%x, idObject %d hwnd %p\n", Event, idObject, hWnd);
              if (IntCallLowLevelEvent( pEH,
                                        Event,
                                        hWnd,
                                        idObject,
                                        idChild,
                                        PtrToUint(NtCurrentTeb()->ClientId.UniqueThread)))
                 Dropped = TRUE;
           }
           UserDerefObjectCo(pEH);
        }
     }
   }
   return Dropped;
}

VOID
APIENTRY
NtUserNotifyWinEvent(
   DWORD Event,
   HWND  hWnd,
   LONG  idObject,
   LONG  idChild)
{
   PWND Window = NULL;
   USER_REFERENCE_ENTRY Ref;
   UserEnterExclusive();

   /* Validate input */
   if (hWnd && (hWnd != INVALID_HANDLE_VALUE))
   {
     Window = UserGetWindowObject(hWnd);
     if (!Window)
     {
       UserLeave();
       return;
     }
   }

   if (gpsi->dwInstalledEventHooks & GetMaskFromEvent(Event))
   {
      if (Window) UserRefObjectCo(Window, &Ref);
      /* An event that a hook thread could not take leaves ERROR_NOT_ENOUGH_QUOTA (Windows 10, measured) */
      if (IntNotifyWinEvent( Event, Window, idObject, idChild, WEF_SETBYWNDPTI))
         EngSetLastError(ERROR_NOT_ENOUGH_QUOTA);
      if (Window) UserDerefObjectCo(Window);
   }
   UserLeave();
}

HWINEVENTHOOK
APIENTRY
NtUserSetWinEventHook(
   UINT eventMin,
   UINT eventMax,
   HMODULE hmodWinEventProc,
   PUNICODE_STRING puString,
   WINEVENTPROC lpfnWinEventProc,
   DWORD idProcess,
   DWORD idThread,
   UINT dwflags)
{
   PEVENTHOOK pEH;
   HWINEVENTHOOK Ret = NULL;
   NTSTATUS Status;
   HANDLE Handle;
   PTHREADINFO pti;
   UNICODE_STRING ModuleName = { 0, 0, NULL };

   TRACE("NtUserSetWinEventHook hmod %p, pfn %p\n", hmodWinEventProc, lpfnWinEventProc);

   UserEnterExclusive();

   if ( !GlobalEvents )
   {
      GlobalEvents = ExAllocatePoolWithTag(PagedPool, sizeof(EVENTTABLE), TAG_HOOK);
      if (GlobalEvents == NULL)
      {
         EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
         goto SetEventExit;
      }
      GlobalEvents->Counts = 0;
      InitializeListHead(&GlobalEvents->Events);
   }

   if (eventMin > eventMax)
   {
      EngSetLastError(ERROR_INVALID_HOOK_FILTER);
      goto SetEventExit;
   }

   if (!lpfnWinEventProc)
   {
      EngSetLastError(ERROR_INVALID_FILTER_PROC);
      goto SetEventExit;
   }

   if (dwflags & WINEVENT_INCONTEXT)
   {
      if (!hmodWinEventProc)
      {
         ERR("Hook needs a module\n");
         EngSetLastError(ERROR_HOOK_NEEDS_HMOD);
         goto SetEventExit;
      }
      /* Its DLL would be loaded into the processes it is called for: under
         JOB_OBJECT_UILIMIT_HANDLES only those of the job */
      if (!UserJobAllowsInContextEventHook(idProcess, idThread))
      {
         EngSetLastError(ERROR_ACCESS_DENIED);
         goto SetEventExit;
      }
      if (puString == NULL)
      {
         ERR("Dll not found\n");
         EngSetLastError(ERROR_DLL_NOT_FOUND);
         goto SetEventExit;
      }

      /* The DLL path is what lets the process the events happen in load the DLL (the hook procedure is called
         there, where the module of the process that installed the hook is not mapped). Capture it. */
      {
         UNICODE_STRING Captured;

         Status = MmCopyFromCaller(&Captured, puString, sizeof(UNICODE_STRING));
         if (!NT_SUCCESS(Status))
         {
            SetLastNtError(Status);
            goto SetEventExit;
         }
         /* Reject a counted string that does not fit its buffer, or a path the callback cannot carry */
         if (!Captured.Buffer || !Captured.Length || Captured.Length > Captured.MaximumLength ||
             (Captured.Length & 1) || Captured.Length > (MAX_PATH - 1) * sizeof(WCHAR))
         {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto SetEventExit;
         }
         ModuleName.Buffer = ExAllocatePoolWithTag(PagedPool, Captured.Length + sizeof(WCHAR), TAG_HOOK);
         if (!ModuleName.Buffer)
         {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto SetEventExit;
         }
         Status = MmCopyFromCaller(ModuleName.Buffer, Captured.Buffer, Captured.Length);
         if (!NT_SUCCESS(Status))
         {
            ExFreePoolWithTag(ModuleName.Buffer, TAG_HOOK);
            ModuleName.Buffer = NULL;
            SetLastNtError(Status);
            goto SetEventExit;
         }
         ModuleName.Buffer[Captured.Length / sizeof(WCHAR)] = UNICODE_NULL;
         ModuleName.Length = Captured.Length;
         ModuleName.MaximumLength = Captured.Length + sizeof(WCHAR);
      }
   }
   else
   {
      TRACE("Out of Context\n");
      hmodWinEventProc = 0;
   }

   if (idThread)
   {
      PETHREAD Thread;
      Status = PsLookupThreadByThreadId(UlongToHandle(idThread), &Thread);
      if (!NT_SUCCESS(Status))
      {
         EngSetLastError(ERROR_INVALID_THREAD_ID);
         goto SetEventExit;
      }
      pti = PsGetThreadWin32Thread(Thread);
      ObDereferenceObject(Thread);
   }
   else
   {
       pti = PsGetCurrentThreadWin32Thread();
   }
   // Creator, pti is set here.
   pEH = UserCreateObject(gHandleTable, NULL, pti, &Handle, TYPE_WINEVENTHOOK, sizeof(EVENTHOOK));
   if (pEH)
   {
      InsertTailList(&GlobalEvents->Events, &pEH->Chain);
      GlobalEvents->Counts++;

      UserHMSetHandle(pEH, Handle);
      pEH->eventMin  = eventMin;
      pEH->eventMax  = eventMax;
      pEH->idProcess = idProcess; // These are cmp'ed
      pEH->idThread  = idThread;  //  "
      pEH->Flags     = dwflags;
      pEH->InstallerProcessId = PsGetCurrentProcessId();
      pEH->InstallerCreateTime.QuadPart = PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess());
    /*
       If WINEVENT_INCONTEXT, set offset from hmod and proc. Save ihmod from
       the atom index table where the hmod data is saved to be recalled later
       if fSync set by WINEVENT_INCONTEXT.
       If WINEVENT_OUTOFCONTEXT just use proc..
       Do this instead....
     */
      if (hmodWinEventProc != NULL)
      {
         pEH->offPfn = (ULONG_PTR)((char *)lpfnWinEventProc - (char *)hmodWinEventProc);
         pEH->ihmod = (INT_PTR)hmodWinEventProc;
         pEH->Proc = lpfnWinEventProc;
      }
      else
      {
         pEH->Proc = lpfnWinEventProc;
         pEH->offPfn = 0;
         pEH->ihmod = (INT_PTR)hmodWinEventProc;
      }

      /* The hook owns the captured path now */
      pEH->ModuleName = ModuleName;
      ModuleName.Buffer = NULL;

      UserDereferenceObject(pEH);

      Ret = Handle;
      IntSetSrvEventMask( eventMin, eventMax);
   }

SetEventExit:
   if (ModuleName.Buffer)
      ExFreePoolWithTag(ModuleName.Buffer, TAG_HOOK);
   UserLeave();
   return Ret;
}

BOOL
APIENTRY
NtUserUnhookWinEvent(
   HWINEVENTHOOK hWinEventHook)
{
   PEVENTHOOK pEH;
   BOOL Ret = FALSE;

   UserEnterExclusive();

   pEH = (PEVENTHOOK)UserGetObject(gHandleTable, hWinEventHook, TYPE_WINEVENTHOOK);
   /* A hook unhooked already (by this call before, or destroyed with its thread) that something still
      holds (a notification walking the hooks) keeps its handle entry, in destroy: it is not unhooked twice */
   /* Only the process that set the hook unhooks it: any other one, at the same integrity level or not, gets
      ERROR_INVALID_HANDLE and the hook stays (measured on Windows, UAC on and off) */
   if (pEH && !UserObjectInDestroy(hWinEventHook) &&
       pEH->InstallerProcessId == PsGetCurrentProcessId() &&
       pEH->InstallerCreateTime.QuadPart == PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess()))
   {
      Ret = IntRemoveEvent(pEH);
   }
   else if (pEH)
   {
      EngSetLastError(ERROR_INVALID_HANDLE);
   }

   UserLeave();
   return Ret;
}

/* EOF */

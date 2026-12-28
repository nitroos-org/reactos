/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Callback to usermode support
 * FILE:             win32ss/user/ntuser/callback.c
 * PROGRAMER:        Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                   Thomas Weidenmueller (w3seek@users.sourceforge.net)
 * NOTES:            Please use the Callback Memory Management functions for
 *                   callbacks to make sure, the memory is freed on thread
 *                   termination!
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserCallback);

/* The most a window procedure callback copies onto the stack of the receiving thread (see co_IntCallWindowProc) */
#define CB_MAX_STACK_LPARAM 16384


/* CALLBACK MEMORY MANAGEMENT ************************************************/

typedef struct _INT_CALLBACK_HEADER
{
   /* List entry in the THREADINFO structure */
   LIST_ENTRY ListEntry;
   /* A block of the thread's process that goes with this callback memory (the large lParam block of a window
      procedure callback): freed with it when the thread ends inside the callback. NULL when there is none */
   PVOID UserBlock;
   /* Keeps the data after the header at the alignment of the pool */
   PVOID Reserved;
}
INT_CALLBACK_HEADER, *PINT_CALLBACK_HEADER;

#if DBG
INT
FASTCALL
IntDbgArmWndProcCallbackFailure(
    _In_reads_bytes_opt_(cjIn) PVOID pvIn,
    _In_ INT cjIn)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    LONG lAllowed;
    INT iRet;

    if (!pti || !pvIn || cjIn != sizeof(LONG))
        return -1;

    _SEH2_TRY
    {
        ProbeForRead(pvIn, sizeof(LONG), 1);
        lAllowed = *(LONG *)pvIn;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return -1);
    }
    _SEH2_END;

    /* Returns 2 when a failure was injected since the previous arming, else 1 */
    iRet = pti->bDbgCbFailFired ? 2 : 1;
    pti->bDbgCbFailFired = FALSE;
    pti->bDbgCbFailArmed = (lAllowed >= 0);
    pti->lDbgCbFailCountdown = lAllowed;
    return iRet;
}

static
BOOL
IntDbgFailWndProcCallback(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pti || !pti->bDbgCbFailArmed)
        return FALSE;

    if (pti->lDbgCbFailCountdown > 0)
    {
        pti->lDbgCbFailCountdown--;
        return FALSE;
    }

    /* One failure per arming */
    pti->bDbgCbFailArmed = FALSE;
    pti->bDbgCbFailFired = TRUE;
    ERR("Injected window procedure callback buffer failure\n");
    return TRUE;
}
#define INT_DBG_FAIL_WNDPROC_CALLBACK() IntDbgFailWndProcCallback()
#else
#define INT_DBG_FAIL_WNDPROC_CALLBACK() FALSE
#endif

PVOID FASTCALL
IntCbAllocateMemory(ULONG Size)
{
   PINT_CALLBACK_HEADER Mem;
   PTHREADINFO W32Thread;

   if(!(Mem = ExAllocatePoolWithTag(PagedPool, Size + sizeof(INT_CALLBACK_HEADER),
                                    USERTAG_CALLBACK)))
   {
      return NULL;
   }

   RtlZeroMemory(Mem, Size + sizeof(INT_CALLBACK_HEADER));
   W32Thread = PsGetCurrentThreadWin32Thread();
   ASSERT(W32Thread);

   /* Insert the callback memory into the thread's callback list */

   InsertTailList(&W32Thread->W32CallbackListHead, &Mem->ListEntry);

   return (Mem + 1);
}

VOID FASTCALL
IntCbFreeMemory(PVOID Data)
{
   PINT_CALLBACK_HEADER Mem;
   PTHREADINFO W32Thread;

   W32Thread = PsGetCurrentThreadWin32Thread();
   ASSERT(W32Thread);

   if (W32Thread->TIF_flags & TIF_INCLEANUP)
   {
      ERR("CbFM Thread is already in cleanup\n");
      return;
   }

   ASSERT(Data);

   Mem = ((PINT_CALLBACK_HEADER)Data - 1);

   /* Remove the memory block from the thread's callback list */
   RemoveEntryList(&Mem->ListEntry);

   /* Free memory */
   ExFreePoolWithTag(Mem, USERTAG_CALLBACK);
}

/* Ties a block of the thread's process to callback memory from IntCbAllocateMemory */
static VOID
IntCbSetUserBlock(PVOID Data, PVOID UserBlock)
{
   ((PINT_CALLBACK_HEADER)Data - 1)->UserBlock = UserBlock;
}

/* Frees the block tied to callback memory and unties it; *UserBlock is NULL afterwards */
static VOID
IntCbFreeUserBlock(PVOID Data, PVOID *UserBlock)
{
   SIZE_T FreeSize = 0;

   ((PINT_CALLBACK_HEADER)Data - 1)->UserBlock = NULL;
   ZwFreeVirtualMemory(NtCurrentProcess(), UserBlock, &FreeSize, MEM_RELEASE);
   *UserBlock = NULL;
}

VOID FASTCALL
IntCleanupThreadCallbacks(PTHREADINFO W32Thread)
{
   PLIST_ENTRY CurrentEntry;
   PINT_CALLBACK_HEADER Mem;

   while (!IsListEmpty(&W32Thread->W32CallbackListHead))
   {
      CurrentEntry = RemoveHeadList(&W32Thread->W32CallbackListHead);
      Mem = CONTAINING_RECORD(CurrentEntry, INT_CALLBACK_HEADER,
                              ListEntry);

      /* The thread ended inside a callback: its block in the process goes too (this is the ending thread, in its
         process) */
      if (Mem->UserBlock)
      {
         SIZE_T FreeSize = 0;
         ZwFreeVirtualMemory(NtCurrentProcess(), &Mem->UserBlock, &FreeSize, MEM_RELEASE);
      }

      /* Free memory */
      ExFreePoolWithTag(Mem, USERTAG_CALLBACK);
   }
}

//
// Pass the Current Window handle and pointer to the Client Callback.
// This will help user space programs speed up read access with the window object.
//
static VOID
IntSetTebWndCallback (HWND * hWnd, PWND * pWnd, PVOID * pActCtx)
{
  HWND hWndS = *hWnd;
  PWND Window = UserGetWindowObject(*hWnd);
  PCLIENTINFO ClientInfo = GetWin32ClientInfo();
  PWND UserWnd = NULL; //// What if Dispatching WM_SYS/TIMER with NULL window? Fix AbiWord Crash when sizing.
  PVOID ActCtx = NULL;

  if (Window)
  {
     UserWnd = DesktopHeapAddressToUser(Window);
     ActCtx = Window->pActCtx;
  }

  /* The callback window is a convenience of the client, kept in its TEB and put back after the call */
  *hWnd = NULL;
  *pWnd = NULL;
  *pActCtx = NULL;
  CLIENT_ACCESS(*hWnd = ClientInfo->CallbackWnd.hWnd;
                *pWnd = ClientInfo->CallbackWnd.pWnd;
                *pActCtx = ClientInfo->CallbackWnd.pActCtx;
                ClientInfo->CallbackWnd.hWnd = hWndS;
                ClientInfo->CallbackWnd.pWnd = UserWnd;
                ClientInfo->CallbackWnd.pActCtx = ActCtx);
}

static VOID
IntRestoreTebWndCallback (HWND hWnd, PWND pWnd, PVOID pActCtx)
{
  PCLIENTINFO ClientInfo = GetWin32ClientInfo();

  CLIENT_ACCESS(ClientInfo->CallbackWnd.hWnd = hWnd;
                ClientInfo->CallbackWnd.pWnd = pWnd;
                ClientInfo->CallbackWnd.pActCtx = pActCtx);
}

/* FUNCTIONS *****************************************************************/

/* Calls ClientLoadLibrary in user32 */
BOOL
NTAPI
co_IntClientLoadLibrary(PUNICODE_STRING pstrLibName,
                        PUNICODE_STRING pstrInitFunc,
                        BOOL Unload,
                        BOOL ApiHook)
{
   PVOID ResultPointer;
   ULONG ResultLength;
   ULONG ArgumentLength;
   PCLIENT_LOAD_LIBRARY_ARGUMENTS pArguments;
   NTSTATUS Status;
   BOOL bResult;
   ULONG_PTR pLibNameBuffer = 0, pInitFuncBuffer = 0;

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   TRACE("co_IntClientLoadLibrary: %S, %S, %d, %d\n", pstrLibName->Buffer, pstrLibName->Buffer, Unload, ApiHook);

   /* Calculate the size of the argument */
   ArgumentLength = sizeof(CLIENT_LOAD_LIBRARY_ARGUMENTS);
   if(pstrLibName)
   {
       pLibNameBuffer = ArgumentLength;
       ArgumentLength += pstrLibName->Length + sizeof(WCHAR);
   }
   if(pstrInitFunc)
   {
       pInitFuncBuffer = ArgumentLength;
       ArgumentLength += pstrInitFunc->Length + sizeof(WCHAR);
   }

   /* Allocate the argument */
   pArguments = IntCbAllocateMemory(ArgumentLength);
   if(pArguments == NULL)
   {
       return FALSE;
   }

   /* Fill the argument */
   pArguments->Unload = Unload;
   pArguments->ApiHook = ApiHook;
   if(pstrLibName)
   {
       /* Copy the string to the callback memory */
       pLibNameBuffer += (ULONG_PTR)pArguments;
       pArguments->strLibraryName.Buffer = (PWCHAR)pLibNameBuffer;
       pArguments->strLibraryName.MaximumLength = pstrLibName->Length + sizeof(WCHAR);
       RtlCopyUnicodeString(&pArguments->strLibraryName, pstrLibName);

       /* Fix argument pointer to be relative to the argument */
       pLibNameBuffer -= (ULONG_PTR)pArguments;
       pArguments->strLibraryName.Buffer = (PWCHAR)(pLibNameBuffer);
   }

   if(pstrInitFunc)
   {
       /* Copy the strings to the callback memory */
       pInitFuncBuffer += (ULONG_PTR)pArguments;
       pArguments->strInitFuncName.Buffer = (PWCHAR)pInitFuncBuffer;
       pArguments->strInitFuncName.MaximumLength = pstrInitFunc->Length + sizeof(WCHAR);
       RtlCopyUnicodeString(&pArguments->strInitFuncName, pstrInitFunc);

       /* Fix argument pointers to be relative to the argument */
       pInitFuncBuffer -= (ULONG_PTR)pArguments;
       pArguments->strInitFuncName.Buffer = (PWCHAR)(pInitFuncBuffer);
   }

   /* Do the callback */
   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_CLIENTLOADLIBRARY,
                               pArguments,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   /* Free the argument */
   IntCbFreeMemory(pArguments);

   if(!NT_SUCCESS(Status))
   {
       return FALSE;
   }

   _SEH2_TRY
   {
       /* Probe and copy the usermode result data */
       if (ResultLength < sizeof(BOOL))
          ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
       ProbeForRead(ResultPointer, sizeof(BOOL), 1);
       bResult = *(BOOL*)ResultPointer;
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
       bResult = FALSE;
   }
   _SEH2_END;

   return bResult;
}

VOID APIENTRY
co_IntCallSentMessageCallback(SENDASYNCPROC CompletionCallback,
                              HWND hWnd,
                              UINT Msg,
                              ULONG_PTR CompletionCallbackContext,
                              LRESULT Result)
{
   SENDASYNCPROC_CALLBACK_ARGUMENTS Arguments;
   PVOID ResultPointer, pActCtx;
   PWND pWnd;
   ULONG ResultLength;
   NTSTATUS Status;

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   RtlZeroMemory(&Arguments, sizeof(Arguments));
   Arguments.Callback = CompletionCallback;
   Arguments.Wnd = hWnd;
   Arguments.Msg = Msg;
   Arguments.Context = CompletionCallbackContext;
   Arguments.Result = Result;

   IntSetTebWndCallback (&hWnd, &pWnd, &pActCtx);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_SENDASYNCPROC,
                               &Arguments,
                               sizeof(SENDASYNCPROC_CALLBACK_ARGUMENTS),
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   IntRestoreTebWndCallback (hWnd, pWnd, pActCtx);

   if (!NT_SUCCESS(Status))
   {
      ERR("KeUserModeCallback failed with %lx\n", Status);
      return;
   }
   return;
}

/* The result of a message whose window procedure could not be called (no callback buffer, an unreadable lParam
   buffer, a failed callback): the value that fails the message. -1 fails WM_CREATE; any other message gets 0, the
   result of a failed SendMessage: 0 fails WM_NCCREATE, is no text for WM_GETTEXT, no WVR_ flags for WM_NCCALCSIZE */
static LRESULT
IntWndProcNotCalledResult(UINT Message)
{
   return (Message == WM_CREATE) ? (LRESULT)-1 : 0;
}

LRESULT APIENTRY
co_IntCallWindowProc(WNDPROC Proc,
                     BOOLEAN IsAnsiProc,
                     HWND Wnd,
                     UINT Message,
                     WPARAM wParam,
                     LPARAM lParam,
                     INT lParamBufferSize)
{
   WINDOWPROC_CALLBACK_ARGUMENTS StackArguments;
   PWINDOWPROC_CALLBACK_ARGUMENTS Arguments;
   NTSTATUS Status;
   PVOID ResultPointer, pActCtx;
   PWND pWnd;
   ULONG ResultLength;
   ULONG ArgumentLength;
   LRESULT Result;
   PVOID BigBuffer = NULL;

   TRACE("co_IntCallWindowProc(Proc %p, IsAnsiProc: %s, Wnd %p, Message %u, wParam %Iu, lParam %Id, lParamBufferSize %d)\n",
       Proc, IsAnsiProc ? "TRUE" : "FALSE", Wnd, Message, wParam, lParam, lParamBufferSize);

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   if (lParamBufferSize != -1)
   {
      ArgumentLength = sizeof(WINDOWPROC_CALLBACK_ARGUMENTS) + lParamBufferSize;
      Arguments = INT_DBG_FAIL_WNDPROC_CALLBACK() ? NULL : IntCbAllocateMemory(ArgumentLength);
      if (NULL == Arguments)
      {
         ERR("Unable to allocate buffer for window proc callback\n");
         return IntWndProcNotCalledResult(Message);
      }
      /* SECURITY: on the same-thread send path lParam can be a raw user pointer
         (PackParam leaves non-packed MsgMemory messages pointing at user memory);
         guard the copy out of it. */
      _SEH2_TRY
      {
         RtlMoveMemory((PVOID) ((char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS)),
                       (PVOID) lParam, lParamBufferSize);
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         ERR("co_IntCallWindowProc: bad lParam buffer, Message %u\n", Message);
         IntCbFreeMemory(Arguments);
         _SEH2_YIELD(return IntWndProcNotCalledResult(Message));
      }
      _SEH2_END;

      /* A buffer too large for the stack of the receiving thread (the arguments are copied onto it): WM_GETTEXT of
         an edit control with more than 16 KB of text, a long WM_SETTEXT. It goes into memory of this process, which
         is the receiver's, and the window procedure gets a pointer to it (lParamBufferSize -2) */
      if (lParamBufferSize > CB_MAX_STACK_LPARAM)
      {
         SIZE_T BigSize = lParamBufferSize;

         /* A 32-bit process gets the address as a 32-bit value: the block lies below 2 GB there */
         if (!NT_SUCCESS(ZwAllocateVirtualMemory(NtCurrentProcess(), &BigBuffer,
                                                 Win32kUserViewZeroBits(PsGetCurrentProcess()), &BigSize,
                                                 MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
         {
            BigBuffer = NULL;
            IntCbFreeMemory(Arguments);
            return IntWndProcNotCalledResult(Message);
         }
         /* freed with the callback memory if the thread ends inside the callback */
         IntCbSetUserBlock(Arguments, BigBuffer);
         /* the process can change its own memory: a fault here is a failed callback */
         _SEH2_TRY
         {
            RtlCopyMemory(BigBuffer, (char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS), lParamBufferSize);
         }
         _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
         {
            IntCbFreeUserBlock(Arguments, &BigBuffer);
            IntCbFreeMemory(Arguments);
            _SEH2_YIELD(return IntWndProcNotCalledResult(Message));
         }
         _SEH2_END;
         ArgumentLength = sizeof(WINDOWPROC_CALLBACK_ARGUMENTS);
      }
   }
   else
   {
      RtlZeroMemory(&StackArguments, sizeof(StackArguments));
      Arguments = &StackArguments;
      ArgumentLength = sizeof(WINDOWPROC_CALLBACK_ARGUMENTS);
   }
   Arguments->Proc = Proc;
   Arguments->IsAnsiProc = IsAnsiProc;
   Arguments->Wnd = Wnd;
   Arguments->Msg = Message;
   Arguments->wParam = wParam;
   Arguments->lParam = BigBuffer ? (LPARAM) BigBuffer : lParam;
   Arguments->lParamBufferSize = BigBuffer ? -2 : lParamBufferSize;
   ResultPointer = NULL;
   ResultLength = ArgumentLength;

   IntSetTebWndCallback (&Wnd, &pWnd, &pActCtx);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_WINDOWPROC,
                               Arguments,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);
   if (!NT_SUCCESS(Status))
   {
      ERR("Error Callback to User space Status %lx Message %d\n",Status,Message);
      if (BigBuffer)
         IntCbFreeUserBlock(Arguments, &BigBuffer);
      if (lParamBufferSize != -1)
         IntCbFreeMemory(Arguments);
      UserEnterCo();
      /* The thread's callback window goes back to the one before this call, as after a callback that worked */
      IntRestoreTebWndCallback(Wnd, pWnd, pActCtx);
      return IntWndProcNotCalledResult(Message);
   }

   _SEH2_TRY
   {
      /* The result is a block of user memory the callback returns (user32 gives back its arguments): as long as
         the arguments, and in user mode */
      if (ResultLength < ArgumentLength)
         ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
      ProbeForRead(ResultPointer, ArgumentLength, 1);
      /* Simulate old behaviour: copy into our local buffer */
      RtlMoveMemory(Arguments, ResultPointer, ArgumentLength);
      /* WM_COPYDATA is read-only: nothing of the receiver's block goes back (the 32-bit layer also rebuilt the
         record in it for a 32-bit procedure) */
      if (BigBuffer && Message != WM_COPYDATA)
      {
         /* What the window procedure left in the large buffer goes back where the write-back below takes it from:
            the size is ours, never one from user mode, and the block is still read as user memory */
         ProbeForRead(BigBuffer, lParamBufferSize, 1);
         RtlMoveMemory((char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS), BigBuffer, lParamBufferSize);
      }
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      ERR("Failed to copy result from user mode, Message %u lParam size %d!\n", Message, lParamBufferSize);
      Status = _SEH2_GetExceptionCode();
   }
   _SEH2_END;

   if (BigBuffer)
      IntCbFreeUserBlock(Arguments, &BigBuffer);

   UserEnterCo();

   IntRestoreTebWndCallback (Wnd, pWnd, pActCtx);

   if (!NT_SUCCESS(Status))
   {
     ERR("Call to user mode failed! 0x%08lx\n",Status);
      if (lParamBufferSize != -1)
      {
         IntCbFreeMemory(Arguments);
      }
      return IntWndProcNotCalledResult(Message);
   }
   Result = Arguments->Result;

   if (lParamBufferSize != -1)
   {
      PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
      // Is this message being processed from inside kernel space?
      BOOL InSendMessage = (pti->pcti->CTI_flags & CTI_INSENDMESSAGE);

      TRACE("Copy lParam Message %u lParam %d!\n", Message, lParam);
      switch (Message)
      {
          default:
          {
            BOOL Write = FALSE;

            /* A control message from another process: its kernel copy takes what the window procedure wrote */
            if (IntMsgMarshalSize(Message, lParam, &Write) == (SIZE_T)lParamBufferSize && Write)
            {
               RtlMoveMemory((PVOID) lParam,
                             (PVOID) ((char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS)),
                             lParamBufferSize);
               break;
            }
            TRACE("Don't copy lParam, Message %u Size %d lParam %d!\n", Message, lParamBufferSize, lParam);
            break;
          }
          // Write back to user/kernel space. Also see g_MsgMemory.
          case WM_CREATE:
          case WM_GETMINMAXINFO:
          case WM_GETTEXT:
          case WM_NCCALCSIZE:
          case WM_NCCREATE:
          case WM_STYLECHANGING:
          case WM_WINDOWPOSCHANGING:
          case WM_SIZING:
          case WM_MOVING:
          case WM_MEASUREITEM:
          case WM_NEXTMENU:
            TRACE("Copy lParam, Message %u Size %d lParam %d!\n", Message, lParamBufferSize, lParam);
            if (InSendMessage)
            {
               // Copy into kernel space.
               /* SECURITY: guard the write-back; lParam is trusted to be a
                  kernel buffer of lParamBufferSize here, but a bad pointer must
                  not crash the kernel. */
               _SEH2_TRY
               {
                  RtlMoveMemory((PVOID) lParam,
                                (PVOID) ((char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS)),
                                 lParamBufferSize);
               }
               _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
               {
                  ERR("co_IntCallWindowProc: bad lParam write-back, Message %u!\n", Message);
               }
               _SEH2_END;
            }
            else
            {
             _SEH2_TRY
             { // Copy into user space.
               RtlMoveMemory((PVOID) lParam,
                             (PVOID) ((char *) Arguments + sizeof(WINDOWPROC_CALLBACK_ARGUMENTS)),
                              lParamBufferSize);
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                ERR("Failed to copy lParam to user space, Message %u!\n", Message);
             }
             _SEH2_END;
            }
            break;
      }
      IntCbFreeMemory(Arguments);
   }

   return Result;
}

HMENU APIENTRY
co_IntLoadSysMenuTemplate(VOID)
{
   LRESULT Result = 0;
   NTSTATUS Status;
   PVOID ResultPointer;
   ULONG ResultLength;

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   ResultPointer = NULL;
   ResultLength = sizeof(LRESULT);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_LOADSYSMENUTEMPLATE,
                               &ResultPointer,
                               0,
                               &ResultPointer,
                               &ResultLength);
   if (NT_SUCCESS(Status))
   {
      /* Simulate old behaviour: copy into our local buffer */
      _SEH2_TRY
      {
        if (ResultLength < sizeof(LRESULT))
           ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
        ProbeForRead(ResultPointer, sizeof(LRESULT), 1);
        Result = *(LRESULT*)ResultPointer;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
        Result = 0;
      }
      _SEH2_END;
   }

   UserEnterCo();

   return (HMENU)Result;
}

extern HCURSOR gDesktopCursor;

BOOL APIENTRY
co_IntLoadDefaultCursors(VOID)
{
   NTSTATUS Status;
   PVOID ResultPointer;
   ULONG ResultLength;
   BOOL DefaultCursor = TRUE;

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   ResultPointer = NULL;
   ResultLength = sizeof(HCURSOR);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_LOADDEFAULTCURSORS,
                               &DefaultCursor,
                               sizeof(BOOL),
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   if (!NT_SUCCESS(Status))
   {
      return FALSE;
   }

   /* HACK: The desktop class doen't have a proper cursor yet, so set it here */
   /* SECURITY: ResultPointer is a user-mode buffer returned by the callback;
      probe and guard before dereferencing it. */
   _SEH2_TRY
   {
      if (ResultLength < sizeof(HCURSOR))
         ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
      ProbeForRead(ResultPointer, sizeof(HCURSOR), 1);
      gDesktopCursor = *((HCURSOR*)ResultPointer);
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      ERR("co_IntLoadDefaultCursors: bad result buffer\n");
   }
   _SEH2_END;

   return TRUE;
}

static INT iTheId = -2; // Set it out of range.

/*
 * WH_DEBUG: the callback gets the DEBUGHOOKINFO of the hook that is about to run, and with it a copy of the record the
 * lParam of that hook points to, when that is one of the flat records below (the user-mode procedure then gets an
 * lParam that is the offset of the record from the header, as for the other hooks). The lParam of a hook that
 * carries a plain value goes through as it is. A CWPSTRUCT or CWPRETSTRUCT goes alone, without what its lParam
 * points to: that lParam is 0 for a message whose lParam is a buffer and the value otherwise (Windows 10, measured:
 * the first debug hook gets 0 for WM_SETTEXT, WM_GETTEXT, WM_CREATE and WM_NCCREATE, and no readable WM_COPYDATA
 * record). The CBT_CREATEWND goes with the CREATESTRUCT and hwndInsertAfter (the user-mode side builds the
 * CBT_CREATEWND pointing at them). The lParam of the debug record of any other hook is not passed on: zero.
 * wow64win converts the same records.
 */
static UINT
IntDebugHookRecordSize(INT HookId, INT Code, LPARAM lParam)
{
    if (!lParam)
        return 0;

    switch (HookId)
    {
        case WH_CALLWNDPROC:
            return sizeof(CWPSTRUCT);
        case WH_CALLWNDPROCRET:
            return sizeof(CWPRETSTRUCT);
        case WH_CBT:
            if (Code == HCBT_CREATEWND)
                return sizeof(HOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS);
            break;
        default:
            break;
    }

    switch (HookId)
    {
        case WH_MSGFILTER:
        case WH_SYSMSGFILTER:
        case WH_GETMESSAGE:
            return sizeof(MSG);
        case WH_MOUSE:
            return sizeof(MOUSEHOOKSTRUCTEX);
        case WH_CBT:
            switch (Code)
            {
                case HCBT_MOVESIZE:
                    return sizeof(RECTL);
                case HCBT_ACTIVATE:
                    return sizeof(CBTACTIVATESTRUCT);
                case HCBT_CLICKSKIPPED:
                    return sizeof(MOUSEHOOKSTRUCT);
            }
            break;
    }
    return 0;
}

/* TRUE when the lParam of the message in a CWPSTRUCT or CWPRETSTRUCT of win32k is a buffer, not a value */
static BOOL
IntDebugHookLParamIsBuffer(UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (!lParam)
        return FALSE;
    /* lParam of the other WM_DEVICECHANGE events is a number */
    if (Msg == WM_DEVICECHANGE)
        return (wParam & 0x8000) != 0;
    /* only PBT_POWERSETTINGCHANGE carries a record; lParam of the other power events is a number */
    if (Msg == WM_POWERBROADCAST)
        return wParam == 0x8013;
    return IntMsgLParamIsBufferPointer(Msg, wParam) || IntMsgMarshalSize(Msg, lParam, NULL) != 0;
}

/* The record a debug call carries for the hook HookId: Size bytes behind the DEBUGHOOKINFO, from the lParam Src of
 * that hook. All zero if Src cannot be read. KernelRecord: Src is the record win32k made for the hook (the first
 * debug call), whose lParam of a buffer message is an address of the sender or of win32k: it goes as 0. A record a
 * caller passes to CallNextHookEx goes as it is. */
static VOID
IntDebugHookCopyRecord(INT HookId, INT Code, PVOID Dest, UINT Size, PVOID Src, BOOLEAN KernelRecord)
{
    _SEH2_TRY
    {
        if (HookId == WH_CBT && Code == HCBT_CREATEWND)
        {
            PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS pExtra = Dest;
            CBT_CREATEWNDW *pCbt = Src;

            RtlCopyMemory(&pExtra->Cs, pCbt->lpcs, sizeof(CREATESTRUCTW));
            pExtra->WndInsertAfter = pCbt->hwndInsertAfter;
        }
        else if (HookId == WH_CALLWNDPROC)
        {
            CWPSTRUCT *pCwp = Dest;

            RtlCopyMemory(Dest, Src, sizeof(CWPSTRUCT));
            if (KernelRecord && IntDebugHookLParamIsBuffer(pCwp->message, pCwp->wParam, pCwp->lParam))
                pCwp->lParam = 0;
        }
        else if (HookId == WH_CALLWNDPROCRET)
        {
            CWPRETSTRUCT *pCwpr = Dest;

            RtlCopyMemory(Dest, Src, sizeof(CWPRETSTRUCT));
            if (KernelRecord && IntDebugHookLParamIsBuffer(pCwpr->message, pCwpr->wParam, pCwpr->lParam))
                pCwpr->lParam = 0;
        }
        else
        {
            RtlCopyMemory(Dest, Src, Size);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        RtlZeroMemory(Dest, Size);
    }
    _SEH2_END;
}

static BOOL
IntDebugHookPlainLParam(INT HookId, INT Code)
{
    switch (HookId)
    {
        case WH_KEYBOARD:
        case WH_SHELL:
        case WH_FOREGROUNDIDLE:
            return TRUE;
        case WH_CBT:
            switch (Code)
            {
                case HCBT_KEYSKIPPED:
                case HCBT_MINMAX:
                case HCBT_SETFOCUS:
                case HCBT_SYSCOMMAND:
                case HCBT_DESTROYWND:
                case HCBT_QS:
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* The message buffer of a CALLWNDPROC or CALLWNDPROCRET hook call that is too large for the stack of the receiving
   thread (the arguments are copied onto it) goes into a block of this process, which is the receiver's, as for the
   window procedure in co_IntCallWindowProc; the hook gets its address (lParamSize -2). The block is tied to the
   callback memory Argument. FALSE: no block, the hook is not called */
static BOOL
IntCbHookBlock(PVOID Argument, PVOID Source, SIZE_T Size, PVOID *Block)
{
   SIZE_T BlockSize = Size;
   BOOL Copied = TRUE;

   *Block = NULL;
   /* A 32-bit process gets the address as a 32-bit value: the block lies below 2 GB there */
   if (!NT_SUCCESS(ZwAllocateVirtualMemory(NtCurrentProcess(), Block, Win32kUserViewZeroBits(PsGetCurrentProcess()),
                                           &BlockSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
   {
      *Block = NULL;
      return FALSE;
   }
   /* freed with the callback memory if the thread ends inside the callback */
   IntCbSetUserBlock(Argument, *Block);
   /* the process can change its own memory: a fault here is a hook that is not called */
   _SEH2_TRY
   {
      RtlCopyMemory(*Block, Source, Size);
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      Copied = FALSE;
   }
   _SEH2_END;
   if (!Copied)
      IntCbFreeUserBlock(Argument, Block);
   return Copied;
}

LRESULT APIENTRY
co_IntCallHookProc(INT HookId,
                   INT Code,
                   WPARAM wParam,
                   LPARAM lParam,
                   HOOKPROC Proc,
                   INT Mod,
                   ULONG_PTR offPfn,
                   BOOLEAN Ansi,
                   PUNICODE_STRING ModuleName)
{
   return co_IntCallHookProcEx(HookId, Code, wParam, lParam, Proc, Mod, offPfn, Ansi, ModuleName, FALSE);
}

LRESULT APIENTRY
co_IntCallHookProcEx(INT HookId,
                     INT Code,
                     WPARAM wParam,
                     LPARAM lParam,
                     HOOKPROC Proc,
                     INT Mod,
                     ULONG_PTR offPfn,
                     BOOLEAN Ansi,
                     PUNICODE_STRING ModuleName,
                     BOOLEAN FlatDebugRecord)
{
   ULONG ArgumentLength;
   PVOID Argument = NULL;
   LRESULT Result = 0;
   NTSTATUS Status;
   PVOID ResultPointer;
   ULONG ResultLength;
   PHOOKPROC_CALLBACK_ARGUMENTS Common;
   CBT_CREATEWNDW *CbtCreateWnd = NULL;
   PCHAR Extra;
   PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS CbtCreatewndExtra = NULL;
   PTHREADINFO pti;
   PWND pWnd;
   PMSG pMsg = NULL;
   BOOL Hit = FALSE;
   UINT lParamSize = 0;
   UINT BlockSize = 0;
   PVOID Block = NULL;
   CWPSTRUCT* pCWP = NULL;
   CWPRETSTRUCT* pCWPR = NULL;
   PDEBUGHOOKINFO pDebug = NULL;
   USER_HELD_POOL_ENTRY HeldOwnClass, HeldOwnName;
   BOOL bOwnHeldClass = FALSE, bOwnHeldName = FALSE;

   ASSERT(Proc);
   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   pti = PsGetCurrentThreadWin32Thread();
   if (pti->TIF_flags & TIF_INCLEANUP)
   {
      ERR("Thread is in cleanup and trying to call hook %d\n", Code);
      return 0;
   }

   /* The process may keep the module of the hook loaded from now on (see IntHookModuleUnused) */
   if (ModuleName && ModuleName->Buffer && offPfn)
      pti->ppi->HookModuleSent = TRUE;

   ArgumentLength = sizeof(HOOKPROC_CALLBACK_ARGUMENTS);

   switch(HookId)
   {
      case WH_CBT:
         TRACE("WH_CBT: Code %d\n", Code);
         switch(Code)
         {
            case HCBT_CREATEWND:
               pWnd = UserGetWindowObject((HWND) wParam);
               if (!pWnd)
               {
                  ERR("WH_CBT HCBT_CREATEWND wParam bad hWnd!\n");
                  goto Fault_Exit;
               }
               TRACE("HCBT_CREATEWND AnsiCreator %s, AnsiHook %s\n", pWnd->state & WNDS_ANSICREATOR ? "True" : "False", Ansi ? "True" : "False");
              // Due to KsStudio.exe, just pass the callers original pointers
              // except class which point to kernel space if not an atom.
              // Found by, Olaf Siejka
               CbtCreateWnd = (CBT_CREATEWNDW *) lParam;
               ArgumentLength += sizeof(HOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS);
               break;

            case HCBT_MOVESIZE:
               ArgumentLength += sizeof(RECTL);
               break;
            case HCBT_ACTIVATE:
               ArgumentLength += sizeof(CBTACTIVATESTRUCT);
               break;
            case HCBT_CLICKSKIPPED:
               ArgumentLength += sizeof(MOUSEHOOKSTRUCT);
               break;
/*   ATM pass on */
            case HCBT_KEYSKIPPED:
            case HCBT_MINMAX:
            case HCBT_SETFOCUS:
            case HCBT_SYSCOMMAND:
/*   These types pass through. */
            case HCBT_DESTROYWND:
            case HCBT_QS:
               break;
            default:
               ERR("Trying to call unsupported CBT hook %d\n", Code);
               goto Fault_Exit;
         }
         break;
     case WH_KEYBOARD_LL:
         ArgumentLength += sizeof(KBDLLHOOKSTRUCT);
         break;
     case WH_MOUSE_LL:
         ArgumentLength += sizeof(MSLLHOOKSTRUCT);
         break;
     case WH_MOUSE:
         ArgumentLength += sizeof(MOUSEHOOKSTRUCTEX);
         break;
     case WH_CALLWNDPROC:
     {
         pCWP = (CWPSTRUCT*) lParam;
         ArgumentLength = sizeof(CWP_Struct);
         if ( pCWP->message == WM_CREATE || pCWP->message == WM_NCCREATE )
         {
             lParamSize = sizeof(CREATESTRUCTW);
         }
         else
             lParamSize = lParamMemorySize(pCWP->message, pCWP->wParam, pCWP->lParam);
         /* too large for the stack: in a block (IntCbHookBlock) */
         if (lParamSize > CB_MAX_STACK_LPARAM)
         {
             BlockSize = lParamSize;
             lParamSize = 0;
         }
         ArgumentLength += lParamSize;
         break;
      }
      case WH_CALLWNDPROCRET:
      {
         pCWPR = (CWPRETSTRUCT*) lParam;
         ArgumentLength = sizeof(CWPR_Struct);
         if ( pCWPR->message == WM_CREATE || pCWPR->message == WM_NCCREATE )
         {
             lParamSize = sizeof(CREATESTRUCTW);
         }
         else
             lParamSize = lParamMemorySize(pCWPR->message, pCWPR->wParam, pCWPR->lParam);
         if (lParamSize > CB_MAX_STACK_LPARAM)
         {
             BlockSize = lParamSize;
             lParamSize = 0;
         }
         ArgumentLength += lParamSize;
         break;
      }
      case WH_MSGFILTER:
      case WH_SYSMSGFILTER:
      case WH_GETMESSAGE:
         ArgumentLength += sizeof(MSG);
         break;
      case WH_FOREGROUNDIDLE:
      case WH_KEYBOARD:
      case WH_SHELL:
         break;
      case WH_DEBUG:
         /* wParam: the hook that is about to run, lParam: its DEBUGHOOKINFO */
         pDebug = (PDEBUGHOOKINFO)lParam;
         if (!pDebug)
            goto Fault_Exit;
         lParamSize = IntDebugHookRecordSize((INT)wParam, pDebug->code, pDebug->lParam);
         ArgumentLength += sizeof(DEBUGHOOKINFO) + lParamSize;
         break;
      default:
         ERR("Trying to call unsupported window hook %d\n", HookId);
         goto Fault_Exit;
   }

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("HookProc callback %d failed: out of memory %d\n",HookId,ArgumentLength);
      goto Fault_Exit;
   }
   Common = (PHOOKPROC_CALLBACK_ARGUMENTS) Argument;
   Common->HookId = HookId;
   Common->Code = Code;
   Common->wParam = wParam;
   Common->lParam = lParam;
   Common->Proc = Proc;
   Common->Mod = Mod;
   Common->offPfn = offPfn;
   Common->Ansi = Ansi;
   Common->lParamSize = BlockSize ? (UINT)-2 : lParamSize;
   if (ModuleName->Buffer && ModuleName->Length)
   {
      /* Defense in depth: never copy more than the fixed array can hold,
       * leaving room for the terminating NUL (the memory is zeroed). */
      ULONG CopyLen = min((ULONG)ModuleName->Length,
                          (ULONG)(sizeof(Common->ModuleName) - sizeof(WCHAR)));
      RtlCopyMemory(&Common->ModuleName, ModuleName->Buffer, CopyLen);
      // If ModuleName->Buffer NULL while in destroy,
      //    this will make User32:Hook.c complain about not loading the library module.
      // Fix symptom for CORE-10549.
   }
   Extra = (PCHAR) Common + sizeof(HOOKPROC_CALLBACK_ARGUMENTS);

   switch(HookId)
   {
      case WH_CBT:
         switch(Code)
         { // Need to remember this is not the first time through! Call Next Hook?
            case HCBT_CREATEWND:
               CbtCreatewndExtra = (PHOOKPROC_CBT_CREATEWND_EXTRA_ARGUMENTS) Extra;
               RtlCopyMemory( &CbtCreatewndExtra->Cs, CbtCreateWnd->lpcs, sizeof(CREATESTRUCTW) );
               CbtCreatewndExtra->WndInsertAfter = CbtCreateWnd->hwndInsertAfter;
               CbtCreatewndExtra->Cs.lpszClass   = CbtCreateWnd->lpcs->lpszClass;
               CbtCreatewndExtra->Cs.lpszName    = CbtCreateWnd->lpcs->lpszName;
               Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
               //ERR("HCBT_CREATEWND: hWnd %p Csw %p Name %p Class %p\n", Common->wParam, CbtCreateWnd->lpcs, CbtCreateWnd->lpcs->lpszName, CbtCreateWnd->lpcs->lpszClass);
               break;
            case HCBT_CLICKSKIPPED:
               RtlCopyMemory(Extra, (PVOID) lParam, sizeof(MOUSEHOOKSTRUCT));
               Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
               break;
            case HCBT_MOVESIZE:
               RtlCopyMemory(Extra, (PVOID) lParam, sizeof(RECTL));
               Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
               break;
            case HCBT_ACTIVATE:
               RtlCopyMemory(Extra, (PVOID) lParam, sizeof(CBTACTIVATESTRUCT));
               Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
               break;
         }
         break;
      case WH_KEYBOARD_LL:
         RtlCopyMemory(Extra, (PVOID) lParam, sizeof(KBDLLHOOKSTRUCT));
         Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
         break;
      case WH_MOUSE_LL:
         RtlCopyMemory(Extra, (PVOID) lParam, sizeof(MSLLHOOKSTRUCT));
         Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
         break;
      case WH_MOUSE:
         RtlCopyMemory(Extra, (PVOID) lParam, sizeof(MOUSEHOOKSTRUCTEX));
         Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
         break;
      case WH_CALLWNDPROC:
      {
         PCWP_Struct pcwps = (PCWP_Struct)Common;
         RtlCopyMemory( &pcwps->cwps, pCWP, sizeof(CWPSTRUCT));
         /* For CALLWNDPROC and CALLWNDPROCRET, we must be wary of the fact that
          * lParam could be a pointer to a buffer. This buffer must be exported
          * to user space too */
         if ( lParamSize )
         {
             /* lParam is a buffer of the kernel here (NtUserMessageCall copies the one of a caller in user
                mode); a bad one still fails the hook call rather than the system */
             _SEH2_TRY
             {
                 RtlCopyMemory( &pcwps->Extra, (PVOID)pCWP->lParam, lParamSize );
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                 Hit = TRUE;
             }
             _SEH2_END;
             if (Hit)
                goto Fault_Exit;
         }
         else if (BlockSize)
         {
             if (!IntCbHookBlock(Argument, (PVOID)pCWP->lParam, BlockSize, &Block))
                goto Fault_Exit;
             pcwps->cwps.lParam = (LPARAM)Block;
         }
      }
         break;
      case WH_CALLWNDPROCRET:
      {
         PCWPR_Struct pcwprs = (PCWPR_Struct)Common;
         RtlCopyMemory( &pcwprs->cwprs, pCWPR, sizeof(CWPRETSTRUCT));
         if ( lParamSize )
         {
             _SEH2_TRY
             {
                 RtlCopyMemory( &pcwprs->Extra, (PVOID)pCWPR->lParam, lParamSize );
             }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
             {
                 Hit = TRUE;
             }
             _SEH2_END;
             if (Hit)
                goto Fault_Exit;
         }
         else if (BlockSize)
         {
             if (!IntCbHookBlock(Argument, (PVOID)pCWPR->lParam, BlockSize, &Block))
                goto Fault_Exit;
             pcwprs->cwprs.lParam = (LPARAM)Block;
         }
      }
         break;
      case WH_MSGFILTER:
      case WH_SYSMSGFILTER:
      case WH_GETMESSAGE:
         pMsg = (PMSG)lParam;
         RtlCopyMemory(Extra, (PVOID) pMsg, sizeof(MSG));
         Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
         break;
      case WH_FOREGROUNDIDLE:
      case WH_KEYBOARD:
      case WH_SHELL:
         break;
      case WH_DEBUG:
      {
         PDEBUGHOOKINFO pOut = (PDEBUGHOOKINFO)Extra;

         *pOut = *pDebug;
         if (lParamSize)
         {
            pOut->lParam = (LPARAM)((PCHAR)(pOut + 1) - (PCHAR)Common);
            IntDebugHookCopyRecord((INT)wParam, pDebug->code, pOut + 1, lParamSize, (PVOID)pDebug->lParam,
                                   !FlatDebugRecord);
         }
         else if (!IntDebugHookPlainLParam((INT)wParam, pDebug->code))
         {
            pOut->lParam = 0;
         }
         Common->lParam = (LPARAM) (Extra - (PCHAR) Common);
         break;
      }
   }

   /* The creation data of the hooks that follow the first: the class name and window name in the form of THIS hook, made from what the
      hook before it left (a pointer it swapped in, the text it changed in place), captured once */
   {
      LPCREATESTRUCTW pCsOut = NULL;
      HWND hwndCreate = NULL;

      if (HookId == WH_CBT && Code == HCBT_CREATEWND && CbtCreatewndExtra)
      {
         pCsOut = &CbtCreatewndExtra->Cs;
         hwndCreate = (HWND)wParam;
      }
      else if (HookId == WH_CALLWNDPROC && (pCWP->message == WM_CREATE || pCWP->message == WM_NCCREATE) && lParamSize)
      {
         pCsOut = (LPCREATESTRUCTW)&((PCWP_Struct)Common)->Extra;
         hwndCreate = pCWP->hwnd;
      }
      else if (HookId == WH_CALLWNDPROCRET && (pCWPR->message == WM_CREATE || pCWPR->message == WM_NCCREATE) && lParamSize)
      {
         pCsOut = (LPCREATESTRUCTW)&((PCWPR_Struct)Common)->Extra;
         hwndCreate = pCWPR->hwnd;
      }
      if (pCsOut)
      {
         PVOID pOwnClass, pOwnName;
         BOOL bOwnFailed, bOwnSkip;

         /* The creation event of a window the thread is making has its frame while its hooks run. Without it, what the hook before
            left in the data cannot be checked: the hook is not called (a creation message a program sends has no frame and is
            not the creation of a window: only the creation event itself is held to it) */
         if (HookId == WH_CBT && !IntCreateHookFrameExists(HookId, hwndCreate))
         {
            Result = 0;
            goto Fault_Exit;
         }
         if (!IntCreateHookDataReadable(HookId, hwndCreate, Ansi, pCsOut->lpszClass, pCsOut->lpszName))
         {
            /* what the hook before left in the data cannot be read: this hook is not called */
            Result = 0;
            goto Fault_Exit;
         }
         if (IntCreateHookOwnStrings(HookId, hwndCreate, Ansi, pCsOut->lpszClass, pCsOut->lpszName, &pOwnClass, &pOwnName, &bOwnFailed, &bOwnSkip))
         {
            /* an atom or no name stays as it is in the copy */
            if (pOwnClass) pCsOut->lpszClass = pOwnClass;
            if (pOwnName) pCsOut->lpszName = pOwnName;
            if (pOwnClass) UserHoldPoolCo(pOwnClass, USER_HELD_HOOK_STRING, &HeldOwnClass);
            if (pOwnName) UserHoldPoolCo(pOwnName, USER_HELD_HOOK_STRING, &HeldOwnName);
            bOwnHeldClass = pOwnClass != NULL;
            bOwnHeldName = pOwnName != NULL;
         }
         else if (bOwnSkip)
         {
            /* the same, found when the copy in the form of this hook was made */
            Result = 0;
            goto Fault_Exit;
         }
         else if (bOwnFailed)
         {
            /* The copy for this hook cannot be made (no memory in the process): the hook gets the strings as the hook before it got them
               (what the hooks did before there was one copy per hook), and the chain goes on. The window and the hooks that follow
               are not affected: each of them asks for its own copy again */
            TRACE("No copy of the creation strings for hook %d\n", HookId);
         }
      }
   }

   ResultPointer = NULL;
   ResultLength = ArgumentLength;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_HOOKPROC,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   if (bOwnHeldName) UserFreePoolCo(&HeldOwnName);
   if (bOwnHeldClass) UserFreePoolCo(&HeldOwnClass);

   if (!NT_SUCCESS(Status))
   {
      if ( iTheId != HookId ) // Hook ID can change.
      {
          ERR("Failure to make Callback %d! Status 0x%x ArgumentLength %d\n",HookId,Status,ArgumentLength);
          iTheId = HookId;
      }
      goto Fault_Exit;
   }

   if (ResultPointer && ResultLength >= ArgumentLength)
   {
      _SEH2_TRY
      {
         /* The result is a block of user memory the callback returns (user32 gives back its arguments) */
         ProbeForRead(ResultPointer, ArgumentLength, 1);
         /* Simulate old behaviour: copy into our local buffer */
         RtlMoveMemory(Argument, ResultPointer, ArgumentLength);
         Result = Common->Result;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Result = 0;
         Hit = TRUE;
      }
      _SEH2_END;
      /* Nothing of a result that could not be read goes back to the records of the caller */
      if (Hit)
         goto Fault_Exit;
   }
   else
   {
      ERR("ERROR: Hook %d Code %d ResultPointer 0x%p ResultLength %u\n",HookId,Code,ResultPointer,ResultLength);
      Result = 0;
      goto Fault_Exit;
   }

   /* Support write backs: the records are the kernel's (co_UserCallNextHookEx passes copies of the caller's ones
      and writes them back under probes) */
   switch (HookId)
   {
      case WH_CBT:
      {
         switch (Code)
         {
            case HCBT_CREATEWND:
               if (CbtCreatewndExtra)
               {/*
                  The parameters could have been changed, include the coordinates
                  and dimensions of the window. We copy it back.
                 */
                  CbtCreateWnd->hwndInsertAfter = CbtCreatewndExtra->WndInsertAfter;
                  CbtCreateWnd->lpcs->x  = CbtCreatewndExtra->Cs.x;
                  CbtCreateWnd->lpcs->y  = CbtCreatewndExtra->Cs.y;
                  CbtCreateWnd->lpcs->cx = CbtCreatewndExtra->Cs.cx;
                  CbtCreateWnd->lpcs->cy = CbtCreatewndExtra->Cs.cy;
               }
            break;
            case HCBT_MOVESIZE:
               if (Extra && lParam)
               {
                  RtlCopyMemory((PVOID) lParam, Extra, sizeof(RECTL));
               }
            break;
         }
      }
      // "The GetMsgProc hook procedure can examine or modify the message."
      case WH_GETMESSAGE:
         if (pMsg)
         {
            RtlCopyMemory((PVOID) pMsg, Extra, sizeof(MSG));
         }
         break;
   }

Fault_Exit:
   if (Hit)
   {
      ERR("Exception CallHookProc HookId %d Code %d\n",HookId,Code);
   }
   /* nothing of the block goes back: the hook's message buffer is a copy */
   if (Block) IntCbFreeUserBlock(Argument, &Block);
   if (Argument) IntCbFreeMemory(Argument);

   return Result;
}

//
// Events are notifications w/o results.
//
LRESULT
APIENTRY
co_IntCallEventProc(HWINEVENTHOOK hook,
                           DWORD event,
                             HWND hWnd,
                         LONG idObject,
                          LONG idChild,
                   DWORD dwEventThread,
                   DWORD dwmsEventTime,
                     WINEVENTPROC Proc,
                               INT_PTR Mod,
                     ULONG_PTR offPfn,
                     PUNICODE_STRING ModuleName)
{
   LRESULT Result = 0;
   NTSTATUS Status;
   PEVENTPROC_CALLBACK_ARGUMENTS Common;
   ULONG ArgumentLength, ResultLength, NameLength = 0;
   PVOID Argument, ResultPointer;
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

   /* The events of a thread's own cleanup (EVENT_OBJECT_DESTROY of the windows it leaves) come after its
      DLLs were told that it detaches and its TLS was freed: an in-context procedure must not run in it any
      more (as co_IntCallHookProc for the hooks) */
   if (pti->TIF_flags & TIF_INCLEANUP)
   {
      TRACE("Thread is in cleanup, no in-context event procedure for event 0x%lx\n", event);
      return 0;
   }

   /* An in-context hook runs in a process that may not have the DLL loaded: its path follows the arguments
      as a NUL-terminated string, for user32 to load it by name */
   if (ModuleName && ModuleName->Buffer && ModuleName->Length)
      NameLength = ModuleName->Length + sizeof(WCHAR);

   ArgumentLength = sizeof(EVENTPROC_CALLBACK_ARGUMENTS) + NameLength;

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("EventProc callback failed: out of memory\n");
      return 0;
   }
   Common = (PEVENTPROC_CALLBACK_ARGUMENTS) Argument;
   Common->hook = hook;
   Common->event = event;
   Common->hwnd = hWnd;
   Common->idObject = idObject;
   Common->idChild = idChild;
   Common->dwEventThread = dwEventThread;
   Common->dwmsEventTime = dwmsEventTime;
   Common->Proc = Proc;
   Common->Mod = Mod;
   Common->offPfn = offPfn;
   if (NameLength)
   {
      PWCHAR Name = (PWCHAR)(Common + 1);
      RtlCopyMemory(Name, ModuleName->Buffer, ModuleName->Length);
      Name[ModuleName->Length / sizeof(WCHAR)] = UNICODE_NULL;
   }

   ResultPointer = NULL;
   ResultLength = sizeof(LRESULT);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_EVENTPROC,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   IntCbFreeMemory(Argument);

   if (!NT_SUCCESS(Status))
   {
      return 0;
   }

   return Result;
}

//
// Callback Load Menu and results.
//
HMENU
APIENTRY
co_IntCallLoadMenu( HINSTANCE hModule,
                    PUNICODE_STRING pMenuName )
{
   LRESULT Result = 0;
   NTSTATUS Status;
   PLOADMENU_CALLBACK_ARGUMENTS Common;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;

   ArgumentLength = sizeof(LOADMENU_CALLBACK_ARGUMENTS);

   ArgumentLength += pMenuName->Length + sizeof(WCHAR);

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("LoadMenu callback failed: out of memory\n");
      return 0;
   }
   Common = (PLOADMENU_CALLBACK_ARGUMENTS) Argument;

   Common->hModule = hModule;
   if (pMenuName->Length)
      RtlCopyMemory(&Common->MenuName, pMenuName->Buffer, pMenuName->Length);
   else
      Common->InterSource = pMenuName->Buffer;

   ResultPointer = NULL;
   ResultLength = sizeof(LRESULT);

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_LOADMENU,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   if (NT_SUCCESS(Status))
   {
      /* SECURITY: ResultPointer is a user-mode result buffer; probe/guard it. */
      _SEH2_TRY
      {
         if (ResultLength < sizeof(LRESULT))
            ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
         ProbeForRead(ResultPointer, sizeof(LRESULT), 1);
         Result = *(LRESULT*)ResultPointer;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Result = 0;
      }
      _SEH2_END;
   }
   else
   {
      Result = 0;
   }

   IntCbFreeMemory(Argument);

   return (HMENU)Result;
}

NTSTATUS
APIENTRY
co_IntClientThreadSetup(VOID)
{
   NTSTATUS Status;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;

   /* Do not allow the desktop thread to do callback to user mode */
   ASSERT(PsGetCurrentThreadWin32Thread() != gptiDesktopThread);

   ArgumentLength = ResultLength = 0;
   Argument = ResultPointer = NULL;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_CLIENTTHREADSTARTUP,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   UserEnterCo();

   return Status;
}

HANDLE FASTCALL
co_IntCopyImage(HANDLE hnd, UINT type, INT desiredx, INT desiredy, UINT flags)
{
   HANDLE Handle;
   NTSTATUS Status;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;
   PCOPYIMAGE_CALLBACK_ARGUMENTS Common;

   ArgumentLength = ResultLength = 0;
   Argument = ResultPointer = NULL;

   ArgumentLength = sizeof(COPYIMAGE_CALLBACK_ARGUMENTS);

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("CopyImage callback failed: out of memory\n");
      return 0;
   }
   Common = (PCOPYIMAGE_CALLBACK_ARGUMENTS) Argument;

   Common->hImage = hnd;
   Common->uType = type;
   Common->cxDesired = desiredx;
   Common->cyDesired = desiredy;
   Common->fuFlags = flags;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_COPYIMAGE,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);


   UserEnterCo();

   if (NT_SUCCESS(Status))
   {
      /* SECURITY: ResultPointer is a user-mode result buffer; probe/guard it. */
      _SEH2_TRY
      {
         if (ResultLength < sizeof(HANDLE))
            ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
         ProbeForRead(ResultPointer, sizeof(HANDLE), 1);
         Handle = *(HANDLE*)ResultPointer;
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         Handle = NULL;
      }
      _SEH2_END;
   }
   else
   {
      ERR("CopyImage callback failed!\n");
      Handle = NULL;
   }

   IntCbFreeMemory(Argument);

   return Handle;
}

BOOL
APIENTRY
co_IntGetCharsetInfo(LCID Locale, PCHARSETINFO pCs)
{
   NTSTATUS Status;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;
   PGET_CHARSET_INFO Common;

   ArgumentLength = sizeof(GET_CHARSET_INFO);

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("GetCharsetInfo callback failed: out of memory\n");
      return 0;
   }
   Common = (PGET_CHARSET_INFO) Argument;

   Common->Locale = Locale;

   ResultPointer = NULL;
   ResultLength = ArgumentLength;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_GETCHARSETINFO,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);

   if (NT_SUCCESS(Status))
   {
      _SEH2_TRY
      {
         /* The result is a block of user memory the callback returns (user32 gives back its arguments) */
         if (ResultLength < ArgumentLength)
            ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
         ProbeForRead(ResultPointer, ArgumentLength, 1);
         /* Need to copy into our local buffer */
         RtlMoveMemory(Argument, ResultPointer, ArgumentLength);
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         ERR("Failed to copy result from user mode!\n");
         Status = _SEH2_GetExceptionCode();
      }
      _SEH2_END;
   }

   UserEnterCo();

   RtlCopyMemory(pCs, &Common->Cs, sizeof(CHARSETINFO));

   IntCbFreeMemory(Argument);

   if (!NT_SUCCESS(Status))
   {
      ERR("GetCharsetInfo Failed!!\n");
      return FALSE;
   }

   return TRUE;
}

BOOL FASTCALL
co_IntSetWndIcons(VOID)
{
   NTSTATUS Status;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;
   PSETWNDICONS_CALLBACK_ARGUMENTS Common;

   ResultPointer = NULL;
   ResultLength = ArgumentLength = sizeof(SETWNDICONS_CALLBACK_ARGUMENTS);

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("Set Window Icons callback failed: out of memory\n");
      return FALSE;
   }
   Common = (PSETWNDICONS_CALLBACK_ARGUMENTS) Argument;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_SETWNDICONS,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);


   UserEnterCo();

   if (!NT_SUCCESS(Status))
   {
      ERR("Set Window Icons callback failed!\n");
      IntCbFreeMemory(Argument);
      return FALSE;
   }

   /* SECURITY: ResultPointer is a user-mode result buffer; probe/guard the read
      before consuming the icon handles out of it. */
   _SEH2_TRY
   {
      if (ResultLength < ArgumentLength)
         ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
      ProbeForRead(ResultPointer, ArgumentLength, 1);
      RtlMoveMemory(Common, ResultPointer, ArgumentLength);
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      ERR("Set Window Icons callback: bad result buffer\n");
      IntCbFreeMemory(Argument);
      _SEH2_YIELD(return FALSE);
   }
   _SEH2_END;
   gpsi->hIconSmWindows = Common->hIconSmWindows;
   gpsi->hIconWindows   = Common->hIconWindows;

   IntLoadSystenIcons(Common->hIconSample,   OIC_SAMPLE);
   IntLoadSystenIcons(Common->hIconHand,     OIC_HAND);
   IntLoadSystenIcons(Common->hIconQuestion, OIC_QUES);
   IntLoadSystenIcons(Common->hIconBang,     OIC_BANG);
   IntLoadSystenIcons(Common->hIconNote,     OIC_NOTE);
   IntLoadSystenIcons(gpsi->hIconWindows,    OIC_WINLOGO);
   IntLoadSystenIcons(gpsi->hIconSmWindows,  OIC_INTERNAL_WINSMALL);

   ERR("hIconSmWindows %p hIconWindows %p \n",gpsi->hIconSmWindows,gpsi->hIconWindows);

   IntCbFreeMemory(Argument);

   return TRUE;
}

VOID FASTCALL
co_IntDeliverUserAPC(VOID)
{
   ULONG ResultLength;
   PVOID ResultPointer;
   NTSTATUS Status;
   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_DELIVERUSERAPC,
                               0,
                               0,
                               &ResultPointer,
                               &ResultLength);


   UserEnterCo();

   if (!NT_SUCCESS(Status))
   {
      ERR("Delivering User APC callback failed!\n");
   }
}

VOID FASTCALL
co_IntSetupOBM(VOID)
{
   NTSTATUS Status;
   ULONG ArgumentLength, ResultLength;
   PVOID Argument, ResultPointer;
   PSETOBM_CALLBACK_ARGUMENTS Common;

   ResultPointer = NULL;
   ResultLength = ArgumentLength = sizeof(SETOBM_CALLBACK_ARGUMENTS);

   Argument = IntCbAllocateMemory(ArgumentLength);
   if (NULL == Argument)
   {
      ERR("Set Window Icons callback failed: out of memory\n");
      return;
   }
   Common = (PSETOBM_CALLBACK_ARGUMENTS) Argument;

   UserLeaveCo();

   Status = KeUserModeCallback(USER32_CALLBACK_SETOBM,
                               Argument,
                               ArgumentLength,
                               &ResultPointer,
                               &ResultLength);


   UserEnterCo();

   if (!NT_SUCCESS(Status))
   {
      ERR("Set Window Icons callback failed!\n");
      IntCbFreeMemory(Argument);
      return;
   }

   /* SECURITY: ResultPointer is a user-mode result buffer; probe/guard it. */
   _SEH2_TRY
   {
      if (ResultLength < ArgumentLength)
         ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
      ProbeForRead(ResultPointer, ArgumentLength, 1);
      RtlMoveMemory(Common, ResultPointer, ArgumentLength);
   }
   _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
   {
      ERR("SetOBM callback: bad result buffer\n");
      IntCbFreeMemory(Argument);
      _SEH2_YIELD(return);
   }
   _SEH2_END;
   RtlCopyMemory(gpsi->oembmi, Common->oembmi, sizeof(gpsi->oembmi));

   IntCbFreeMemory(Argument);
}

//
//  Called from Kernel GDI sides, no UserLeave/EnterCo required.
//
LRESULT
APIENTRY
co_UserCBClientPrinterThunk( PVOID pkt, INT InSize, PVOID pvOutData, INT OutSize )
{
   NTSTATUS Status;
   PVOID ResultPointer = NULL;
   ULONG ResultLength = (OutSize > 0) ? (ULONG)OutSize : 0;
   ULONG CopyLength;

   Status = KeUserModeCallback( USER32_CALLBACK_UMPD,
                                pkt,
                                InSize,
                               &ResultPointer,
                               &ResultLength );


   if (!NT_SUCCESS(Status))
   {
      ERR("User UMPD callback failed!\n");
      return 1;
   }

   /* SECURITY: ResultLength is overwritten by the user-mode callback return
      (NtCallbackReturn) and is fully attacker-controlled. The previous code fed
      it straight back as the RtlMoveMemory length into pvOutData - a fixed-size
      kernel buffer declared by the (kernel GDI) caller as OutSize bytes - giving
      an unbounded out-of-bounds write. Clamp the copy to the caller's OutSize
      and guard the read of the user result buffer with SEH (Astra static audit
      #8, pre-existing; not dynamically confirmed). */
   CopyLength = ResultLength;
   if (OutSize <= 0)
      CopyLength = 0;
   else if (CopyLength > (ULONG)OutSize)
      CopyLength = (ULONG)OutSize;

   if (CopyLength != 0 && pvOutData != NULL && ResultPointer != NULL)
   {
      _SEH2_TRY
      {
         ProbeForRead(ResultPointer, CopyLength, 1);
         RtlMoveMemory( pvOutData, ResultPointer, CopyLength );
      }
      _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
      {
         /* pvOutData may be partly written; report failure rather than a
            spurious success with a half-populated output buffer. */
         ERR("UMPD callback: bad user result buffer\n");
         _SEH2_YIELD(return 1);
      }
      _SEH2_END;
   }

   return 0;
}

DWORD
APIENTRY
co_IntImmProcessKey(HWND hWnd, HKL hKL, UINT vKey, LPARAM lParam, DWORD dwHotKeyID)
{
    DWORD ret = 0;
    NTSTATUS Status;
    ULONG ResultLength = sizeof(DWORD);
    PVOID ResultPointer = NULL;
    IMMPROCESSKEY_CALLBACK_ARGUMENTS Common;

    RtlZeroMemory(&Common, sizeof(Common));
    Common.hWnd = hWnd;
    Common.hKL = hKL;
    Common.vKey = vKey;
    Common.lParam = lParam;
    Common.dwHotKeyID = dwHotKeyID;

    UserLeaveCo();
    Status = KeUserModeCallback(USER32_CALLBACK_IMMPROCESSKEY,
                                &Common,
                                sizeof(Common),
                                &ResultPointer,
                                &ResultLength);
    UserEnterCo();

    if (NT_SUCCESS(Status))
    {
        /* SECURITY: ResultPointer is a user-mode result buffer; probe/guard it. */
        _SEH2_TRY
        {
            if (ResultLength < sizeof(DWORD))
                ExRaiseStatus(STATUS_INFO_LENGTH_MISMATCH);
            ProbeForRead(ResultPointer, sizeof(DWORD), 1);
            ret = *(LPDWORD)ResultPointer;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ret = 0;
        }
        _SEH2_END;
    }

    return ret;
}

BOOL
APIENTRY
co_ClientImmLoadLayout(
    _In_ HKL hKL,
    _Inout_ PIMEINFOEX pImeInfoEx)
{
    BOOL ret;
    NTSTATUS Status;
    IMMLOADLAYOUT_CALLBACK_ARGUMENTS Common = { hKL };
    ULONG ResultLength = sizeof(IMMLOADLAYOUT_CALLBACK_OUTPUT);
    PIMMLOADLAYOUT_CALLBACK_OUTPUT ResultPointer = NULL;

    RtlZeroMemory(pImeInfoEx, sizeof(IMEINFOEX));

    UserLeaveCo();
    Status = KeUserModeCallback(USER32_CALLBACK_IMMLOADLAYOUT,
                                &Common,
                                sizeof(Common),
                                (PVOID*)&ResultPointer,
                                &ResultLength);
    UserEnterCo();

    if (!NT_SUCCESS(Status) || !ResultPointer ||
        ResultLength != sizeof(IMMLOADLAYOUT_CALLBACK_OUTPUT))
    {
        ERR("0x%lX, %p, %lu\n", Status, ResultPointer, ResultLength);
        return FALSE;
    }

    _SEH2_TRY
    {
        ProbeForRead(ResultPointer, ResultLength, 1);
        ret = ResultPointer->ret;
        if (ret)
            RtlCopyMemory(pImeInfoEx, &ResultPointer->iiex, sizeof(IMEINFOEX));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ret = FALSE;
    }
    _SEH2_END;

    return ret;
}

/* EOF */

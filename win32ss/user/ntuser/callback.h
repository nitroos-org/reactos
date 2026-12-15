#pragma once

LRESULT APIENTRY
co_IntCallWindowProc(WNDPROC Proc,
                  BOOLEAN IsAnsiProc,
                  HWND Wnd,
                  UINT Message,
                  WPARAM wParam,
                  LPARAM lParam,
                  INT lParamBufferSize);

#if DBG
/* Debug builds only: ExtEscape code that makes the allocation of one window procedure callback buffer of the calling
   thread fail (co_IntCallWindowProc, a message with an lParam buffer: WM_NCCREATE, WM_CREATE, WM_GETMINMAXINFO, ...).
   Input: a LONG, the number of such allocations to let through first; -1 disarms. Returns 2 if a failure was
   injected since the previous call, 1 if not, -1 on bad input. */
#define USER_DBG_ESCAPE_FAIL_WNDPROC_CALLBACK 0x7FFE4342
INT FASTCALL IntDbgArmWndProcCallbackFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
#endif

VOID APIENTRY
co_IntCallSentMessageCallback(SENDASYNCPROC CompletionCallback,
			    HWND hWnd,
			    UINT Msg,
			    ULONG_PTR CompletionCallbackContext,
			    LRESULT Result);


HMENU APIENTRY
co_IntLoadSysMenuTemplate(VOID);

BOOL APIENTRY
co_IntLoadDefaultCursors(VOID);

LRESULT APIENTRY
co_IntCallHookProc(INT HookId,
                INT Code,
                WPARAM wParam,
                LPARAM lParam,
                HOOKPROC Proc,
                INT Mod,
                ULONG_PTR offPfn,
                BOOLEAN Ansi,
                PUNICODE_STRING ModuleName);

/* FlatDebugRecord: a WH_DEBUG call whose record (DEBUGHOOKINFO lParam) is a flat copy of the record of a caller in
   user mode: it goes on as it is, with its pointers as values. Without it the record is the one win32k made for the
   hook (the first debug call): the lParam of a buffer message in a CWPSTRUCT or CWPRETSTRUCT goes as 0. In neither
   case is anything the record points to read */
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
                     BOOLEAN FlatDebugRecord);

LRESULT APIENTRY
co_IntCallEventProc(HWINEVENTHOOK hook,
                           DWORD event,
                             HWND hwnd,
                         LONG idObject,
                          LONG idChild,
                   DWORD dwEventThread,
                   DWORD dwmsEventTime,
                     WINEVENTPROC Proc,
                               INT_PTR Mod,
                     ULONG_PTR offPfn,
                     PUNICODE_STRING ModuleName);

VOID FASTCALL
IntCleanupThreadCallbacks(PTHREADINFO W32Thread);

PVOID FASTCALL
IntCbAllocateMemory(ULONG Size);

VOID FASTCALL
IntCbFreeMemory(PVOID Data);

HMENU APIENTRY co_IntCallLoadMenu(HINSTANCE,PUNICODE_STRING);

NTSTATUS APIENTRY co_IntClientThreadSetup(VOID);

BOOL
NTAPI
co_IntClientLoadLibrary(PUNICODE_STRING strLibName,
                        PUNICODE_STRING strInitFunc,
                        BOOL Unload,
                        BOOL ApiHook);

BOOL
APIENTRY
co_IntGetCharsetInfo(LCID Locale, PCHARSETINFO pCs);

HANDLE FASTCALL co_IntCopyImage(HANDLE,UINT,INT,INT,UINT);

BOOL FASTCALL co_IntSetWndIcons(VOID);
VOID FASTCALL co_IntDeliverUserAPC(VOID);
VOID FASTCALL co_IntSetupOBM(VOID);
BOOL FASTCALL IntMsgCreateStructW(PWND,CREATESTRUCTW*,CREATESTRUCTW*,PVOID*,PVOID*);

DWORD
APIENTRY
co_IntImmProcessKey(HWND hWnd, HKL hKL, UINT vKey, LPARAM lParam, DWORD dwHotKeyID);

BOOL
APIENTRY
co_ClientImmLoadLayout(
    _In_ HKL hKL,
    _Inout_ PIMEINFOEX pImeInfoEx);

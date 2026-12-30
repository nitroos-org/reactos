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
/* The size of the record co_IntCallHookProcEx copies from the lParam of a DEBUGHOOKINFO for the hook HookId
   (0: none). Whoever passes a record that came from user mode passes a kernel copy of at least this size */
UINT
IntDebugHookRecordSize(INT HookId, INT Code, LPARAM lParam);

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

/* The creation data that a thread passes to its WH_CBT, WH_CALLWNDPROC and WH_CALLWNDPROCRET hooks: the kernel's own class name and window name,
   kept while the hooks run so that each hook of the chain gets them in the form of its own SetWindowsHookEx call */
/* The longest string that a hook can leave in the creation data and that the hooks after it still get: Windows 10 was measured with a class
   name and a window name of 500000 characters (a window name of 70000 characters in every form pair), whole at the next hook. The bound keeps
   one hook from asking for an unbounded block of the kernel */
#define CREATE_HOOK_CAPTURE_MAX_CHARS 0x400000   /* also the budget of characters of all the captures of one creation event */

typedef struct _CREATEHOOKFRAME
{
    struct _CREATEHOOKFRAME *Next;
    HWND hwnd;
    INT HookId;
    PUNICODE_STRING Class;
    PLARGE_STRING Name;
    BOOL PrimaryAnsi;
    UINT Event;     /* HCBT_CREATEWND, or the creation message of a window procedure hook: the event the frame is for */
    BOOL Dead;      /* a string a hook left faulted: the hooks after it are not called, and nothing more is read for this frame */
    ULONG Budget;   /* characters of hook strings that may still be captured for this frame (bounds the time under the lock) */
    BOOL Called;    /* a hook of the chain has been given the data of this frame */
    BOOL CurAnsi;   /* the form of the strings the last hook left in the data: that of the hook before the one that is called next */
} CREATEHOOKFRAME, *PCREATEHOOKFRAME;

VOID FASTCALL IntCreateHookFrameEnter(_Out_ PCREATEHOOKFRAME Frame, _In_ PWND Window, _In_ INT HookId, _In_ UINT Event, _In_ CREATESTRUCTW *Cs);
VOID FASTCALL IntCreateHookFrameLeave(_In_ PCREATEHOOKFRAME Frame);
BOOL FASTCALL IntCreateHookOwnStrings(_In_ INT HookId, _In_ HWND hwnd, _In_ BOOL Ansi, _In_opt_ const VOID * InClass, _In_opt_ const VOID * InName, _Out_ PVOID *ppClass, _Out_ PVOID *ppName, _Out_ PBOOL pbFailed, _Out_ PBOOL pbSkip);
BOOL FASTCALL IntCreateHookFrameExists(_In_ INT HookId, _In_ HWND hwnd);
BOOL FASTCALL IntCreateHookDataReadable(_In_ INT HookId, _In_ HWND hwnd, _In_ BOOL Ansi, _In_opt_ const VOID * InClass, _In_opt_ const VOID * InName);
VOID FASTCALL IntCreateHookFrameNoteForm(_In_ INT HookId, _In_ BOOL Ansi, _In_ UINT Event, _In_opt_ HWND hwnd);
PVOID FASTCALL IntCreateHookNameBack(_In_ PWND Window, _In_ PCREATEHOOKFRAME Frame, _In_opt_ PVOID pszName, _Out_opt_ PLARGE_STRING pEdited);

DWORD
APIENTRY
co_IntImmProcessKey(HWND hWnd, HKL hKL, UINT vKey, LPARAM lParam, DWORD dwHotKeyID);

BOOL
APIENTRY
co_ClientImmLoadLayout(
    _In_ HKL hKL,
    _Inout_ PIMEINFOEX pImeInfoEx);

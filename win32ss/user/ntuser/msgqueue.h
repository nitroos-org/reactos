#pragma once

#define MSQ_HUNG        5000
/* A process that has not shown a window is not judged for hung sends this long after its start */
#define MSQ_APPSTARTING_TIMEOUT 30000
#define MSQ_NORMAL      0
#define MSQ_ISHOOK      1
#define MSQ_INJECTMODULE 2
#define MSQ_UNLOADHOOKMODULE 3   /* lParam: a pack made by IntHookModuleUnused, the receiver frees it */

typedef struct _USER_MESSAGE
{
  LIST_ENTRY ListEntry;
  MSG Msg;
  DWORD QS_Flags;
  LONG_PTR ExtraInfo;
  DWORD dwQEvent;
  PTHREADINFO pti;
  BOOLEAN Counted;  // counted in pti->cPostedMessages
  BOOLEAN CountedEvent;  // an out-of-context win event, counted in pti->cPostedEvents
  /* The DDE data a peek took out of ExtraInfo to unpack it (msgqueue.c MsqDdeTakeData). No look at the queue of this
     thread runs while the entry is being unpacked: the get callback (user32 unpack_dde_message, and the WoW64 thunk
     before it) only allocates and copies global memory and records a pair under a critical section; it makes no call
     that takes or dispatches messages */
  LONG_PTR DdeUnpacking;
} USER_MESSAGE, *PUSER_MESSAGE;

/* Messages that can wait in the posted queue of one thread (Windows: USERPostMessageLimit, default 10000) */
#define USER_POST_MESSAGE_LIMIT 10000
#define USER_POST_MESSAGE_LIMIT_MIN 4000
extern ULONG gUserPostMessageLimit;

struct _USER_MESSAGE_QUEUE;

typedef struct _USER_SENT_MESSAGE
{
  LIST_ENTRY ListEntry;
  MSG Msg;
  DWORD QS_Flags;  // Original QS bits used to create this message.
  PKEVENT pkCompletionEvent;
  LRESULT lResult;
  DWORD flags;
  PTHREADINFO ptiSender;
  PTHREADINFO ptiReceiver;
  SENDASYNCPROC CompletionCallback;
  PTHREADINFO ptiCallBackSender;
  ULONG_PTR CompletionCallbackContext;
  INT HookMessage;
  BOOL HasPackedLParam;
  /* lParam is the kernel buffer of a control message of the sender for a window of another process
     (USER_MSG_MARSHAL): its size, and whether the receiver's results go back into it */
  SIZE_T MarshalSize;
  BOOL MarshalWrite;
  KEVENT CompletionEvent;
} USER_SENT_MESSAGE, *PUSER_SENT_MESSAGE;

#define SMF_RECEIVERDIED    0x00000002
#define SMF_SENDERDIED      0x00000004
#define SMF_RECEIVERFREE    0x00000008
#define SMF_RECEIVEDMESSAGE 0x00000010
#define SMF_RECEIVERBUSY    0x00004000

/*
   A walk of a queue's hardware message list that calls out (hooks, sent messages) while it
   holds a node. It lives on the walker's stack, is linked into the queue and into the thread,
   and holds a reference on the queue. Every removal from the list moves pNext past the node
   it removes and clears pCurrent if that is the node, so the walk never touches freed memory.
   A thread that dies inside a callout abandons its walks; thread cleanup unlinks them.
 */
typedef struct _MSQ_HW_WALK
{
  LIST_ENTRY QueueLink;
  struct _MSQ_HW_WALK *pPrevOfThread;
  struct _USER_MESSAGE_QUEUE *MessageQueue;
  PLIST_ENTRY pNext;
  struct _USER_MESSAGE *pCurrent;
} MSQ_HW_WALK, *PMSQ_HW_WALK;

typedef struct _USER_MESSAGE_QUEUE
{
  /* Reference counter, only access this variable with interlocked functions! */
  LONG References;

  /* Desktop that the message queue is attached to */
  struct _DESKTOP *Desktop;

  PTHREADINFO ptiSysLock;
  ULONG_PTR   idSysLock;
  ULONG_PTR   idSysPeek;
  PTHREADINFO ptiMouse;
  PTHREADINFO ptiKeyboard;

  /* Queue for hardware messages for the queue. */
  LIST_ENTRY HardwareMessagesListHead;
  /* Outstanding raw input packets for the queue. */
  LIST_ENTRY RawInputListHead;
  ULONG cRawInput;
  /* Walks of the hardware message list in progress (MSQ_HW_WALK), nested ones included */
  LIST_ENTRY HwWalkListHead;
  /* Last click message for translating double clicks */
  MSG msgDblClk;
  /* Current capture window for this queue. */
  PWND spwndCapture;
  /* Current window with focus (ie. receives keyboard input) for this queue. */
  PWND spwndFocus;
  /* Current active window for this queue. */
  PWND spwndActive;
  PWND spwndActivePrev;
  /* Current move/size window for this queue */
  HWND MoveSize;
  /* Current menu owner window for this queue */
  HWND MenuOwner;
  /* Identifes the menu state */
  BYTE MenuState;
  /* The menu loop hid the caret of this queue and shows it again on exit; GetGUIThreadInfo still reports it blinking */
  BOOLEAN MenuCaretHidden;
  /* Message Queue Flags */
  DWORD QF_flags;
  DWORD cThreads; // Shared message queue counter.

  /* Extra message information */
  LPARAM ExtraInfo;

  /* State of each key */
  BYTE afKeyRecentDown[256 / 8]; // 1 bit per key
  BYTE afKeyState[256 * 2 / 8]; // 2 bits per key
  /* The mouse buttons marked down by SetKeyboardState, not by input: bit 1 << VK_xBUTTON */
  BYTE fButtonsSetByProgram;

  /* Showing cursor counter (value>=0 - cursor visible, value<0 - cursor hidden) */
  INT iCursorLevel;
  /* Cursor object */
  PCURICON_OBJECT CursorObject;

  /* Caret information for this queue */
  THRDCARETINFO CaretInfo;
} USER_MESSAGE_QUEUE, *PUSER_MESSAGE_QUEUE;

#define QF_UPDATEKEYSTATE         0x00000001
#define QF_FMENUSTATUSBREAK       0x00000004
#define QF_FMENUSTATUS            0x00000008
#define QF_FF10STATUS             0x00000010
#define QF_MOUSEMOVED             0x00000020
#define QF_ACTIVATIONCHANGE       0x00000040
#define QF_TABSWITCHING           0x00000080
#define QF_KEYSTATERESET          0x00000100
#define QF_INDESTROY              0x00000200
#define QF_LOCKNOREMOVE           0x00000400
#define QF_FOCUSNULLSINCEACTIVE   0x00000800
#define QF_DIALOGACTIVE           0x00004000
#define QF_EVENTDEACTIVATEREMOVED 0x00008000
#define QF_TRACKMOUSELEAVE        0x00020000
#define QF_TRACKMOUSEHOVER        0x00040000
#define QF_TRACKMOUSEFIRING       0x00080000
#define QF_CAPTURELOCKED          0x00100000
#define QF_ACTIVEWNDTRACKING      0x00200000

/* Internal messages codes */
enum internal_event_message
{
    WM_ASYNC_SHOWWINDOW = 0x80000000,
    WM_ASYNC_SETWINDOWPOS,
    WM_ASYNC_SETACTIVEWINDOW,
    WM_ASYNC_DESTROYWINDOW,
    WM_ASYNC_PRINTWINDOW,
    WM_ASYNC_WINARROWSNAP,  /* wParam = VK_LEFT/RIGHT/UP/DOWN, lParam = TRUE when Shift is held */
    WM_ASYNC_REFITMAXIMIZED, /* a maximized window is placed again for the monitor (display mode, work area) */
    WM_ASYNC_REFITNORMAL    /* a window that is not maximized follows a new display mode (the sizes are those of the
                               latest mode change). These two are only the ids of a POSTEVENT_REFIT event (winpos.c):
                               they are not sent */
};

#define POSTEVENT_DAW 4
#define POSTEVENT_SAW 5
#define POSTEVENT_REFIT 6  /* a window is placed again after a display mode or work area change (winpos.c) */
#define POSTEVENT_NWE 14
#define POSTEVENT_NONE 0xFFFF

extern LIST_ENTRY usmList;

BOOL FASTCALL MsqIsHung(PTHREADINFO pti, DWORD TimeOut);
BOOL FASTCALL MsqIsHungForSend(PTHREADINFO pti, DWORD TimeOut);
#define UserEndAppStarting(pWnd) ((pWnd)->head.pti->ppi->W32PF_flags &= ~W32PF_APPSTARTING)
VOID CALLBACK HungAppSysTimerProc(HWND,UINT,UINT_PTR,DWORD);
NTSTATUS FASTCALL co_MsqSendMessage(PTHREADINFO ptirec,
           HWND Wnd, UINT Msg, WPARAM wParam, LPARAM lParam,
           UINT uTimeout, BOOL Block, INT HookMessage, ULONG_PTR *uResult);
PUSER_MESSAGE FASTCALL MsqCreateMessage(LPMSG Msg);
VOID FASTCALL MsqDestroyMessage(PUSER_MESSAGE Message);
BOOL FASTCALL MsqPostMessage(PTHREADINFO, MSG*, BOOLEAN, DWORD, DWORD, LONG_PTR);
VOID FASTCALL MsqPostQuitMessage(PTHREADINFO pti, ULONG ExitCode);
BOOLEAN APIENTRY
MsqPeekMessage(IN PTHREADINFO pti,
	              IN BOOLEAN Remove,
	              IN PWND Window,
	              IN UINT MsgFilterLow,
	              IN UINT MsgFilterHigh,
	              IN UINT QSflags,
	              OUT LONG_PTR *ExtraInfo,
	              OUT DWORD *dwQEvent,
	              OUT PMSG Message);
BOOL APIENTRY
co_MsqPeekHardwareMessage(IN PTHREADINFO pti,
	                      IN BOOL Remove,
	                      IN PWND Window,
	                      IN UINT MsgFilterLow,
	                      IN UINT MsgFilterHigh,
	                      IN UINT QSflags,
	                      OUT MSG* pMsg);
BOOLEAN FASTCALL MsqInitializeMessageQueue(PTHREADINFO, PUSER_MESSAGE_QUEUE);
PUSER_MESSAGE_QUEUE FASTCALL MsqCreateMessageQueue(PTHREADINFO);
VOID FASTCALL MsqCleanupThreadMsgs(PTHREADINFO);
VOID FASTCALL MsqFreeEventPacks(PTHREADINFO);
VOID FASTCALL MsqDestroyMessageQueue(_In_ PTHREADINFO pti);
VOID FASTCALL MsqPurgeRawInputOfThread(_In_ PTHREADINFO pti);
VOID FASTCALL MsqRetireRawInputMessage(_In_ PUSER_MESSAGE_QUEUE MessageQueue, _In_ PUSER_MESSAGE Message);
VOID FASTCALL MsqDestroyHardwareMessage(_In_ PUSER_MESSAGE_QUEUE MessageQueue, _In_ PUSER_MESSAGE Message);
BOOL FASTCALL MsqHardwareMessageInPlay(_In_ PUSER_MESSAGE_QUEUE MessageQueue, _In_ PUSER_MESSAGE Message);
VOID FASTCALL MsqRundownHardwareWalks(_In_ PTHREADINFO pti);
VOID FASTCALL MsqMoveHardwareMessages(_In_ PUSER_MESSAGE_QUEUE From, _In_ PUSER_MESSAGE_QUEUE To);
VOID FASTCALL MsqMoveHardwareMessagesOfThreads(_In_ PUSER_MESSAGE_QUEUE From, _In_ PUSER_MESSAGE_QUEUE To,
                                               _In_reads_(cThreads) PTHREADINFO *ppti, _In_ ULONG cThreads,
                                               _In_ PTHREADINFO ptiStay);
VOID FASTCALL MsqRetargetHardwareMessagesOfThread(_In_ PUSER_MESSAGE_QUEUE Queue, _In_ PTHREADINFO pti);
CODE_SEG("INIT") NTSTATUS NTAPI MsqInitializeImpl(VOID);
BOOLEAN FASTCALL co_MsqDispatchOneSentMessage(_In_ PTHREADINFO pti);
NTSTATUS FASTCALL
co_MsqWaitForNewMessages(PTHREADINFO pti, PWND WndFilter,
                      UINT MsgFilterMin, UINT MsgFilterMax);
VOID FASTCALL MsqIncPaintCountQueue(PTHREADINFO);
VOID FASTCALL MsqDecPaintCountQueue(PTHREADINFO);
LRESULT FASTCALL co_IntSendMessage(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
LRESULT FASTCALL co_IntPostOrSendMessage(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
LRESULT FASTCALL co_IntSendMessageWithRecord(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
LRESULT FASTCALL
co_IntSendMessageTimeout(HWND hWnd,
                      UINT Msg,
                      WPARAM wParam,
                      LPARAM lParam,
                      UINT uFlags,
                      UINT uTimeout,
                      ULONG_PTR *uResult);

BOOL FASTCALL UserSendNotifyMessage( HWND hWnd,UINT Msg,WPARAM wParam,LPARAM lParam );
LRESULT FASTCALL co_IntSendMessageNoWait(HWND hWnd,
                        UINT Msg,
                        WPARAM wParam,
                        LPARAM lParam);
LRESULT FASTCALL
co_IntSendMessageWithCallBack(HWND hWnd,
                              UINT Msg,
                              WPARAM wParam,
                              LPARAM lParam,
                              SENDASYNCPROC CompletionCallback,
                              ULONG_PTR CompletionCallbackContext,
                              ULONG_PTR *uResult);
BOOL FASTCALL
co_MsqSendMessageAsync(PTHREADINFO ptiReceiver,
                       HWND hwnd,
                       UINT Msg,
                       WPARAM wParam,
                       LPARAM lParam,
                       SENDASYNCPROC CompletionCallback,
                       ULONG_PTR CompletionCallbackContext,
                       BOOL HasPackedLParam,
                       INT HookMessage);

VOID FASTCALL MsqWithdrawSentMessagesOf(_In_ PTHREADINFO ptiSender);
VOID FASTCALL IntCoalesceMouseMove(PTHREADINFO);
LRESULT FASTCALL IntDispatchMessage(MSG* Msg);
BOOL FASTCALL IntTranslateKbdMessage(LPMSG lpMsg, UINT flags);
VOID FASTCALL co_MsqInsertMouseMessage(MSG* Msg, DWORD flags, ULONG_PTR dwExtraInfo, BOOL Hook);
BOOL FASTCALL co_MsqInsertMouseMessageEx(MSG* Msg, DWORD flags, ULONG_PTR dwExtraInfo, BOOL Hook, DWORD dwHookTime);
BOOL FASTCALL MsqIsClkLck(LPMSG Msg, BOOL Remove);
BOOL FASTCALL MsqIsDblClk(LPMSG Msg, BOOL Remove);
HWND FASTCALL MsqSetStateWindow(PTHREADINFO pti, ULONG Type, HWND hWnd);
BOOL APIENTRY IntInitMessagePumpHook(VOID);
BOOL APIENTRY IntUninitMessagePumpHook(VOID);

LPARAM FASTCALL MsqSetMessageExtraInfo(LPARAM lParam);
LPARAM FASTCALL MsqGetMessageExtraInfo(VOID);
VOID APIENTRY MsqRemoveWindowMessagesFromQueue(PWND pWindow);

#define IntReferenceMessageQueue(MsgQueue) \
  InterlockedIncrement(&(MsgQueue)->References)

#define IntDereferenceMessageQueue(MsgQueue) \
  do { \
    if(InterlockedDecrement(&(MsgQueue)->References) == 0) \
    { \
      TRACE("Free message queue 0x%p\n", (MsgQueue)); \
      ExFreePoolWithTag((MsgQueue), USERTAG_Q); \
    } \
  } while(0)

#define IS_BTN_MESSAGE(message,code) \
  ((message) == WM_LBUTTON##code || \
   (message) == WM_MBUTTON##code || \
   (message) == WM_RBUTTON##code || \
   (message) == WM_XBUTTON##code || \
   (message) == WM_NCLBUTTON##code || \
   (message) == WM_NCMBUTTON##code || \
   (message) == WM_NCRBUTTON##code || \
   (message) == WM_NCXBUTTON##code )

/* The last mouse message is WM_MOUSEHWHEEL, whatever _WIN32_WINNT win32k is compiled for */
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif
#ifndef MOUSEEVENTF_HWHEEL
#define MOUSEEVENTF_HWHEEL 0x1000
#endif
#if (WM_MOUSELAST < WM_MOUSEHWHEEL)
#undef WM_MOUSELAST
#define WM_MOUSELAST WM_MOUSEHWHEEL
#endif

#define WM_NCMOUSEFIRST WM_NCMOUSEMOVE
#define WM_NCMOUSELAST  (WM_NCMOUSEFIRST+(WM_XBUTTONDBLCLK-WM_MOUSEFIRST))

#define IS_MOUSE_MESSAGE(message) \
    ((message >= WM_NCMOUSEFIRST && message <= WM_NCMOUSELAST) || \
            (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST))

#define IS_KBD_MESSAGE(message) \
    (message >= WM_KEYFIRST && message <= WM_KEYLAST)

HANDLE FASTCALL IntMsqSetWakeMask(DWORD WakeMask);
UINT FASTCALL GetWakeMask(UINT first, UINT last);
BOOL FASTCALL IntMsqClearWakeMask(VOID);
NTSTATUS FASTCALL co_MsqMsgWait(PMSGWAITINFO pUserInfo);

VOID FASTCALL IdlePing(VOID);
VOID FASTCALL IdleSignal(VOID);
VOID FASTCALL IdlePong(VOID);
BOOL FASTCALL co_MsqReplyMessage(LRESULT);
VOID FASTCALL MsqWakeQueue(PTHREADINFO,DWORD,BOOL);
VOID FASTCALL ClearMsgBitsMask(PTHREADINFO,UINT);
BOOL FASTCALL IntCallMsgFilter(LPMSG,INT);
WPARAM FASTCALL MsqGetDownKeyState(PUSER_MESSAGE_QUEUE);
BOOL FASTCALL IsThreadSuspended(PTHREADINFO);
PUSER_SENT_MESSAGE FASTCALL AllocateUserMessage(BOOL);
VOID FASTCALL FreeUserMessage(PUSER_SENT_MESSAGE);
VOID FASTCALL MsqDestroyMessage(PUSER_MESSAGE);

int UserShowCursor(BOOL bShow);
PCURICON_OBJECT
FASTCALL
UserSetCursor(PCURICON_OBJECT NewCursor,
              BOOL ForceChange);
VOID
FASTCALL
UserRefreshPointerShape(PCURICON_OBJECT Cursor);

DWORD APIENTRY IntGetQueueStatus(DWORD);

UINT lParamMemorySize(UINT Msg, WPARAM wParam, LPARAM lParam);

/* A control message (edit, list box, combo box, scroll bar) whose wParam / lParam point to memory, sent to a window
   of another process, goes with a kernel copy of that memory (message.c). The sending thread, and then the
   receiving thread with a copy of its own, records the buffer here while the message is on its way: the window
   procedure and the hooks get Size bytes of it, and with Write what they leave in it goes back to the sender. */
typedef struct _USER_MSG_MARSHAL
{
    struct _USER_MSG_MARSHAL *pPrevious;
    UINT Msg;
    LPARAM lParam;
    SIZE_T Size;
    BOOL Write;
} USER_MSG_MARSHAL, *PUSER_MSG_MARSHAL;

/* The size of the marshalled buffer lParam of Msg on this thread, 0 when lParam is not one */
SIZE_T FASTCALL IntMsgMarshalSize(UINT Msg, LPARAM lParam, PBOOL pWrite);
/* TRUE when lParam of Msg is a pointer to a buffer of the sender */
BOOL FASTCALL IntMsgLParamIsBufferPointer(UINT Msg, WPARAM wParam);

BOOL APIENTRY
co_IntGetPeekMessage( PMSG pMsg,
                      HWND hWnd,
                      UINT MsgFilterMin,
                      UINT MsgFilterMax,
                      UINT RemoveMsg,
                      BOOL bGMSG );
BOOL FASTCALL
UserPostThreadMessage( PTHREADINFO pti,
                       UINT Msg,
                       WPARAM wParam,
                       LPARAM lParam );
BOOL FASTCALL
co_IntWaitMessage( PWND Window,
                   UINT MsgFilterMin,
                   UINT MsgFilterMax );

VOID FASTCALL
MsqReleaseModifierKeys(PUSER_MESSAGE_QUEUE MessageQueue);

#if DBG
/* Debug builds only: ExtEscape code that makes one allocation of the receiver's own copy of a sent message's
   lParam fail (IntCopySentMessageLParam, the copy a thread makes of the kernel buffer of another thread that
   sent it a message). Armed on the receiving thread. Input: a LONG, the number of such allocations to let through
   first; -1 disarms. Returns 2 if a failure was injected since the previous call, 1 if not, -1 on bad input. */
#define USER_DBG_ESCAPE_FAIL_SENT_LPARAM_COPY 0x7FFE4D43
INT FASTCALL IntDbgArmSentLParamCopyFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
#endif


BOOLEAN FASTCALL MsqDdeTakeData(PTHREADINFO pti, LONG_PTR ExtraInfo);
VOID FASTCALL MsqDdeSetUnpacked(PTHREADINFO pti, LONG_PTR Data, LPARAM lParam);
VOID FASTCALL MsqDdeDropUnpacking(PTHREADINFO pti, LONG_PTR Data);

/* EOF */

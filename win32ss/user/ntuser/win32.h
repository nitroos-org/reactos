#pragma once

/* W32PROCESS flags */
#define W32PF_CONSOLEAPPLICATION      0x00000001
#define W32PF_FORCEOFFFEEDBACK        0x00000002
#define W32PF_STARTGLASS              0x00000004
#define W32PF_WOW                     0x00000008
#define W32PF_READSCREENACCESSGRANTED 0x00000010
#define W32PF_INITIALIZED             0x00000020
#define W32PF_APPSTARTING             0x00000040
#define W32PF_WOW64                   0x00000080
#define W32PF_ALLOWFOREGROUNDACTIVATE 0x00000100
#define W32PF_OWNDCCLEANUP            0x00000200
#define W32PF_SHOWSTARTGLASSCALLED    0x00000400
#define W32PF_FORCEBACKGROUNDPRIORITY 0x00000800
#define W32PF_TERMINATED              0x00001000
#define W32PF_CLASSESREGISTERED       0x00002000
#define W32PF_THREADCONNECTED         0x00004000
#define W32PF_PROCESSCONNECTED        0x00008000
#define W32PF_SETFOREGROUNDALLOWED    0x00008000
#define W32PF_WAKEWOWEXEC             0x00010000
#define W32PF_WAITFORINPUTIDLE        0x00020000
#define W32PF_IOWINSTA                0x00040000
#define W32PF_CONSOLEFOREGROUND       0x00080000
#define W32PF_OLELOADED               0x00100000
#define W32PF_SCREENSAVER             0x00200000
#define W32PF_IDLESCREENSAVER         0x00400000
#define W32PF_DISABLEIME              0x00800000
#define W32PF_ICONTITLEREGISTERED     0x10000000
#define W32PF_DPIAWARE                0x20000000
// ReactOS
#define W32PF_NOWINDOWGHOSTING       (0x01000000)
#define W32PF_MANUALGUICHECK         (0x02000000)
#define W32PF_CREATEDWINORDC         (0x04000000)
#define W32PF_APIHOOKLOADED          (0x08000000)
#define W32PF_APIHOOKUNLOADING       (0x80000000)
#define W32PF_JOBRESTRICTED          (0x40000000)

#define QSIDCOUNTS 8

typedef enum _QS_ROS_TYPES
{
    QSRosKey = 0,
    QSRosMouseMove,
    QSRosMouseButton,
    QSRosPostMessage,
    QSRosSendMessage,
    QSRosHotKey,
    QSRosEvent,
    QSRosRawInput,
} QS_ROS_TYPES, *PQS_ROS_TYPES;

extern BOOL ClientPfnInit;
extern HINSTANCE hModClient;
extern HANDLE hModuleWin;    // This Win32k Instance.
extern struct _CLS *SystemClassList;
extern BOOL RegisteredSysClasses;

struct _TL;
typedef struct _TL *PTL;

typedef struct _W32THREAD
{
    PETHREAD pEThread;
    LONG RefCount;
    PTL ptlW32;
    PVOID pgdiDcattr;
    PVOID pgdiBrushAttr;
    PVOID pUMPDObjs;
    PVOID pUMPDHeap;
    DWORD dwEngAcquireCount;
    PVOID pSemTable;
    PVOID pUMPDObj;
} W32THREAD, *PW32THREAD;

struct tagIMC;

/*
 * THREADINFO structure.
 * See also: https://reactos.org/wiki/Techwiki:Win32k/THREADINFO
 */
#ifdef __cplusplus
typedef struct _THREADINFO : _W32THREAD
{
#else
typedef struct _THREADINFO
{
    W32THREAD;
#endif
    PTL                 ptl;
    PPROCESSINFO        ppi;
    struct _USER_MESSAGE_QUEUE* MessageQueue;
    struct tagKL*       KeyboardLayout;
    struct _CLIENTTHREADINFO  * pcti;
    struct _DESKTOP*    rpdesk;
    struct _DESKTOPINFO  *  pDeskInfo;
    struct _CLIENTINFO * pClientInfo;
    FLONG               TIF_flags;
    PUNICODE_STRING     pstrAppName;
    struct _USER_SENT_MESSAGE *pusmSent;
    struct _USER_SENT_MESSAGE *pusmCurrent;
    /* Queue of messages sent to the queue. */
    LIST_ENTRY          SentMessagesListHead;    // psmsReceiveList
    /* Last message time and ID */
    LONG                timeLast;
    ULONG_PTR           idLast;
    /* True if a WM_QUIT message is pending. */
    BOOLEAN             QuitPosted;
    /* The quit exit code. */
    INT                 exitCode;
    HDESK               hdesk;
    UINT                cPaintsReady; /* Count of paints pending. */
    UINT                cTimersReady; /* Count of timers pending. */
    struct tagMENUSTATE* pMenuState;
    DWORD               dwExpWinVer;
    DWORD               dwCompatFlags;
    DWORD               dwCompatFlags2;
    /* The window and command of the user's Alt+Tab or Alt+Esc while the default window procedure has it:
       no CBT hook is asked about that one command */
    HWND                hwndSystemSwitch;
    WPARAM              wSystemSwitch;
    struct _USER_MESSAGE_QUEUE* pqAttach;
    PTHREADINFO         ptiSibling;
    ULONG               fsHooks;
    struct tagHOOK *    sphkCurrent;
    LPARAM              lParamHkCurrent;
    WPARAM              wParamHkCurrent;
    struct tagSBTRACK*  pSBTrack;
    /* Set if there are new messages specified by WakeMask in any of the queues. */
    HANDLE              hEventQueueClient;
    /* Handle for the above event (in the context of the process owning the queue). */
    PKEVENT             pEventQueueServer;
    LIST_ENTRY          PtiLink;
    INT                 iCursorLevel;
    /* Last message cursor position */
    POINT               ptLast;
    /* Input context-related */
    struct _WND*        spwndDefaultIme;
    struct tagIMC*      spDefaultImc;
    HKL                 hklPrev;

    INT                 cEnterCount;
    /* Queue of messages posted to the queue. */
    LIST_ENTRY          PostedMessagesListHead; // mlPost
    ULONG               cPostedMessages;        // posted messages of PostedMessagesListHead that count against the limit
    ULONG               cPostedEvents;          // out-of-context win events of PostedMessagesListHead (their own limit)
    WORD                fsChangeBitsRemoved;
    WCHAR               wchInjected;
    UINT                cWindows;
    UINT                cVisWindows;
#ifndef __cplusplus /// FIXME!
    LIST_ENTRY          aphkStart[NB_HOOKS];
    CLIENTTHREADINFO    cti;  // Used only when no Desktop or pcti NULL.

    /* ReactOS */

    /* Thread Queue state tracking */
    // Send list QS_SENDMESSAGE
    // Post list QS_POSTMESSAGE|QS_HOTKEY|QS_PAINT|QS_TIMER|QS_KEY
    // Hard list QS_MOUSE|QS_KEY only
    // Accounting of queue bit sets, the rest are flags. QS_TIMER QS_PAINT counts are handled in thread information.
    DWORD nCntsQBits[QSIDCOUNTS]; // QS_KEY QS_MOUSEMOVE QS_MOUSEBUTTON QS_POSTMESSAGE QS_SENDMESSAGE QS_HOTKEY

    HRAWINPUT hPrevRawInput;

    LIST_ENTRY WindowListHead;
    LIST_ENTRY W32CallbackListHead;
    SINGLE_LIST_ENTRY  ReferencesList;
    /* Pool blocks that kernel frames of this thread hold across callbacks to user mode (UserHoldPoolCo) */
    SINGLE_LIST_ENTRY  HeldPoolList;
    /* Hardware message list walks of this thread, innermost first (msgqueue.c) */
    struct _MSQ_HW_WALK *pHwWalks;
    /* Activations (co_IntSetActiveWindow) this thread is inside, innermost first (focus.c) */
    struct _USER_ACTIVATION_FRAME *pActivationFrames;
    /* The creation data this thread is passing to its hooks, innermost first (message.c); the frames are on the kernel stack of the
       thread, which may end inside a hook without unwinding them: nothing but this thread follows the chain */
    struct _CREATEHOOKFRAME *pCreateHookFrames;
    /* The NtUserSetShellWindowEx calls this thread is inside, innermost first (window.c) */
    struct _USER_SHELL_SET_FRAME *pShellSetFrames;
    /* Menu tracking of this thread (menu.c): the top popup window and menu, and whether the loop goes on */
    HWND hwndMenuTopPopup;
    HMENU hmenuMenuTopPopup;
    BOOL fMenuInsideLoop;
    BOOL fMenuInEndMenu;
    ULONG cExclusiveLocks;
    /* The hook chain of the call that runs (co_HOOK_CallHooks): TRUE once a hook of the thread's own chain has
       called CallNextHookEx past its last hook, which is how the chain goes on into the global hooks */
    BOOLEAN fHookChainEnded;
    /* A keyboard layout was chosen while the thread had no IME window: it is activated when the window is made */
    BOOLEAN bImmActivatePending;
    /* The buffer of a control message this thread sends to a window of another process, or answers for one
       (message.c, USER_MSG_MARSHAL): innermost send only */
    struct _USER_MSG_MARSHAL *pMsgMarshal;
#if DBG
    USHORT acExclusiveLockCount[GDIObjTypeTotal + 1];
    UINT cRefObjectCo;
    /* Region allocation failure injection, see REGION_iDbgArmAllocFailure */
    BOOLEAN bDbgRgnFailArmed;
    BOOLEAN bDbgRgnFailFired;
    BOOLEAN bDbgRgnFailBuffers;
    LONG lDbgRgnFailCountdown;
    /* Path allocation failure injection, see PATH_iDbgArmAllocFailure */
    BOOLEAN bDbgPathFailArmed;
    BOOLEAN bDbgPathFailFired;
    LONG lDbgPathFailCountdown;
    /* Display mode list allocation failure injection, see LDEVOBJ_iDbgArmDevmodeFailure */
    BOOLEAN bDbgDevmodeFailArmed;
    BOOLEAN bDbgDevmodeFailFired;
    LONG lDbgDevmodeFailCountdown;
    /* Sent message lParam copy failure injection, see IntDbgArmSentLParamCopyFailure */
    BOOLEAN bDbgMsgCopyFailArmed;
    BOOLEAN bDbgMsgCopyFailFired;
    LONG lDbgMsgCopyFailCountdown;
    /* FreeType allocation failure injection, see EngDbgArmFreeTypeAllocFailure */
    BOOLEAN bDbgFtFailArmed;
    BOOLEAN bDbgFtFailFired;
    LONG lDbgFtFailCountdown;
    /* Window procedure callback buffer failure injection, see IntDbgArmWndProcCallbackFailure */
    BOOLEAN bDbgCbFailArmed;
    BOOLEAN bDbgCbFailFired;
    LONG lDbgCbFailCountdown;
    /* DirectDraw global of a new PDEV failure injection, see PDEVOBJ_iDbgArmDdGlobalFailure */
    BOOLEAN bDbgDdGlobalFailArmed;
    BOOLEAN bDbgDdGlobalFailFired;
    /* Enabling DirectDraw on a new PDEV failure injection, see PDEVOBJ_iDbgArmDdEnableFailure */
    BOOLEAN bDbgDdEnableFailArmed;
    BOOLEAN bDbgDdEnableFailFired;
    /* Brush realization failure injection, see EngDbgArmBrushRealizeFailure */
    BOOLEAN bDbgBrushFailArmed;
    BOOLEAN bDbgBrushFailFired;
#endif
#endif // __cplusplus
} THREADINFO;


/* A user object is counted for a process (under the USER lock); the peak is the highest count so far */
#define IntIncrementUserHandleCount(ppi) \
do { \
    if (++(ppi)->UserHandleCount > (ppi)->UserHandleCountPeak) \
        (ppi)->UserHandleCountPeak = (ppi)->UserHandleCount; \
} while (0)

/* The client information of a thread is in its TEB, memory of its process: the process can protect it or write it at
   any time. Every access to it (and to the TEB and the PEB) is made inside an exception frame, a fault is ignored,
   and nothing the kernel decides depends on a value read back from there */
#define CLIENT_ACCESS(...) \
    do { _SEH2_TRY { __VA_ARGS__; } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { NOTHING; } _SEH2_END; } while (0)

#define IntReferenceThreadInfo(pti) \
    InterlockedIncrement(&(pti)->RefCount)

VOID UserDeleteW32Thread(PTHREADINFO);

/* The thread flags, as the client is told them */
#define IntSetClientTIFlags(pti) \
    CLIENT_ACCESS(if ((pti)->pClientInfo) (pti)->pClientInfo->dwTIFlags = (pti)->TIF_flags)

#define IntDereferenceThreadInfo(pti) \
do { \
    if (InterlockedDecrement(&(pti)->RefCount) == 0) \
    { \
        ASSERT(((pti)->TIF_flags & (TIF_INCLEANUP|TIF_DONTATTACHQUEUE)) == (TIF_INCLEANUP|TIF_DONTATTACHQUEUE)); \
        UserDeleteW32Thread(pti); \
    } \
} while(0)


VOID UserAddStartingProcess(PEPROCESS Process, BOOLEAN IsGui);
BOOLEAN UserTakeStartingProcess(PEPROCESS Process, PBOOLEAN IsGui);
BOOLEAN UserGetStartingProcess(PEPROCESS Process, PBOOLEAN IsGui);

#define IntReferenceProcessInfo(ppi) \
    InterlockedIncrement((volatile LONG*)(&(ppi)->RefCount))

VOID UserDeleteW32Process(_Pre_notnull_ __drv_freesMem(Mem) PPROCESSINFO);

#define IntDereferenceProcessInfo(ppi) \
do { \
    if (InterlockedDecrement((volatile LONG*)(&(ppi)->RefCount)) == 0) \
    { \
        ASSERT(((ppi)->W32PF_flags & W32PF_TERMINATED) != 0); \
        UserDeleteW32Process(ppi); \
    } \
} while(0)


typedef struct _W32HEAP_USER_MAPPING
{
    struct _W32HEAP_USER_MAPPING* Next;
    PVOID KernelMapping;
    PVOID UserMapping;
    ULONG_PTR Limit;
    ULONG Count;
    struct _DESKTOP* pdesk; /* Referenced desktop of a desktop heap mapping, NULL for the global heap */
} W32HEAP_USER_MAPPING, *PW32HEAP_USER_MAPPING;


/*
 * Information from STARTUPINFOW, psdk/winbase.h.
 * Set from PsGetCurrentProcess()->Peb->ProcessParameters.
 * See also: https://reactos.org/wiki/Techwiki:Win32k/PROCESSINFO
*/
typedef struct tagUSERSTARTUPINFO
{
    ULONG cb;
    DWORD dwX;        // STARTF_USEPOSITION StartupInfo->dwX/Y
    DWORD dwY;
    DWORD dwXSize;    // STARTF_USESIZE StartupInfo->dwX/YSize
    DWORD dwYSize;
    DWORD dwFlags;    // STARTF_ StartupInfo->dwFlags
    WORD wShowWindow; // StartupInfo->wShowWindow
    USHORT cbReserved2;
} USERSTARTUPINFO, *PUSERSTARTUPINFO;

typedef struct _W32PROCESS
{
    PEPROCESS     peProcess;
    DWORD         RefCount;
    ULONG         W32PF_flags;
    PKEVENT       InputIdleEvent;
    DWORD         StartCursorHideTime;
    struct _W32PROCESS* NextStart;
    PVOID         pDCAttrList;
    PVOID         pBrushAttrList;
    DWORD         W32Pid;
    LONG          GDIHandleCount;
    LONG          UserHandleCount;
    LONG          GDIHandleCountPeak;   /* The highest counts the process has held (GetGuiResources GR_*_PEAK) */
    LONG          UserHandleCountPeak;
    PEX_PUSH_LOCK GDIPushLock;  /* Locking Process during access to structure. */
    RTL_AVL_TABLE GDIEngUserMemAllocTable;  /* Process AVL Table. */
    LIST_ENTRY    GDIDcAttrFreeList;
    LIST_ENTRY    GDIBrushAttrFreeList;
} W32PROCESS, *PW32PROCESS;

#define CLIBS 32

/*
 * PROCESSINFO structure.
 * See also: https://reactos.org/wiki/Techwiki:Win32k/PROCESSINFO
 */
#ifdef __cplusplus
typedef struct _PROCESSINFO : _W32PROCESS
{
#else
typedef struct _PROCESSINFO
{
    W32PROCESS;
#endif
    PTHREADINFO ptiList;
    PTHREADINFO ptiMainThread;
    struct _DESKTOP* rpdeskStartup;
    struct _CLS *pclsPrivateList;
    struct _CLS *pclsPublicList;
    PPROCESSINFO ppiNext;
    INT cThreads;
    HDESK hdeskStartup;
    DWORD dwhmodLibLoadedMask;
    HANDLE ahmodLibLoaded[CLIBS];
    struct _WINSTATION_OBJECT* prpwinsta;
    HWINSTA hwinsta;
    ACCESS_MASK amwinsta;
    DWORD dwHotkey;
    HMONITOR hMonitor;
    UINT iClipSerialNumber;
    struct _CURICON_OBJECT* pCursorCache;
    PVOID pClientBase;
    DWORD dwLpkEntryPoints;
    struct _JOBINFO *pW32Job;
    DWORD dwImeCompatFlags;
    LUID luidSession;
    USERSTARTUPINFO usi;
    DWORD dwLayout;
    DWORD dwRegisteredClasses;

    /* ReactOS */
    struct _RAWINPUT_REGTABLE *pRawInputRegs;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    /* Published once under the USER lock; lives until PROCESSINFO is freed. */
    struct _CLIENTPFN *pClientPfn;
#endif
    /* The desktop handles that threads of this process have as their thread desktop, so that a close of one
       can be refused without the USER lock (IntDesktopOkToClose). Changed under the USER lock by the threads
       of the process and read by the close callout, both under gThreadDesktopLock (desktop.c) */
    struct _THREAD_DESKTOP_HANDLE *pThreadDesktops;
    ULONG cThreadDesktops;
    ULONG cThreadDesktopsMax;
    ULONG cThreadDesktopsKept; /* entries whose threads have all ended, at most THREAD_DESKTOPS_KEPT_MAX */
    FAST_MUTEX PrivateFontListLock;
    LIST_ENTRY PrivateFontListHead;
    LIST_ENTRY PrivateMemFontListHead;
    UINT PrivateMemFontHandleCount;
    /* Realization ids of the fonts of this process, under the FreeType lock */
    struct _REALIZATION_TABLE *pRealizationTable;

    FAST_MUTEX DriverObjListLock;
    LIST_ENTRY DriverObjListHead;
    W32HEAP_USER_MAPPING HeapMappings;
    struct _GDI_POOL* pPoolDcAttr;
    struct _GDI_POOL* pPoolBrushAttr;
    struct _GDI_POOL* pPoolRgnAttr;

    /* Tick count of the process creation, for the startup time of W32PF_APPSTARTING */
    DWORD AppStartTick;

    /* A hook call was made in this process with a module that another process may have set: user32 keeps the module
       loaded until the kernel says that no hook of it is left (IntHookModuleUnused) */
    BOOLEAN HookModuleSent;

    /* The startup position, size and flags of the process as they were when it connected: usi is cleared in part
       when the first window is shown, this copy is not (it gives the default position of every later window) */
    USERSTARTUPINFO usiDefault;

#if DBG
    BYTE DbgChannelLevel[DbgChCount];
#ifndef __cplusplus
    DWORD DbgHandleCount[TYPE_CTYPES];
#endif // __cplusplus
#endif // DBG
} PROCESSINFO;

#if DBG
void NTAPI UserDbgPreServiceHook(ULONG ulSyscallId, PULONG_PTR pulArguments);
ULONG_PTR NTAPI UserDbgPostServiceHook(ULONG ulSyscallId, ULONG_PTR ulResult);

/* Debug builds only: ExtEscape code that makes the win32k setup of a child process of the calling process fail
   (InitProcessCallback). Input: a GDI_DBG_PROCESS_SETUP_FAILURE. Allowed is the number of child processes whose
   setup is let through first; -1 disarms. Stage 0 fails before the process info is made, stage 1 after the USER
   and GDI process info exist. The first child after those is the victim: its setup fails every time it is tried
   (each win32k call of its threads tries it again) until the injection is disarmed. Returns 2 if a failure was
   injected since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_PROCESS_SETUP 0x7FFE5053
typedef struct _GDI_DBG_PROCESS_SETUP_FAILURE
{
    LONG Allowed;
    ULONG Stage;
} GDI_DBG_PROCESS_SETUP_FAILURE;
INT FASTCALL UserDbgArmProcessSetupFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);

/* Debug builds only: ExtEscape code that checks the shell hook window list of every desktop of the caller's
   window station (each entry names a live window of that desktop, the links are whole) and returns the number
   of problems found in those lists since boot, those found now included. The lists are also checked where they
   are used and changed (the USER lock is held, the links are whole). No input. */
#define GDI_DBG_ESCAPE_SHELL_HOOK_CHECK 0x7FFE5348
INT FASTCALL UserDbgCheckShellHookLists(VOID);
#endif

/* Helper function used by some wine code */

__forceinline
int
lstrlenW(
    _In_ LPCWSTR lpString)
{
    size_t size = wcslen(lpString);
    if (size > ULONG_MAX) __fastfail(FAST_FAIL_RANGE_CHECK_FAILURE);
    return (int)size;
}

#define strlenW lstrlenW

/* Client procedure addresses belong to a process, even for system classes.
 * Default builds expand to the original session-wide table accesses. */
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
#ifndef __cplusplus
typedef struct _CLIENTPFN
{
    PFNCLIENT ClientA;
    PFNCLIENT ClientW;
    PFNCLIENTWORKER ClientWorker;
    HINSTANCE hModule;
} CLIENTPFN, *PCLIENTPFN;
#endif

WNDPROC IntGetClientProc(PPROCESSINFO ppi, INT fnid, BOOL Ansi);
HINSTANCE IntGetClientModule(PPROCESSINFO ppi);
#define IntGetClientProcA(ppi, fnid) IntGetClientProc(ppi, fnid, TRUE)
#define IntGetClientProcW(ppi, fnid) IntGetClientProc(ppi, fnid, FALSE)
WNDPROC IntGetClientProcServer(PPROCESSINFO ppi, INT fnid);
#else
#define IntGetClientProcA(ppi, fnid) GETPFNCLIENTA(fnid)
#define IntGetClientProcW(ppi, fnid) GETPFNCLIENTW(fnid)
#define IntGetClientProcServer(ppi, fnid) GETPFNSERVER(fnid)
#define IntGetClientModule(ppi) hModClient
#endif

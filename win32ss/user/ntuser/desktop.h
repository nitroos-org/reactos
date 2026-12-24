#pragma once

typedef struct _DESKTOP
{
    /* Must be the first member */
    DWORD dwSessionId;

    PDESKTOPINFO pDeskInfo;
    LIST_ENTRY ListEntry;
    /* Pointer to the associated window station. */
    struct _WINSTATION_OBJECT *rpwinstaParent;
    DWORD dwDTFlags;
    DWORD_PTR dwDesktopId;
    /* Never repeated, never 0 or -1: names the desktop for the screen DCs that were got for it (DC::ullScreenDesk) */
    ULONGLONG ullScreenSerial;
    PMENU spmenuSys;
    PMENU spmenuDialogSys;
    PMENU spmenuHScroll;
    PMENU spmenuVScroll;
    PWND spwndForeground;
    PWND spwndTray;
    PWND spwndMessage;
    PWND spwndTooltip;
    PVOID hsectionDesktop;
    PWIN32HEAP pheapDesktop;
    ULONG_PTR ulHeapSize;
    LIST_ENTRY PtiList;

    /* One console input thread per desktop, maintained by CONSRV */
    DWORD dwConsoleThreadId;

    /* Use for tracking mouse moves. */
    PWND spwndTrack;
    DWORD htEx;
    RECT rcMouseHover;
    DWORD dwMouseHoverTime;

    /* ReactOS */
    /* Pointer to the active queue. */
    struct _USER_MESSAGE_QUEUE *ActiveMessageQueue;
    /* Handle of the desktop window. */
    HWND DesktopWindow;
    /* Thread blocking input */
    PVOID BlockInputThread;
    /* Shell hook windows of this desktop (SHELL_HOOK_WINDOW) and their number: exclusive USER lock */
    LIST_ENTRY ShellHookWindows;
    ULONG cShellHookWindows;
} DESKTOP, *PDESKTOP;

// Desktop flags
#define DF_TME_HOVER        0x00000400
#define DF_TME_LEAVE        0x00000800
#define DF_HOTTRACK         0x00004000
#define DF_DESTROYED        0x00008000
#define DF_DESKWNDDESTROYED 0x00010000
#define DF_DYING            0x00020000
/* ReactOS: a desktop the logon process made for itself (Winlogon, Screen-Saver), set once when it is created */
#define DF_LOGONDESKTOP     0x00040000

// Index offset for Desktop data. Should these be global?
#define DT_GWL_PROCESSID 0
#define DT_GWL_THREADID  4

extern PDESKTOP gpdeskInputDesktop;
extern PCLS DesktopWindowClass;
extern HDC ScreenDeviceContext;
extern DWORD gdwDesktopSectionSize;
extern DWORD gdwNOIOSectionSize;
extern DWORD gdwWinlogonSectionSize;
extern PTHREADINFO gptiForeground;
VOID FASTCALL IntSetForegroundProcess(PTHREADINFO ptiNew);
VOID FASTCALL IntForegroundProcessExit(PEPROCESS Process);
extern PTHREADINFO gptiDesktopThread;
BOOLEAN IntIsDesktopOwnedWindow(_In_ PWND pwnd);
VOID IntDesktopThreadProcessExit(_In_ PPROCESSINFO ppi);
VOID IntDesktopHeapWindowGone(_In_ PVOID Object);
VOID IntReferenceDesktopForObject(_In_ PDESKTOP pdesk);
VOID IntDereferenceDesktopForObject(_In_ PDESKTOP pdesk, _In_ PVOID Object);
extern PKEVENT gpDesktopThreadStartedEvent;
extern PKEVENT gpDesktopSwitchEvent;
extern HANDLE ghDesktopSwitchEvent;

typedef struct _SHELL_HOOK_WINDOW
{
  LIST_ENTRY ListEntry;
  HWND hWnd;
} SHELL_HOOK_WINDOW, *PSHELL_HOOK_WINDOW;

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDesktopImpl(VOID);

NTSTATUS
APIENTRY
IntDesktopObjectParse(IN PVOID ParseObject,
                      IN PVOID ObjectType,
                      IN OUT PACCESS_STATE AccessState,
                      IN KPROCESSOR_MODE AccessMode,
                      IN ULONG Attributes,
                      IN OUT PUNICODE_STRING CompleteName,
                      IN OUT PUNICODE_STRING RemainingName,
                      IN OUT PVOID Context OPTIONAL,
                      IN PSECURITY_QUALITY_OF_SERVICE SecurityQos OPTIONAL,
                      OUT PVOID *Object);

NTSTATUS
NTAPI
IntDesktopObjectDelete(
    _In_ PVOID Parameters);

NTSTATUS
NTAPI
IntDesktopOkToClose(
    _In_ PVOID Parameters);

NTSTATUS
NTAPI
IntDesktopObjectOpen(
    _In_ PVOID Parameters);

NTSTATUS
NTAPI
IntDesktopObjectClose(
    _In_ PVOID Parameters);

HDC FASTCALL
IntGetScreenDC(VOID);

HWND FASTCALL
IntGetDesktopWindow (VOID);

PWND FASTCALL
UserGetDesktopWindow(VOID);

PWND FASTCALL
UserGetThreadDesktopWindow(VOID);

HWND FASTCALL
IntGetCurrentThreadDesktopWindow(VOID);

PUSER_MESSAGE_QUEUE FASTCALL
IntGetFocusMessageQueue(VOID);

BOOL FASTCALL
IntSetFocusMessageQueue(PTHREADINFO ptiNew);

VOID FASTCALL
IntRemoveFocusMessageQueue(PUSER_MESSAGE_QUEUE Queue);

BOOL FASTCALL
IntSetDesktopFocusMessageQueue(PDESKTOP pdesk, PTHREADINFO ptiNew);

BOOL FASTCALL
IntIsThreadOnInputDesktop(PTHREADINFO pti);

BOOL FASTCALL
IntIsLogonDesktopInput(VOID);

PDESKTOP FASTCALL
IntGetActiveDesktop(VOID);

NTSTATUS FASTCALL
co_IntShowDesktop(PDESKTOP Desktop, ULONG Width, ULONG Height, BOOL Redraw);

NTSTATUS FASTCALL
IntHideDesktop(PDESKTOP Desktop);

VOID IntFreeProcessDesktopViews(_In_ PEPROCESS Process, _In_ PPROCESSINFO ppi);

/* An entry of PROCESSINFO.pThreadDesktops: a desktop handle and the number of threads of the process that have it
   (0: its last thread has ended; only CloseDesktop closes the handle) */
typedef struct _THREAD_DESKTOP_HANDLE
{
    HDESK hdesk;
    ULONG cThreads;
} THREAD_DESKTOP_HANDLE, *PTHREAD_DESKTOP_HANDLE;

/* The most entries with no threads a process keeps; the handle of a thread that ends beyond it is closable again.
   It bounds the record of a process that gives many handles to threads that end and never closes them; a program
   keeps a few such handles (measured on Windows, a program kept one or two such handles) */
#define THREAD_DESKTOPS_KEPT_MAX 64

/* The access a process needs on a desktop opened by its name to start there (InitThreadCallback) */
#define DESKTOP_START_ACCESS (DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS)

VOID IntFreeThreadDesktopHandles(_In_ PPROCESSINFO ppi);
VOID IntThreadDesktopHandleExit(_In_ PTHREADINFO pti);

BOOL IntSetThreadDesktop(IN HDESK hDesktop,
                         IN BOOL FreeOnFailure);

NTSTATUS
FASTCALL
IntResolveDesktop(
    IN PEPROCESS Process,
    IN PUNICODE_STRING DesktopPath,
    IN BOOL bInherit,
    OUT HWINSTA* phWinSta,
    OUT HDESK* phDesktop,
    OUT PBOOLEAN pbOpenedByName OPTIONAL);

/* The startup desktop of a new process is held open from CreateProcess until the process has connected to it */
VOID IntPinStartupDesktop(_In_ PEPROCESS Process);
VOID IntReleaseStartupDesktopPin(_In_ HANDLE ProcessId);

NTSTATUS FASTCALL
IntValidateDesktopHandle(
   HDESK Desktop,
   KPROCESSOR_MODE AccessMode,
   ACCESS_MASK DesiredAccess,
   PDESKTOP *Object);

NTSTATUS
FASTCALL
IntCreateDesktop(
    OUT HDESK* phDesktop,
    IN POBJECT_ATTRIBUTES ObjectAttributes,
    IN KPROCESSOR_MODE AccessMode,
    IN PUNICODE_STRING lpszDesktopDevice OPTIONAL,
    IN LPDEVMODEW lpdmw OPTIONAL,
    IN DWORD dwFlags,
    IN ACCESS_MASK dwDesiredAccess);

VOID APIENTRY UserRedrawDesktop(VOID);
BOOL IntRegisterShellHookWindow(PWND Window);
BOOL IntDeRegisterShellHookWindow(PWND Window);
VOID co_IntShellHookNotify(WPARAM Message, WPARAM wParam, LPARAM lParam);
HDC FASTCALL UserGetDesktopDC(ULONG,BOOL,BOOL);

#define IntIsActiveDesktop(Desktop) \
    ((Desktop)->rpwinstaParent->ActiveDesktop == (Desktop))

HWND FASTCALL IntGetMessageWindow(VOID);
HWND FASTCALL IntGetCurrentThreadMessageWindow(VOID);
PWND FASTCALL UserGetMessageWindow(VOID);

#if 0
static __inline BOOL
UserIsDesktopWindow(IN PWND pWnd)
{
    // return (pWnd == UserGetDesktopWindow());
    return (pWnd && (pWnd->fnid == FNID_DESKTOP));
}

static __inline BOOL
UserIsMessageWindow(IN PWND pWnd)
{
    // return (pWnd == UserGetMessageWindow());
    return (pWnd && (pWnd->fnid == FNID_MESSAGEWND));
}
#else

#define UserIsDesktopWindow(pWnd)   \
    ((pWnd) && ((pWnd)->fnid == FNID_DESKTOP))

#define UserIsMessageWindow(pWnd)   \
    ((pWnd) && ((pWnd)->fnid == FNID_MESSAGEWND))

#endif


static __inline PVOID
DesktopHeapAlloc(IN PDESKTOP Desktop,
                 IN SIZE_T Bytes)
{
    /* Desktop heap has no lock, using global user lock instead. */
    ASSERT(UserIsEnteredExclusive());
    return RtlAllocateHeap(Desktop->pheapDesktop,
                           HEAP_NO_SERIALIZE,
                           Bytes);
}

static __inline BOOL
DesktopHeapFree(IN PDESKTOP Desktop,
                IN PVOID lpMem)
{
    /* Desktop heap has no lock, using global user lock instead. */
    ASSERT(UserIsEnteredExclusive());
    return RtlFreeHeap(Desktop->pheapDesktop,
                       HEAP_NO_SERIALIZE,
                       lpMem);
}

static __inline PVOID
DesktopHeapReAlloc(IN PDESKTOP Desktop,
                   IN PVOID lpMem,
                   IN SIZE_T Bytes)
{
#if 0
    /* NOTE: ntoskrnl doesn't export RtlReAllocateHeap... */
    return RtlReAllocateHeap(Desktop->pheapDesktop,
                             HEAP_NO_SERIALIZE,
                             lpMem,
                             Bytes);
#else
    SIZE_T PrevSize;
    PVOID pNew;

    /* Desktop heap has no lock, using global user lock instead. */
    ASSERT(UserIsEnteredExclusive());

    PrevSize = RtlSizeHeap(Desktop->pheapDesktop,
                           HEAP_NO_SERIALIZE,
                           lpMem);

    if (PrevSize == Bytes)
        return lpMem;

    pNew = RtlAllocateHeap(Desktop->pheapDesktop,
                           HEAP_NO_SERIALIZE,
                           Bytes);
    if (pNew != NULL)
    {
        if (PrevSize < Bytes)
            Bytes = PrevSize;

        RtlCopyMemory(pNew,
                      lpMem,
                      Bytes);

        RtlFreeHeap(Desktop->pheapDesktop,
                    HEAP_NO_SERIALIZE,
                    lpMem);
    }

    return pNew;
#endif
}

static __inline ULONG_PTR
DesktopHeapGetUserDelta(VOID)
{
    PW32HEAP_USER_MAPPING Mapping;
    PTHREADINFO pti;
    PPROCESSINFO W32Process;
    PWIN32HEAP pheapDesktop;
    ULONG_PTR Delta = 0;

    pti = PsGetCurrentThreadWin32Thread();
    if (!pti->rpdesk)
        return 0;

    pheapDesktop = pti->rpdesk->pheapDesktop;

    W32Process = PsGetCurrentProcessWin32Process();

    /*
     * Start the search at the next mapping: skip the first entry
     * as it must be the global user heap mapping.
     */
    Mapping = W32Process->HeapMappings.Next;
    while (Mapping != NULL)
    {
        if (Mapping->KernelMapping == (PVOID)pheapDesktop)
        {
            Delta = (ULONG_PTR)Mapping->KernelMapping - (ULONG_PTR)Mapping->UserMapping;
            break;
        }

        Mapping = Mapping->Next;
    }

    return Delta;
}

static __inline PVOID
DesktopHeapAddressToUser(PVOID lpMem)
{
    PW32HEAP_USER_MAPPING Mapping;
    PPROCESSINFO W32Process;

    W32Process = PsGetCurrentProcessWin32Process();

    /*
     * Start the search at the next mapping: skip the first entry
     * as it must be the global user heap mapping.
     */
    Mapping = W32Process->HeapMappings.Next;
    while (Mapping != NULL)
    {
        if ((ULONG_PTR)lpMem >= (ULONG_PTR)Mapping->KernelMapping &&
            (ULONG_PTR)lpMem < (ULONG_PTR)Mapping->KernelMapping + Mapping->Limit)
        {
            return (PVOID)(((ULONG_PTR)lpMem - (ULONG_PTR)Mapping->KernelMapping) +
                           (ULONG_PTR)Mapping->UserMapping);
        }

        Mapping = Mapping->Next;
    }

    return NULL;
}

PWND FASTCALL IntGetThreadDesktopWindow(PTHREADINFO);
PWND FASTCALL co_GetDesktopWindow(PWND);
BOOL FASTCALL IntPaintDesktop(HDC);
VOID IntDeleteWallpaperBitmap(_In_opt_ HBITMAP hBitmap);
BOOL FASTCALL DesktopWindowProc(PWND, UINT, WPARAM, LPARAM, LRESULT *);
BOOL FASTCALL UserMessageWindowProc(PWND pwnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *lResult);
VOID NTAPI DesktopThreadMain(VOID);
HDESK UserOpenInputDesktop(DWORD dwFlags, BOOL fInherit, ACCESS_MASK dwDesiredAccess);

/* EOF */

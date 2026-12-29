/*
 *  COPYRIGHT:        See COPYING in the top level directory
 *  PROJECT:          ReactOS Win32k subsystem
 *  PURPOSE:          Desktops
 *  FILE:             subsystems/win32/win32k/ntuser/desktop.c
 *  PROGRAMMER:       Casper S. Hornstrup (chorns@users.sourceforge.net)
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserDesktop);

#include <reactos/buildno.h>

static NTSTATUS
UserInitializeDesktop(PDESKTOP pdesk, PUNICODE_STRING DesktopName, PWINSTATION_OBJECT pwinsta);

static NTSTATUS
IntMapDesktopView(IN PDESKTOP pdesk, IN PEPROCESS Process, IN PPROCESSINFO ppi);

static NTSTATUS
IntUnmapDesktopView(IN PDESKTOP pdesk, IN PEPROCESS Process, IN PPROCESSINFO ppi);

static VOID
IntFreeDesktopHeap(IN PDESKTOP pdesk);

static BOOLEAN
IntOrphanDesktopHeap(_Inout_ PDESKTOP pdesk, _In_ ULONG cWindows);

static BOOLEAN
IntReferenceDesktopIfAlive(_In_ PDESKTOP pdesk);

/* GLOBALS *******************************************************************/

/* These can be changed via registry settings.
 * Default values (interactive desktop / non-interactive desktop):
 * Windows 2003 x86: 3 MB / 512 KB (Disconnect: 64 KB, Winlogon: 128 KB)
 * Windows 7 x86: 12 MB / 512 KB
 * Windows 7 x64: 20 MB / 768 KB
 * Windows 10 x64: 20 MB / 4 MB
 *
 * The non-interactive heap is the one of the Service-0x0-3e7$\Default desktop,
 * shared by every process the SYSTEM account starts outside the interactive
 * window station (the Chrome updater and its crash handlers, COM surrogates).
 * With 128 KB it ran out of room for the CLIENTTHREADINFO of the threads that
 * connect, and the next process failed with STATUS_DLL_INIT_FAILED (0xC0000142)
 * from user32's DllMain. Windows 7 uses 512 KB (x86) and 768 KB (x64), the third
 * value of SharedSection in Session Manager\SubSystems\Windows; Windows 10 is
 * not smaller (see above).
 * See:
 * - https://dbmentors.blogspot.com/2011/09/desktop-heap-overview.html
 * - https://www.ibm.com/support/pages/using-microsoft-desktop-heap-monitor-dheapmon-determine-desktop-heap-space-and-troubleshoot-filenet-p8-and-image-services-issues
 * - https://www.betaarchive.com/wiki/index.php?title=Microsoft_KB_Archive/184802
 * - https://kb.firedaemon.com/support/solutions/articles/4000086192-windows-service-quota-limits-and-desktop-heap-exhaustion
 * - https://learn.microsoft.com/en-us/troubleshoot/windows-server/performance/desktop-heap-limitation-out-of-memory
 */
#ifdef _WIN64
DWORD gdwDesktopSectionSize = 20 * 1024; // 20 MB (Windows 7 style)
#else
DWORD gdwDesktopSectionSize = 3 * 1024;  // 3 MB (Windows 2003 style)
#endif
#ifdef _WIN64
DWORD gdwNOIOSectionSize    = 768;
#else
DWORD gdwNOIOSectionSize    = 512;
#endif
DWORD gdwWinlogonSectionSize = 128;

/*
 * Currently active (input) desktop. It holds no object reference: every thread on a
 * desktop references it, so it is only deleted when nothing runs on it, and the delete
 * (IntLeaveInputDesktop, under the USER lock) hands input back to "Default" before the
 * object goes away, so this pointer never dangles. A COPY of it (or of its desktop
 * window) must not be used after a call that leaves the USER lock: the input desktop can
 * be switched away from and closed meanwhile. Code that waits uses the thread's own
 * desktop (referenced by the thread) or re-reads this.
 */
PDESKTOP gpdeskInputDesktop = NULL;
static LARGE_INTEGER gliDesktopSerial;
static KSPIN_LOCK gsplDesktopSerial;
HDC ScreenDeviceContext = NULL;
PTHREADINFO gptiDesktopThread = NULL;
HCURSOR gDesktopCursor = NULL;
PKEVENT gpDesktopThreadStartedEvent = NULL;
PKEVENT gpDesktopSwitchEvent = NULL;    ///< WinSta0_DesktopSwitch legacy (NT 3.5+) event.
HANDLE ghDesktopSwitchEvent = NULL;     ///< WinSta0_DesktopSwitch handle in the CSRSS process.

/* OBJECT CALLBACKS **********************************************************/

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
                      OUT PVOID *Object)
{
    NTSTATUS Status;
    PDESKTOP Desktop;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PLIST_ENTRY NextEntry, ListHead;
    PWINSTATION_OBJECT WinStaObject = (PWINSTATION_OBJECT)ParseObject;
    UNICODE_STRING DesktopName;
    PBOOLEAN pContext = (PBOOLEAN) Context;

    if (pContext)
        *pContext = FALSE;

    /* Set the list pointers and loop the window station */
    ListHead = &WinStaObject->DesktopListHead;
    NextEntry = ListHead->Flink;
    while (NextEntry != ListHead)
    {
        /* Get the current desktop */
        Desktop = CONTAINING_RECORD(NextEntry, DESKTOP, ListEntry);

        /* A desktop whose last reference went is gone, even while its delete is still queued (the last
           object of its heap gives its reference back with a deferred delete): it is not found any more */
        if ((Desktop->dwDTFlags & DF_DESTROYED) ||
            OBJECT_TO_OBJECT_HEADER(Desktop)->PointerCount == 0)
        {
            NextEntry = NextEntry->Flink;
            continue;
        }

        /* A desktop that failed to get its DESKTOPINFO stays linked until its deferred delete runs */
        if (Desktop->pDeskInfo == NULL)
        {
            NextEntry = NextEntry->Flink;
            continue;
        }

        /* Get the desktop name */
        RtlInitUnicodeString(&DesktopName, Desktop->pDeskInfo->szDesktopName);

        /* Compare the name */
        if (RtlEqualUnicodeString(RemainingName,
                                  &DesktopName,
                                  (Attributes & OBJ_CASE_INSENSITIVE) != 0))
        {
            /* We found a match. Did this come from a create? */
            if (Context)
            {
                /* Unless OPEN_IF was given, fail with an error */
                if (!(Attributes & OBJ_OPENIF))
                {
                    /* Name collision */
                    return STATUS_OBJECT_NAME_COLLISION;
                }
                else
                {
                    /* Otherwise, return with a warning only */
                    Status = STATUS_OBJECT_NAME_EXISTS;
                }
            }
            else
            {
                /* This was a real open, so this is OK */
                Status = STATUS_SUCCESS;
            }

            /* Reference the desktop and return it (unless its last reference went meanwhile) */
            if (!IntReferenceDesktopIfAlive(Desktop))
            {
                NextEntry = NextEntry->Flink;
                continue;
            }
            *Object = Desktop;
            return Status;
        }

        /* Go to the next desktop */
        NextEntry = NextEntry->Flink;
    }

    /* If we got here but this isn't a create, just fail */
    if (!Context) return STATUS_OBJECT_NAME_NOT_FOUND;

    /* Create the desktop object */
    InitializeObjectAttributes(&ObjectAttributes, RemainingName, 0, NULL, NULL);
    Status = ObCreateObject(KernelMode,
                            ExDesktopObjectType,
                            &ObjectAttributes,
                            KernelMode,
                            NULL,
                            sizeof(DESKTOP),
                            0,
                            0,
                            (PVOID*)&Desktop);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlZeroMemory(Desktop, sizeof(DESKTOP));

    /* A serial number no other desktop gets: a screen DC names its desktop by it, and a freed desktop's address may be reused */
    {
        LARGE_INTEGER One, Old;

        One.QuadPart = 1;
        Old = ExInterlockedAddLargeInteger(&gliDesktopSerial, One, &gsplDesktopSerial);   /* the value before: unique per caller */
        Desktop->ullScreenSerial = (ULONGLONG)Old.QuadPart + 1;
    }

    /* Assign the session ID to the desktop */
    Desktop->dwSessionId = PsGetCurrentProcessSessionId(); // gSessionId
    ASSERT(Desktop->dwSessionId == WinStaObject->dwSessionId);

    /* Assign security to the desktop we have created */
    Status = IntAssignDesktopSecurityOnParse(WinStaObject, Desktop, AccessState);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Desktop);
        return Status;
    }

    /* Initialize the desktop */
    Status = UserInitializeDesktop(Desktop, RemainingName, WinStaObject);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Desktop);
        return Status;
    }

    /* Set the desktop object and return success */
    *Object = Desktop;
    *pContext = TRUE;
    return STATUS_SUCCESS;
}

/*
 * Frees the desktop window or the message window of a desktop that is deleted.
 * The windows belong to the desktop thread, which is not the thread that drops the
 * last reference. The window procedures are in win32k and the windows have no children,
 * so no message is needed: do what the desktop thread would do when it destroys them.
 * A process that exits with the last handle to a desktop (a sandboxed child on its
 * alternate desktop) has no Win32 thread any more, it borrows the desktop thread's.
 * It has no Win32 process either (ObKillProcess closes the handles after the process
 * callout), and a deferred delete runs in a system worker thread: freeing the window
 * needs one (region ownership and REGION_vCleanup), use CSRSS's.
 *
 * KeStackAttachProcess nests: a thread that is already attached (a handle closed from
 * an attached context) saves its state in ApcState and gets it back at the detach.
 * Only KeAttachProcess, or any attach from a DPC, is an INVALID_PROCESS_ATTACH_ATTEMPT,
 * and object deletion never runs at DISPATCH_LEVEL (Ob defers it to a worker).
 * CSRSS's Win32 process is tested under the USER lock, which its process callout also
 * takes, so it cannot go away between the test and the free.
 *
 * Returns FALSE, without touching the window, if no process with a Win32 process is
 * available (CSRSS has exited: it is a critical process, so the system is going down).
 * The caller then leaks the desktop heap with the window in it rather than freeing
 * memory the window still lives in, or freeing it without the context it needs.
 */
static BOOLEAN
IntFreeDesktopWindow(IN PWND pwnd)
{
    USER_REFERENCE_ENTRY Ref;
    PETHREAD Thread = PsGetCurrentThread();
    BOOLEAN bBorrowed = FALSE, bAttached = FALSE, bStillReferenced;
    KAPC_STATE ApcState;

    ASSERT(UserIsEnteredExclusive());
    ASSERT(KeGetCurrentIrql() < DISPATCH_LEVEL); /* not in a DPC */

    /* The desktop thread is gone (IntDesktopThreadProcessExit, IntReleaseDesktopThread):
       nothing is left to own the window or to free it with. Leak it and its heap. */
    if (gptiDesktopThread == NULL)
    {
        WARN("No desktop thread to free window %p of a deleted desktop with, leaking it\n", pwnd);
        return FALSE;
    }

    ASSERT(pwnd->head.pti == gptiDesktopThread);
    ASSERT(pwnd->spwndChild == NULL);

    if (PsGetCurrentProcessWin32Process() == NULL)
    {
        if (gpepCSRSS == NULL || PsGetProcessWin32Process(gpepCSRSS) == NULL)
        {
            ERR("No Win32 process to free window %p of a deleted desktop in, leaking it\n", pwnd);
            return FALSE;
        }

        KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
        bAttached = TRUE;
    }

    if (PsGetCurrentThreadWin32Thread() == NULL)
    {
        PsSetThreadWin32Thread(Thread, gptiDesktopThread, NULL);
        bBorrowed = TRUE;
    }

    UserRefObjectCo(pwnd, &Ref);
    co_UserFreeWindow(pwnd, gptiDesktopThread->ppi, gptiDesktopThread, FALSE);
    /* Still referenced by someone else (a thread that sent it a message and waits for the answer in
       co_IntSendMessageTimeoutSingle, BroadcastSystemMessage to all desktops): the window object stays
       in the desktop heap until that reference goes, and its handle with it. Freeing the heap now would
       leave both pointing at unmapped memory (the next UserGetWindowObject of the handle, or the last
       dereference, faults). Leak the heap instead, as when there is nothing to free the window with. */
    bStillReferenced = (pwnd->head.cLockObj > 1);
    if (bStillReferenced)
    {
        /* The desktop object is freed after this: the last dereference must not free the window into
           the heap of a desktop that is gone (FreeDeskThreadObject leaves it in the leaked heap) */
        pwnd->head.rpdesk = NULL;
    }
    UserDerefObjectCo(pwnd);

    /* Undo in the reverse order: nothing above returns early */
    if (bBorrowed)
        PsSetThreadWin32Thread(Thread, NULL, gptiDesktopThread);

    if (bAttached)
        KeUnstackDetachProcess(&ApcState);

    if (bStillReferenced)
    {
        ERR("Window %p of a deleted desktop is still referenced, keeping its heap\n", pwnd);
        return FALSE;
    }
    return TRUE;
}

/* CSRSS exited while desktop windows of its desktop thread still had child windows */
static BOOLEAN gbDesktopWindowsLeft = FALSE;

/*
 * The desktop window and the message window of a desktop are owned by the desktop
 * thread but live as long as their desktop: IntDesktopObjectDelete frees them. The
 * desktop thread runs in CSRSS, and the CSRSS of a session other than 0 exits when
 * the session ends (session 0's is a critical process). Its threads end in any
 * order, so the desktop thread must not destroy these windows at its exit: the
 * top-level windows of the other threads, CSRSS's console windows among them, are
 * their children and still unlink from them.
 */
BOOLEAN
IntIsDesktopOwnedWindow(_In_ PWND pwnd)
{
    PDESKTOP pdesk = pwnd->head.rpdesk;

    if (!pdesk)
        return FALSE;

    return (pdesk->pDeskInfo && pdesk->pDeskInfo->spwnd == pwnd) ||
           (pdesk->spwndMessage == pwnd);
}

/*
 * The last Win32 thread of the desktop thread's process (CSRSS) is exiting. Free the
 * desktop and message windows the desktop thread left (IntIsDesktopOwnedWindow) now,
 * while CSRSS still has its Win32 process and the system classes these windows use
 * (DestroyProcessClasses frees them next), then drop the reference DesktopThreadMain
 * took. A window that still has a child stays: a process of the session still has a
 * top-level window, CSRSS was terminated before it. Then the desktop thread's
 * THREADINFO and CSRSS's classes stay until the desktop frees the window
 * (IntReleaseDesktopThread); a desktop deleted with no Win32 process left to free
 * its window in leaves its heap and keeps them (IntFreeDesktopWindow).
 * Called with the USER lock, from the thread callout.
 */
VOID
IntDesktopThreadProcessExit(_In_ PPROCESSINFO ppi)
{
    PTHREADINFO ptiDesktop = gptiDesktopThread;
    ULONG i, Freed = 0, Left = 0;

    ASSERT(UserIsEnteredExclusive());

    if (!ptiDesktop || ptiDesktop->ppi != ppi)
        return;

    for (i = 0; i < gHandleTable->allocated_handles; i++)
    {
        PUSER_HANDLE_ENTRY Entry = &gHandleTable->handles[i];
        PWND pwnd, pwndOther;
        PDESKTOP pdesk;

        if (Entry->type != TYPE_WINDOW || Entry->pi != ptiDesktop)
            continue;

        pwnd = Entry->ptr;
        if (!IntIsDesktopOwnedWindow(pwnd))
            continue;

        /* One in destroy is not ours to free: it stays, and so does the THREADINFO */
        if (Entry->flags & HANDLEENTRY_INDESTROY)
        {
            Left++;
            continue;
        }

        pdesk = pwnd->head.rpdesk;
        pwndOther = (pdesk->pDeskInfo && pdesk->pDeskInfo->spwnd == pwnd) ?
                    pdesk->spwndMessage : (pdesk->pDeskInfo ? pdesk->pDeskInfo->spwnd : NULL);

        /* A window with children stays. So do both windows of a desktop when one has
           children or is in destroy: a thread of the desktop reaches them through the
           desktop's pointers, which are NULL once a window is freed (nothing may
           find the desktop with only one of the two) */
        if (pwnd->spwndChild ||
            (pwndOther && (pwndOther->spwndChild || UserObjectInDestroy(UserHMGetHandle(pwndOther)))))
        {
            Left++;
            continue;
        }

        if (!IntFreeDesktopWindow(pwnd))
        {
            Left++;
            continue;
        }

        Freed++;
        if (pdesk->pDeskInfo && pdesk->pDeskInfo->spwnd == pwnd)
        {
            pdesk->pDeskInfo->spwnd = NULL;
            pdesk->DesktopWindow = NULL;
        }
        if (pdesk->spwndMessage == pwnd)
            pdesk->spwndMessage = NULL;
    }

    if (Left)
    {
        WARN("CSRSS exits while %lu desktop windows still have child windows: they stay, "
             "with the desktop thread's THREADINFO and the classes of CSRSS\n", Left);
        ppi->W32PF_flags &= ~W32PF_CLASSESREGISTERED;
        gbDesktopWindowsLeft = TRUE;
        return;
    }

    TRACE("CSRSS exits: freed %lu windows of the desktop thread\n", Freed);
    /* As in IntReleaseDesktopThread: no desktop thread for the nested delete */
    gptiDesktopThread = NULL;
    IntDereferenceThreadInfo(ptiDesktop);
}

/*
 * A desktop freed the last of the windows IntDesktopThreadProcessExit had to leave:
 * free CSRSS's classes they used and drop the desktop thread's THREADINFO. Called
 * with the USER lock.
 */
static VOID
IntReleaseDesktopThread(VOID)
{
    PTHREADINFO ptiDesktop = gptiDesktopThread;
    ULONG i;

    ASSERT(UserIsEnteredExclusive());

    if (!gbDesktopWindowsLeft || !ptiDesktop)
        return;

    for (i = 0; i < gHandleTable->allocated_handles; i++)
    {
        PUSER_HANDLE_ENTRY Entry = &gHandleTable->handles[i];

        if (Entry->type == TYPE_WINDOW && Entry->pi == ptiDesktop &&
            IntIsDesktopOwnedWindow(Entry->ptr))
        {
            return;
        }
    }

    WARN("The windows CSRSS left are gone, releasing the desktop thread\n");
    gbDesktopWindowsLeft = FALSE;
    DestroyProcessClasses(ptiDesktop->ppi);

    /* The last reference to the THREADINFO ends in UserDeleteW32Process, which drops
       the startup desktop of CSRSS: another desktop delete, nested under the USER lock
       we hold. It finds no desktop thread (IntFreeDesktopWindow leaks then rather than
       free a window with a THREADINFO that is going away), and no window of its own to
       free: none of the windows tested above is left. */
    gptiDesktopThread = NULL;
    IntDereferenceThreadInfo(ptiDesktop);
}

/*
 * A desktop that is deleted cannot stay the input desktop: nothing references it
 * for that (a thread on a desktop references it, so no thread is on it any more).
 * Give input back to the "Default" desktop of the window station, as when it is
 * switched to, and clear the pointers if there is none. Called with the USER lock.
 */
static VOID
IntLeaveInputDesktop(IN PDESKTOP pdesk)
{
    static const UNICODE_STRING DefaultName = RTL_CONSTANT_STRING(L"Default");
    PWINSTATION_OBJECT pwinsta = pdesk->rpwinstaParent;
    PDESKTOP pdeskNew = NULL;
    PLIST_ENTRY Entry;

    if (pwinsta && pwinsta->ActiveDesktop == pdesk)
        pwinsta->ActiveDesktop = NULL;

    if (gpdeskInputDesktop != pdesk)
        return;

    ERR("Deleting the input desktop %p, switching input back to the default desktop\n", pdesk);

    if (pwinsta)
    {
        for (Entry = pwinsta->DesktopListHead.Flink;
             Entry != &pwinsta->DesktopListHead;
             Entry = Entry->Flink)
        {
            PDESKTOP pdeskTry = CONTAINING_RECORD(Entry, DESKTOP, ListEntry);
            UNICODE_STRING Name;

            if (pdeskTry == pdesk ||
                (pdeskTry->dwDTFlags & DF_DESTROYED) ||
                !pdeskTry->pDeskInfo ||
                !pdeskTry->pDeskInfo->spwnd)
            {
                continue;
            }

            RtlInitUnicodeString(&Name, pdeskTry->pDeskInfo->szDesktopName);
            if (RtlEqualUnicodeString(&Name, &DefaultName, TRUE))
            {
                pdeskNew = pdeskTry;
                break;
            }
        }
    }

    gpdeskInputDesktop = pdeskNew;
    /* As NtUserSwitchDesktop: the global foreground becomes the one of the desktop that has the input
       now (no foreground when there is none), the "pressed since" bits and the key state of the queues
       of the desktop that gets the input start again */
    IntForegroundFollowsInputDesktop();
    UserResetAsyncKeyStateRecent();
    UserResetDesktopKeyStates(NULL);
    UserSpbDropAll();
    /* Window redirection: no composed pixels of the old input desktop are kept */
    UserRedirFreeFrameBuffer();
    if (pwinsta)
        pwinsta->ActiveDesktop = pdeskNew;

    if (pdeskNew)
    {
        /* Show it as NtUserSwitchDesktop does, without the window-position call
           (it can send messages, and this runs in the context of whoever drops the
           last reference, often a process that is exiting). Its size is unchanged.
           The invalidation makes GDI regions, which need the PROCESSINFO of the
           current process: an exiting process has none any more, use CSRSS's. */
        PWND pwndDesk = pdeskNew->pDeskInfo->spwnd;
        BOOLEAN bAttached = FALSE;
        KAPC_STATE ApcState;

        pwndDesk->style |= WS_VISIBLE;

        if (PsGetCurrentProcessWin32Process() == NULL && gpepCSRSS)
        {
            KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
            bAttached = TRUE;
        }

        if (PsGetCurrentProcessWin32Process() != NULL)
        {
            PREGION Rgn = IntSysCreateRectpRgnIndirect(&pwndDesk->rcWindow);
            if (Rgn)
            {
                IntInvalidateWindows(pwndDesk, Rgn, RDW_FRAME | RDW_ERASE |
                                     RDW_INVALIDATE | RDW_ALLCHILDREN);
                REGION_Delete(Rgn);
            }
        }

        if (bAttached)
            KeUnstackDetachProcess(&ApcState);

        if (gpDesktopSwitchEvent)
            KePulseEvent(gpDesktopSwitchEvent, EVENT_INCREMENT, FALSE);
    }
}

#if DBG
static VOID IntDbgShellHookProblem(_In_ PDESKTOP Desktop, _In_ PCSTR What, _In_opt_ PVOID Arg);
static ULONG IntDbgCheckShellHookList(_In_ PDESKTOP Desktop, _In_ BOOLEAN Change, _In_ BOOLEAN CheckWindows);
#endif
static VOID IntFreeShellHookWindows(PDESKTOP Desktop);

NTSTATUS
NTAPI
IntDesktopObjectDelete(
    _In_ PVOID Parameters)
{
    PWIN32_DELETEMETHOD_PARAMETERS DeleteParameters = Parameters;
    PDESKTOP pdesk = (PDESKTOP)DeleteParameters->Object;
    BOOLEAN bLeakHeap = FALSE, bNoFree = FALSE;
    ULONG cHeld = 0;

    TRACE("Deleting desktop object 0x%p\n", pdesk);

    /*
     * A desktop whose create failed before UserInitializeDesktop linked it to its window station (its
     * security could not be assigned: a label above the creator, an owner it may not assign) is still the
     * zeroed object of IntDesktopObjectParse: no window station reference, no list entry, no heap, no window
     */
    if (pdesk->ListEntry.Flink == NULL)
    {
        ASSERT(pdesk->rpwinstaParent == NULL && pdesk->pheapDesktop == NULL);
        return STATUS_SUCCESS;
    }

    /* Free the desktop window and the message window */
    UserEnterExclusive();
    pdesk->dwDTFlags |= DF_DESTROYED;

    /* The input desktop holds no reference: when the last handle of a process that
       switched to its own desktop goes away, input must not stay on a freed desktop */
    IntLeaveInputDesktop(pdesk);

    /* A foreground queue still remembered for this desktop (no thread runs on it any more: only the queue of
       the desktop window thread, which serves every desktop, can be left here) stops pointing at it and gives
       its reference back: the queue would keep a pointer to the freed desktop */
    {
        PUSER_MESSAGE_QUEUE Queue = InterlockedExchangePointer((PVOID*)&pdesk->ActiveMessageQueue, NULL);
        if (Queue)
        {
            ERR("Deleted desktop %p still had the foreground queue %p\n", pdesk, Queue);
            if (InterlockedCompareExchangePointer((PVOID*)&Queue->Desktop, NULL, pdesk) == pdesk)
            {
                if (gpqForeground == Queue)
                    gpqForeground = NULL;
                IntDereferenceMessageQueue(Queue);
            }
        }
    }

    if (pdesk->pDeskInfo &&
        pdesk->pDeskInfo->spwnd)
    {
        PWND pwndDesktop = pdesk->pDeskInfo->spwnd;

        if (!IntFreeDesktopWindow(pwndDesktop))
        {
            bLeakHeap = TRUE;
            /* Freed but still referenced (its storage went, the object stays): the message window can and
               must be freed all the same. Not freed at all (no desktop thread or no Win32 process to free it
               with): neither can the message window be */
            if (pwndDesktop->state & WNDS_DESTROYED)
                cHeld++;
            else
                bNoFree = TRUE;
        }
    }

    /* Left alone, the message window would stay a live window (its handle valid, not destroyed) naming the
       desktop object freed after this */
    if (pdesk->spwndMessage && !bNoFree)
    {
        PWND pwndMessage = pdesk->spwndMessage;

        if (!IntFreeDesktopWindow(pwndMessage))
        {
            bLeakHeap = TRUE;
            if (pwndMessage->state & WNDS_DESTROYED)
                cHeld++;
            else
                bNoFree = TRUE;
        }
    }

    /* Remove the desktop from the window station's list of associated desktops */
    RemoveEntryList(&pdesk->ListEntry);

#if DBG
    /* Every window of the desktop is gone, and each takes its shell hook entry with it */
    if (pdesk->ShellHookWindows.Flink && IntDbgCheckShellHookList(pdesk, TRUE, FALSE) != 0)
        IntDbgShellHookProblem(pdesk, "entries are left when the desktop is deleted", pdesk->ShellHookWindows.Flink);
#endif
    /* The list of shell hook windows goes with the desktop */
    IntFreeShellHookWindows(pdesk);

    /* CSRSS has exited: the desktop thread may have no window left now */
    if (!bLeakHeap)
        IntReleaseDesktopThread();

    /* Only freed windows that are still referenced live in the heap: it goes with the last of them */
    if (bLeakHeap && !bNoFree && IntOrphanDesktopHeap(pdesk, cHeld))
        bLeakHeap = FALSE;

    UserLeave();

    /* Free the heap, unless a window still lives in it (see IntFreeDesktopWindow) */
    if (bLeakHeap)
        ERR("Leaking the heap of deleted desktop %p, its windows could not be freed\n", pdesk);
    else
        IntFreeDesktopHeap(pdesk);

    ObDereferenceObject(pdesk->rpwinstaParent);

    return STATUS_SUCCESS;
}

/*
 * The thread desktop handles of each process (PROCESSINFO.pThreadDesktops).
 *
 * A desktop handle that a thread of the process has as its thread desktop cannot be closed, also
 * not by another thread of the process: as on Windows (10.0.19045, cell W-C), CloseDesktop fails
 * with ERROR_BUSY and CloseHandle with ERROR_INVALID_HANDLE. When the last thread that has it
 * ends, the entry stays with no threads: as on Windows (cell W-C2), CloseDesktop closes the handle
 * then, while CloseHandle still fails with ERROR_INVALID_HANDLE. A thread that switches to another
 * desktop leaves no such entry (what Windows does then is not measured). The close callout
 * (IntDesktopOkToClose) runs with the handle table entry locked and must not take the USER lock,
 * so it cannot walk the threads of the process: it looks the handle up in this record instead.
 *
 * Lock order: USER lock -> handle table entry -> gThreadDesktopLock. gThreadDesktopLock is a
 * leaf: nothing else is taken or called while it is held. The record is changed only by the
 * threads of the process with the USER lock held (IntSetThreadDesktop, which thread init,
 * SetThreadDesktop and thread exit go through), so the changes are serialised by the USER lock;
 * gThreadDesktopLock orders them with the callout. The callout looks the PROCESSINFO up under
 * gThreadDesktopLock and the PROCESSINFO is freed only after the lock was taken once more
 * (IntFreeThreadDesktopHandles), so the callout never reads a freed one.
 *
 * Size: the lookup is a walk under gThreadDesktopLock, which all processes share, and the record is
 * nonpaged. An entry with threads is held by a live thread of the process, so those entries are never
 * more than its threads (and an entry is far smaller than the thread's own kernel stack). Entries with
 * no threads are held by nothing but an open handle; at most THREAD_DESKTOPS_KEPT_MAX of them are kept,
 * beyond that the handle of an ending thread is closable again. So the walk and the memory are bounded
 * by the live threads of the process plus that constant.
 */
static KSPIN_LOCK gThreadDesktopLock;

static
LONG
IntFindThreadDesktopHandle(
    _In_ PPROCESSINFO ppi,
    _In_ HDESK hdesk)
{
    ULONG i;

    for (i = 0; i < ppi->cThreadDesktops; i++)
    {
        if (ppi->pThreadDesktops[i].hdesk == hdesk)
            return (LONG)i;
    }
    return -1;
}

static
NTSTATUS
IntAddThreadDesktopHandle(
    _In_ PPROCESSINFO ppi,
    _In_ HDESK hdesk)
{
    PTHREAD_DESKTOP_HANDLE pNew, pOld;
    ULONG cNew;
    LONG i;
    KIRQL OldIrql;

    ASSERT(UserIsEnteredExclusive());
    ASSERT(hdesk != NULL);

    i = IntFindThreadDesktopHandle(ppi, hdesk);
    if (i >= 0)
    {
        /* The count is used only by the writers, which the USER lock serialises */
        if (ppi->pThreadDesktops[i].cThreads == 0)
            ppi->cThreadDesktopsKept--;
        ppi->pThreadDesktops[i].cThreads++;
        return STATUS_SUCCESS;
    }

    if (ppi->cThreadDesktops == ppi->cThreadDesktopsMax)
    {
        /* Grow outside the spin lock */
        cNew = ppi->cThreadDesktopsMax ? ppi->cThreadDesktopsMax * 2 : 4;
        pNew = ExAllocatePoolWithTag(NonPagedPool, cNew * sizeof(THREAD_DESKTOP_HANDLE), USERTAG_THREADDESKTOPS);
        if (pNew == NULL)
            return STATUS_NO_MEMORY;
        if (ppi->cThreadDesktops)
            RtlCopyMemory(pNew, ppi->pThreadDesktops, ppi->cThreadDesktops * sizeof(THREAD_DESKTOP_HANDLE));

        KeAcquireSpinLock(&gThreadDesktopLock, &OldIrql);
        pOld = ppi->pThreadDesktops;
        ppi->pThreadDesktops = pNew;
        ppi->cThreadDesktopsMax = cNew;
        KeReleaseSpinLock(&gThreadDesktopLock, OldIrql);

        if (pOld)
            ExFreePoolWithTag(pOld, USERTAG_THREADDESKTOPS);
    }

    KeAcquireSpinLock(&gThreadDesktopLock, &OldIrql);
    ppi->pThreadDesktops[ppi->cThreadDesktops].hdesk = hdesk;
    ppi->pThreadDesktops[ppi->cThreadDesktops].cThreads = 1;
    ppi->cThreadDesktops++;
    KeReleaseSpinLock(&gThreadDesktopLock, OldIrql);

    return STATUS_SUCCESS;
}

/* bThreadEnds: the thread that leaves the handle is ending; its last one keeps the entry with no threads, unless
   THREAD_DESKTOPS_KEPT_MAX entries are kept already */
static
VOID
IntRemoveThreadDesktopHandle(
    _In_ PPROCESSINFO ppi,
    _In_ HDESK hdesk,
    _In_ BOOLEAN bThreadEnds)
{
    LONG i;
    KIRQL OldIrql;

    ASSERT(UserIsEnteredExclusive());

    i = IntFindThreadDesktopHandle(ppi, hdesk);
    ASSERT(i >= 0);
    if (i < 0)
        return;

    if (ppi->pThreadDesktops[i].cThreads > 1)
    {
        ppi->pThreadDesktops[i].cThreads--;
        return;
    }
    if (bThreadEnds && ppi->pThreadDesktops[i].cThreads == 1)
    {
        if (ppi->cThreadDesktopsKept < THREAD_DESKTOPS_KEPT_MAX)
        {
            ppi->pThreadDesktops[i].cThreads = 0;
            ppi->cThreadDesktopsKept++;
            return;
        }
        WARN("Desktop handle 0x%p of an ended thread is not kept: %lu are\n", hdesk, ppi->cThreadDesktopsKept);
    }
    else if (ppi->pThreadDesktops[i].cThreads == 0)
    {
        /* A kept entry goes (CloseDesktop) */
        ppi->cThreadDesktopsKept--;
    }

    KeAcquireSpinLock(&gThreadDesktopLock, &OldIrql);
    ppi->cThreadDesktops--;
    ppi->pThreadDesktops[i] = ppi->pThreadDesktops[ppi->cThreadDesktops];
    KeReleaseSpinLock(&gThreadDesktopLock, OldIrql);
}

/* Gives the thread its desktop handle and keeps the record of the process in step */
static
NTSTATUS
IntSetThreadDesktopHandle(
    _In_ PTHREADINFO pti,
    _In_opt_ HDESK hdesk)
{
    NTSTATUS Status;

    if (pti->hdesk == hdesk)
        return STATUS_SUCCESS;

    /* The new one first: the only step that can fail */
    if (hdesk != NULL)
    {
        Status = IntAddThreadDesktopHandle(pti->ppi, hdesk);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (pti->hdesk != NULL)
        IntRemoveThreadDesktopHandle(pti->ppi, pti->hdesk, (pti->TIF_flags & TIF_INCLEANUP) != 0);

    pti->hdesk = hdesk;
    return STATUS_SUCCESS;
}

/* Thread exit: a thread that could not leave its desktop leaves the handle closable through CloseDesktop */
VOID
IntThreadDesktopHandleExit(
    _In_ PTHREADINFO pti)
{
    if (pti->hdesk != NULL)
    {
        ERR("Thread 0x%p ends with desktop handle 0x%p\n", pti, pti->hdesk);
        IntSetThreadDesktopHandle(pti, NULL);
    }
}

/* Called when the last thread of the process has ended (UserProcessDestroy) and again before the PROCESSINFO is
   freed, when Win32Process of the process no longer points to it */
VOID
IntFreeThreadDesktopHandles(
    _In_ PPROCESSINFO ppi)
{
    PTHREAD_DESKTOP_HANDLE p;
    KIRQL OldIrql;

    /* Also waits for a callout that found this PROCESSINFO before it was unlinked from the process */
    KeAcquireSpinLock(&gThreadDesktopLock, &OldIrql);
    p = ppi->pThreadDesktops;
    ppi->pThreadDesktops = NULL;
    ppi->cThreadDesktops = 0;
    ppi->cThreadDesktopsMax = 0;
    ppi->cThreadDesktopsKept = 0;
    KeReleaseSpinLock(&gThreadDesktopLock, OldIrql);

    if (p)
        ExFreePoolWithTag(p, USERTAG_THREADDESKTOPS);
}

/* Is the handle the thread desktop of a thread of the process? Called without the USER lock */
static
BOOLEAN
IntIsThreadDesktopHandle(
    _In_ PEPROCESS Process,
    _In_ HANDLE Handle)
{
    PPROCESSINFO ppi;
    BOOLEAN bFound = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&gThreadDesktopLock, &OldIrql);
    ppi = PsGetProcessWin32Process(Process);
    if (ppi != NULL)
        bFound = (IntFindThreadDesktopHandle(ppi, (HDESK)Handle) >= 0);
    KeReleaseSpinLock(&gThreadDesktopLock, OldIrql);

    return bFound;
}

/* The number of threads of the process that have the handle as their desktop: 0 for an entry kept after its last
   thread ended, -1 when the handle is not in the record. The USER lock serialises the writers */
static
LONG
IntThreadDesktopHandleThreads(
    _In_ PPROCESSINFO ppi,
    _In_ HDESK hdesk)
{
    LONG i;

    ASSERT(UserIsEnteredExclusive());

    i = IntFindThreadDesktopHandle(ppi, hdesk);
    return (i < 0) ? -1 : (LONG)ppi->pThreadDesktops[i].cThreads;
}

NTSTATUS
NTAPI
IntDesktopOkToClose(
    _In_ PVOID Parameters)
{
    PWIN32_OKAYTOCLOSEMETHOD_PARAMETERS OkToCloseParameters = Parameters;
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    /* The thread desktop of any thread of the process that owns the handle, whoever closes it.
       A terminating process has no PROCESSINFO any more when its handles are closed */
    if (OkToCloseParameters->Process != NULL &&
        IntIsThreadDesktopHandle(OkToCloseParameters->Process, OkToCloseParameters->Handle))
    {
        return STATUS_ACCESS_DENIED;
    }

    if (pti == NULL || pti->ppi == NULL)
    {
        /* This happens when we leak desktop handles */
        return STATUS_SUCCESS;
    }

    /* Do not allow the current desktop or the initial desktop to be closed */
    if (OkToCloseParameters->Handle == pti->ppi->hdeskStartup ||
        OkToCloseParameters->Handle == pti->hdesk)
    {
        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IntDesktopObjectOpen(
    _In_ PVOID Parameters)
{
    NTSTATUS Ret;
    PWIN32_OPENMETHOD_PARAMETERS OpenParameters = Parameters;
    PPROCESSINFO ppi = PsGetProcessWin32Process(OpenParameters->Process);
    if (ppi == NULL)
        return STATUS_SUCCESS;

    UserEnterExclusive();
    /*
     * The view belongs to the process the handle is opened in. The callout can run
     * attached to another process (a process outside the desktop's session is called
     * out through a process of that session): the current process is not the one to use.
     * Look at the process info again under the lock: it can have gone while waiting.
     */
    ppi = PsGetProcessWin32Process(OpenParameters->Process);
    if (ppi == NULL)
        Ret = STATUS_SUCCESS;
    else
        Ret = IntMapDesktopView((PDESKTOP)OpenParameters->Object,
                                OpenParameters->Process,
                                ppi);
    UserLeave();
    return Ret;
}

NTSTATUS
NTAPI
IntDesktopObjectClose(
    _In_ PVOID Parameters)
{
    NTSTATUS Ret;
    PWIN32_CLOSEMETHOD_PARAMETERS CloseParameters = Parameters;
    PPROCESSINFO ppi = PsGetProcessWin32Process(CloseParameters->Process);
    if (ppi == NULL)
    {
        /* This happens when the process leaks desktop handles.
         * At this point the PPROCESSINFO is already destroyed */
        return STATUS_SUCCESS;
    }

    UserEnterExclusive();
    /*
     * The view belongs to the process whose handle is closed, which is not always the
     * current process (the callout runs attached to a process of the desktop's session
     * when the closing one is outside it). The process info can also have been torn down
     * while this thread waited for the lock: look again, and take nothing from the
     * current process.
     */
    ppi = PsGetProcessWin32Process(CloseParameters->Process);
    if (ppi == NULL)
        Ret = STATUS_SUCCESS;
    else
        Ret = IntUnmapDesktopView((PDESKTOP)CloseParameters->Object,
                                  CloseParameters->Process,
                                  ppi);
    UserLeave();
    return Ret;
}


/* PRIVATE FUNCTIONS **********************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDesktopImpl(VOID)
{
    GENERIC_MAPPING IntDesktopMapping = { DESKTOP_READ,
                                          DESKTOP_WRITE,
                                          DESKTOP_EXECUTE,
                                          DESKTOP_ALL_ACCESS};

    /* Set Desktop Object Attributes */
    ExDesktopObjectType->TypeInfo.DefaultNonPagedPoolCharge = sizeof(DESKTOP);
    ExDesktopObjectType->TypeInfo.GenericMapping = IntDesktopMapping;
    ExDesktopObjectType->TypeInfo.ValidAccessMask = DESKTOP_ALL_ACCESS;

    KeInitializeSpinLock(&gThreadDesktopLock);

    /* Allocate memory for the event structure */
    gpDesktopThreadStartedEvent = ExAllocatePoolWithTag(NonPagedPool,
                                                        sizeof(KEVENT),
                                                        USERTAG_EVENT);
    if (!gpDesktopThreadStartedEvent)
    {
        ERR("Failed to allocate event!\n");
        return STATUS_NO_MEMORY;
    }

    /* Initialize the kernel event */
    KeInitializeEvent(gpDesktopThreadStartedEvent,
                      SynchronizationEvent,
                      FALSE);

    return STATUS_SUCCESS;
}

static NTSTATUS
GetSystemVersionString(OUT PWSTR pwszzVersion,
                       IN SIZE_T cchDest,
                       IN BOOLEAN InSafeMode,
                       IN BOOLEAN AppendNtSystemRoot)
{
    NTSTATUS Status;

    RTL_OSVERSIONINFOEXW VerInfo;
    UNICODE_STRING BuildLabString;
    UNICODE_STRING CSDVersionString;
    RTL_QUERY_REGISTRY_TABLE VersionConfigurationTable[] =
    {
        {
            NULL,
            RTL_QUERY_REGISTRY_DIRECT,
            L"BuildLab",
            &BuildLabString,
            REG_NONE, NULL, 0
        },
        {
            NULL,
            RTL_QUERY_REGISTRY_DIRECT,
            L"CSDVersion",
            &CSDVersionString,
            REG_NONE, NULL, 0
        },

        {0}
    };

    WCHAR BuildLabBuffer[256];
    WCHAR VersionBuffer[256];
    PWCHAR EndBuffer;

    VerInfo.dwOSVersionInfoSize = sizeof(VerInfo);

    /*
     * This call is uniquely used to retrieve the current CSD numbers.
     * All the rest (major, minor, ...) is either retrieved from the
     * SharedUserData structure, or from the registry.
     */
    RtlGetVersion((PRTL_OSVERSIONINFOW)&VerInfo);

    /*
     * - Retrieve the BuildLab string from the registry (set by the kernel).
     * - In kernel-mode, szCSDVersion is not initialized. Initialize it
     *   and query its value from the registry.
     */
    RtlZeroMemory(BuildLabBuffer, sizeof(BuildLabBuffer));
    RtlInitEmptyUnicodeString(&BuildLabString,
                              BuildLabBuffer,
                              sizeof(BuildLabBuffer));
    RtlZeroMemory(VerInfo.szCSDVersion, sizeof(VerInfo.szCSDVersion));
    RtlInitEmptyUnicodeString(&CSDVersionString,
                              VerInfo.szCSDVersion,
                              sizeof(VerInfo.szCSDVersion));
    Status = RtlQueryRegistryValues(RTL_REGISTRY_WINDOWS_NT,
                                    L"",
                                    VersionConfigurationTable,
                                    NULL,
                                    NULL);
    if (!NT_SUCCESS(Status))
    {
        /* Indicate nothing is there */
        BuildLabString.Length = 0;
        CSDVersionString.Length = 0;
    }
    /* NULL-terminate the strings */
    BuildLabString.Buffer[BuildLabString.Length / sizeof(WCHAR)] = UNICODE_NULL;
    CSDVersionString.Buffer[CSDVersionString.Length / sizeof(WCHAR)] = UNICODE_NULL;

    EndBuffer = VersionBuffer;
    if ( /* VerInfo.wServicePackMajor != 0 && */ CSDVersionString.Length)
    {
        /* Print the version string */
        Status = RtlStringCbPrintfExW(VersionBuffer,
                                      sizeof(VersionBuffer),
                                      &EndBuffer,
                                      NULL,
                                      0,
                                      L": %wZ",
                                      &CSDVersionString);
        if (!NT_SUCCESS(Status))
        {
            /* No version, NULL-terminate the string */
            *EndBuffer = UNICODE_NULL;
        }
    }
    else
    {
        /* No version, NULL-terminate the string */
        *EndBuffer = UNICODE_NULL;
    }

    if (InSafeMode)
    {
        /* String for Safe Mode */
        Status = RtlStringCchPrintfW(pwszzVersion,
                                     cchDest,
                                     L"%S (NT %u.%u Build %u%s)\n",
                                     NITRO_SERIES_TITLE_STR,
                                     SharedUserData->NtMajorVersion,
                                     SharedUserData->NtMinorVersion,
                                     (VerInfo.dwBuildNumber & 0xFFFF),
                                     VersionBuffer);

        if (AppendNtSystemRoot && NT_SUCCESS(Status))
        {
            Status = RtlStringCbPrintfW(VersionBuffer,
                                        sizeof(VersionBuffer),
                                        L" - %s\n",
                                        SharedUserData->NtSystemRoot);
            if (NT_SUCCESS(Status))
            {
                /* Replace the last newline by a NULL, before concatenating */
                EndBuffer = wcsrchr(pwszzVersion, L'\n');
                if (EndBuffer) *EndBuffer = UNICODE_NULL;

                /* The concatenated string has a terminating newline */
                Status = RtlStringCchCatW(pwszzVersion,
                                          cchDest,
                                          VersionBuffer);
                if (!NT_SUCCESS(Status))
                {
                    /* Concatenation failed, put back the newline */
                    if (EndBuffer) *EndBuffer = L'\n';
                }
            }

            /* Override any failures as the NtSystemRoot string is optional */
            Status = STATUS_SUCCESS;
        }
    }
    else
    {
        /* Multi-string for Normal Mode */
        Status = RtlStringCchPrintfW(pwszzVersion,
                                     cchDest,
                                     L"%S\n"
                                     L"Reporting NT %u.%u (Build %u%s)\n",
                                     NITRO_SERIES_TITLE_STR,
                                     SharedUserData->NtMajorVersion,
                                     SharedUserData->NtMinorVersion,
                                     (VerInfo.dwBuildNumber & 0xFFFF),
                                     VersionBuffer);

        if (AppendNtSystemRoot && NT_SUCCESS(Status))
        {
            Status = RtlStringCbPrintfW(VersionBuffer,
                                        sizeof(VersionBuffer),
                                        L"%s\n",
                                        SharedUserData->NtSystemRoot);
            if (NT_SUCCESS(Status))
            {
                Status = RtlStringCchCatW(pwszzVersion,
                                          cchDest,
                                          VersionBuffer);
            }

            /* Override any failures as the NtSystemRoot string is optional */
            Status = STATUS_SUCCESS;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        /* Fall-back string */
        Status = RtlStringCchPrintfW(pwszzVersion,
                                     cchDest,
                                     L"%S\n",
                                     NITRO_SERIES_TITLE_STR);
        if (!NT_SUCCESS(Status))
        {
            /* General failure, NULL-terminate the string */
            pwszzVersion[0] = UNICODE_NULL;
        }
    }

    /*
     * Convert the string separators (newlines) into NULLs
     * and NULL-terminate the multi-string.
     */
    while (*pwszzVersion)
    {
        EndBuffer = wcschr(pwszzVersion, L'\n');
        if (!EndBuffer) break;
        pwszzVersion = EndBuffer;

        *pwszzVersion++ = UNICODE_NULL;
    }
    *pwszzVersion = UNICODE_NULL;

    return Status;
}


/*
 * Whether the DACL of the window station gives the caller what a process needs to use it: the clipboard,
 * the global atoms, ending the session and reading its attributes (the rights of the interactive user,
 * not the limited ones of the administrators group).
 */
static BOOLEAN
IntWinStaGrantsUserAccess(
    _In_ HWINSTA hWinSta)
{
    const ACCESS_MASK UserRights = WINSTA_ACCESSCLIPBOARD | WINSTA_ACCESSGLOBALATOMS |
                                   WINSTA_EXITWINDOWS | WINSTA_READATTRIBUTES;
    OBJECT_HANDLE_INFORMATION HandleInfo;
    PVOID WinStaObject;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(hWinSta,
                                       0,
                                       ExWindowStationObjectType,
                                       KernelMode,
                                       &WinStaObject,
                                       &HandleInfo);
    if (!NT_SUCCESS(Status))
        return FALSE;

    ObDereferenceObject(WinStaObject);
    return (HandleInfo.GrantedAccess & UserRights) == UserRights;
}

/*
 * Whether the DACL of the window station has an entry that allows the token's own identity: its user
 * or one of its enabled groups (deny-only groups and restricting SIDs do not count). When the window
 * station refuses a process although such an entry exists, it is the restricting SIDs that refuse it.
 * FALSE when this cannot be found out.
 */
static BOOLEAN
IntWinStaDaclNamesTokenIdentity(
    _In_ PEPROCESS Process,
    _In_ PWINSTATION_OBJECT WinSta)
{
    PACCESS_TOKEN Token;
    PTOKEN_USER User = NULL;
    PTOKEN_GROUPS Groups = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL;
    BOOLEAN SdAllocated = FALSE, DaclPresent = FALSE, DaclDefaulted, Found = FALSE;
    PACL Dacl = NULL;
    PACE_HEADER Ace;
    PSID Sid;
    ULONG i, j;

    Token = PsReferencePrimaryToken(Process);
    if (!Token)
        return FALSE;
    if (!NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID*)&User)) ||
        !NT_SUCCESS(SeQueryInformationToken(Token, TokenGroups, (PVOID*)&Groups)))
    {
        goto Done;
    }
    if (!NT_SUCCESS(ObGetObjectSecurity(WinSta, &Sd, &SdAllocated)) || !Sd)
        goto Done;
    if (!NT_SUCCESS(RtlGetDaclSecurityDescriptor(Sd, &DaclPresent, &Dacl, &DaclDefaulted)) ||
        !DaclPresent || !Dacl)
    {
        goto Done;
    }

    for (i = 0; !Found && i < Dacl->AceCount; i++)
    {
        if (!NT_SUCCESS(RtlGetAce(Dacl, i, (PVOID*)&Ace)))
            break;
        if (Ace->AceType != ACCESS_ALLOWED_ACE_TYPE || (Ace->AceFlags & INHERIT_ONLY_ACE) ||
            ((PACCESS_ALLOWED_ACE)Ace)->Mask == 0)
        {
            continue;
        }
        Sid = (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart;
        if (!(User->User.Attributes & SE_GROUP_USE_FOR_DENY_ONLY) && RtlEqualSid(Sid, User->User.Sid))
            Found = TRUE;
        for (j = 0; !Found && j < Groups->GroupCount; j++)
        {
            if ((Groups->Groups[j].Attributes & (SE_GROUP_ENABLED | SE_GROUP_USE_FOR_DENY_ONLY)) == SE_GROUP_ENABLED &&
                RtlEqualSid(Sid, Groups->Groups[j].Sid))
            {
                Found = TRUE;
            }
        }
    }

Done:
    if (Sd)
        ObReleaseObjectSecurity(Sd, SdAllocated);
    if (Groups)
        ExFreePool(Groups);
    if (User)
        ExFreePool(User);
    ObDereferenceObject(Token);
    return Found;
}

/*
 * IntResolveDesktop
 *
 * The IntResolveDesktop function attempts to retrieve valid handles to
 * a desktop and a window station suitable for the specified process.
 * The specified desktop path string is used only as a hint for the resolution.
 *
 * - If the process is already assigned to a window station and a desktop,
 *   handles to these objects are returned directly regardless of the specified
 *   desktop path string. This is what happens when this function is called for
 *   a process that has been already started and connected to the Win32 USER.
 *
 * - If the process is being connected to the Win32 USER, or is in a state
 *   where a window station is assigned to it but no desktop yet, the desktop
 *   path string is used as a hint for the resolution.
 *   A specified window station (if any, otherwise "WinSta0" is used as default)
 *   is tested for existence and accessibility. If the checks are OK a handle
 *   to it is returned. Otherwise we either fail (the window station does not
 *   exist) or, in case a default window station was used, we attempt to open
 *   or create a non-interactive Service-0xXXXX-YYYY$ window station. This is
 *   typically what happens when a non-interactive process is started while
 *   the WinSta0 window station was used as the default one.
 *   A specified desktop (if any, otherwise "Default" is used as default)
 *   is then tested for existence on the opened window station.
 *
 * - Rules for the choice of the default window station, when none is specified
 *   in the desktop path:
 *
 *   1. By default, a SYSTEM process connects to a non-interactive window
 *      station, either the Service-0x0-3e7$ (from the SYSTEM LUID) station,
 *      or one that has been inherited and that is non-interactive.
 *      Only when the interactive window station WinSta0 is specified that
 *      the process can connect to it (e.g. the case of interactive services).
 *
 *   2. An interactive process, i.e. a process whose LUID is the same as the
 *      one assigned to WinSta0 by Winlogon on user logon, connects by default
 *      to the WinSta0 window station, unless it has inherited from another
 *      interactive window station (which must be... none other than WinSta0).
 *
 *   3. A non-interactive (but not SYSTEM) process connects by default to
 *      a non-interactive Service-0xXXXX-YYYY$ window station (whose name
 *      is derived from the process' LUID), or to another non-interactive
 *      window station that has been inherited.
 *      Otherwise it may be able connect to the interactive WinSta0 only if
 *      it has explicit access rights to it.
 *
 * Parameters
 *    Process
 *       The user process object.
 *
 *    DesktopPath
 *       The desktop path string used as a hint for desktop resolution.
 *
 *    bInherit
 *       Whether or not the returned handles are inheritable.
 *
 *    phWinSta
 *       Pointer to a window station handle.
 *
 *    phDesktop
 *       Pointer to a desktop handle.
 *
 * Return Value
 *    Status code.
 */

NTSTATUS
FASTCALL
IntResolveDesktop(
    IN PEPROCESS Process,
    IN PUNICODE_STRING DesktopPath,
    IN BOOL bInherit,
    OUT HWINSTA* phWinSta,
    OUT HDESK* phDesktop)
{
    NTSTATUS Status;
    HWINSTA hWinSta = NULL, hWinStaDup = NULL;
    HDESK hDesktop = NULL, hDesktopDup = NULL;
    PPROCESSINFO ppi;
    HANDLE hProcess = NULL;
    LUID ProcessLuid;
    USHORT StrSize;
    SIZE_T MemSize;
    PSECURITY_DESCRIPTOR ServiceSD;
    POBJECT_ATTRIBUTES ObjectAttributes = NULL;
    PUNICODE_STRING ObjectName;
    UNICODE_STRING WinStaName, DesktopName;
    const UNICODE_STRING WinSta0Name = RTL_CONSTANT_STRING(L"WinSta0");
    PWINSTATION_OBJECT WinStaObject;
    HWINSTA hTempWinSta = NULL;
    BOOLEAN bUseDefaultWinSta = FALSE;
    BOOLEAN bInteractive = FALSE;
    BOOLEAN bAccessAllowed = FALSE;
    BOOLEAN bWinStaDenied = FALSE;

    ASSERT(UserIsEnteredExclusive());

    ASSERT(phWinSta);
    ASSERT(phDesktop);
    ASSERT(DesktopPath);

    *phWinSta  = NULL;
    *phDesktop = NULL;

    ppi = PsGetProcessWin32Process(Process);
    /* ppi is typically NULL for console applications that connect to Win32 USER */
    if (!ppi) TRACE("IntResolveDesktop: ppi is NULL!\n");

    if (ppi && ppi->hwinsta != NULL && ppi->hdeskStartup != NULL)
    {
        /*
         * If this process is the current one, just return the cached handles.
         * Otherwise, open the window station and desktop objects.
         */
        if (Process == PsGetCurrentProcess())
        {
            hWinSta  = ppi->hwinsta;
            hDesktop = ppi->hdeskStartup;
        }
        else
        {
            Status = ObOpenObjectByPointer(ppi->prpwinsta,
                                           0,
                                           NULL,
                                           MAXIMUM_ALLOWED,
                                           ExWindowStationObjectType,
                                           UserMode,
                                           (PHANDLE)&hWinSta);
            if (!NT_SUCCESS(Status))
            {
                ERR("IntResolveDesktop: Could not reference window station 0x%p\n", ppi->prpwinsta);
                SetLastNtError(Status);
                return Status;
            }

            Status = ObOpenObjectByPointer(ppi->rpdeskStartup,
                                           0,
                                           NULL,
                                           MAXIMUM_ALLOWED,
                                           ExDesktopObjectType,
                                           UserMode,
                                           (PHANDLE)&hDesktop);
            if (!NT_SUCCESS(Status))
            {
                ERR("IntResolveDesktop: Could not reference desktop 0x%p\n", ppi->rpdeskStartup);
                ObCloseHandle(hWinSta, UserMode);
                SetLastNtError(Status);
                return Status;
            }
        }

        *phWinSta  = hWinSta;
        *phDesktop = hDesktop;
        return STATUS_SUCCESS;
    }

    /* We will by default use the default window station and desktop */
    RtlInitEmptyUnicodeString(&WinStaName, NULL, 0);
    RtlInitEmptyUnicodeString(&DesktopName, NULL, 0);

    /*
     * Parse the desktop path string which can be of the form "WinSta\Desktop"
     * or just "Desktop". In the latter case we use the default window station
     * on which the process is attached to (or if none, "WinSta0").
     */
    if (DesktopPath->Buffer != NULL && DesktopPath->Length > sizeof(WCHAR))
    {
        DesktopName = *DesktopPath;

        /* Find the separator */
        while (DesktopName.Length > 0 && *DesktopName.Buffer &&
               *DesktopName.Buffer != OBJ_NAME_PATH_SEPARATOR)
        {
            DesktopName.Buffer++;
            DesktopName.Length -= sizeof(WCHAR);
            DesktopName.MaximumLength -= sizeof(WCHAR);
        }
        if (DesktopName.Length > 0)
        {
            RtlInitEmptyUnicodeString(&WinStaName, DesktopPath->Buffer,
                                      DesktopPath->Length - DesktopName.Length);
            // (USHORT)((ULONG_PTR)DesktopName.Buffer - (ULONG_PTR)DesktopPath->Buffer);
            WinStaName.Length = WinStaName.MaximumLength;

            /* Skip the separator */
            DesktopName.Buffer++;
            DesktopName.Length -= sizeof(WCHAR);
            DesktopName.MaximumLength -= sizeof(WCHAR);
        }
        else
        {
            RtlInitEmptyUnicodeString(&WinStaName, NULL, 0);
            DesktopName = *DesktopPath;
        }
    }

    TRACE("IntResolveDesktop: WinStaName:'%wZ' ; DesktopName:'%wZ'\n", &WinStaName, &DesktopName);

    /* Retrieve the process LUID */
    Status = GetProcessLuid(NULL, Process, &ProcessLuid);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntResolveDesktop: Failed to retrieve the process LUID, Status 0x%08lx\n", Status);
        SetLastNtError(Status);
        return Status;
    }

    /*
     * If this process is not the current one, obtain a temporary handle
     * to it so that we can perform handles duplication later.
     */
    if (Process != PsGetCurrentProcess())
    {
        Status = ObOpenObjectByPointer(Process,
                                       OBJ_KERNEL_HANDLE,
                                       NULL,
                                       0,
                                       *PsProcessType,
                                       KernelMode,
                                       &hProcess);
        if (!NT_SUCCESS(Status))
        {
            ERR("IntResolveDesktop: Failed to obtain a handle to process 0x%p, Status 0x%08lx\n", Process, Status);
            SetLastNtError(Status);
            return Status;
        }
        ASSERT(hProcess);
    }

    /*
     * If no window station has been specified, search the process handle table
     * for inherited window station handles, otherwise use a default one.
     */
    if (WinStaName.Buffer == NULL)
    {
        /*
         * We want to find a suitable default window station.
         * For applications that can be interactive, i.e. that have allowed
         * access to the single interactive window station on the system,
         * the default window station is 'WinSta0'.
         * For applications that cannot be interactive, i.e. that do not have
         * access to 'WinSta0' (e.g. non-interactive services), the default
         * window station is 'Service-0xXXXX-YYYY$' (created if needed).
         * Precedence will however be taken by any inherited window station
         * that possesses the required interactivity property.
         */
        bUseDefaultWinSta = TRUE;

        /*
         * Use the default 'WinSta0' window station. Whether we should
         * use 'Service-0xXXXX-YYYY$' instead will be determined later.
         */
        // RtlInitUnicodeString(&WinStaName, L"WinSta0");
        WinStaName = WinSta0Name;

        if (ObFindHandleForObject(Process,
                                  NULL,
                                  ExWindowStationObjectType,
                                  NULL,
                                  (PHANDLE)&hWinSta))
        {
            TRACE("IntResolveDesktop: Inherited window station is: 0x%p\n", hWinSta);
        }
    }

    /*
     * If no desktop has been specified, search the process handle table
     * for inherited desktop handles, otherwise use the Default desktop.
     * Note that the inherited desktop that we may use, may not belong
     * to the window station we will connect to.
     */
    if (DesktopName.Buffer == NULL)
    {
        /* Use a default desktop name */
        RtlInitUnicodeString(&DesktopName, L"Default");

        if (ObFindHandleForObject(Process,
                                  NULL,
                                  ExDesktopObjectType,
                                  NULL,
                                  (PHANDLE)&hDesktop))
        {
            TRACE("IntResolveDesktop: Inherited desktop is: 0x%p\n", hDesktop);
        }
    }


    /*
     * We are going to open either a window station or a desktop.
     * Even if this operation is done from kernel-mode, we should
     * "emulate" an opening from user-mode (i.e. using an ObjectAttributes
     * allocated in user-mode, with AccessMode == UserMode) for the
     * Object Manager to perform proper access validation to the
     * window station or desktop.
     */

    /*
     * Estimate the maximum size needed for the window station name
     * and desktop name to be given to ObjectAttributes->ObjectName.
     */
    StrSize = 0;

    /* Window station name */
    MemSize = _scwprintf(L"Service-0x%x-%x$", MAXULONG, MAXULONG) * sizeof(WCHAR);
    MemSize = gustrWindowStationsDir.Length + sizeof(OBJ_NAME_PATH_SEPARATOR)
              + max(WinStaName.Length, MemSize) + sizeof(UNICODE_NULL);
    if (MemSize > MAXUSHORT)
    {
        ERR("IntResolveDesktop: Window station name length is too long.\n");
        Status = STATUS_NAME_TOO_LONG;
        goto Quit;
    }
    StrSize = max(StrSize, (USHORT)MemSize);

    /* Desktop name */
    MemSize = max(DesktopName.Length + sizeof(UNICODE_NULL), sizeof(L"Default"));
    StrSize = max(StrSize, (USHORT)MemSize);

    /* Size for the OBJECT_ATTRIBUTES */
    MemSize = ALIGN_UP(sizeof(OBJECT_ATTRIBUTES), sizeof(PVOID));

    /* Add the string size */
    MemSize += ALIGN_UP(sizeof(UNICODE_STRING), sizeof(PVOID));
    MemSize += StrSize;

    /* Allocate the memory in user-mode */
    Status = ZwAllocateVirtualMemory(ZwCurrentProcess(),
                                     (PVOID*)&ObjectAttributes,
                                     0,
                                     &MemSize,
                                     MEM_COMMIT,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        ERR("ZwAllocateVirtualMemory() failed, Status 0x%08lx\n", Status);
        goto Quit;
    }

    ObjectName = (PUNICODE_STRING)((ULONG_PTR)ObjectAttributes +
                     ALIGN_UP(sizeof(OBJECT_ATTRIBUTES), sizeof(PVOID)));

    RtlInitEmptyUnicodeString(ObjectName,
                              (PWCHAR)((ULONG_PTR)ObjectName +
                                  ALIGN_UP(sizeof(UNICODE_STRING), sizeof(PVOID))),
                              StrSize);


    /* If we got an inherited window station handle, duplicate and use it */
    if (hWinSta)
    {
        ASSERT(bUseDefaultWinSta);

        /* Duplicate the handle if it belongs to another process than the current one */
        if (Process != PsGetCurrentProcess())
        {
            ASSERT(hProcess);
            Status = ZwDuplicateObject(hProcess,
                                       hWinSta,
                                       ZwCurrentProcess(),
                                       (PHANDLE)&hWinStaDup,
                                       0,
                                       0,
                                       DUPLICATE_SAME_ACCESS);
            if (!NT_SUCCESS(Status))
            {
                ERR("IntResolveDesktop: Failed to duplicate the window station handle, Status 0x%08lx\n", Status);
                /* We will use a default window station */
                hWinSta = NULL;
            }
            else
            {
                hWinSta = hWinStaDup;
            }
        }
    }

    /*
     * If we have an inherited window station, check whether
     * it is interactive and remember that for later.
     */
    if (hWinSta)
    {
        ASSERT(bUseDefaultWinSta);

        /* Reference the inherited window station */
        Status = ObReferenceObjectByHandle(hWinSta,
                                           0,
                                           ExWindowStationObjectType,
                                           KernelMode,
                                           (PVOID*)&WinStaObject,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("Failed to reference the inherited window station, Status 0x%08lx\n", Status);
            /* We will use a default window station */
            if (hWinStaDup)
            {
                ASSERT(hWinSta == hWinStaDup);
                ObCloseHandle(hWinStaDup, UserMode);
                hWinStaDup = NULL;
            }
            hWinSta = NULL;
        }
        else
        {
            ERR("Process LUID is: 0x%x-%x, inherited window station LUID is: 0x%x-%x\n",
                ProcessLuid.HighPart, ProcessLuid.LowPart,
                WinStaObject->luidUser.HighPart, WinStaObject->luidUser.LowPart);

            /* Check whether this window station is interactive, and remember it for later */
            bInteractive = !(WinStaObject->Flags & WSS_NOIO);

            /* Dereference the window station */
            ObDereferenceObject(WinStaObject);
        }
    }

    /* Build a valid window station name */
    Status = RtlStringCbPrintfW(ObjectName->Buffer,
                                ObjectName->MaximumLength,
                                L"%wZ\\%wZ",
                                &gustrWindowStationsDir,
                                &WinStaName);
    if (!NT_SUCCESS(Status))
    {
        ERR("Impossible to build a valid window station name, Status 0x%08lx\n", Status);
        goto Quit;
    }
    ObjectName->Length = (USHORT)(wcslen(ObjectName->Buffer) * sizeof(WCHAR));

    TRACE("Parsed initial window station: '%wZ'\n", ObjectName);

    /* Try to open the window station */
    InitializeObjectAttributes(ObjectAttributes,
                               ObjectName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    if (bInherit)
        ObjectAttributes->Attributes |= OBJ_INHERIT;

    Status = ObOpenObjectByName(ObjectAttributes,
                                ExWindowStationObjectType,
                                UserMode,
                                NULL,
                                MAXIMUM_ALLOWED,
                                NULL,
                                (PHANDLE)&hTempWinSta);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to open the window station '%wZ', Status 0x%08lx\n", ObjectName, Status);
        bWinStaDenied = (Status == STATUS_ACCESS_DENIED);
    }
    else
    {
        //
        // FIXME TODO: Perform a window station access check!!
        // If we fail AND bUseDefaultWinSta == FALSE we just quit.
        //

        /*
         * Check whether we are opening the (single) interactive
         * window station, and if so, perform an access check.
         */
        /* Check whether we are allowed to perform interactions */
        if (RtlEqualUnicodeString(&WinStaName, &WinSta0Name, TRUE))
        {
            LUID SystemLuid = SYSTEM_LUID;

            /* Interactive window station: check for user LUID */
            WinStaObject = InputWindowStation;

            Status = STATUS_ACCESS_DENIED;

            // TODO: Check also that we compare wrt. window station WinSta0
            // which is the only one that can be interactive on the system.
            if (((!bUseDefaultWinSta || bInherit) && RtlEqualLuid(&ProcessLuid, &SystemLuid)) ||
                 RtlEqualLuid(&ProcessLuid, &WinStaObject->luidUser))
            {
                /* We are interactive on this window station */
                bAccessAllowed = TRUE;
                Status = STATUS_SUCCESS;
            }
            else if (!bUseDefaultWinSta && IntWinStaGrantsUserAccess(hTempWinSta))
            {
                /*
                 * The process asked for WinSta0 by name and its logon is not the interactive one,
                 * e.g. a process the Secondary Logon service started for another user (runas).
                 * Like on Windows, the DACL of the window station decides: the logon SID
                 * of that process has been added to it.
                 */
                bAccessAllowed = TRUE;
                Status = STATUS_SUCCESS;
            }
        }
        else
        {
            /* Non-interactive window station: we have access since we were able to open it */
            bAccessAllowed = TRUE;
            Status = STATUS_SUCCESS;
        }
    }

    /* If we failed, bail out if we were not trying to open the default window station */
    if (!NT_SUCCESS(Status) && !bUseDefaultWinSta) // if (!bAccessAllowed)
        goto Quit;

    if (/* bAccessAllowed && */ bInteractive || !bAccessAllowed)
    {
        /*
         * Close WinSta0 if the inherited window station is interactive so that
         * we can use it, or we do not have access to the interactive WinSta0.
         */
        ObCloseHandle(hTempWinSta, UserMode);
        hTempWinSta = NULL;
    }
    if (bInteractive == bAccessAllowed)
    {
        /* Keep using the inherited window station */
        NOTHING;
    }
    else // if (bInteractive != bAccessAllowed)
    {
        /*
         * Close the inherited window station, we will either keep using
         * the interactive WinSta0, or use Service-0xXXXX-YYYY$.
         */
        if (hWinStaDup)
        {
            ASSERT(hWinSta == hWinStaDup);
            ObCloseHandle(hWinStaDup, UserMode);
            hWinStaDup = NULL;
        }
        hWinSta = hTempWinSta; // hTempWinSta is NULL in case bAccessAllowed == FALSE
    }

    if (bUseDefaultWinSta)
    {
        if (hWinSta == NULL && !bInteractive)
        {
            /*
             * A process of the interactive logon whose own identity the DACL of
             * WinSta0 keeps out (a restricted token whose user, logon SID and
             * groups are deny-only) does not get a non-interactive window station
             * of its own instead: as on Windows, its connection to USER fails.
             * A process that only its restricting SIDs keep out still gets one.
             * A restricted token that lists RESTRICTED or the logon SID is let in
             * by the DACL of WinSta0 (winlogon gives RESTRICTED the logon SID's
             * entries, as Windows does); one whose restricting SIDs WinSta0 does
             * not name falls back to the window station of its LUID here.
             */
            if (bWinStaDenied && InputWindowStation &&
                RtlEqualLuid(&ProcessLuid, &InputWindowStation->luidUser) &&
                !IntWinStaDaclNamesTokenIdentity(Process, InputWindowStation))
            {
                ERR("IntResolveDesktop: WinSta0 refuses a process of its own logon, no other window station\n");
                Status = STATUS_ACCESS_DENIED;
                goto Quit;
            }

            /* Build a valid window station name from the LUID */
            Status = RtlStringCbPrintfW(ObjectName->Buffer,
                                        ObjectName->MaximumLength,
                                        L"%wZ\\Service-0x%x-%x$",
                                        &gustrWindowStationsDir,
                                        ProcessLuid.HighPart,
                                        ProcessLuid.LowPart);
            if (!NT_SUCCESS(Status))
            {
                ERR("Impossible to build a valid window station name, Status 0x%08lx\n", Status);
                goto Quit;
            }
            ObjectName->Length = (USHORT)(wcslen(ObjectName->Buffer) * sizeof(WCHAR));

            /*
             * Set up a security descriptor for the new service's window station.
             * A service has an associated window station and desktop. The newly
             * created window station and desktop will get this security descriptor
             * if such objects weren't created before.
             */
            Status = IntCreateServiceSecurity(&ServiceSD);
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to create a security descriptor for service window station, Status 0x%08lx\n", Status);
                goto Quit;
            }

            /*
             * Create or open the non-interactive window station.
             * NOTE: The non-interactive window station handle is never inheritable.
             */
            InitializeObjectAttributes(ObjectAttributes,
                                       ObjectName,
                                       OBJ_CASE_INSENSITIVE | OBJ_OPENIF,
                                       NULL,
                                       ServiceSD);

            Status = IntCreateWindowStation(&hWinSta,
                                            ObjectAttributes,
                                            UserMode,
                                            &ProcessLuid,
                                            FALSE,
                                            MAXIMUM_ALLOWED,
                                            0, 0, 0, 0, 0);

            IntFreeSecurityBuffer(ServiceSD);

            if (!NT_SUCCESS(Status))
            {
                ASSERT(hWinSta == NULL);
                ERR("Failed to create or open the non-interactive window station '%wZ', Status 0x%08lx\n",
                    ObjectName, Status);
                goto Quit;
            }

            //
            // FIXME: We might not need to always create or open the "Default"
            // desktop on the Service-0xXXXX-YYYY$ window station; we may need
            // to use another one....
            //

            /* Create or open the Default desktop on the window station */
            Status = RtlStringCbCopyW(ObjectName->Buffer,
                                      ObjectName->MaximumLength,
                                      L"Default");
            if (!NT_SUCCESS(Status))
            {
                ERR("Impossible to build a valid desktop name, Status 0x%08lx\n", Status);
                goto Quit;
            }
            ObjectName->Length = (USHORT)(wcslen(ObjectName->Buffer) * sizeof(WCHAR));

            /* The desktop of LocalSystem belongs to it too */
            Status = IntCreateOwnerSecurity(&ServiceSD);
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to create a security descriptor for service desktop, Status 0x%08lx\n", Status);
                goto Quit;
            }

            /*
             * NOTE: The non-interactive desktop handle is never inheritable.
             * The access list is inherited from the newly created
             * window station for the desktop.
             */
            InitializeObjectAttributes(ObjectAttributes,
                                       ObjectName,
                                       OBJ_CASE_INSENSITIVE | OBJ_OPENIF,
                                       hWinSta,
                                       ServiceSD);

            Status = IntCreateDesktop(&hDesktop,
                                      ObjectAttributes,
                                      UserMode,
                                      NULL,
                                      NULL,
                                      0,
                                      MAXIMUM_ALLOWED);

            if (ServiceSD)
                IntFreeSecurityBuffer(ServiceSD);

            if (!NT_SUCCESS(Status))
            {
                ASSERT(hDesktop == NULL);
                ERR("Failed to create or open the desktop '%wZ' on window station 0x%p, Status 0x%08lx\n",
                    ObjectName, hWinSta, Status);
            }

            goto Quit;
        }
/*
        if (hWinSta == NULL)
        {
            Status = STATUS_UNSUCCESSFUL;
            goto Quit;
        }
*/
    }

    /*
     * If we got an inherited desktop handle, duplicate and use it,
     * otherwise open a new desktop.
     */
    if (hDesktop != NULL)
    {
        /* Duplicate the handle if it belongs to another process than the current one */
        if (Process != PsGetCurrentProcess())
        {
            ASSERT(hProcess);
            Status = ZwDuplicateObject(hProcess,
                                       hDesktop,
                                       ZwCurrentProcess(),
                                       (PHANDLE)&hDesktopDup,
                                       0,
                                       0,
                                       DUPLICATE_SAME_ACCESS);
            if (!NT_SUCCESS(Status))
            {
                ERR("IntResolveDesktop: Failed to duplicate the desktop handle, Status 0x%08lx\n", Status);
                /* We will use a default desktop */
                hDesktop = NULL;
            }
            else
            {
                hDesktop = hDesktopDup;
            }
        }
    }

    if ((hWinSta != NULL) && (hDesktop == NULL))
    {
        Status = RtlStringCbCopyNW(ObjectName->Buffer,
                                   ObjectName->MaximumLength,
                                   DesktopName.Buffer,
                                   DesktopName.Length);
        if (!NT_SUCCESS(Status))
        {
            ERR("Impossible to build a valid desktop name, Status 0x%08lx\n", Status);
            goto Quit;
        }
        ObjectName->Length = (USHORT)(wcslen(ObjectName->Buffer) * sizeof(WCHAR));

        TRACE("Parsed initial desktop: '%wZ'\n", ObjectName);

        /* Open the desktop object */
        InitializeObjectAttributes(ObjectAttributes,
                                   ObjectName,
                                   OBJ_CASE_INSENSITIVE,
                                   hWinSta,
                                   NULL);
        if (bInherit)
            ObjectAttributes->Attributes |= OBJ_INHERIT;

        /* 
         * A sandboxed process can be denied a piece of DESKTOP_ALL_ACCESS 
         * on its startup desktop and must still be able to connect to it.
         */
        Status = ObOpenObjectByName(ObjectAttributes,
                                    ExDesktopObjectType,
                                    UserMode,
                                    NULL,
                                    MAXIMUM_ALLOWED,
                                    NULL,
                                    (PHANDLE)&hDesktop);
        if (!NT_SUCCESS(Status))
        {
            ERR("Failed to open the desktop '%wZ' on window station 0x%p, Status 0x%08lx\n",
                ObjectName, hWinSta, Status);
            goto Quit;
        }
    }

Quit:
    /* Release the object attributes */
    if (ObjectAttributes)
    {
        MemSize = 0;
        ZwFreeVirtualMemory(ZwCurrentProcess(),
                            (PVOID*)&ObjectAttributes,
                            &MemSize,
                            MEM_RELEASE);
    }

    /* Close the temporary process handle */
    if (hProcess) // if (Process != PsGetCurrentProcess())
        ObCloseHandle(hProcess, KernelMode);

    if (NT_SUCCESS(Status))
    {
        *phWinSta  = hWinSta;
        *phDesktop = hDesktop;
        return STATUS_SUCCESS;
    }
    else
    {
        ERR("IntResolveDesktop(%wZ) failed, Status 0x%08lx\n", DesktopPath, Status);

        if (hDesktopDup)
            ObCloseHandle(hDesktopDup, UserMode);
        if (hWinStaDup)
            ObCloseHandle(hWinStaDup, UserMode);

        if (hDesktop)
            ObCloseHandle(hDesktop, UserMode);
        if (hWinSta)
            ObCloseHandle(hWinSta, UserMode);

        SetLastNtError(Status);
        return Status;
    }
}

/*
 * IntValidateDesktopHandle
 *
 * Validates the desktop handle.
 *
 * Remarks
 *    If the function succeeds, the handle remains referenced.
 *    If the function fails, last error is set.
 */

NTSTATUS FASTCALL
IntValidateDesktopHandle(
    HDESK Desktop,
    KPROCESSOR_MODE AccessMode,
    ACCESS_MASK DesiredAccess,
    PDESKTOP *Object)
{
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(Desktop,
                                       DesiredAccess,
                                       ExDesktopObjectType,
                                       AccessMode,
                                       (PVOID*)Object,
                                       NULL);

    /* Only a desktop of the caller's session (its heap and windows are that session's) */
    if (NT_SUCCESS(Status) && ((*Object)->dwSessionId != PsGetCurrentProcessSessionId()))
    {
        ERR("Desktop of session %lu used from session %lu\n",
            (*Object)->dwSessionId, PsGetCurrentProcessSessionId());
        ObDereferenceObject(*Object);
        *Object = NULL;
        Status = STATUS_ACCESS_DENIED;
    }

    TRACE("IntValidateDesktopHandle: handle:0x%p obj:0x%p access:0x%x Status:0x%lx\n",
          Desktop, *Object, DesiredAccess, Status);

    if (!NT_SUCCESS(Status))
        SetLastNtError(Status);

    return Status;
}

PDESKTOP FASTCALL
IntGetActiveDesktop(VOID)
{
    return gpdeskInputDesktop;
}

/*
 * Returns or creates a handle to the desktop object. A handle that has to be created is
 * opened for DesiredAccess, and the access check runs on it: zero access is always refused
 * for an object with a security descriptor (as the desktops have), so with 0 only a handle
 * the process already has can be returned.
 */
HDESK FASTCALL
IntGetDesktopObjectHandle(PDESKTOP DesktopObject, ACCESS_MASK DesiredAccess)
{
    NTSTATUS Status;
    HDESK hDesk;

    ASSERT(DesktopObject);

    if (!ObFindHandleForObject(PsGetCurrentProcess(),
                               DesktopObject,
                               ExDesktopObjectType,
                               NULL,
                               (PHANDLE)&hDesk))
    {
        Status = ObOpenObjectByPointer(DesktopObject,
                                       0,
                                       NULL,
                                       DesiredAccess,
                                       ExDesktopObjectType,
                                       UserMode,
                                       (PHANDLE)&hDesk);
        if (!NT_SUCCESS(Status))
        {
            /* Unable to create a handle */
            ERR("Unable to create a desktop handle\n");
            return NULL;
        }
    }
    else
    {
        TRACE("Got handle: 0x%p\n", hDesk);
    }

    return hDesk;
}

PUSER_MESSAGE_QUEUE FASTCALL
IntGetFocusMessageQueue(VOID)
{
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return(NULL);
    }
    return (PUSER_MESSAGE_QUEUE)pdo->ActiveMessageQueue;
}

/*
 * Is the thread on the desktop that has the input (the one on the screen, that keys and mouse go to)?
 */
BOOL FASTCALL
IntIsThreadOnInputDesktop(PTHREADINFO pti)
{
    return pti && pti->rpdesk && pti->rpdesk == gpdeskInputDesktop;
}

/*
 * Does a desktop of the logon process have the input (the logon or unlock dialog, the Security screen,
 * the screen saver)? Then a program of another desktop learns nothing of the keys: no hot key of it
 * fires. With an ordinary second desktop (CreateDesktop + SwitchDesktop) Windows lets the hot keys of
 * the other desktops fire (measured on Windows Server 2022, rows V4 / W-H1 / W-H2).
 */
BOOL FASTCALL
IntIsLogonDesktopInput(VOID)
{
    return gpdeskInputDesktop && (gpdeskInputDesktop->dwDTFlags & DF_LOGONDESKTOP);
}

/*
 * Is the desktop one whose screen is NOT on the monitor: some other desktop has the input (the logon, lock
 * and elevation-prompt desktops included)? A DC that draws on the screen belongs to the desktop its program
 * got it for (DC::ullScreenDesk, the desktop's serial number: not its address, which a new desktop can reuse
 * once the old one is freed): while that desktop lacks the input, what the DC reads and draws is not the real
 * screen (dclife.c, DC_vBlindOnScreen). 0 is the system's own DC, never blind; (ULONGLONG)-1 is a DC got by a
 * thread without a desktop, never equal to a desktop's number, so blind whenever a desktop has the input.
 * Before the first desktop has the input nothing is shown yet, so nothing is withheld. A session that does not
 * own the console (session 0, the services) has no monitor: its screen is a memory display that nobody sees,
 * and its programs draw and read it as they always did (the service desktops are not the one that "has the
 * input" there, and must not be blinded).
 */
BOOL FASTCALL
UserDesktopLacksInput(ULONGLONG ullDesk)
{
    if (gbHeadlessSession)
        return FALSE;

    return ullDesk != 0 && gpdeskInputDesktop != NULL && ullDesk != gpdeskInputDesktop->ullScreenSerial;
}

/* Does the desktop of the calling thread (none: a thread without one) lack the input? */
BOOL FASTCALL
UserCurrentThreadLacksInput(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    return UserDesktopLacksInput(UserDesktopScreenId(pti ? pti->rpdesk : NULL));
}

/*
 * Does a program's thread call whose desktop lacks the input? The threads of the system and of CSRSS, and the logon
 * process (which switches the desktops and paints the one it switches to), draw for every desktop: never. A kernel
 * thread without Win32 thread information is the system's too.
 */
BOOL FASTCALL
UserCallerLacksInput(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pti || (pti->TIF_flags & (TIF_SYSTEMTHREAD | TIF_CSRSSTHREAD)))
        return FALSE;
    if (gpidLogon && PsGetCurrentProcessId() == gpidLogon)
        return FALSE;
    return UserDesktopLacksInput(UserDesktopScreenId(pti->rpdesk));
}

/* The number a screen DC got for pdesk carries ((ULONGLONG)-1: no desktop) */
ULONGLONG FASTCALL
UserDesktopScreenId(PDESKTOP pdesk)
{
    return pdesk ? pdesk->ullScreenSerial : (ULONGLONG)-1;
}

/*
 * Every desktop has its own foreground queue (ActiveMessageQueue), always a queue of a thread
 * of that desktop. The foreground queue of the INPUT desktop is the global foreground
 * (gpqForeground): it routes the keyboard and the mouse capture. The others are kept for the
 * time their desktop is switched to again (NtUserSwitchDesktop).
 *
 * Makes the queue of ptiNew the foreground queue of the input desktop, NULL clears it. A
 * thread of another desktop is refused: its program would receive what is typed on a desktop
 * it cannot see (the lock screen, the Security screen, a screen saver).
 */
BOOL FASTCALL
IntSetFocusMessageQueue(PTHREADINFO ptiNew)
{
    PUSER_MESSAGE_QUEUE Old, NewQueue = NULL;
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return FALSE;
    }
    if (ptiNew != NULL)
    {
        NewQueue = ptiNew->MessageQueue;
        /* The desktop window thread serves the desktop windows of every desktop: the caller checked
           the window's desktop (SetForegroundWindow(GetDesktopWindow()) leaves no foreground window) */
        if (!NewQueue || (ptiNew->rpdesk != pdo && ptiNew != gptiDesktopThread))
        {
            WARN("Thread 0x%p is not on the input desktop 0x%p: it does not get the foreground\n", ptiNew, pdo);
            return FALSE;
        }
        if (NewQueue->Desktop != NULL)
        {
            TRACE("Message Queue already attached to a desktop!\n");
            return NewQueue->Desktop == pdo;
        }
        IntReferenceMessageQueue(NewQueue);
        (void)InterlockedExchangePointer((PVOID*)&NewQueue->Desktop, pdo);
    }
    Old = (PUSER_MESSAGE_QUEUE)InterlockedExchangePointer((PVOID*)&pdo->ActiveMessageQueue, NewQueue);
    if (Old != NULL)
    {
        (void)InterlockedExchangePointer((PVOID*)&Old->Desktop, 0);
        gpqForegroundPrev = Old;
        IntDereferenceMessageQueue(Old);
    }
    // Only one Q can have active foreground even when there are more than one desktop.
    if (NewQueue)
    {
        gpqForeground = pdo->ActiveMessageQueue;
    }
    else
    {
        gpqForeground = NULL;
        ERR("ptiLastInput is CLEARED!!\n");
        ptiLastInput = NULL; // ReactOS hacks... should check for process death.
    }
    return TRUE;
}

/*
 * The foreground queue of a given desktop becomes the queue of ptiNew, a thread of that desktop.
 * For the input desktop this is IntSetFocusMessageQueue; for another desktop only its own
 * foreground changes (the one it gets back when it is switched to), never the global one.
 */
BOOL FASTCALL
IntSetDesktopFocusMessageQueue(PDESKTOP pdesk, PTHREADINFO ptiNew)
{
    PUSER_MESSAGE_QUEUE Old, NewQueue;

    if (pdesk == IntGetActiveDesktop())
        return IntSetFocusMessageQueue(ptiNew);

    NewQueue = ptiNew->MessageQueue;
    if (!pdesk || !NewQueue || ptiNew->rpdesk != pdesk)
        return FALSE;
    if (NewQueue->Desktop != NULL)
        return NewQueue->Desktop == pdesk;

    IntReferenceMessageQueue(NewQueue);
    (void)InterlockedExchangePointer((PVOID*)&NewQueue->Desktop, pdesk);
    Old = (PUSER_MESSAGE_QUEUE)InterlockedExchangePointer((PVOID*)&pdesk->ActiveMessageQueue, NewQueue);
    if (Old != NULL)
    {
        (void)InterlockedExchangePointer((PVOID*)&Old->Desktop, 0);
        IntDereferenceMessageQueue(Old);
    }
    return TRUE;
}

/*
 * The queue stops being the foreground queue of the desktop it is the foreground queue of,
 * whichever desktop that is (a queue that goes away or whose thread leaves the desktop). Only
 * when that is the input desktop does the global foreground change: a program of a desktop
 * without the input never clears the foreground of the one that has it.
 */
VOID FASTCALL
IntRemoveFocusMessageQueue(PUSER_MESSAGE_QUEUE Queue)
{
    PDESKTOP pdesk = Queue->Desktop;

    if (pdesk == NULL)
    {
        if (gpqForeground == Queue)
        {
            gpqForeground = NULL;
            ptiLastInput = NULL;
        }
        return;
    }

    if (pdesk == IntGetActiveDesktop())
    {
        IntSetFocusMessageQueue(NULL);
        return;
    }

    if (InterlockedCompareExchangePointer((PVOID*)&pdesk->ActiveMessageQueue, NULL, Queue) == Queue)
    {
        (void)InterlockedExchangePointer((PVOID*)&Queue->Desktop, 0);
        IntDereferenceMessageQueue(Queue);
    }
}

PWND FASTCALL
IntGetThreadDesktopWindow(PTHREADINFO pti)
{
    if (!pti) pti = PsGetCurrentThreadWin32Thread();
    if (pti->pDeskInfo) return pti->pDeskInfo->spwnd;
    return NULL;
}

PWND FASTCALL co_GetDesktopWindow(PWND pWnd)
{
    if (pWnd->head.rpdesk &&
        pWnd->head.rpdesk->pDeskInfo)
        return pWnd->head.rpdesk->pDeskInfo->spwnd;
    return NULL;
}

HWND FASTCALL IntGetDesktopWindow(VOID)
{
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return NULL;
    }
    return pdo->DesktopWindow;
}

/*
 * The desktop window of the INPUT desktop (the one on the screen). Only for screen and
 * hardware-input work (cursor, mouse hit testing in the input path, screen DCs). For
 * "the desktop window" in the Windows API sense (GetDesktopWindow, NULL parents, top-level
 * checks) use the calling thread's desktop (UserGetThreadDesktopWindow), the window's own
 * desktop (co_GetDesktopWindow) or UserIsDesktopWindow. The input desktop holds no
 * object reference: do not keep the result across a call that can leave the USER lock.
 */
PWND FASTCALL UserGetDesktopWindow(VOID)
{
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return NULL;
    }
    // return pdo->pDeskInfo->spwnd;
    return UserGetWindowObject(pdo->DesktopWindow);
}

/*
 * The desktop window of the desktop the calling thread is attached to. A message sent
 * with HWND_BROADCAST goes to the windows of the caller's desktop, not to those of the
 * input desktop. The thread holds a reference to its desktop, so the desktop window and
 * the desktop heap stay valid while the thread waits for a receiver. The input desktop
 * can be switched away from and closed (its heap destroyed) while the USER lock is
 * released during such a wait.
 */
PWND FASTCALL UserGetThreadDesktopWindow(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (pti && pti->rpdesk && pti->rpdesk->DesktopWindow &&
        !(pti->rpdesk->dwDTFlags & DF_DESTROYED))
    {
        return UserGetWindowObject(pti->rpdesk->DesktopWindow);
    }
    return UserGetDesktopWindow();
}

HWND FASTCALL IntGetMessageWindow(VOID)
{
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return NULL;
    }
    return UserHMGetHandle(pdo->spwndMessage);
}

PWND FASTCALL UserGetMessageWindow(VOID)
{
    PDESKTOP pdo = IntGetActiveDesktop();
    if (!pdo)
    {
        TRACE("No active desktop\n");
        return NULL;
    }
    return pdo->spwndMessage;
}

HWND FASTCALL IntGetCurrentThreadDesktopWindow(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP pdo = pti->rpdesk;
    if (!pdo)
    {
        ERR("Thread doesn't have a desktop\n");
        return NULL;
    }
    return pdo->DesktopWindow;
}

/* The message-only window of the calling thread's desktop (HWND_MESSAGE), else of the input desktop */
HWND FASTCALL IntGetCurrentThreadMessageWindow(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (pti && pti->rpdesk && pti->rpdesk->spwndMessage)
        return UserHMGetHandle(pti->rpdesk->spwndMessage);
    return IntGetMessageWindow();
}

/* PUBLIC FUNCTIONS ***********************************************************/

BOOL FASTCALL
DesktopWindowProc(PWND Wnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *lResult)
{
    *lResult = 0;

    switch (Msg)
    {
        case WM_NCCREATE:
            if (!Wnd->fnid)
                Wnd->fnid = FNID_DESKTOP;
            *lResult = (LRESULT)TRUE;
            return TRUE;

        case WM_CREATE:
        {
            /* Save process and thread IDs */
            ULONG Value;
            Value = HandleToULong(PsGetCurrentProcessId());
            co_UserSetWindowLong(UserHMGetHandle(Wnd), DT_GWL_PROCESSID, Value, FALSE);
            Value = HandleToULong(PsGetCurrentThreadId());
            co_UserSetWindowLong(UserHMGetHandle(Wnd), DT_GWL_THREADID, Value, FALSE);
            __fallthrough;
        }
        case WM_CLOSE:
            return TRUE;

        case WM_DISPLAYCHANGE:
            co_WinPosSetWindowPos(Wnd, 0, 0, 0, LOWORD(lParam), HIWORD(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
            return TRUE;

        case WM_ERASEBKGND:
            IntPaintDesktop((HDC)wParam);
            *lResult = (LRESULT)TRUE;
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT Ps;
            if (IntBeginPaint(Wnd, &Ps))
                IntEndPaint(Wnd, &Ps);
            return TRUE;
        }

        case WM_SYSCOLORCHANGE:
            co_UserRedrawWindow(Wnd, NULL, NULL, RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
            return TRUE;

        case WM_SETCURSOR:
        {
            PCURICON_OBJECT pcurOld, pcurNew;
            pcurNew = UserGetCurIconObject(gDesktopCursor);
            if (!pcurNew)
                return TRUE;

            pcurNew->CURSORF_flags |= CURSORF_CURRENT;
            pcurOld = UserSetCursor(pcurNew, FALSE);
            if (pcurOld)
            {
                pcurOld->CURSORF_flags &= ~CURSORF_CURRENT;
                UserDereferenceObject(pcurOld);
            }
            return TRUE;
        }

        case WM_WINDOWPOSCHANGING:
        {
            PWINDOWPOS pWindowPos = (PWINDOWPOS)lParam;
            BOOL bShow = FALSE;

            /* SECURITY: lParam is a kernel-built WINDOWPOS from the
               kernel's own sends, but a posted/queued message can carry a raw
               user pointer. NtUserMessageCall captures it already; guard the
               read so a bad pointer never faults the kernel. */
            _SEH2_TRY
            {
                bShow = (pWindowPos->flags & SWP_SHOWWINDOW) != 0;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                ERR("DesktopWindowProc: bad WM_WINDOWPOSCHANGING lParam %p\n", pWindowPos);
            }
            _SEH2_END;

            if (bShow)
            {
                PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
                HDESK hdeskOld = pti ? pti->hdesk : NULL;
                HDESK hdesk = UserOpenInputDesktop(0, FALSE, DESKTOP_ALL_ACCESS);

                /* Every switch opens a handle to the new input desktop for this thread. Close
                   it if the thread did not take the desktop, and the previous one if it did:
                   a leaked handle keeps a desktop (and its heap) alive after the last user
                   closed it */
                if (hdesk != NULL)
                {
                    if (IntSetThreadDesktop(hdesk, FALSE))
                    {
                        if (hdeskOld != NULL && hdeskOld != hdesk &&
                            hdeskOld != pti->ppi->hdeskStartup)
                        {
                            ObCloseHandle(hdeskOld, UserMode);
                        }
                    }
                    else
                    {
                        ObCloseHandle(hdesk, UserMode);
                    }
                }
            }
            break;
        }

        default:
            TRACE("DWP calling IDWP Msg %d\n",Msg);
            *lResult = IntDefWindowProc(Wnd, Msg, wParam, lParam, FALSE);
    }

    return TRUE; /* We are done. Do not do any callbacks to user mode */
}

BOOL FASTCALL
UserMessageWindowProc(PWND pwnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *lResult)
{
    *lResult = 0;

    switch(Msg)
    {
    case WM_NCCREATE:
        pwnd->fnid |= FNID_MESSAGEWND;
        *lResult = (LRESULT)TRUE;
        break;
    case WM_DESTROY:
        pwnd->fnid |= FNID_DESTROY;
        break;
    default:
        ERR("UMWP calling IDWP\n");
        *lResult = IntDefWindowProc(pwnd, Msg, wParam, lParam, FALSE);
    }

    return TRUE; /* We are done. Do not do any callbacks to user mode */
}

VOID NTAPI DesktopThreadMain(VOID)
{
    BOOL Ret;
    MSG Msg;

    gptiDesktopThread = PsGetCurrentThreadWin32Thread();

    /* The desktop and message windows of the desktops are this thread's and may
       outlive it (see IntIsDesktopOwnedWindow): they keep its THREADINFO */
    IntReferenceThreadInfo(gptiDesktopThread);

    UserEnterExclusive();

    /* Register system classes. This thread does not belong to any desktop so the
       classes will be allocated from the shared heap */
    UserRegisterSystemClasses();

    KeSetEvent(gpDesktopThreadStartedEvent, IO_NO_INCREMENT, FALSE);

    while (TRUE)
    {
        Ret = co_IntGetPeekMessage(&Msg, 0, 0, 0, PM_REMOVE, TRUE);
        if (Ret)
        {
            IntDispatchMessage(&Msg);
        }
    }

    UserLeave();
}

HDC FASTCALL
UserGetDesktopDC(ULONG DcType, BOOL bAltDc, BOOL ValidatehWnd)
{
    PWND DesktopObject = 0;
    HDC DesktopHDC = 0;

    /* This can be called from GDI/DX, so acquire the USER lock */
    UserEnterExclusive();

    if (DcType == DCTYPE_DIRECT)
    {
        /*
         * A direct DC of the screen for the caller's own desktop (DirectDraw's primary surface asks for it): the
         * desktop window of the input desktop would hand a program of another desktop the DC of the screen
         * that is shown. A caller without a desktop gets none.
         */
        PTHREADINFO ptiCaller = PsGetCurrentThreadWin32Thread();

        if (ptiCaller && ptiCaller->rpdesk)
        {
            DesktopObject = UserGetWindowObject(ptiCaller->rpdesk->DesktopWindow);
            if (DesktopObject)
                DesktopHDC = (HDC)UserGetWindowDC(DesktopObject);
        }
    }
    else
    {
        PMONITOR pMonitor = UserGetPrimaryMonitor();
        DesktopHDC = IntGdiCreateDisplayDC(pMonitor->hDev, DcType, bAltDc);
    }

    UserLeave();

    return DesktopHDC;
}

VOID APIENTRY
UserRedrawDesktop(VOID)
{
    PWND Window = NULL;
    PREGION Rgn;

    /* After a display change: the desktop on the screen (input desktop) */
    Window = UserGetDesktopWindow();
    if (!Window)
        return;
    Rgn = IntSysCreateRectpRgnIndirect(&Window->rcWindow);
    if (!Rgn)
        return;

    IntInvalidateWindows(Window,
                         Rgn,
                         RDW_FRAME | RDW_ERASE |
                         RDW_INVALIDATE | RDW_ALLCHILDREN);

    REGION_Delete(Rgn);
}


NTSTATUS FASTCALL
co_IntShowDesktop(PDESKTOP Desktop, ULONG Width, ULONG Height, BOOL bRedraw)
{
    PWND pwnd = Desktop->pDeskInfo->spwnd;
    UINT flags = SWP_NOACTIVATE|SWP_NOZORDER|SWP_SHOWWINDOW;
    USER_REFERENCE_ENTRY Ref;

    /* The desktop window is gone when CSRSS exited (IntDesktopThreadProcessExit) */
    if (!pwnd)
        return STATUS_UNSUCCESSFUL;

    if (!bRedraw)
        flags |= SWP_NOREDRAW;

    /* Positioning the window sends messages: keep it allocated, and do not redraw it if it was destroyed */
    UserRefObjectCo(pwnd, &Ref);

    co_WinPosSetWindowPos(pwnd, NULL, 0, 0, Width, Height, flags);

    if (bRedraw && !(pwnd->state & WNDS_DESTROYED) && !(pwnd->state2 & WNDS2_INDESTROY))
        co_UserRedrawWindow( pwnd, NULL, 0, RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_INVALIDATE );

    UserDerefObjectCo(pwnd);

    return STATUS_SUCCESS;
}

NTSTATUS FASTCALL
IntHideDesktop(PDESKTOP Desktop)
{
    PWND DesktopWnd;

    /* No reference: IntGetWindowObject took one that was never released, so the window
       of every desktop switched away from stayed allocated (with its USER handle) after
       the desktop was deleted, and the input desktop window gained a lock per switch */
    DesktopWnd = UserGetWindowObject(Desktop->DesktopWindow);
    if (! DesktopWnd)
    {
        return ERROR_INVALID_WINDOW_HANDLE;
    }
    DesktopWnd->style &= ~WS_VISIBLE;

    return STATUS_SUCCESS;
}

#if DBG
/* Debug builds: problems found in the shell hook window lists since boot (GDI_DBG_ESCAPE_SHELL_HOOK_CHECK) */
static LONG glDbgShellHookProblems;

static VOID
IntDbgShellHookProblem(_In_ PDESKTOP Desktop, _In_ PCSTR What, _In_opt_ PVOID Arg)
{
    InterlockedIncrement(&glDbgShellHookProblems);
    ERR("Shell hook window list of desktop %p: %s (%p)\n", Desktop, What, Arg);
}

/*
 * Checks a desktop's list of shell hook windows where it is used: the USER lock is held (exclusively
 * to change the list) and the links are whole; with CheckWindows, each entry also names a live window
 * of this desktop. Returns the number of entries.
 */
static ULONG
IntDbgCheckShellHookList(_In_ PDESKTOP Desktop, _In_ BOOLEAN Change, _In_ BOOLEAN CheckWindows)
{
    PLIST_ENTRY Head = &Desktop->ShellHookWindows, ListEntry, Prev = Head;
    ULONG Count = 0;

    if (Change ? !UserIsEnteredExclusive() : !UserIsEntered())
        IntDbgShellHookProblem(Desktop, "used without the USER lock", PsGetCurrentThread());
    if (Head->Blink->Flink != Head)
        IntDbgShellHookProblem(Desktop, "the last entry does not lead back to the head", Head->Blink);

    for (ListEntry = Head->Flink; ListEntry != Head; Prev = ListEntry, ListEntry = ListEntry->Flink)
    {
        PSHELL_HOOK_WINDOW Current = CONTAINING_RECORD(ListEntry, SHELL_HOOK_WINDOW, ListEntry);

        if (ListEntry->Blink != Prev)
        {
            IntDbgShellHookProblem(Desktop, "an entry does not lead back to the one before it", ListEntry);
            break;
        }
        if (++Count > 0x10000)
        {
            IntDbgShellHookProblem(Desktop, "the list does not end", ListEntry);
            break;
        }
        if (CheckWindows)
        {
            PWND Window = ValidateHwndNoErr(Current->hWnd);

            if (!Window)
                IntDbgShellHookProblem(Desktop, "an entry names a window that is gone", Current->hWnd);
            else if (Window->head.rpdesk != Desktop)
                IntDbgShellHookProblem(Desktop, "an entry names a window of another desktop", Current->hWnd);
        }
    }
    if (ListEntry == Head && Count != Desktop->cShellHookWindows)
        IntDbgShellHookProblem(Desktop, "the number of entries is not the count", (PVOID)(ULONG_PTR)Count);

    return Count;
}

INT FASTCALL
UserDbgCheckShellHookLists(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PWINSTATION_OBJECT WinSta;
    PLIST_ENTRY ListEntry;
    INT Problems;

    UserEnterExclusive();
    WinSta = (pti && pti->rpdesk) ? pti->rpdesk->rpwinstaParent : InputWindowStation;
    if (WinSta)
    {
        for (ListEntry = WinSta->DesktopListHead.Flink;
             ListEntry != &WinSta->DesktopListHead;
             ListEntry = ListEntry->Flink)
        {
            IntDbgCheckShellHookList(CONTAINING_RECORD(ListEntry, DESKTOP, ListEntry), FALSE, TRUE);
        }
    }
    Problems = (INT)glDbgShellHookProblems;
    UserLeave();

    return Problems;
}
#endif

/*
 * A copy of the desktop's shell hook windows, NULL-terminated, made in one walk under the
 * USER lock that guards the list; the walk never stores more entries than the list counts.
 */
static
HWND* FASTCALL
UserBuildShellHookHwndList(PDESKTOP Desktop)
{
    ULONG entries = Desktop->cShellHookWindows, i = 0;
    PLIST_ENTRY ListEntry;
    PSHELL_HOOK_WINDOW Current;
    HWND* list;

    ASSERT(UserIsEntered());
#if DBG
    IntDbgCheckShellHookList(Desktop, FALSE, FALSE);
#endif

    if (!entries) return NULL;

    list = ExAllocatePoolWithTag(PagedPool, sizeof(HWND) * (entries + 1), USERTAG_WINDOWLIST); /* alloc one extra for nullterm */
    if (list)
    {
        ListEntry = Desktop->ShellHookWindows.Flink;
        while (ListEntry != &Desktop->ShellHookWindows && i < entries)
        {
            Current = CONTAINING_RECORD(ListEntry, SHELL_HOOK_WINDOW, ListEntry);
            ListEntry = ListEntry->Flink;
            list[i++] = Current->hWnd;
        }
        ASSERT(i == entries && ListEntry == &Desktop->ShellHookWindows);

        list[i] = NULL; /* Nullterm list */
    }

    return list;
}

/* Frees the shell hook entries a desktop still has when it is deleted (its windows are gone) */
static VOID
IntFreeShellHookWindows(PDESKTOP Desktop)
{
    ASSERT(UserIsEnteredExclusive());

    /* A desktop whose initialization failed early has no list yet */
    if (Desktop->ShellHookWindows.Flink == NULL)
        return;

    while (!IsListEmpty(&Desktop->ShellHookWindows))
    {
        PLIST_ENTRY ListEntry = RemoveHeadList(&Desktop->ShellHookWindows);
        PSHELL_HOOK_WINDOW Current = CONTAINING_RECORD(ListEntry, SHELL_HOOK_WINDOW, ListEntry);

        TRACE("Desktop %p deleted with the shell hook window %p listed\n", Desktop, Current->hWnd);
        ExFreePoolWithTag(Current, TAG_WINSTA);
    }
    Desktop->cShellHookWindows = 0;
}

/*
 * Send the Message to the windows registered for ShellHook
 * notifications. The lParam contents depend on the Message. See
 * MSDN for more details (RegisterShellHookWindow)
 */
VOID co_IntShellHookNotify(WPARAM Message, WPARAM wParam, LPARAM lParam)
{
    PDESKTOP Desktop = NULL;
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    HWND* HwndList;

    /* The shell windows of the desktop the notification is about. A window notification
       (created, destroyed, activated..., wParam = the window) goes to the desktop of that
       window. Everything else goes to the caller's desktop, and so does a window
       notification whose window is already gone: HSHELL_APPCOMMAND comes from
       DefWindowProc on the thread of a window of that desktop, HSHELL_LANGUAGE from the
       thread whose keyboard layout changed (wParam is not a window for these two). Only a
       caller without a desktop (a system thread) falls back to the input desktop. A shell
       on the input desktop must not get the windows of other desktops (its taskbar would
       list them). Caller's desktop for the two input notifications: the plausible Windows
       behaviour (the shell on that desktop owns its windows' app commands), not measured. */
    if (Message != HSHELL_LANGUAGE && Message != HSHELL_APPCOMMAND && wParam)
    {
        PWND pwnd = ValidateHwndNoErr((HWND)wParam);
        if (pwnd)
            Desktop = pwnd->head.rpdesk;
    }
    if (!Desktop && pti)
        Desktop = pti->rpdesk;
    if (!Desktop)
        Desktop = IntGetActiveDesktop();

    if (!gpsi->uiShellMsg)
    {
        gpsi->uiShellMsg = IntAddAtom(L"SHELLHOOK");

        TRACE("MsgType = %x\n", gpsi->uiShellMsg);
        if (!gpsi->uiShellMsg)
            ERR("LastError: %x\n", EngGetLastError());
    }

    if (!Desktop)
    {
        TRACE("IntShellHookNotify: No desktop!\n");
        return;
    }

    // Allow other devices have a shot at foreground.
    if (Message == HSHELL_APPCOMMAND) ptiLastInput = NULL;

    // FIXME: System Tray Support.

    HwndList = UserBuildShellHookHwndList(Desktop);
    if (HwndList)
    {
        HWND* cursor = HwndList;
        LPARAM shellhookparam = (Message == HSHELL_LANGUAGE || Message == HSHELL_APPCOMMAND)
                                ? lParam : (LPARAM)wParam;

        for (; *cursor; cursor++)
        {
            TRACE("Sending notify\n");
            UserPostMessage(*cursor,
                            gpsi->uiShellMsg,
                            Message,
                            shellhookparam);
/*            co_IntPostOrSendMessage(*cursor,
                                    gpsi->uiShellMsg,
                                    Message,
                                    shellhookparam);*/
        }

        ExFreePoolWithTag(HwndList, USERTAG_WINDOWLIST);
    }

    if (ISITHOOKED(WH_SHELL))
    {
        co_HOOK_CallHooks(WH_SHELL, Message, wParam, lParam);
    }
}

/*
 * Add the window to the ShellHookWindows list. The windows
 * on that list get notifications that are important to shell
 * type applications.
 *
 * The entry goes to the list of the window's own desktop, whichever thread
 * registers it, so that the window's destruction finds it there whichever
 * thread destroys the window. A window that is being destroyed is not added:
 * its destruction has already removed it.
 *
 * TODO: Validate the window? I'm not sure if sending these messages to
 * an unsuspecting application that is not your own is a nice thing to do.
 */
BOOL IntRegisterShellHookWindow(PWND Window)
{
    PDESKTOP Desktop = Window->head.rpdesk;
    PSHELL_HOOK_WINDOW Entry;

    TRACE("IntRegisterShellHookWindow\n");
    ASSERT(UserIsEnteredExclusive());

    if (Desktop == NULL ||
        (Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY))
    {
        return FALSE;
    }

    /* First deregister the window, so we can be sure it's never twice in the
     * list.
     */
    IntDeRegisterShellHookWindow(Window);

    Entry = ExAllocatePoolWithTag(PagedPool,
                                  sizeof(SHELL_HOOK_WINDOW),
                                  TAG_WINSTA);

    if (!Entry)
        return FALSE;

    Entry->hWnd = UserHMGetHandle(Window);

#if DBG
    IntDbgCheckShellHookList(Desktop, TRUE, FALSE);
#endif
    InsertTailList(&Desktop->ShellHookWindows, &Entry->ListEntry);
    Desktop->cShellHookWindows++;

    return TRUE;
}

/*
 * Remove the window from the ShellHookWindows list of its desktop. The windows
 * on that list get notifications that are important to shell
 * type applications.
 */
BOOL IntDeRegisterShellHookWindow(PWND Window)
{
    PDESKTOP Desktop = Window->head.rpdesk;
    HWND hWnd = UserHMGetHandle(Window);
    PLIST_ENTRY ListEntry;
    PSHELL_HOOK_WINDOW Current;

    ASSERT(UserIsEnteredExclusive());

    if (Desktop == NULL)
        return FALSE;

#if DBG
    IntDbgCheckShellHookList(Desktop, TRUE, FALSE);
#endif
    ListEntry = Desktop->ShellHookWindows.Flink;
    while (ListEntry != &Desktop->ShellHookWindows)
    {
        Current = CONTAINING_RECORD(ListEntry, SHELL_HOOK_WINDOW, ListEntry);
        ListEntry = ListEntry->Flink;
        if (Current->hWnd == hWnd)
        {
            RemoveEntryList(&Current->ListEntry);
            ASSERT(Desktop->cShellHookWindows > 0);
            Desktop->cShellHookWindows--;
            ExFreePoolWithTag(Current, TAG_WINSTA);
            return TRUE;
        }
    }

    return FALSE;
}

/* Unmaps the view of a desktop heap from session space and dereferences its section (either may be NULL) */
static VOID
IntFreeDesktopHeapParts(
    _In_opt_ PVOID pheapDesktop,
    _In_opt_ PVOID hsectionDesktop)
{
    if (pheapDesktop != NULL)
    {
        PEPROCESS Process = PsGetCurrentProcess();
        KAPC_STATE ApcState;
        BOOLEAN bAttached = FALSE;
        NTSTATUS Status;

        /* The view is in session space: unmap it from a process of the session
         * (the last reference can be dropped from the system process) */
        if (!Process->ProcessInSession && gpepCSRSS != NULL)
        {
            KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
            bAttached = TRUE;
        }

        Status = MmUnmapViewInSessionSpace(pheapDesktop);
        if (!NT_SUCCESS(Status))
            ERR("Failed to unmap the desktop heap %p, Status 0x%08lx\n", pheapDesktop, Status);

        if (bAttached)
            KeUnstackDetachProcess(&ApcState);
    }

    if (hsectionDesktop != NULL)
        ObDereferenceObject(hsectionDesktop);
}

static VOID
IntFreeDesktopHeap(IN OUT PDESKTOP Desktop)
{
    /* The heap belongs to the desktop: its view in session space and its section
     * go away with the desktop object, like on Windows. Every process view was
     * unmapped by IntUnmapDesktopView, each holds a reference to the desktop. */
    IntFreeDesktopHeapParts(Desktop->pheapDesktop, Desktop->hsectionDesktop);
    if (Desktop->pheapDesktop != NULL)
        Desktop->pDeskInfo = NULL;
    Desktop->pheapDesktop = NULL;
    Desktop->hsectionDesktop = NULL;
}

/*
 * The heap of a deleted desktop whose desktop window or message window was still referenced when it was freed
 * (IntFreeDesktopWindow: the window object stays in the heap until that reference goes). The heap outlives
 * the desktop object for them, and goes with the last of them (FreeDeskThreadObject finds it by the address
 * of the window). A heap is several MB of session space: kept for good, a program that sends to the desktop
 * window of desktops it creates and closes ran the session out of it.
 */
typedef struct _ORPHAN_DESKTOP_HEAP
{
    LIST_ENTRY ListEntry;
    PVOID pheapDesktop;
    PVOID hsectionDesktop;
    ULONG_PTR Base;
    ULONG_PTR Limit;
    ULONG cWindows;
} ORPHAN_DESKTOP_HEAP, *PORPHAN_DESKTOP_HEAP;

/* Under the USER lock */
static LIST_ENTRY gOrphanDesktopHeaps = { &gOrphanDesktopHeaps, &gOrphanDesktopHeaps };

/* The heap of pdesk is handed over to cWindows windows that still live in it. FALSE: it stays leaked */
static BOOLEAN
IntOrphanDesktopHeap(
    _Inout_ PDESKTOP pdesk,
    _In_ ULONG cWindows)
{
    PORPHAN_DESKTOP_HEAP Orphan;

    ASSERT(UserIsEnteredExclusive());

    if (!pdesk->pheapDesktop || !pdesk->pDeskInfo || cWindows == 0)
        return FALSE;
    Orphan = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Orphan), USERTAG_TRACKDESKTOP);
    if (!Orphan)
        return FALSE;
    Orphan->pheapDesktop = pdesk->pheapDesktop;
    Orphan->hsectionDesktop = pdesk->hsectionDesktop;
    Orphan->Base = (ULONG_PTR)pdesk->pDeskInfo->pvDesktopBase;
    Orphan->Limit = (ULONG_PTR)pdesk->pDeskInfo->pvDesktopLimit;
    Orphan->cWindows = cWindows;
    InsertTailList(&gOrphanDesktopHeaps, &Orphan->ListEntry);

    /* The desktop object does not free them any more */
    pdesk->pDeskInfo = NULL;
    pdesk->pheapDesktop = NULL;
    pdesk->hsectionDesktop = NULL;
    return TRUE;
}

/*
 * Every object allocated in a desktop heap (windows, hooks, menus, call procedures, input contexts) holds a
 * reference to the desktop object from its allocation to its free: the desktop object, and with it the heap,
 * outlives every object in it. A thread that sends a message to a window of another desktop and holds it
 * (UserRefObjectCo) across the wait, or a process that keeps a menu it made on a desktop it has left, keeps
 * that desktop until the window or the menu goes, instead of reading it in a heap that was unmapped.
 *
 * Only the desktop window and the message window do not hold one: the desktop frees them when it is deleted
 * (IntDesktopObjectDelete); if one of them is still referenced then, the heap is kept for it alone
 * (IntOrphanDesktopHeap). IntCreateDesktop gives back the reference their allocation took.
 *
 * A reference held this way ends with the object, and every such object ends at the latest with its owner:
 * windows, hooks and input contexts with their thread, menus and call procedures with their process, a
 * Co reference with the thread that holds it. A program keeps a desktop this way no longer than it could
 * by keeping a handle to it.
 *
 * The last one is given back with ObDereferenceObjectDeferDelete: the free of an object runs anywhere under
 * the USER lock (in a loop over the windows of that very desktop, for instance), where the delete of the
 * desktop (the free of its windows, the unmapping of its heap) must not run nested.
 */
VOID
IntReferenceDesktopForObject(
    _In_ PDESKTOP pdesk)
{
    ObReferenceObject(pdesk);
}

VOID
IntDereferenceDesktopForObject(
    _In_ PDESKTOP pdesk,
    _In_ PVOID Object)
{
    /* Object is only compared: it is freed already */
    if (pdesk->pDeskInfo &&
        (pdesk->pDeskInfo->spwnd == Object || pdesk->spwndMessage == Object))
    {
        return;
    }

    ObDereferenceObjectDeferDelete(pdesk);
}

/* A reference to a desktop that is still alive: FALSE when its last reference went already (its delete is
   queued and runs later, the desktop is still in the list of its window station until then) */
static BOOLEAN
IntReferenceDesktopIfAlive(
    _In_ PDESKTOP pdesk)
{
    POBJECT_HEADER Header = OBJECT_TO_OBJECT_HEADER(pdesk);
    LONG_PTR OldValue, NewValue;

    OldValue = Header->PointerCount;
    while (OldValue != 0)
    {
        NewValue = (LONG_PTR)InterlockedCompareExchangePointer((PVOID*)&Header->PointerCount,
                                                               (PVOID)(OldValue + 1),
                                                               (PVOID)OldValue);
        if (NewValue == OldValue)
            return TRUE;
        OldValue = NewValue;
    }
    return FALSE;
}

/*
 * The last reference of a window without a desktop (IntFreeDesktopWindow) went (FreeDeskThreadObject): the
 * heap of its deleted desktop goes with the last such window in it. Object is only compared.
 */
VOID
IntDesktopHeapWindowGone(
    _In_ PVOID Object)
{
    PLIST_ENTRY Entry;
    PORPHAN_DESKTOP_HEAP Orphan;

    ASSERT(UserIsEnteredExclusive());

    for (Entry = gOrphanDesktopHeaps.Flink; Entry != &gOrphanDesktopHeaps; Entry = Entry->Flink)
    {
        Orphan = CONTAINING_RECORD(Entry, ORPHAN_DESKTOP_HEAP, ListEntry);
        if ((ULONG_PTR)Object < Orphan->Base || (ULONG_PTR)Object >= Orphan->Limit)
            continue;
        if (--Orphan->cWindows == 0)
        {
            RemoveEntryList(&Orphan->ListEntry);
            TRACE("Freeing the heap %p of a deleted desktop, its last window went\n", Orphan->pheapDesktop);
            IntFreeDesktopHeapParts(Orphan->pheapDesktop, Orphan->hsectionDesktop);
            ExFreePoolWithTag(Orphan, USERTAG_TRACKDESKTOP);
        }
        return;
    }
}

static VOID
IntCalcWallpaperCoordinates(
    _In_ PWND pwndDesktop,
    _Out_ PSIZE pszDesk,
    _Out_ PSIZE pszSrc,
    _Out_ PSIZE pszDst,
    _Out_ PPOINT pptSrc,
    _Out_ PPOINT pptDst)
{
    int x, y;
    POINT ptSrc, ptDst;
    SIZE szDesk, szSrc, szDst;
    int scaledWidth, scaledHeight;

    szDesk.cx = pwndDesktop->rcWindow.right - pwndDesktop->rcWindow.left;
    szDesk.cy = pwndDesktop->rcWindow.bottom - pwndDesktop->rcWindow.top;

    if (gspv.WallpaperMode == wmFit ||
        gspv.WallpaperMode == wmFill)
    {
        int scaleNum, scaleDen;

        /* Precision improvement over ((sz.cx / gspv.cxWallpaper) > (sz.cy / gspv.cyWallpaper)) */
        if ((szDesk.cx * gspv.cyWallpaper) > (szDesk.cy * gspv.cxWallpaper))
        {
            if (gspv.WallpaperMode == wmFit)
            {
                scaleNum = szDesk.cy;
                scaleDen = gspv.cyWallpaper;
            }
            else
            {
                scaleNum = szDesk.cx;
                scaleDen = gspv.cxWallpaper;
            }
        }
        else
        {
            if (gspv.WallpaperMode == wmFit)
            {
                scaleNum = szDesk.cx;
                scaleDen = gspv.cxWallpaper;
            }
            else
            {
                scaleNum = szDesk.cy;
                scaleDen = gspv.cyWallpaper;
            }
        }

        scaledWidth = EngMulDiv(gspv.cxWallpaper, scaleNum, scaleDen);
        scaledHeight = EngMulDiv(gspv.cyWallpaper, scaleNum, scaleDen);
    }

    if (gspv.WallpaperMode == wmStretch ||
        gspv.WallpaperMode == wmTile ||
        gspv.WallpaperMode == wmFill)
    {
        x = 0;
        y = 0;
    }
    else if (gspv.WallpaperMode == wmFit)
    {
        x = (szDesk.cx - scaledWidth) / 2;
        y = (szDesk.cy - scaledHeight) / 2;
    }
    else
    {
        /* Find the upper left corner, can be negative if the bitmap is bigger than the screen */
        x = (szDesk.cx / 2) - (gspv.cxWallpaper / 2);
        y = (szDesk.cy / 2) - (gspv.cyWallpaper / 2);
    }

    if (gspv.WallpaperMode == wmTile)
    {
        szSrc.cx = 0; // not used
        szSrc.cy = 0; // not used
        szDst.cx = gspv.cxWallpaper;
        szDst.cy = gspv.cyWallpaper;
        ptSrc.x = 0;
        ptSrc.y = 0;
    }
    else if (gspv.WallpaperMode == wmStretch)
    {
        szSrc.cx = gspv.cxWallpaper;
        szSrc.cy = gspv.cyWallpaper;
        szDst.cx = szDesk.cx;
        szDst.cy = szDesk.cy;
        ptSrc.x = 0;
        ptSrc.y = 0;
    }
    else if (gspv.WallpaperMode == wmFit)
    {
        szSrc.cx = gspv.cxWallpaper;
        szSrc.cy = gspv.cyWallpaper;
        szDst.cx = scaledWidth;
        szDst.cy = scaledHeight;
        ptSrc.x = 0;
        ptSrc.y = 0;
    }
    else if (gspv.WallpaperMode == wmFill)
    {
        int wallpaperX = (((scaledWidth - szDesk.cx) * gspv.cxWallpaper) / (2 * scaledWidth));
        int wallpaperY = (((scaledHeight - szDesk.cy) * gspv.cyWallpaper) / (2 * scaledHeight));

        szSrc.cx = EngMulDiv(gspv.cxWallpaper, szDesk.cx, scaledWidth);
        szSrc.cy = EngMulDiv(gspv.cyWallpaper, szDesk.cy, scaledHeight);
        szDst.cx = szDesk.cx;
        szDst.cy = szDesk.cy;
        ptSrc.x = wallpaperX;
        ptSrc.y = wallpaperY;
    }
    else if (gspv.WallpaperMode == wmCenter)
    {
        szSrc.cx = 0; // not used
        szSrc.cy = 0; // not used
        szDst.cx = gspv.cxWallpaper;
        szDst.cy = gspv.cyWallpaper;
        ptSrc.x = 0;
        ptSrc.y = 0;
    }
    ptDst.x = x;
    ptDst.y = y;

    *pszDesk = szDesk;
    *pszSrc = szSrc;
    *pszDst = szDst;
    *pptSrc = ptSrc;
    *pptDst = ptDst;
}

/*
 * Deletes a wallpaper bitmap. The wallpaper bitmaps are public (no process owns them, so none can delete them
 * through the handle); the object goes when the current process has taken it over.
 */
VOID
IntDeleteWallpaperBitmap(
    _In_opt_ HBITMAP hBitmap)
{
    if (!hBitmap)
        return;
    GreSetObjectOwner(hBitmap, GDI_OBJ_HMGR_POWNED);
    if (!GreDeleteObject(hBitmap))
        ERR("Cannot delete the wallpaper bitmap %p\n", hBitmap);
}

/*
 * A copy of the wallpaper hBitmap stretched to the size of the desktop window, public. hBitmap is used up in
 * every case: it is deleted, also when no copy could be made (then NULL is returned).
 */
HBITMAP
IntStretchWallpaper(
    _In_ PWND pwndDesktop,
    _In_ HBITMAP hBitmap)
{
    HDC hWallpaperDC;
    HBITMAP hNewBitmap;
    POINT ptSrc, ptDst;
    SIZE szDesk, szSrc, szDst;

    if (!hBitmap)
        return NULL;

    IntCalcWallpaperCoordinates(pwndDesktop, &szDesk, &szSrc, &szDst, &ptSrc, &ptDst);

    hWallpaperDC = NtGdiCreateCompatibleDC(ScreenDeviceContext);
    if (hWallpaperDC)
    {
        hNewBitmap = NtGdiCreateCompatibleBitmap(ScreenDeviceContext, szDesk.cx, szDesk.cy);
        if (hNewBitmap)
        {
            HBITMAP hOldBitmap1, hOldBitmap2;

            hOldBitmap1 = NtGdiSelectBitmap(hSystemBM, hNewBitmap);
            hOldBitmap2 = NtGdiSelectBitmap(hWallpaperDC, hBitmap);

            /*
             * Stretch the bitmap to the required coordinates
             * on the system memory DC first,
             * and then simply blit the result to an ouput hDC
             * to show the bitmap on the desktop.
             * Fixes improper wallpaper painting.
             */
            NtGdiStretchBlt(hSystemBM,
                            ptDst.x,
                            ptDst.y,
                            szDst.cx,
                            szDst.cy,
                            hWallpaperDC,
                            ptSrc.x,
                            ptSrc.y,
                            szSrc.cx,
                            szSrc.cy,
                            SRCCOPY,
                            0);

            NtGdiSelectBitmap(hSystemBM, hOldBitmap1);
            NtGdiSelectBitmap(hWallpaperDC, hOldBitmap2);
            NtGdiDeleteObjectApp(hWallpaperDC);
            /* The source is public: NtGdiDeleteObjectApp would refuse it and leave it behind */
            IntDeleteWallpaperBitmap(hBitmap);
            GreSetBitmapOwner(hNewBitmap, GDI_OBJ_HMGR_PUBLIC);
            return hNewBitmap;
        }
        NtGdiDeleteObjectApp(hWallpaperDC);
    }
    IntDeleteWallpaperBitmap(hBitmap);
    return NULL;
}

static BOOL
IntPaintWallpaper(HDC hDC, PWND pwndDesktop)
{
    HBRUSH DesktopBrush, PreviousBrush;
    HBITMAP hOldBitmap;
    POINT ptSrc, ptDst;
    SIZE szDesk, szSrc, szDst;
    RECT Rect;

    if (GdiGetClipBox(hDC, &Rect) == ERROR)
        return FALSE;

    DesktopBrush = (HBRUSH)pwndDesktop->pcls->hbrBackground;

    IntCalcWallpaperCoordinates(pwndDesktop, &szDesk, &szSrc, &szDst, &ptSrc, &ptDst);

    /* Fill in the area that the bitmap is not going to cover */
    if (ptDst.x > 0 || ptDst.y > 0)
    {
        /* FIXME: Clip out the bitmap
           can be replaced with "NtGdiPatBlt(hDC, x, y, gspv.cxWallpaper, gspv.cyWallpaper, PATCOPY | DSTINVERT);"
           once we support DSTINVERT */
        PreviousBrush = NtGdiSelectBrush(hDC, DesktopBrush);
        NtGdiPatBlt(hDC, Rect.left, Rect.top, Rect.right, Rect.bottom, PATCOPY);
        NtGdiSelectBrush(hDC, PreviousBrush);
    }

    hOldBitmap = NtGdiSelectBitmap(hSystemBM, gspv.hbmWallpaper);

    if (gspv.WallpaperMode == wmStretch ||
        gspv.WallpaperMode == wmFit ||
        gspv.WallpaperMode == wmFill)
    {
        NtGdiBitBlt(hDC,
                    ptDst.x,
                    ptDst.y,
                    szDst.cx,
                    szDst.cy,
                    hSystemBM,
                    ptDst.x,
                    ptDst.y,
                    SRCCOPY,
                    CLR_INVALID,
                    0);
    }
    else if (gspv.WallpaperMode == wmTile)
    {
        /* Paint the bitmap across the screen then down */
        for (int y = 0; y < Rect.bottom; y += gspv.cyWallpaper)
        {
            for (int x = 0; x < Rect.right; x += gspv.cxWallpaper)
            {
                NtGdiBitBlt(hDC,
                            x,
                            y,
                            szDst.cx,
                            szDst.cy,
                            hSystemBM,
                            ptSrc.x,
                            ptSrc.y,
                            SRCCOPY,
                            CLR_INVALID,
                            0);
            }
        }
    }
    else /* wmCenter */
    {
        NtGdiBitBlt(hDC,
                    ptDst.x,
                    ptDst.y,
                    szDst.cx,
                    szDst.cy,
                    hSystemBM,
                    ptSrc.x,
                    ptSrc.y,
                    SRCCOPY,
                    CLR_INVALID,
                    0);
    }
    NtGdiSelectBitmap(hSystemBM, hOldBitmap);
    return TRUE;
}

BOOL FASTCALL
IntPaintDesktop(HDC hDC)
{
    static WCHAR s_wszSafeMode[] = L"Safe Mode"; // FIXME: Localize!

    RECTL Rect;
    HBRUSH DesktopBrush, PreviousBrush;
    HWND hWndDesktop;
    BOOL doPatBlt = TRUE;
    PWND WndDesktop;
    BOOLEAN InSafeMode;

    if (GdiGetClipBox(hDC, &Rect) == ERROR)
        return FALSE;

    hWndDesktop = IntGetDesktopWindow(); // rpdesk->DesktopWindow;

    WndDesktop = UserGetWindowObject(hWndDesktop); // rpdesk->pDeskInfo->spwnd;
    if (!WndDesktop)
        return FALSE;

    /* Retrieve the current SafeMode state */
    InSafeMode = (UserGetSystemMetrics(SM_CLEANBOOT) != 0); // gpsi->aiSysMet[SM_CLEANBOOT];

    if (!InSafeMode)
    {
        DesktopBrush = (HBRUSH)WndDesktop->pcls->hbrBackground;

        /*
         * Paint desktop background
         */
        if (gspv.hbmWallpaper != NULL)
        {
            /* Do not fill the background after it is painted no matter the size of the picture */
            doPatBlt = !IntPaintWallpaper(hDC, WndDesktop);
        }
    }
    else
    {
        /* Black desktop background in Safe Mode */
        DesktopBrush = StockObjects[BLACK_BRUSH];
    }

    /* Background is set to none, clear the screen */
    if (doPatBlt)
    {
        PreviousBrush = NtGdiSelectBrush(hDC, DesktopBrush);
        NtGdiPatBlt(hDC, Rect.left, Rect.top, Rect.right, Rect.bottom, PATCOPY);
        NtGdiSelectBrush(hDC, PreviousBrush);
    }

    /*
     * Display the system version on the desktop background
     */
    if (InSafeMode || g_AlwaysDisplayVersion || g_PaintDesktopVersion)
    {
        NTSTATUS Status;
        static WCHAR wszzVersion[1024] = L"\0";

        /* Only used in normal mode */
        // We expect at most 4 strings (3 for version, 1 for optional NtSystemRoot)
        static POLYTEXTW VerStrs[4] = {{0},{0},{0},{0}};
        INT i = 0;
        SIZE_T len;

        HFONT hFont1 = NULL, hFont2 = NULL, hOldFont = NULL;
        COLORREF crText, color_old;
        UINT align_old;
        INT mode_old;
        PDC pdc;

        if (!UserSystemParametersInfo(SPI_GETWORKAREA, 0, &Rect, 0))
        {
            Rect.left = Rect.top = 0;
            Rect.right  = UserGetSystemMetrics(SM_CXSCREEN);
            Rect.bottom = UserGetSystemMetrics(SM_CYSCREEN);
        }
        else
        {
            RECTL_vOffsetRect(&Rect, -Rect.left, -Rect.top);
        }

        /*
         * Set up the fonts (otherwise use default ones)
         */

        /* Font for the principal version string */
        hFont1 = GreCreateFontIndirectW(&gspv.ncm.lfCaptionFont);
        /* Font for the secondary version strings */
        hFont2 = GreCreateFontIndirectW(&gspv.ncm.lfMenuFont);

        if (hFont1)
            hOldFont = NtGdiSelectFont(hDC, hFont1);

        if (gspv.hbmWallpaper == NULL)
        {
            /* Retrieve the brush fill colour */
            // TODO: The following code constitutes "GreGetBrushColor".
            PreviousBrush = NtGdiSelectBrush(hDC, DesktopBrush);
            pdc = DC_LockDc(hDC);
            if (pdc)
            {
                crText = pdc->eboFill.ulRGBColor;
                DC_UnlockDc(pdc);
            }
            else
            {
                crText = RGB(0, 0, 0);
            }
            NtGdiSelectBrush(hDC, PreviousBrush);

            /* Adjust text colour according to the brush */
            if (GetRValue(crText) + GetGValue(crText) + GetBValue(crText) > 128 * 3)
                crText = RGB(0, 0, 0);
            else
                crText = RGB(255, 255, 255);
        }
        else
        {
            /* Always use white when the text is displayed on top of a wallpaper */
            crText = RGB(255, 255, 255);
        }

        color_old = IntGdiSetTextColor(hDC, crText);
        align_old = IntGdiSetTextAlign(hDC, TA_RIGHT);
        mode_old  = IntGdiSetBkMode(hDC, TRANSPARENT);

        /* Display the system version information */
        if (!*wszzVersion)
        {
            Status = GetSystemVersionString(wszzVersion,
                                            ARRAYSIZE(wszzVersion),
                                            InSafeMode,
                                            g_AlwaysDisplayVersion);
            if (!InSafeMode && NT_SUCCESS(Status) && *wszzVersion)
            {
                PWCHAR pstr = wszzVersion;
                for (i = 0; (i < ARRAYSIZE(VerStrs)) && *pstr; ++i)
                {
                    VerStrs[i].n = lstrlenW(pstr);
                    VerStrs[i].lpstr = pstr;
                    pstr += (VerStrs[i].n + 1);
                }
            }
        }
        else
        {
            Status = STATUS_SUCCESS;
        }
        if (NT_SUCCESS(Status) && *wszzVersion)
        {
            if (!InSafeMode)
            {
                SIZE Size = {0, 0};
                LONG TotalHeight = 0;

                /* Normal Mode: multiple version information text separated by newlines */
                IntGdiSetTextAlign(hDC, TA_RIGHT | TA_BOTTOM);

                /* Compute the heights of the strings */
                if (hFont1) NtGdiSelectFont(hDC, hFont1);
                for (i = 0; i < ARRAYSIZE(VerStrs); ++i)
                {
                    if (!VerStrs[i].lpstr || !*VerStrs[i].lpstr || (VerStrs[i].n == 0))
                        break;

                    GreGetTextExtentW(hDC, VerStrs[i].lpstr, VerStrs[i].n, &Size, 1);
                    VerStrs[i].y = Size.cy; // Store the string height
                    TotalHeight += Size.cy;

                    /* While the first string was using hFont1, all the others use hFont2 */
                    if (hFont2) NtGdiSelectFont(hDC, hFont2);
                }
                /* The total height must not exceed the screen height */
                TotalHeight = min(TotalHeight, Rect.bottom);

                /* Display the strings */
                if (hFont1) NtGdiSelectFont(hDC, hFont1);
                for (i = 0; i < ARRAYSIZE(VerStrs); ++i)
                {
                    if (!VerStrs[i].lpstr || !*VerStrs[i].lpstr || (VerStrs[i].n == 0))
                        break;

                    TotalHeight -= VerStrs[i].y;
                    GreExtTextOutW(hDC,
                                   Rect.right - 5,
                                   Rect.bottom - TotalHeight - 5,
                                   0, NULL,
                                   VerStrs[i].lpstr,
                                   VerStrs[i].n,
                                   NULL, 0);

                    /* While the first string was using hFont1, all the others use hFont2 */
                    if (hFont2) NtGdiSelectFont(hDC, hFont2);
                }
            }
            else
            {
                if (hFont1) NtGdiSelectFont(hDC, hFont1);

                /* Safe Mode: single version information text in top center */
                len = wcslen(wszzVersion);

                IntGdiSetTextAlign(hDC, TA_CENTER | TA_TOP);
                GreExtTextOutW(hDC, (Rect.right + Rect.left)/2, Rect.top + 3, 0, NULL, wszzVersion, len, NULL, 0);
            }
        }

        if (InSafeMode)
        {
            if (hFont1) NtGdiSelectFont(hDC, hFont1);

            /* Print Safe Mode text in corners */
            len = wcslen(s_wszSafeMode);

            IntGdiSetTextAlign(hDC, TA_LEFT | TA_TOP);
            GreExtTextOutW(hDC, Rect.left, Rect.top + 3, 0, NULL, s_wszSafeMode, len, NULL, 0);
            IntGdiSetTextAlign(hDC, TA_RIGHT | TA_TOP);
            GreExtTextOutW(hDC, Rect.right, Rect.top + 3, 0, NULL, s_wszSafeMode, len, NULL, 0);
            IntGdiSetTextAlign(hDC, TA_LEFT | TA_BOTTOM);
            GreExtTextOutW(hDC, Rect.left, Rect.bottom - 5, 0, NULL, s_wszSafeMode, len, NULL, 0);
            IntGdiSetTextAlign(hDC, TA_RIGHT | TA_BOTTOM);
            GreExtTextOutW(hDC, Rect.right, Rect.bottom - 5, 0, NULL, s_wszSafeMode, len, NULL, 0);
        }

        IntGdiSetBkMode(hDC, mode_old);
        IntGdiSetTextAlign(hDC, align_old);
        IntGdiSetTextColor(hDC, color_old);

        if (hFont2)
            GreDeleteObject(hFont2);

        if (hFont1)
        {
            NtGdiSelectFont(hDC, hOldFont);
            GreDeleteObject(hFont1);
        }
    }

    return TRUE;
}

static NTSTATUS
UserInitializeDesktop(PDESKTOP pdesk, PUNICODE_STRING DesktopName, PWINSTATION_OBJECT pwinsta)
{
    static const UNICODE_STRING WinlogonDesktop = RTL_CONSTANT_STRING(L"Winlogon");
    PVOID DesktopHeapSystemBase = NULL;
    ULONG_PTR HeapSize;
    SIZE_T DesktopInfoSize;
    ULONG i;

    TRACE("UserInitializeDesktop desktop 0x%p with name %wZ\n", pdesk, DesktopName);

    /* Set desktop size, based on whether the WinSta is interactive or not */
    if (pwinsta == InputWindowStation)
    {
        /* Check if the Desktop is named "Winlogon" */
        if (RtlEqualUnicodeString(DesktopName, &WinlogonDesktop, TRUE))
        {
            HeapSize = gdwWinlogonSectionSize * 1024;
        }
        else
        {
            HeapSize = gdwDesktopSectionSize * 1024;
        }
    }
    else
    {
        HeapSize = gdwNOIOSectionSize * 1024;
    }

    /* Link the desktop with the parent window station */
    ObReferenceObject(pwinsta);
    pdesk->rpwinstaParent = pwinsta;
    InsertTailList(&pwinsta->DesktopListHead, &pdesk->ListEntry);

    DesktopInfoSize = sizeof(DESKTOPINFO) + DesktopName->Length + sizeof(WCHAR);

    /* Create the desktop heap. DESKTOPINFO is allocated before the caller has the heap mapped
       (IntMapDesktopView runs when the handle is opened), and a heap cannot grow before that:
       commit the heap header and the whole DESKTOPINFO up front, whatever the name length. */
    pdesk->hsectionDesktop = NULL;
    pdesk->pheapDesktop = UserCreateHeap(&pdesk->hsectionDesktop,
                                         &DesktopHeapSystemBase,
                                         HeapSize,
                                         DesktopInfoSize + PAGE_SIZE);
    if (pdesk->pheapDesktop == NULL)
    {
        ERR("Failed to create desktop heap!\n");
        return STATUS_NO_MEMORY;
    }

    /* Create DESKTOPINFO */
    pdesk->pDeskInfo = RtlAllocateHeap(pdesk->pheapDesktop,
                                       HEAP_NO_SERIALIZE | HEAP_ZERO_MEMORY,
                                       DesktopInfoSize);
    if (pdesk->pDeskInfo == NULL)
    {
        ERR("Failed to create the DESKTOP structure!\n");
        return STATUS_NO_MEMORY;
    }

    /* Initialize the DESKTOPINFO */
    pdesk->pDeskInfo->pvDesktopBase = DesktopHeapSystemBase;
    pdesk->pDeskInfo->pvDesktopLimit = (PVOID)((ULONG_PTR)DesktopHeapSystemBase + HeapSize);
    RtlCopyMemory(pdesk->pDeskInfo->szDesktopName,
                  DesktopName->Buffer,
                  DesktopName->Length + sizeof(WCHAR));
    for (i = 0; i < NB_HOOKS; i++)
    {
        InitializeListHead(&pdesk->pDeskInfo->aphkStart[i]);
    }

    InitializeListHead(&pdesk->ShellHookWindows);
    pdesk->cShellHookWindows = 0;
    InitializeListHead(&pdesk->PtiList);

    return STATUS_SUCCESS;
}

/* SYSCALLS *******************************************************************/

/*
 * NtUserCreateDesktop
 *
 * Creates a new desktop.
 *
 * Parameters
 *    poaAttribs
 *       Object Attributes.
 *
 *    lpszDesktopDevice
 *       Name of the device.
 *
 *    pDeviceMode
 *       Device Mode.
 *
 *    dwFlags
 *       Interaction flags.
 *
 *    dwDesiredAccess
 *       Requested type of access.
 *
 *
 * Return Value
 *    If the function succeeds, the return value is a handle to the newly
 *    created desktop. If the specified desktop already exists, the function
 *    succeeds and returns a handle to the existing desktop. When you are
 *    finished using the handle, call the CloseDesktop function to close it.
 *    If the function fails, the return value is NULL.
 *
 * Status
 *    @implemented
 */

NTSTATUS
FASTCALL
IntCreateDesktop(
    OUT HDESK* phDesktop,
    IN POBJECT_ATTRIBUTES ObjectAttributes,
    IN KPROCESSOR_MODE AccessMode,
    IN PUNICODE_STRING lpszDesktopDevice OPTIONAL,
    IN LPDEVMODEW lpdmw OPTIONAL,
    IN DWORD dwFlags,
    IN ACCESS_MASK dwDesiredAccess)
{
    NTSTATUS Status;
    PDESKTOP pdesk = NULL;
    HDESK hDesk;
    BOOLEAN Context = FALSE;
    UNICODE_STRING ClassName;
    LARGE_STRING WindowName;
    BOOL NoHooks = FALSE;
    PWND pWnd = NULL;
    CREATESTRUCTW Cs;
    PTHREADINFO ptiCurrent;
    PCLS pcls;

    TRACE("Enter IntCreateDesktop\n");

    ASSERT(UserIsEnteredExclusive());

    ASSERT(phDesktop);
    *phDesktop = NULL;

    ptiCurrent = PsGetCurrentThreadWin32Thread();
    ASSERT(ptiCurrent);

    /* Turn off hooks when calling any CreateWindowEx from inside win32k */
    NoHooks = (ptiCurrent->TIF_flags & TIF_DISABLEHOOKS);
    ptiCurrent->TIF_flags |= TIF_DISABLEHOOKS;
    IntSetClientTIFlags(ptiCurrent);

    /*
     * Try to open already existing desktop
     */
    Status = ObOpenObjectByName(ObjectAttributes,
                                ExDesktopObjectType,
                                AccessMode,
                                NULL,
                                dwDesiredAccess,
                                (PVOID)&Context,
                                (PHANDLE)&hDesk);
    if (!NT_SUCCESS(Status))
    {
        ERR("ObOpenObjectByName failed to open/create desktop\n");
        goto Quit;
    }

    /* In case the object was not created (eg if it existed), return now */
    if (Context == FALSE)
    {
        TRACE("IntCreateDesktop opened desktop\n");
        Status = STATUS_SUCCESS;
        goto Quit;
    }

    /* The desktop thread owns the windows of a desktop: none once CSRSS has exited.
       Opening an existing desktop above does not need it. The desktop just created
       goes with the failed status (Quit closes the handle) */
    if (!gptiDesktopThread || (gptiDesktopThread->TIF_flags & TIF_INCLEANUP))
    {
        WARN("No desktop thread (CSRSS has exited), cannot create a desktop\n");
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    /* Reference the desktop */
    Status = ObReferenceObjectByHandle(hDesk,
                                       0,
                                       ExDesktopObjectType,
                                       KernelMode,
                                       (PVOID*)&pdesk,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to reference desktop object\n");
        goto Quit;
    }

    /* The desktops the logon process makes for itself (the Winlogon desktop: logon, lock, Security screen;
       the Screen-Saver desktop) get the secure treatment while they have the input: nothing of what is typed
       there reaches a program of another desktop, not even through the hot keys and raw input that Windows
       leaves open between ordinary desktops. Decided once, here, from who creates the desktop: only the
       process registered by CSRSS as the logon process can be that creator (a desktop of the same name made by
       anyone else is an ordinary desktop, and the flag never changes afterwards). The application desktop
       "Default" is made by the logon process too and is the ordinary desktop of the session. */
    if (gpidLogon && PsGetCurrentProcessId() == gpidLogon && pdesk->pDeskInfo &&
        _wcsicmp(pdesk->pDeskInfo->szDesktopName, L"Default") != 0)
    {
        pdesk->dwDTFlags |= DF_LOGONDESKTOP;
    }

    /* Get the desktop window class. The thread desktop does not belong to any desktop
     * so the classes created there (including the desktop class) are allocated in the shared heap
     * It would cause problems if we used a class that belongs to the caller
     */
    ClassName.Buffer = WC_DESKTOP;
    ClassName.Length = 0;
    pcls = IntGetAndReferenceClass(&ClassName, 0, TRUE);
    if (pcls == NULL)
    {
        ASSERT(FALSE);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    RtlZeroMemory(&WindowName, sizeof(WindowName));
    RtlZeroMemory(&Cs, sizeof(Cs));
    Cs.x = UserGetSystemMetrics(SM_XVIRTUALSCREEN),
    Cs.y = UserGetSystemMetrics(SM_YVIRTUALSCREEN),
    Cs.cx = UserGetSystemMetrics(SM_CXVIRTUALSCREEN),
    Cs.cy = UserGetSystemMetrics(SM_CYVIRTUALSCREEN),
    Cs.style = WS_POPUP|WS_CLIPCHILDREN;
    Cs.hInstance = IntGetClientModule(gptiDesktopThread->ppi); // hModuleWin; // Server side winproc!
    Cs.lpszName = (LPCWSTR) &WindowName;
    Cs.lpszClass = (LPCWSTR) &ClassName;

    /* Use IntCreateWindow instead of co_UserCreateWindowEx because the later expects a thread with a desktop */
    pWnd = IntCreateWindow(&Cs, &WindowName, pcls, NULL, NULL, NULL, pdesk, WINVER);
    if (pWnd == NULL)
    {
        ERR("Failed to create desktop window for the new desktop\n");
        /* the window was not made: the reference on the class is still the caller's */
        IntDereferenceClass(pcls, gptiDesktopThread->pDeskInfo, gptiDesktopThread->ppi);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }
    pWnd->fnid = FNID_DESKTOP;

    /* Assign the desktop window to the desktop */
    pdesk->DesktopWindow = UserHMGetHandle(pWnd);
    pdesk->pDeskInfo->spwnd = pWnd;

    /* The desktop frees its desktop window itself (IntDesktopObjectDelete): the window gives back the
       reference to the desktop its allocation took (IntDereferenceDesktopForObject knows it from now on) */
    ObDereferenceObject(pdesk);

    /* IntCreateWindow returns a locked window: the handle keeps it alive, release the
       caller's reference (co_UserCreateWindowEx does the same) or the window, its handle
       entry and its memory in the desktop heap are never freed */
    UserDereferenceObject(pWnd);

    ClassName.Buffer = MAKEINTATOM(gpsi->atomSysClass[ICLS_HWNDMESSAGE]);
    ClassName.Length = 0;
    pcls = IntGetAndReferenceClass(&ClassName, 0, TRUE);
    if (pcls == NULL)
    {
        ASSERT(FALSE);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    RtlZeroMemory(&WindowName, sizeof(WindowName));
    RtlZeroMemory(&Cs, sizeof(Cs));
    Cs.cx = Cs.cy = 100;
    Cs.style = WS_POPUP|WS_CLIPCHILDREN;
    Cs.hInstance = IntGetClientModule(gptiDesktopThread->ppi); // hModuleWin; // Server side winproc!
    Cs.lpszName = (LPCWSTR)&WindowName;
    Cs.lpszClass = (LPCWSTR)&ClassName;
    pWnd = IntCreateWindow(&Cs, &WindowName, pcls, NULL, NULL, NULL, pdesk, WINVER);
    if (pWnd == NULL)
    {
        ERR("Failed to create message window for the new desktop\n");
        /* the window was not made: the reference on the class is still the caller's */
        IntDereferenceClass(pcls, gptiDesktopThread->pDeskInfo, gptiDesktopThread->ppi);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }
    pWnd->fnid = FNID_MESSAGEWND;

    /* Assign the message window to the desktop */
    pdesk->spwndMessage = pWnd;
    /* As for the desktop window above */
    ObDereferenceObject(pdesk);
    UserDereferenceObject(pWnd);

    /* Now...
       if !(WinStaObject->Flags & WSF_NOIO) is (not set) for desktop input output mode (see wiki)
       Create Tooltip. Saved in DesktopObject->spwndTooltip.
       Tooltip dwExStyle: WS_EX_TOOLWINDOW|WS_EX_TOPMOST
       hWndParent are spwndMessage. Use hModuleWin for server side winproc!
       The rest is same as message window.
       https://learn.microsoft.com/en-us/windows/win32/controls/tooltip-controls
    */
    Status = STATUS_SUCCESS;

Quit:
    if (pdesk != NULL)
    {
        ObDereferenceObject(pdesk);
    }
    if (!NT_SUCCESS(Status) && hDesk != NULL)
    {
        ObCloseHandle(hDesk, AccessMode);
        hDesk = NULL;
    }
    if (!NoHooks)
    {
        ptiCurrent->TIF_flags &= ~TIF_DISABLEHOOKS;
        IntSetClientTIFlags(ptiCurrent);
    }

    TRACE("Leave IntCreateDesktop, Status 0x%08lx\n", Status);

    if (NT_SUCCESS(Status))
        *phDesktop = hDesk;
    else
        SetLastNtError(Status);
    return Status;
}

HDESK APIENTRY
NtUserCreateDesktop(
    POBJECT_ATTRIBUTES ObjectAttributes,
    PUNICODE_STRING lpszDesktopDevice,
    LPDEVMODEW lpdmw,
    DWORD dwFlags,
    ACCESS_MASK dwDesiredAccess)
{
    NTSTATUS Status;
    HDESK hDesk;
    HDESK Ret = NULL;

    TRACE("Enter NtUserCreateDesktop\n");
    UserEnterExclusive();

    /* MSDN (JOBOBJECT_BASIC_UI_RESTRICTIONS): JOB_OBJECT_UILIMIT_DESKTOP
       prevents creating desktops */
    if (UserJobDenies(JOB_OBJECT_UILIMIT_DESKTOP))
        goto Exit; // Return NULL

    Status = IntCreateDesktop(&hDesk,
                              ObjectAttributes,
                              UserMode,
                              lpszDesktopDevice,
                              lpdmw,
                              dwFlags,
                              dwDesiredAccess);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateDesktop failed, Status 0x%08lx\n", Status);
        // SetLastNtError(Status);
        goto Exit; // Return NULL
    }

    Ret = hDesk;

Exit:
    TRACE("Leave NtUserCreateDesktop, ret=0x%p\n", Ret);
    UserLeave();
    return Ret;
}

/*
 * NtUserOpenDesktop
 *
 * Opens an existing desktop.
 *
 * Parameters
 *    lpszDesktopName
 *       Name of the existing desktop.
 *
 *    dwFlags
 *       Interaction flags.
 *
 *    dwDesiredAccess
 *       Requested type of access.
 *
 * Return Value
 *    Handle to the desktop or zero on failure.
 *
 * Status
 *    @implemented
 */

HDESK APIENTRY
NtUserOpenDesktop(
    POBJECT_ATTRIBUTES ObjectAttributes,
    DWORD dwFlags,
    ACCESS_MASK dwDesiredAccess)
{
    NTSTATUS Status;
    HDESK Desktop;

    /* NT6+ always grants read/write object access when opening a desktop */
    if (SharedUserData->NtMajorVersion >= 6)
        dwDesiredAccess |= DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS;

    /* The lookup walks the list of the desktops of the window station, which NtUserCreateDesktop changes
       under the USER lock (a desktop is linked before its DESKTOPINFO exists) */
    UserEnterExclusive();
    Status = ObOpenObjectByName(
                 ObjectAttributes,
                 ExDesktopObjectType,
                 UserMode,
                 NULL,
                 dwDesiredAccess,
                 NULL,
                 (HANDLE*)&Desktop);
    UserLeave();

    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to open desktop\n");
        SetLastNtError(Status);
        return NULL;
    }

    TRACE("Opened desktop with handle 0x%p\n", Desktop);

    return Desktop;
}

HDESK UserOpenInputDesktop(DWORD dwFlags,
                           BOOL fInherit,
                           ACCESS_MASK dwDesiredAccess)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    NTSTATUS Status;
    ULONG HandleAttributes = 0;
    HDESK hdesk = NULL;

    if (!gpdeskInputDesktop)
    {
        return NULL;
    }

    if (pti->ppi->prpwinsta != InputWindowStation)
    {
        ERR("Tried to open input desktop from non interactive winsta!\n");
        EngSetLastError(ERROR_INVALID_FUNCTION);
        return NULL;
    }

    if (fInherit) HandleAttributes = OBJ_INHERIT;

    /* Create a new handle to the object */
    Status = ObOpenObjectByPointer(
                 gpdeskInputDesktop,
                 HandleAttributes,
                 NULL,
                 dwDesiredAccess,
                 ExDesktopObjectType,
                 UserMode,
                 (PHANDLE)&hdesk);

    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to open input desktop object\n");
        SetLastNtError(Status);
    }

    return hdesk;
}

/*
 * NtUserOpenInputDesktop
 *
 * Opens the input (interactive) desktop.
 *
 * Parameters
 *    dwFlags
 *       Interaction flags.
 *
 *    fInherit
 *       Inheritance option.
 *
 *    dwDesiredAccess
 *       Requested type of access.
 *
 * Return Value
 *    Handle to the input desktop or zero on failure.
 *
 * Status
 *    @implemented
 */

HDESK APIENTRY
NtUserOpenInputDesktop(
    DWORD dwFlags,
    BOOL fInherit,
    ACCESS_MASK dwDesiredAccess)
{
    HDESK hdesk;

    /* NT6+ always grants read/write object access when opening a desktop */
    if (SharedUserData->NtMajorVersion >= 6)
        dwDesiredAccess |= DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS;

    UserEnterExclusive();
    TRACE("Enter NtUserOpenInputDesktop gpdeskInputDesktop 0x%p\n", gpdeskInputDesktop);

    hdesk = UserOpenInputDesktop(dwFlags, fInherit, dwDesiredAccess);

    TRACE("NtUserOpenInputDesktop returning 0x%p\n", hdesk);
    UserLeave();
    return hdesk;
}

/*
 * NtUserCloseDesktop
 *
 * Closes a desktop handle.
 *
 * Parameters
 *    hDesktop
 *       Handle to the desktop.
 *
 * Return Value
 *   Status
 *
 * Remarks
 *   The desktop handle can be created with NtUserCreateDesktop or
 *   NtUserOpenDesktop. This function will fail if any thread in the calling
 *   process is using the specified desktop handle or if the handle refers
 *   to the initial desktop of the calling process.
 *
 * Status
 *    @implemented
 */

BOOL APIENTRY
NtUserCloseDesktop(HDESK hDesktop)
{
    PDESKTOP pdesk;
    NTSTATUS Status;
    BOOL Ret = FALSE;
    LONG cThreads;

    TRACE("NtUserCloseDesktop(0x%p) called\n", hDesktop);
    UserEnterExclusive();

    /* Also the thread desktop of any other thread of the process */
    cThreads = IntThreadDesktopHandleThreads(gptiCurrent->ppi, hDesktop);
    if (hDesktop == gptiCurrent->hdesk || hDesktop == gptiCurrent->ppi->hdeskStartup || cThreads > 0)
    {
        ERR("Attempted to close thread desktop\n");
        EngSetLastError(ERROR_BUSY);
        goto Exit; // Return FALSE
    }

    Status = IntValidateDesktopHandle(hDesktop, UserMode, 0, &pdesk);
    if (!NT_SUCCESS(Status))
    {
        ERR("Validation of desktop handle 0x%p failed\n", hDesktop);
        goto Exit; // Return FALSE
    }

    ObDereferenceObject(pdesk);

    /* The desktop of threads that have ended: only CloseDesktop closes it (IntDesktopOkToClose) */
    if (cThreads == 0)
        IntRemoveThreadDesktopHandle(gptiCurrent->ppi, hDesktop, FALSE);

    Status = ObCloseHandle(hDesktop, UserMode);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to close desktop handle 0x%p\n", hDesktop);
        /* Still open, so still not closable but through CloseDesktop; the entry was just freed, so adding it
           cannot grow. Any other failure (another thread closed the handle meanwhile) leaves no entry */
        if (cThreads == 0 && Status == STATUS_HANDLE_NOT_CLOSABLE &&
            NT_SUCCESS(IntAddThreadDesktopHandle(gptiCurrent->ppi, hDesktop)))
            IntRemoveThreadDesktopHandle(gptiCurrent->ppi, hDesktop, TRUE);
        SetLastNtError(Status);
        goto Exit; // Return FALSE
    }

    Ret = TRUE;

Exit:
    TRACE("Leave NtUserCloseDesktop, ret=%i\n", Ret);
    UserLeave();
    return Ret;
}

/*
 * NtUserPaintDesktop
 *
 * The NtUserPaintDesktop function fills the clipping region in the
 * specified device context with the desktop pattern or wallpaper. The
 * function is provided primarily for shell desktops.
 *
 * Parameters
 *    hDC
 *       Handle to the device context.
 *
 * Status
 *    @implemented
 */

BOOL APIENTRY
NtUserPaintDesktop(HDC hDC)
{
    BOOL Ret;

    UserEnterExclusive();
    TRACE("Enter NtUserPaintDesktop\n");

    Ret = IntPaintDesktop(hDC);

    TRACE("Leave NtUserPaintDesktop, ret=%i\n", Ret);
    UserLeave();
    return Ret;
}

/*
 * NtUserResolveDesktop
 *
 * The NtUserResolveDesktop function attempts to retrieve valid handles to
 * a desktop and a window station suitable for the specified process.
 * The specified desktop path string is used only as a hint for the resolution.
 *
 * See the description of IntResolveDesktop for more details.
 *
 * Parameters
 *    ProcessHandle
 *       Handle to a user process.
 *
 *    DesktopPath
 *       The desktop path string used as a hint for desktop resolution.
 *
 *    bInherit
 *       Whether or not the returned handles are inheritable.
 *
 *    phWinSta
 *       Pointer to a window station handle.
 *
 * Return Value
 *    Handle to the desktop (direct return value) and
 *    handle to the associated window station (by pointer).
 *    NULL in case of failure.
 *
 * Remarks
 *    Callable by CSRSS only.
 *
 * Status
 *    @implemented
 */

HDESK
NTAPI
NtUserResolveDesktop(
    IN HANDLE ProcessHandle,
    IN PUNICODE_STRING DesktopPath,
    IN BOOL bInherit,
    OUT HWINSTA* phWinSta)
{
    NTSTATUS Status;
    PEPROCESS Process;
    HWINSTA hWinSta = NULL;
    HDESK hDesktop  = NULL;
    UNICODE_STRING CapturedDesktopPath;

    /* Allow only the Console Server to perform this operation (via CSRSS) */
    if (PsGetCurrentProcess() != gpepCSRSS)
        return NULL;

    /* Get the process object the user handle was referencing */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_INFORMATION,
                                       *PsProcessType,
                                       UserMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return NULL;

    UserEnterExclusive();

    _SEH2_TRY
    {
        /* Probe the handle pointer */
        // ProbeForWriteHandle
        ProbeForWrite(phWinSta, sizeof(HWINSTA), sizeof(HWINSTA));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quit);
    }
    _SEH2_END;

    /* Capture the user desktop path string */
    Status = ProbeAndCaptureUnicodeString(&CapturedDesktopPath,
                                          UserMode,
                                          DesktopPath);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Call the internal function */
    Status = IntResolveDesktop(Process,
                               &CapturedDesktopPath,
                               bInherit,
                               &hWinSta,
                               &hDesktop);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntResolveDesktop failed, Status 0x%08lx\n", Status);
        hWinSta  = NULL;
        hDesktop = NULL;
    }

    _SEH2_TRY
    {
        /* Return the window station handle */
        *phWinSta = hWinSta;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();

        /* We failed, close the opened desktop and window station */
        if (hDesktop) ObCloseHandle(hDesktop, UserMode);
        hDesktop = NULL;
        if (hWinSta) ObCloseHandle(hWinSta, UserMode);
    }
    _SEH2_END;

    /* Free the captured string */
    ReleaseCapturedUnicodeString(&CapturedDesktopPath, UserMode);

Quit:
    UserLeave();

    /* Dereference the process object */
    ObDereferenceObject(Process);

    /* Return the desktop handle */
    return hDesktop;
}

/*
 * NtUserSwitchDesktop
 *
 * Sets the current input (interactive) desktop.
 *
 * Parameters
 *    hDesktop
 *       Handle to desktop.
 *
 * Return Value
 *    Status
 *
 * Status
 *    @unimplemented
 */

/* The first visible top-level window of the input desktop that can be activated becomes its foreground window */
static VOID FASTCALL
IntActivateTopWindowOfInputDesktop(PDESKTOP pdesk)
{
    PWND pwnd;
    USER_REFERENCE_ENTRY Ref;

    if (!pdesk->pDeskInfo || !pdesk->pDeskInfo->spwnd)
        return;
    for (pwnd = pdesk->pDeskInfo->spwnd->spwndChild; pwnd; pwnd = pwnd->spwndNext)
    {
        if ((pwnd->style & (WS_VISIBLE | WS_DISABLED)) != WS_VISIBLE ||
            (pwnd->ExStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) ||
            (pwnd->state & WNDS_DESTROYED) ||
            !pwnd->head.pti || pwnd->head.pti == gptiDesktopThread ||
            (pwnd->head.pti->TIF_flags & TIF_INCLEANUP) ||
            pwnd->head.rpdesk != pdesk)
        {
            continue;
        }
        break;
    }
    if (!pwnd)
        return;

    UserRefObjectCo(pwnd, &Ref);
    co_IntSetForegroundMessageQueue(pwnd, PsGetCurrentThreadWin32Thread(), FALSE, 0);
    UserDerefObjectCo(pwnd);
}

BOOL APIENTRY
NtUserSwitchDesktop(HDESK hdesk)
{
    PDESKTOP pdesk, pdeskOldInput;
    NTSTATUS Status;
    BOOL bRedrawDesktop;
    BOOL bFirstOnLiveDisplay = FALSE;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    TRACE("Enter NtUserSwitchDesktop(0x%p)\n", hdesk);

    /* MSDN (JOBOBJECT_BASIC_UI_RESTRICTIONS): JOB_OBJECT_UILIMIT_DESKTOP
       prevents switching desktops */
    if (UserJobDenies(JOB_OBJECT_UILIMIT_DESKTOP))
        goto Exit;

    Status = IntValidateDesktopHandle(hdesk, UserMode, DESKTOP_SWITCHDESKTOP, &pdesk);
    if (!NT_SUCCESS(Status))
    {
        ERR("Validation of desktop handle 0x%p failed\n", hdesk);
        goto Exit;
    }

    if (PsGetCurrentProcessSessionId() != pdesk->dwSessionId)
    {
        ObDereferenceObject(pdesk);
        ERR("NtUserSwitchDesktop called for a desktop of a different session\n");
        goto Exit;
    }

    if (pdesk == gpdeskInputDesktop)
    {
        ObDereferenceObject(pdesk);
        WARN("NtUserSwitchDesktop called for active desktop\n");
        Ret = TRUE;
        goto Exit;
    }

    /*
     * Don't allow applications switch the desktop if it's locked,
     * unless the caller is the logon application itself.
     */
    if ((pdesk->rpwinstaParent->Flags & WSS_LOCKED) &&
        gpidLogon != PsGetCurrentProcessId())
    {
        ObDereferenceObject(pdesk);
        ERR("Switching desktop 0x%p denied because the window station is locked!\n", hdesk);
        goto Exit;
    }

    if (pdesk->rpwinstaParent != InputWindowStation)
    {
        ObDereferenceObject(pdesk);
        ERR("Switching desktop 0x%p denied because desktop doesn't belong to the interactive winsta!\n", hdesk);
        goto Exit;
    }

    /* FIXME: Fail if the process is associated with a secured
              desktop such as Winlogon or Screen-Saver */
    /* FIXME: Connect to input device */

    TRACE("Switching from desktop 0x%p to 0x%p\n", gpdeskInputDesktop, pdesk);

    bRedrawDesktop = FALSE;

    /* The first time SwitchDesktop is called, gpdeskInputDesktop is NULL */
    if (gpdeskInputDesktop != NULL)
    {
        if (gpdeskInputDesktop->pDeskInfo->spwnd &&
            (gpdeskInputDesktop->pDeskInfo->spwnd->style & WS_VISIBLE) == WS_VISIBLE)
            bRedrawDesktop = TRUE;

        /* Hide the previous desktop window */
        IntHideDesktop(gpdeskInputDesktop);
    }
    else if (ScreenDeviceContext)
    {
        /* The display was set up before any desktop had the input (co_IntInitializeDesktopGraphics shows
           nothing then): this switch is what puts the first desktop on the screen, painted */
        bRedrawDesktop = TRUE;
        bFirstOnLiveDisplay = TRUE;
    }

    /* Set the active desktop in the desktop's window station */
    InputWindowStation->ActiveDesktop = pdesk;

    /* Set the global state */
    pdeskOldInput = gpdeskInputDesktop;
    gpdeskInputDesktop = pdesk;
    /* The keyboard follows: the foreground becomes the one of the new input desktop (the one it had when
       it was last switched away from), the desktop left keeps its own for the switch back */
    IntForegroundFollowsInputDesktop();
    UserResetAsyncKeyStateRecent();
    UserResetDesktopKeyStates(pdeskOldInput);
    UserSpbDropAll();
    /* Window redirection: no composed pixels of the old input desktop are kept */
    UserRedirFreeFrameBuffer();

    /* The screen still holds the picture of the desktop left; a window of the new desktop that does not erase
       (no class brush, WM_ERASEBKGND returns 1) would leave it there for any program to read. The new desktop is
       repainted right after (bRedrawDesktop), so the screen starts black, as measured on Windows. */
    if (bRedrawDesktop && pdeskOldInput)
        GreClearScreen();

    /* Show the new desktop window */
    co_IntShowDesktop(pdesk, UserGetSystemMetrics(SM_CXSCREEN), UserGetSystemMetrics(SM_CYSCREEN), bRedrawDesktop);
    if (bFirstOnLiveDisplay)
        IntPaintSecondaryDisplays();

    /* A session without the console keeps its memory display from its first input desktop on */
    co_IntHoldHeadlessDisplay();

    // TODO: Request hard-error popups to be respawned to the new desktop.

    /* Notify waiters that a desktop has been switched on the
     * interactive window station: pulse the legacy (NT 3.5+)
     * event and send the desktop-switch notification (Vista+) */
    KePulseEvent(gpDesktopSwitchEvent, EVENT_INCREMENT, FALSE);
#if (_WIN32_WINNT >= _WIN32_WINNT_VISTA)
    IntNotifyWinEvent(EVENT_SYSTEM_DESKTOPSWITCH, NULL, OBJID_WINDOW, CHILDID_SELF, 0);
#endif

    /* A desktop that has no foreground yet (switched to for the first time) gets one: its top-level window
       is activated, as on Windows (Server 2022, user32 apitest InputDesktopRouting row R0: the only window
       of a new desktop is its foreground window right after SwitchDesktop). The window's own thread
       activates it (an event posted to it); the desktop may have changed during the callbacks above. */
    if (gpdeskInputDesktop == pdesk && !gpqForeground)
        IntActivateTopWindowOfInputDesktop(pdesk);

    TRACE("SwitchDesktop gpdeskInputDesktop 0x%p\n", gpdeskInputDesktop);
    ObDereferenceObject(pdesk);

    Ret = TRUE;

Exit:
    TRACE("Leave NtUserSwitchDesktop, ret=%i\n", Ret);
    UserLeave();
    return Ret;
}

/*
 * NtUserGetThreadDesktop
 *
 * Status
 *    @implemented
 */

HDESK APIENTRY
NtUserGetThreadDesktop(DWORD dwThreadId, HDESK hConsoleDesktop)
{
    HDESK hDesk;
    NTSTATUS Status;
    PTHREADINFO pti;
    PEPROCESS Process;
    PDESKTOP DesktopObject;
    OBJECT_HANDLE_INFORMATION HandleInformation;

    UserEnterExclusive();
    TRACE("Enter NtUserGetThreadDesktop\n");

    if (!dwThreadId)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        hDesk = NULL;
        goto Quit;
    }

    /* Validate the Win32 thread and retrieve its information */
    pti = IntTID2PTI(UlongToHandle(dwThreadId));
    if (pti)
    {
        /* Get the desktop handle of the thread */
        hDesk = pti->hdesk;
        Process = pti->ppi->peProcess;
    }
    else if (hConsoleDesktop)
    {
        /*
         * The thread may belong to a console, so attempt to use the provided
         * console desktop handle as a fallback. Otherwise this means that the
         * thread is either not Win32 or invalid.
         */
        hDesk = hConsoleDesktop;
        Process = gpepCSRSS;
    }
    else
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        hDesk = NULL;
        goto Quit;
    }

    if (!hDesk)
    {
        ERR("Desktop information of thread 0x%x broken!?\n", dwThreadId);
        goto Quit;
    }

    if (Process == PsGetCurrentProcess())
    {
        /*
         * Just return the handle, since we queried the desktop handle
         * of a thread running in the same context.
         */
        goto Quit;
    }

    /*
     * We could just use the cached rpdesk instead of looking up the handle,
     * but it may actually be safer to validate the desktop and get a temporary
     * reference to it so that it does not disappear under us (e.g. when the
     * desktop is being destroyed) during the operation.
     */
    /*
     * Switch into the context of the thread we are trying to get
     * the desktop from, so we can use the handle.
     */
    KeAttachProcess(&Process->Pcb);
    Status = ObReferenceObjectByHandle(hDesk,
                                       0,
                                       ExDesktopObjectType,
                                       UserMode,
                                       (PVOID*)&DesktopObject,
                                       &HandleInformation);
    KeDetachProcess();

    if (NT_SUCCESS(Status))
    {
        /*
         * Lookup our handle table if we can find a handle to the desktop object.
         * If not, create one.
         * QUESTION: Do we really need to create a handle in case it doesn't exist??
         */
        hDesk = IntGetDesktopObjectHandle(DesktopObject, 0);

        /* All done, we got a valid handle to the desktop */
        ObDereferenceObject(DesktopObject);
    }
    else
    {
        /* The handle could not be found, there is nothing to get... */
        hDesk = NULL;
    }

    if (!hDesk)
    {
        ERR("Could not retrieve or access desktop for thread 0x%x\n", dwThreadId);
        EngSetLastError(ERROR_ACCESS_DENIED);
    }

Quit:
    TRACE("Leave NtUserGetThreadDesktop, hDesk = 0x%p\n", hDesk);
    UserLeave();
    return hDesk;
}

static NTSTATUS
IntUnmapDesktopView(IN PDESKTOP pdesk, IN PEPROCESS Process, IN PPROCESSINFO ppi)
{
    PW32HEAP_USER_MAPPING HeapMapping, *PrevLink;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("IntUnmapDesktopView called for desktop object %p\n", pdesk);

    /* A process without process info has no views */
    if (ppi == NULL)
        return STATUS_SUCCESS;

    /*
     * Unmap if we're the last thread using the desktop.
     * Start the search at the next mapping: skip the first entry
     * as it must be the global user heap mapping.
     */
    PrevLink = &ppi->HeapMappings.Next;
    HeapMapping = *PrevLink;
    while (HeapMapping != NULL)
    {
        if (HeapMapping->KernelMapping == (PVOID)pdesk->pheapDesktop)
        {
            if (--HeapMapping->Count == 0)
            {
                *PrevLink = HeapMapping->Next;

                TRACE("ppi 0x%p unmapped heap of desktop 0x%p\n", ppi, pdesk);
                /*
                 * Another process than the current one is a process that is going away
                 * (see IntFreeProcessDesktopViews): its address space is not touched
                 */
                if (Process == PsGetCurrentProcess())
                {
                    Status = MmUnmapViewOfSection(Process,
                                                  HeapMapping->UserMapping);
                }

                ObDereferenceObject(pdesk);

                UserHeapFree(HeapMapping);
                break;
            }
        }

        PrevLink = &HeapMapping->Next;
        HeapMapping = HeapMapping->Next;
    }

    return Status;
}

static NTSTATUS
IntMapDesktopView(IN PDESKTOP pdesk, IN PEPROCESS Process, IN PPROCESSINFO ppi)
{
    PW32HEAP_USER_MAPPING HeapMapping, *PrevLink;
    PVOID UserBase = NULL;
    SIZE_T ViewSize = 0;
    LARGE_INTEGER Offset;
    NTSTATUS Status;

    TRACE("IntMapDesktopView called for desktop object 0x%p\n", pdesk);

    /* A process without process info has no views and gets none */
    if (ppi == NULL)
        return STATUS_SUCCESS;

    /*
     * Find out if another thread already mapped the desktop heap.
     * Start the search at the next mapping: skip the first entry
     * as it must be the global user heap mapping.
     */
    PrevLink = &ppi->HeapMappings.Next;
    HeapMapping = *PrevLink;
    while (HeapMapping != NULL)
    {
        if (HeapMapping->KernelMapping == (PVOID)pdesk->pheapDesktop)
        {
            HeapMapping->Count++;
            return STATUS_SUCCESS;
        }

        PrevLink = &HeapMapping->Next;
        HeapMapping = HeapMapping->Next;
    }

    /* We're the first, map the heap */
    Offset.QuadPart = 0;
    Status = MmMapViewOfSection(pdesk->hsectionDesktop,
                                Process,
                                &UserBase,
                                Win32kUserViewZeroBits(Process),
                                0,
                                &Offset,
                                &ViewSize,
                                ViewUnmap,
                                SEC_NO_CHANGE,
                                PAGE_READONLY);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to map desktop\n");
        return Status;
    }

    TRACE("ppi 0x%p mapped heap of desktop 0x%p\n", ppi, pdesk);

    /* Add the mapping */
    HeapMapping = UserHeapAlloc(sizeof(*HeapMapping));
    if (HeapMapping == NULL)
    {
        MmUnmapViewOfSection(Process, UserBase);
        ERR("UserHeapAlloc() failed!\n");
        return STATUS_NO_MEMORY;
    }

    HeapMapping->Next = NULL;
    HeapMapping->KernelMapping = (PVOID)pdesk->pheapDesktop;
    HeapMapping->UserMapping = UserBase;
    HeapMapping->Limit = ViewSize;
    HeapMapping->Count = 1;
    HeapMapping->pdesk = pdesk;
    *PrevLink = HeapMapping;

    ObReferenceObject(pdesk);

    return STATUS_SUCCESS;
}

/*
 * Drops the desktop heap views a terminating process still has.
 * Every open desktop handle counts as a use of the view (IntDesktopObjectOpen).
 * The handles a process did not close are closed by the object manager after
 * the process callout, when the PROCESSINFO is gone and IntDesktopObjectClose
 * cannot find the view any more: without this, the reference each view holds
 * on its desktop would keep the desktop, its heap and its window station alive
 * forever (a sandbox broker exiting with its alternate desktop open).
 */
VOID
IntFreeProcessDesktopViews(
    _In_ PEPROCESS Process,
    _In_ PPROCESSINFO ppi)
{
    PW32HEAP_USER_MAPPING HeapMapping, Next;

    /* Skip the first entry: it is the global user heap mapping */
    HeapMapping = ppi->HeapMappings.Next;
    ppi->HeapMappings.Next = NULL;

    while (HeapMapping != NULL)
    {
        Next = HeapMapping->Next;

        TRACE("ppi 0x%p releases heap view of desktop 0x%p, %lu uses left\n",
              ppi, HeapMapping->pdesk, HeapMapping->Count);

        if (Process == PsGetCurrentProcess())
            MmUnmapViewOfSection(Process, HeapMapping->UserMapping);

        ObDereferenceObject(HeapMapping->pdesk);
        UserHeapFree(HeapMapping);

        HeapMapping = Next;
    }
}

BOOL
IntSetThreadDesktop(IN HDESK hDesktop,
                    IN BOOL FreeOnFailure)
{
    PDESKTOP pdesk = NULL, pdeskOld;
    PTHREADINFO pti;
    NTSTATUS Status;
    PCLIENTTHREADINFO pctiOld, pctiNew = NULL;
    PCLIENTINFO pci;
    LONG cThreadsBefore = -1;
    ULONG_PTR ulClientDelta;

    ASSERT(NtCurrentTeb());

    TRACE("IntSetThreadDesktop hDesktop:0x%p, FOF:%i\n",hDesktop, FreeOnFailure);

    pti = PsGetCurrentThreadWin32Thread();
    pci = pti->pClientInfo;

    /* If the caller gave us a desktop, ensure it is valid */
    if (hDesktop != NULL)
    {
        /* Validate the new desktop. */
        Status = IntValidateDesktopHandle(hDesktop, UserMode, 0, &pdesk);
        if (!NT_SUCCESS(Status))
        {
            ERR("Validation of desktop handle 0x%p failed\n", hDesktop);
            return FALSE;
        }

        if (pti->rpdesk == pdesk)
        {
            /* The thread stays on its desktop, but the handle it is given is the one it has from
               now on: its access is what hooks check (DESKTOP_HOOKCONTROL) */
            Status = IntSetThreadDesktopHandle(pti, hDesktop);
            ObDereferenceObject(pdesk);
            if (!NT_SUCCESS(Status))
            {
                SetLastNtError(Status);
                return FALSE;
            }
            return TRUE;
        }
    }

    /* Make sure that we don't own any window in the current desktop */
    if (!IsListEmpty(&pti->WindowListHead))
    {
        if (pdesk)
            ObDereferenceObject(pdesk);
        ERR("Attempted to change thread desktop although the thread has windows!\n");
        EngSetLastError(ERROR_BUSY);
        return FALSE;
    }

    /* A queue shared with other threads (AttachThreadInput) must not serve two desktops: the foreground
       queue of one desktop would route the keys to a thread of another. The thread leaves its attachments
       and takes its own queue with it, as on Windows (Server 2022, row W-T1: SetThreadDesktop of an attached
       thread returns TRUE, and AttachThreadInput(FALSE) afterwards fails: the attachment is gone) */
    if (pdesk && pti->rpdesk && pti->rpdesk != pdesk &&
        pti->MessageQueue && pti->MessageQueue->cThreads > 1)
    {
        IsRemoveAttachThread(pti);
        if (pti->MessageQueue && pti->MessageQueue->cThreads > 1)
        {
            /* Still shared through attachments between other threads of the queue */
            ObDereferenceObject(pdesk);
            ERR("Attempted to change thread desktop although the thread shares its input queue!\n");
            EngSetLastError(ERROR_BUSY);
            return FALSE;
        }
    }

    /* Desktop is being re-set so clear out foreground: the queue stops being the foreground
       queue of the desktop it leaves, whichever desktop that is */
    if (pti->rpdesk != pdesk && pti->MessageQueue && pti->MessageQueue->Desktop)
    {
        // Like above, there shouldn't be any windows, hooks or anything active on this threads desktop!
        IntRemoveFocusMessageQueue(pti->MessageQueue);
    }

    /* Before doing the switch, map the new desktop heap and allocate the new pcti */
    if (pdesk != NULL)
    {
        Status = IntMapDesktopView(pdesk, PsGetCurrentProcess(), pti->ppi);
        if (!NT_SUCCESS(Status))
        {
            ERR("Failed to map desktop heap!\n");
            ObDereferenceObject(pdesk);
            SetLastNtError(Status);
            return FALSE;
        }

        pctiNew = DesktopHeapAlloc(pdesk, sizeof(CLIENTTHREADINFO));
        if (pctiNew == NULL)
        {
            ERR("Failed to allocate new pcti\n");
            IntUnmapDesktopView(pdesk, PsGetCurrentProcess(), pti->ppi);
            ObDereferenceObject(pdesk);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        /* The handle cannot be closed from now on (IntDesktopOkToClose) */
        cThreadsBefore = IntThreadDesktopHandleThreads(pti->ppi, hDesktop);
        Status = IntAddThreadDesktopHandle(pti->ppi, hDesktop);
        if (!NT_SUCCESS(Status))
        {
            DesktopHeapFree(pdesk, pctiNew);
            IntUnmapDesktopView(pdesk, PsGetCurrentProcess(), pti->ppi);
            ObDereferenceObject(pdesk);
            SetLastNtError(Status);
            return FALSE;
        }
    }

    /*
     * Processes, in particular Winlogon.exe, that manage window stations
     * (especially the interactive WinSta0 window station) and desktops,
     * may not be able to connect at startup to a window station and have
     * an associated desktop as well, if none exists on the system already.
     * Because creating a new window station does not affect the window station
     * associated to the process, and because neither by associating a window
     * station to the process nor creating a new desktop on it does associate
     * a startup desktop to that process, the process has to actually assigns
     * one of its threads to a desktop so that it gets automatically an assigned
     * startup desktop.
     *
     * This is what actually happens for Winlogon.exe, which is started without
     * any window station and desktop. By creating the first (and therefore
     * interactive) WinSta0 window station, then assigning WinSta0 to itself
     * and creating the Default desktop on it, and then assigning this desktop
     * to its main thread, Winlogon.exe basically does the similar steps that
     * would have been done automatically at its startup if there were already
     * an existing WinSta0 window station and Default desktop.
     *
     * Of course all this must not be done if we are a SYSTEM or CSRSS thread.
     */
    // if (pti->ppi->peProcess != gpepCSRSS)
    if (!(pti->TIF_flags & (TIF_SYSTEMTHREAD | TIF_CSRSSTHREAD)) &&
        pti->ppi->rpdeskStartup == NULL && hDesktop != NULL)
    {
        ERR("The process 0x%p '%s' didn't have an assigned startup desktop before, assigning it now!\n",
            pti->ppi->peProcess, pti->ppi->peProcess->ImageFileName);

        pti->ppi->hdeskStartup = hDesktop;
        pti->ppi->rpdeskStartup = pdesk;
    }

    /* free all classes or move them to the shared heap */
    if (pti->rpdesk != NULL)
    {
        if (!IntCheckProcessDesktopClasses(pti->rpdesk, FreeOnFailure))
        {
            ERR("Failed to move process classes to shared heap!\n");
            if (pdesk)
            {
                /* Back to the record as it was: an entry kept with no threads stays kept */
                IntRemoveThreadDesktopHandle(pti->ppi, hDesktop, cThreadsBefore == 0);
                DesktopHeapFree(pdesk, pctiNew);
                IntUnmapDesktopView(pdesk, PsGetCurrentProcess(), pti->ppi);
                ObDereferenceObject(pdesk);
            }
            return FALSE;
        }
    }

    pdeskOld = pti->rpdesk;
    if (pti->pcti != &pti->cti)
        pctiOld = pti->pcti;
    else
        pctiOld = NULL;

    /* The handle the thread leaves can be closed again; at thread exit only through CloseDesktop */
    if (pti->hdesk != NULL)
        IntRemoveThreadDesktopHandle(pti->ppi, pti->hdesk, (pti->TIF_flags & TIF_INCLEANUP) != 0);

    /* do the switch */
    if (pdesk != NULL)
    {
        pti->rpdesk = pdesk;
        pti->hdesk = hDesktop;
        pti->pDeskInfo = pti->rpdesk->pDeskInfo;
        pti->pcti = pctiNew;

        /* The client information tells the thread where to look; the kernel keeps its own pointers */
        ulClientDelta = DesktopHeapGetUserDelta();
        CLIENT_ACCESS(pci->ulClientDelta = ulClientDelta;
                      pci->pDeskInfo = (PVOID)((ULONG_PTR)pti->pDeskInfo - ulClientDelta);
                      pci->pClientThreadInfo = (PVOID)((ULONG_PTR)pti->pcti - ulClientDelta));

        /* initialize the new pcti */
        if (pctiOld != NULL)
        {
            RtlCopyMemory(pctiNew, pctiOld, sizeof(CLIENTTHREADINFO));
        }
        else
        {
            /* keep timeLastRead and the wake state set at thread init */
            RtlCopyMemory(pctiNew, &pti->cti, sizeof(CLIENTTHREADINFO));
            CLIENT_ACCESS(pci->fsHooks = pti->fsHooks;
                          pci->dwTIFlags = pti->TIF_flags);
        }

        /* The queue took the key state of the keyboard when it was made: on a desktop without
           the input it must not show what is held down on the one that has it */
        if (pti->MessageQueue && pti->MessageQueue->cThreads <= 1 && pdesk != gpdeskInputDesktop)
            UserCopyAsyncKeyState(pti->MessageQueue->afKeyState, FALSE);
    }
    else
    {
        pti->rpdesk = NULL;
        pti->hdesk = NULL;
        pti->pDeskInfo = NULL;
        pti->pcti = &pti->cti; // Always point inside so there will be no crash when posting or sending msg's!
        CLIENT_ACCESS(pci->ulClientDelta = 0;
                      pci->pDeskInfo = NULL;
                      pci->pClientThreadInfo = NULL);
    }

    /* clean up the old desktop */
    if (pdeskOld != NULL)
    {
        RemoveEntryList(&pti->PtiLink);
        if (pctiOld) DesktopHeapFree(pdeskOld, pctiOld);
        IntUnmapDesktopView(pdeskOld, PsGetCurrentProcess(), pti->ppi);
        ObDereferenceObject(pdeskOld);
    }

    if (pdesk)
    {
        InsertTailList(&pdesk->PtiList, &pti->PtiLink);
    }

    TRACE("IntSetThreadDesktop: pti 0x%p ppi 0x%p switched from object 0x%p to 0x%p\n", pti, pti->ppi, pdeskOld, pdesk);

    return TRUE;
}

/*
 * NtUserSetThreadDesktop
 *
 * Status
 *    @implemented
 */

BOOL APIENTRY
NtUserSetThreadDesktop(HDESK hDesktop)
{
    BOOL ret = FALSE;

    UserEnterExclusive();

    // FIXME: IntSetThreadDesktop validates the desktop handle, it should happen
    // here too and set the NT error level. Q. Is it necessary to have the validation
    // in IntSetThreadDesktop? Is it needed there too?
    if (hDesktop || (!hDesktop && PsGetCurrentProcess() == gpepCSRSS))
        ret = IntSetThreadDesktop(hDesktop, FALSE);

    UserLeave();

    return ret;
}

/*
 * The desktop that STARTUPINFO.lpDesktop names is opened by the new process when it first connects to USER, some
 * time after CreateProcess has returned. A desktop is deleted when its last handle is closed, so a parent that
 * closes its own handle right after CreateProcess took the desktop away from the child. On Windows the child has
 * its desktop before CreateProcess returns. Here the process creation (csrss, NtUserNotifyProcessCreate) opens a
 * kernel handle to the named desktop, only to keep it, and only if the creator holds that desktop open itself: the
 * child still opens (and is checked for) its desktop itself as before, then IntReleaseStartupDesktopPin gives the
 * pin back. A process that never connects to USER gives it back when it ends.
 */
typedef struct _DESKTOP_PIN
{
    LIST_ENTRY Entry;
    HANDLE ProcessId;
    HANDLE hDesktop;
} DESKTOP_PIN, *PDESKTOP_PIN;

#define DESKTOP_PIN_MAX_PATH    256     /* WCHARs of "WinSta\Desktop" */

static LIST_ENTRY gDesktopPins = { &gDesktopPins, &gDesktopPins };
static KSPIN_LOCK gDesktopPinLock;
static LONG gDesktopPinNotify;

VOID
IntReleaseStartupDesktopPin(_In_ HANDLE ProcessId)
{
    PLIST_ENTRY Entry, Next;
    PDESKTOP_PIN Pin;
    LIST_ENTRY Found;
    KIRQL OldIrql;

    InitializeListHead(&Found);

    /* Every pin of the process (a second notification for the same process id adds another) */
    KeAcquireSpinLock(&gDesktopPinLock, &OldIrql);
    for (Entry = gDesktopPins.Flink; Entry != &gDesktopPins; Entry = Next)
    {
        PDESKTOP_PIN Item = CONTAINING_RECORD(Entry, DESKTOP_PIN, Entry);

        Next = Entry->Flink;
        if (Item->ProcessId == ProcessId)
        {
            RemoveEntryList(&Item->Entry);
            InsertTailList(&Found, &Item->Entry);
        }
    }
    KeReleaseSpinLock(&gDesktopPinLock, OldIrql);

    while (!IsListEmpty(&Found))
    {
        Pin = CONTAINING_RECORD(RemoveHeadList(&Found), DESKTOP_PIN, Entry);
        ObCloseHandle(Pin->hDesktop, KernelMode);
        ExFreePoolWithTag(Pin, USERTAG_DESKTOPPIN);
    }
}

static VOID
NTAPI
IntDesktopPinProcessNotify(
    _In_ HANDLE ParentId,
    _In_ HANDLE ProcessId,
    _In_ BOOLEAN Create)
{
    UNREFERENCED_PARAMETER(ParentId);

    if (!Create)
        IntReleaseStartupDesktopPin(ProcessId);
}

/* Called with the USER lock, by csrss while it creates the process (NtUserNotifyProcessCreate) */
VOID
IntPinStartupDesktop(_In_ PEPROCESS Process)
{
    WCHAR Path[DESKTOP_PIN_MAX_PATH + 1];
    PWSTR Desktop = NULL;
    SIZE_T Length = 0;
    KAPC_STATE ApcState;
    PRTL_USER_PROCESS_PARAMETERS Params;
    UNICODE_STRING WinStaName, DesktopName, FullName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE hWinSta = NULL, hDesktop = NULL;
    PVOID DesktopObject;
    BOOLEAN Held;
    PDESKTOP_PIN Pin;
    PWSTR Separator;
    KIRQL OldIrql;
    NTSTATUS Status;
    WCHAR WinStaPath[MAX_PATH];

    ASSERT(UserIsEnteredExclusive());

    if (!Process->Peb)
        return;

    /* The parameters are the new process's own memory, written by its parent: nothing in them is trusted */
    KeStackAttachProcess(&Process->Pcb, &ApcState);
    _SEH2_TRY
    {
        Params = Process->Peb->ProcessParameters;
        if (Params)
        {
            ProbeForRead(Params, sizeof(*Params), sizeof(UCHAR));
            Length = Params->DesktopInfo.Length / sizeof(WCHAR);
            Desktop = Params->DesktopInfo.Buffer;
            /* Not normalized yet: an offset from the parameters */
            if (!(Params->Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED))
                Desktop = (PWSTR)((PUCHAR)Params + (ULONG_PTR)Desktop);
            if (Length > 1 && Length <= DESKTOP_PIN_MAX_PATH)
            {
                ProbeForRead(Desktop, Length * sizeof(WCHAR), sizeof(WCHAR));
                RtlCopyMemory(Path, Desktop, Length * sizeof(WCHAR));
            }
            else
            {
                Length = 0;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Length = 0;
    }
    _SEH2_END;
    KeUnstackDetachProcess(&ApcState);

    if (Length == 0)
        return;
    Path[Length] = UNICODE_NULL;

    /* "WinSta\Desktop", or "Desktop" on the interactive window station */
    Separator = wcschr(Path, OBJ_NAME_PATH_SEPARATOR);
    if (Separator)
    {
        RtlInitEmptyUnicodeString(&WinStaName, Path, (USHORT)((Separator - Path) * sizeof(WCHAR)));
        WinStaName.Length = WinStaName.MaximumLength;
        RtlInitUnicodeString(&DesktopName, Separator + 1);
    }
    else
    {
        RtlInitUnicodeString(&WinStaName, L"WinSta0");
        RtlInitUnicodeString(&DesktopName, Path);
    }
    if (WinStaName.Length == 0 || DesktopName.Length == 0 ||
        gustrWindowStationsDir.Length + sizeof(OBJ_NAME_PATH_SEPARATOR) + WinStaName.Length >= sizeof(WinStaPath))
        return;

    RtlInitEmptyUnicodeString(&FullName, WinStaPath, sizeof(WinStaPath));
    RtlCopyUnicodeString(&FullName, &gustrWindowStationsDir);
    RtlAppendUnicodeToString(&FullName, L"\\");
    RtlAppendUnicodeStringToString(&FullName, &WinStaName);

    InitializeObjectAttributes(&ObjectAttributes, &FullName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ObOpenObjectByName(&ObjectAttributes, ExWindowStationObjectType, KernelMode, NULL, MAXIMUM_ALLOWED, NULL,
                                &hWinSta);
    if (!NT_SUCCESS(Status))
        return;

    InitializeObjectAttributes(&ObjectAttributes, &DesktopName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, hWinSta, NULL);
    Status = ObOpenObjectByName(&ObjectAttributes, ExDesktopObjectType, KernelMode, NULL, MAXIMUM_ALLOWED, NULL,
                                &hDesktop);
    ObCloseHandle(hWinSta, KernelMode);
    if (!NT_SUCCESS(Status))
        return;

    /* This must not let a process keep alive a desktop it could not keep alive itself: only a desktop that the
       creator (the parent of the new process) holds open, as its own startup desktop or by a handle, is pinned */
    Held = FALSE;
    if (NT_SUCCESS(ObReferenceObjectByHandle(hDesktop, 0, ExDesktopObjectType, KernelMode, &DesktopObject, NULL)))
    {
        PEPROCESS Parent;
        HANDLE hInParent;

        if (NT_SUCCESS(PsLookupProcessByProcessId(Process->InheritedFromUniqueProcessId, &Parent)))
        {
            PPROCESSINFO ppiParent = PsGetProcessWin32Process(Parent);

            /* The process id may have been reused: the real parent is older than the new process */
            if (PsGetProcessCreateTimeQuadPart(Parent) > PsGetProcessCreateTimeQuadPart(Process))
                Held = FALSE;
            else if (ppiParent && ppiParent->rpdeskStartup == DesktopObject)
                Held = TRUE;
            else
                Held = ObFindHandleForObject(Parent, DesktopObject, ExDesktopObjectType, NULL, &hInParent);
            ObDereferenceObject(Parent);
        }
        ObDereferenceObject(DesktopObject);
    }
    if (!Held)
    {
        ObCloseHandle(hDesktop, KernelMode);
        return;
    }

    Pin = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Pin), USERTAG_DESKTOPPIN);
    if (!Pin)
    {
        ObCloseHandle(hDesktop, KernelMode);
        return;
    }
    Pin->ProcessId = PsGetProcessId(Process);
    Pin->hDesktop = hDesktop;

    /* A process that ends before it connects gives its pin back */
    if (InterlockedCompareExchange(&gDesktopPinNotify, 1, 0) == 0)
    {
        if (!NT_SUCCESS(PsSetCreateProcessNotifyRoutine(IntDesktopPinProcessNotify, FALSE)))
            InterlockedExchange(&gDesktopPinNotify, 0);
    }

    KeAcquireSpinLock(&gDesktopPinLock, &OldIrql);
    InsertTailList(&gDesktopPins, &Pin->Entry);
    KeReleaseSpinLock(&gDesktopPinLock, OldIrql);

    /* A process that ended between the lookup and the insert has had its notification already: nobody else
       gives this pin back. The exit flag is set before the notification runs, so either the notification finds
       the pin or this finds the flag. */
    if (PsGetProcessExitProcessCalled(Process))
        IntReleaseStartupDesktopPin(PsGetProcessId(Process));
}

/* EOF */

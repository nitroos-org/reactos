/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Driver entry and initialization of win32k
 * FILE:             win32ss/user/ntuser/main.c
 * PROGRAMER:
 */

#include <win32k.h>
#include <napi.h>
#include <winbase_undoc.h>

#define NDEBUG
#include <debug.h>
#include <kdros.h>

HANDLE hModuleWin;

NTSTATUS ExitProcessCallback(PEPROCESS Process);
NTSTATUS NTAPI ExitThreadCallback(PETHREAD Thread);

// TODO: Should be moved to some GDI header
NTSTATUS GdiProcessCreate(PEPROCESS Process);
NTSTATUS GdiProcessDestroy(PEPROCESS Process);
NTSTATUS GdiThreadCreate(PETHREAD Thread);
NTSTATUS GdiThreadDestroy(PETHREAD Thread);

PSERVERINFO gpsi = NULL; // Global User Server Information.

PPROCESSINFO ppiScrnSaver;
PPROCESSINFO gppiList = NULL;

extern ULONG_PTR Win32kSSDT[];
extern UCHAR Win32kSSPT[];
extern ULONG Win32kNumberOfSysCalls;

#if DBG
void
NTAPI
DbgPreServiceHook(ULONG ulSyscallId, PULONG_PTR pulArguments)
{
    GdiDbgPreServiceHook(ulSyscallId, pulArguments);
    UserDbgPreServiceHook(ulSyscallId, pulArguments);
}

ULONG_PTR
NTAPI
DbgPostServiceHook(ULONG ulSyscallId, ULONG_PTR ulResult)
{
    ulResult = GdiDbgPostServiceHook(ulSyscallId, ulResult);
    ulResult = UserDbgPostServiceHook(ulSyscallId, ulResult);
    return ulResult;
}
#endif


NTSTATUS
AllocW32Process(IN  PEPROCESS Process,
                OUT PPROCESSINFO* W32Process)
{
    PPROCESSINFO ppiCurrent;
    NTSTATUS Status;

    TRACE_CH(UserProcess, "In AllocW32Process(0x%p)\n", Process);

    /* Check that we were not called with an already existing Win32 process info */
    ppiCurrent = PsGetProcessWin32Process(Process);
    if (ppiCurrent) return STATUS_SUCCESS;

    /* Allocate a new Win32 process info */
    ppiCurrent = ExAllocatePoolWithTag(NonPagedPool,
                                       sizeof(*ppiCurrent),
                                       USERTAG_PROCESSINFO);
    if (ppiCurrent == NULL)
    {
        ERR_CH(UserProcess, "Failed to allocate ppi for PID:0x%lx\n",
               HandleToUlong(Process->UniqueProcessId));
        return STATUS_NO_MEMORY;
    }

    TRACE_CH(UserProcess, "Allocated ppi 0x%p for PID:0x%lx\n",
             ppiCurrent, HandleToUlong(Process->UniqueProcessId));

    RtlZeroMemory(ppiCurrent, sizeof(*ppiCurrent));

    /* Fails once the process is terminating; its thread can still get here */
    Status = PsSetProcessWin32Process(Process, ppiCurrent, NULL);
    if (!NT_SUCCESS(Status))
    {
        TRACE_CH(UserProcess, "Cannot set ppi for PID:0x%lx, Status 0x%08lx\n",
                 HandleToUlong(Process->UniqueProcessId), Status);
        ExFreePoolWithTag(ppiCurrent, USERTAG_PROCESSINFO);
        return Status;
    }
    IntReferenceProcessInfo(ppiCurrent);

    *W32Process = ppiCurrent;
    return STATUS_SUCCESS;
}

/*
 * Called from IntDereferenceProcessInfo
 */
VOID
UserDeleteW32Process(
    _Pre_notnull_ __drv_freesMem(Mem) PPROCESSINFO ppiCurrent)
{
    if (ppiCurrent->InputIdleEvent)
    {
        /* Free the allocated memory */
        ExFreePoolWithTag(ppiCurrent->InputIdleEvent, USERTAG_EVENT);
    }

    /* This also waits for a close callout still reading the record */
    IntFreeThreadDesktopHandles(ppiCurrent);

    /* Close the startup desktop */
    if (ppiCurrent->rpdeskStartup)
        ObDereferenceObject(ppiCurrent->rpdeskStartup);

#if DBG
    if (DBG_IS_CHANNEL_ENABLED(ppiCurrent, DbgChUserObj, WARN_LEVEL))
    {
        TRACE_PPI(ppiCurrent, UserObj, "Dumping user handles now that process info %p is gets freed.\n", ppiCurrent);
        DbgUserDumpHandleTable();
    }
#endif

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (ppiCurrent->pClientPfn)
        ExFreePoolWithTag(ppiCurrent->pClientPfn, USERTAG_CLIENTPFN);
#endif

    /* Free the PROCESSINFO */
    ExFreePoolWithTag(ppiCurrent, USERTAG_PROCESSINFO);
}

/*
 * Processes that csrss announced while creating them (NtUserNotifyProcessCreate), with whether the image is a GUI
 * one, and that have not reached the win32k process callout yet. Right after CreateProcess the new process has no
 * PROCESSINFO: NtUserWaitForInputIdle waits for a GUI image to connect instead of failing, and answers a console
 * image as Windows 10 does (measured). When the process callout runs (InitProcessCallback) the entry goes and a console
 * image's PROCESSINFO is marked W32PF_CONSOLEAPPLICATION. An entry holds a reference on the process; the entry of a
 * process that exited without ever calling win32k is kept for USER_STARTING_PROCESS_KEEP_EXITED after a prune first
 * sees the exit (a GUI image that exited that way is answered as idle), then goes at the next add or lookup. All of it
 * under the exclusive USER lock.
 */
typedef struct _USER_STARTING_PROCESS
{
    LIST_ENTRY ListEntry;
    PEPROCESS Process;
    BOOLEAN IsGui;
    ULONGLONG ExitSeen;     /* KeQueryInterruptTime when a prune first saw the process exited, 0 before */
} USER_STARTING_PROCESS, *PUSER_STARTING_PROCESS;

/* How long the entry of a process that exited without connecting is kept: a WaitForInputIdle on it right after
   CreateProcess still finds it (100 ns units) */
#define USER_STARTING_PROCESS_KEEP_EXITED (5ULL * 10000000)

#define USER_STARTING_PROCESS_MAX 1024

static LIST_ENTRY gUserStartingProcesses = { &gUserStartingProcesses, &gUserStartingProcesses };
static ULONG gUserStartingProcessCount;

static VOID
UserFreeStartingProcess(PUSER_STARTING_PROCESS Entry)
{
    RemoveEntryList(&Entry->ListEntry);
    gUserStartingProcessCount--;
    ObDereferenceObject(Entry->Process);
    ExFreePoolWithTag(Entry, USERTAG_PROCESSINFO);
}

/* Forgets the entries of processes that exited (or are exiting) without connecting, a while after their exit */
static VOID
UserPruneStartingProcesses(VOID)
{
    PLIST_ENTRY Current = gUserStartingProcesses.Flink;
    ULONGLONG Now = KeQueryInterruptTime();

    while (Current != &gUserStartingProcesses)
    {
        PUSER_STARTING_PROCESS Entry = CONTAINING_RECORD(Current, USER_STARTING_PROCESS, ListEntry);
        Current = Current->Flink;
        if (!PsGetProcessExitProcessCalled(Entry->Process))
            continue;
        if (!Entry->ExitSeen)
            Entry->ExitSeen = Now;
        else if (Now - Entry->ExitSeen > USER_STARTING_PROCESS_KEEP_EXITED)
            UserFreeStartingProcess(Entry);
    }
}

static PUSER_STARTING_PROCESS
UserFindStartingProcess(PEPROCESS Process)
{
    PLIST_ENTRY Current;

    for (Current = gUserStartingProcesses.Flink; Current != &gUserStartingProcesses; Current = Current->Flink)
    {
        PUSER_STARTING_PROCESS Entry = CONTAINING_RECORD(Current, USER_STARTING_PROCESS, ListEntry);
        if (Entry->Process == Process)
            return Entry;
    }
    return NULL;
}

/* csrss creates PROCESS, a GUI image or not (NtUserNotifyProcessCreate) */
VOID
UserAddStartingProcess(PEPROCESS Process, BOOLEAN IsGui)
{
    PUSER_STARTING_PROCESS Entry;

    UserPruneStartingProcesses();
    if (PsGetProcessWin32Process(Process) || UserFindStartingProcess(Process) ||
        gUserStartingProcessCount >= USER_STARTING_PROCESS_MAX)
        return;
    Entry = ExAllocatePoolWithTag(PagedPool, sizeof(*Entry), USERTAG_PROCESSINFO);
    if (!Entry)
        return;
    ObReferenceObject(Process);
    Entry->Process = Process;
    Entry->IsGui = IsGui;
    Entry->ExitSeen = 0;
    InsertTailList(&gUserStartingProcesses, &Entry->ListEntry);
    gUserStartingProcessCount++;
}

/* Takes the entry of PROCESS away; TRUE if there was one, and then whether it is a GUI image */
BOOLEAN
UserTakeStartingProcess(PEPROCESS Process, PBOOLEAN IsGui)
{
    PUSER_STARTING_PROCESS Entry = UserFindStartingProcess(Process);

    if (!Entry)
        return FALSE;
    *IsGui = Entry->IsGui;
    UserFreeStartingProcess(Entry);
    return TRUE;
}

/* PROCESS was announced by csrss, has not reached the process callout and has not exited; then whether it is GUI */
BOOLEAN
UserGetStartingProcess(PEPROCESS Process, PBOOLEAN IsGui)
{
    PUSER_STARTING_PROCESS Entry = UserFindStartingProcess(Process);
    BOOLEAN Found = FALSE;

    if (Entry)
    {
        *IsGui = Entry->IsGui;
        Found = TRUE;
    }
    UserPruneStartingProcesses();
    return Found;
}

/* The startup fields of the process parameters of the current process. The parameters are memory of the process,
   written by its parent and by the process itself: they are probed and copied once, here, and only the copy is used. */
typedef struct _USER_STARTUP_COPY
{
    ULONG WindowFlags;
    ULONG StartingX;
    ULONG StartingY;
    ULONG CountX;
    ULONG CountY;
    ULONG ShowWindowFlags;
    HANDLE StandardInput;
    HANDLE StandardOutput;
    UNICODE_STRING DesktopInfo;
} USER_STARTUP_COPY;

/* Teb and Peb are addresses in the current process (Teb is NULL when the Peb is given alone): the block of the
   process, the process parameters and their fields are all read inside the exception frame */
static VOID
UserCaptureStartupParameters(
    _In_opt_ PTEB Teb,
    _In_opt_ PPEB Peb,
    _Out_ USER_STARTUP_COPY *Copy)
{
    RtlZeroMemory(Copy, sizeof(*Copy));

    _SEH2_TRY
    {
        PRTL_USER_PROCESS_PARAMETERS Params;

        if (Teb)
        {
            ProbeForRead(Teb, sizeof(*Teb), 1);
            Peb = Teb->ProcessEnvironmentBlock;
        }
        if (Peb)
        {
            ProbeForRead(Peb, sizeof(*Peb), 1);
            Params = Peb->ProcessParameters;
            if (Params)
            {
                ProbeForRead(Params, sizeof(*Params), 1);
                Copy->WindowFlags = Params->WindowFlags;
                Copy->StartingX = Params->StartingX;
                Copy->StartingY = Params->StartingY;
                Copy->CountX = Params->CountX;
                Copy->CountY = Params->CountY;
                Copy->ShowWindowFlags = Params->ShowWindowFlags;
                Copy->StandardInput = Params->StandardInput;
                Copy->StandardOutput = Params->StandardOutput;
                Copy->DesktopInfo = Params->DesktopInfo;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        RtlZeroMemory(Copy, sizeof(*Copy));
    }
    _SEH2_END;
}

/* The text of a string of the startup copy, as a null-terminated string of the kernel (to be freed with TAG_STRING);
   the length and the pointer are those of the copy */
static NTSTATUS
UserCopyStartupString(
    _In_ const UNICODE_STRING *Source,
    _Out_ PUNICODE_STRING Dest)
{
    NTSTATUS Status = STATUS_SUCCESS;

    RtlInitUnicodeString(Dest, NULL);

    if (Source->Length == 0 || Source->Buffer == NULL)
        return STATUS_SUCCESS;
    if (Source->Length > 0x4000)
        return STATUS_UNSUCCESSFUL;

    Dest->Buffer = ExAllocatePoolWithTag(PagedPool, Source->Length + sizeof(WCHAR), TAG_STRING);
    if (!Dest->Buffer)
        return STATUS_NO_MEMORY;

    _SEH2_TRY
    {
        ProbeForRead(Source->Buffer, Source->Length, 1);
        RtlCopyMemory(Dest->Buffer, Source->Buffer, Source->Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Dest->Buffer, TAG_STRING);
        RtlInitUnicodeString(Dest, NULL);
        return Status;
    }

    Dest->Length = Source->Length;
    Dest->MaximumLength = Source->Length + sizeof(WCHAR);
    Dest->Buffer[Dest->Length / sizeof(WCHAR)] = UNICODE_NULL;
    return STATUS_SUCCESS;
}

NTSTATUS
UserProcessCreate(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    USER_STARTUP_COPY Startup;
    ASSERT(ppiCurrent);

    InitializeListHead(&ppiCurrent->DriverObjListHead);
    ExInitializeFastMutex(&ppiCurrent->DriverObjListLock);

    {
        PKEVENT Event;

        /* Allocate memory for the event structure */
        Event = ExAllocatePoolWithTag(NonPagedPool,
                                      sizeof(*Event),
                                      USERTAG_EVENT);
        if (Event)
        {
            /* Initialize the kernel event */
            KeInitializeEvent(Event,
                              SynchronizationEvent,
                              FALSE);
        }
        else
        {
            /* Out of memory */
            DPRINT("CreateEvent() failed\n");
            KeBugCheck(0);
        }

        /* Set the event */
        ppiCurrent->InputIdleEvent = Event;
        KeInitializeEvent(ppiCurrent->InputIdleEvent, NotificationEvent, FALSE);
    }

    ppiCurrent->peProcess = Process;
    ppiCurrent->W32Pid = HandleToUlong(PsGetProcessId(Process));

    /* Setup process flags */
    ppiCurrent->W32PF_flags |= W32PF_PROCESSCONNECTED;
    /* The block of the process is memory of that process: it is read in its address space */
    if (Process == PsGetCurrentProcess())
    {
        UserCaptureStartupParameters(NULL, Process->Peb, &Startup);
    }
    else
    {
        KAPC_STATE ApcState;

        KeStackAttachProcess(&Process->Pcb, &ApcState);
        UserCaptureStartupParameters(NULL, Process->Peb, &Startup);
        KeUnstackDetachProcess(&ApcState);
    }
    if (Startup.WindowFlags & STARTF_SCREENSAVER)
    {
        ppiScrnSaver = ppiCurrent;
        ppiCurrent->W32PF_flags |= W32PF_SCREENSAVER;
    }

    // FIXME: check if this process is allowed.
    ppiCurrent->W32PF_flags |= W32PF_ALLOWFOREGROUNDACTIVATE; // Starting application will get it toggled off.

    /* The process is starting until it activates a window; its age counts from its creation */
    {
        LARGE_INTEGER Now;
        LONGLONG Age;

        KeQuerySystemTime(&Now);
        Age = (Now.QuadPart - PsGetProcessCreateTimeQuadPart(Process)) / 10000;
        if (Age < MSQ_APPSTARTING_TIMEOUT)
        {
            ppiCurrent->AppStartTick = EngGetTickCount32() - (DWORD)max(Age, 0);
            ppiCurrent->W32PF_flags |= W32PF_APPSTARTING;
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
UserProcessDestroy(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    ASSERT(ppiCurrent);

    if (ppiScrnSaver == ppiCurrent)
        ppiScrnSaver = NULL;

    IntFreeImeHotKeys();

    UserRawInputProcessDestroy(ppiCurrent);

    if (gpwlCache)
    {
        ExFreePoolWithTag(gpwlCache, USERTAG_WINDOWLIST);
        gpwlCache = NULL;
    }

    /* Destroy user objects */
    UserDestroyObjectsForOwner(gHandleTable, ppiCurrent);

    TRACE_CH(UserProcess, "Freeing ppi 0x%p\n", ppiCurrent);
#if DBG
    if (DBG_IS_CHANNEL_ENABLED(ppiCurrent, DbgChUserObj, WARN_LEVEL))
    {
        TRACE_CH(UserObj, "Dumping user handles at the end of the process %s (Info %p).\n",
            ppiCurrent->peProcess->ImageFileName, ppiCurrent);
        DbgUserDumpHandleTable();
    }
#endif

    /* Remove it from the list of GUI apps */
    co_IntGraphicsCheck(FALSE);

    /*
     * Deregister logon application automatically
     */
    if (gpidLogon == ppiCurrent->peProcess->UniqueProcessId)
        gpidLogon = 0;

    /* Close the current window station */
    UserSetProcessWindowStation(NULL);

    if (gppiInputProvider == ppiCurrent) gppiInputProvider = NULL;

    /* Every thread of the process has ended: the entries kept for their desktop
       handles would refuse the close of the startup desktop handle below */
    IntFreeThreadDesktopHandles(ppiCurrent);

    if (ppiCurrent->hdeskStartup)
    {
        ZwClose(ppiCurrent->hdeskStartup);
        ppiCurrent->hdeskStartup = NULL;
    }

    /* Desktop handles the process leaves open are closed after this callout:
       release the desktop heap views (and desktop references) they hold now */
    IntFreeProcessDesktopViews(Process, ppiCurrent);

    /* Clean up the process icon cache */
    IntCleanupCurIconCache(ppiCurrent);

    return STATUS_SUCCESS;
}

#if DBG
/* Failure injection for the win32k setup of a child process (GDI_DBG_ESCAPE_FAIL_PROCESS_SETUP), under the USER lock */
static HANDLE gDbgSetupFailParent;
static LONG gDbgSetupFailAllowed;
static ULONG gDbgSetupFailStage;
static BOOLEAN gDbgSetupFailArmed;
static BOOLEAN gDbgSetupFailFired;
static HANDLE gDbgSetupFailVictim;

INT
FASTCALL
UserDbgArmProcessSetupFailure(
    _In_reads_bytes_opt_(cjIn) PVOID pvIn,
    _In_ INT cjIn)
{
    GDI_DBG_PROCESS_SETUP_FAILURE Input;
    INT iRet;

    if (!pvIn || cjIn != sizeof(Input))
        return -1;

    _SEH2_TRY
    {
        ProbeForRead(pvIn, sizeof(Input), 1);
        Input = *(GDI_DBG_PROCESS_SETUP_FAILURE *)pvIn;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return -1);
    }
    _SEH2_END;

    if (Input.Stage > 1)
        return -1;

    UserEnterExclusive();
    /* Returns 2 when a failure was injected since the previous arming, else 1 */
    iRet = gDbgSetupFailFired ? 2 : 1;
    gDbgSetupFailFired = FALSE;
    gDbgSetupFailArmed = (Input.Allowed >= 0);
    gDbgSetupFailAllowed = Input.Allowed;
    gDbgSetupFailStage = Input.Stage;
    gDbgSetupFailParent = PsGetCurrentProcessId();
    gDbgSetupFailVictim = NULL;
    UserLeave();

    return iRet;
}

/* TRUE if the setup of this child process fails at this stage. The first child to get there is the victim: its
   setup fails every time it is tried (each call into win32k tries it again), until the injection is disarmed */
static
BOOLEAN
UserDbgFailProcessSetup(PEPROCESS Process, ULONG Stage)
{
    if (!gDbgSetupFailArmed || gDbgSetupFailStage != Stage)
        return FALSE;

    if (gDbgSetupFailVictim)
        return Process->UniqueProcessId == gDbgSetupFailVictim;

    if (Process->InheritedFromUniqueProcessId != gDbgSetupFailParent)
        return FALSE;

    if (gDbgSetupFailAllowed > 0)
    {
        gDbgSetupFailAllowed--;
        return FALSE;
    }

    gDbgSetupFailVictim = Process->UniqueProcessId;
    gDbgSetupFailFired = TRUE;
    ERR_CH(UserProcess, "Injected failure of the win32k setup of PID:0x%lx\n",
           HandleToUlong(Process->UniqueProcessId));
    return TRUE;
}
#define USER_DBG_FAIL_PROCESS_SETUP(Process, Stage) UserDbgFailProcessSetup(Process, Stage)
#else
#define USER_DBG_FAIL_PROCESS_SETUP(Process, Stage) FALSE
#endif

NTSTATUS
InitProcessCallback(PEPROCESS Process)
{
    NTSTATUS Status;
    PPROCESSINFO ppiCurrent;
    BOOLEAN bAnnounced, bGui = FALSE;
    PVOID KernelMapping = NULL, UserMapping = NULL;

    /* It is not starting any more: a waiter (NtUserWaitForInputIdle) now sees its PROCESSINFO, or none if this fails */
    bAnnounced = UserTakeStartingProcess(Process, &bGui);

    /* We might be called with an already allocated win32 process */
    ppiCurrent = PsGetProcessWin32Process(Process);
    if (ppiCurrent != NULL)
    {
        /* There is no more to do for us (this is a success code!) */
        return STATUS_ALREADY_WIN32;
    }
    // if (ppiCurrent->W32PF_flags & W32PF_PROCESSCONNECTED)
        // return STATUS_ALREADY_WIN32;

    if (USER_DBG_FAIL_PROCESS_SETUP(Process, 0))
        return STATUS_NO_MEMORY;

    /* Allocate a new Win32 process info */
    Status = AllocW32Process(Process, &ppiCurrent);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserProcess, "Failed to allocate ppi for PID:0x%lx, Status 0x%08lx\n",
               HandleToUlong(Process->UniqueProcessId), Status);
        return Status;
    }

#if DBG
    DbgInitDebugChannels();
#endif

    /* Map the global user heap into the process */
    Status = MapGlobalUserHeap(Process, &KernelMapping, &UserMapping);
    if (!NT_SUCCESS(Status))
    {
        TRACE_CH(UserProcess, "Failed to map the global heap! 0x%x\n", Status);
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (Win32kUserViewZeroBits(Process))
            goto error_uninitialized;
#endif
        goto error;
    }

    TRACE_CH(UserProcess, "InitProcessCallback -- We have KernelMapping 0x%p and UserMapping 0x%p with delta = 0x%x\n",
           KernelMapping, UserMapping, (ULONG_PTR)KernelMapping - (ULONG_PTR)UserMapping);

    /* Initialize USER process info */
    Status = UserProcessCreate(Process);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserProcess, "UserProcessCreate failed, Status 0x%08lx\n", Status);
        goto error;
    }

    /* csrss created it from a console image */
    if (bAnnounced && !bGui)
        ppiCurrent->W32PF_flags |= W32PF_CONSOLEAPPLICATION;

    /* Initialize GDI process info */
    Status = GdiProcessCreate(Process);
    if (NT_SUCCESS(Status) && USER_DBG_FAIL_PROCESS_SETUP(Process, 1))
        Status = STATUS_NO_MEMORY;
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserProcess, "GdiProcessCreate failed, Status 0x%08lx\n", Status);
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (Win32kUserViewZeroBits(Process))
            goto error_uninitialized;
#endif
        goto error;
    }

    /* Add the process to the global list */
    ppiCurrent->ppiNext = gppiList;
    gppiList = ppiCurrent;

    /* If we belong to a job that restricts the UI, join it now. A process is
       normally assigned to its job while still suspended, i.e. before it ever
       calls into win32k, so the kernel could not hand us over back then. */
    Status = IntJobConnectProcess(ppiCurrent);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserProcess, "IntJobConnectProcess failed, Status 0x%08lx\n", Status);
        goto error;
    }

    return STATUS_SUCCESS;

error:
    ERR_CH(UserProcess, "InitProcessCallback failed! Freeing ppi 0x%p for PID:0x%lx\n",
           ppiCurrent, HandleToUlong(Process->UniqueProcessId));
    ExitProcessCallback(Process);
    return Status;

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
error_uninitialized:
    /* Low address space may be exhausted before GDI pools and gppiList are
     * initialized. ExitProcessCallback requires a fully initialized process. */
    if (ppiCurrent->HeapMappings.KernelMapping != NULL)
        UnmapGlobalUserHeap(Process);
    if (ppiScrnSaver == ppiCurrent)
        ppiScrnSaver = NULL;
    ppiCurrent->W32PF_flags |= W32PF_TERMINATED;
    PsSetProcessWin32Process(Process, NULL, ppiCurrent);
    ppiCurrent->peProcess = NULL;
    IntDereferenceProcessInfo(ppiCurrent);
    return Status;
#endif
}

NTSTATUS
ExitProcessCallback(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent, *pppi;

    /* Get the Win32 Process */
    ppiCurrent = PsGetProcessWin32Process(Process);
    ASSERT(ppiCurrent);
    ASSERT(ppiCurrent->peProcess == Process);

    TRACE_CH(UserProcess, "Destroying ppi 0x%p\n", ppiCurrent);
    ppiCurrent->W32PF_flags |= W32PF_TERMINATED;

    /* Leave the job we were restricted by, if any */
    IntJobDisconnectProcess(ppiCurrent);

    /* Drop the foreground scheduling reference if this process held it */
    IntForegroundProcessExit(Process);

    /* Remove it from the list */
    pppi = &gppiList;
    while (*pppi != NULL && *pppi != ppiCurrent)
    {
        pppi = &(*pppi)->ppiNext;
    }
    /* A process whose setup failed (InitProcessCallback) is not in the list yet */
    if (*pppi == ppiCurrent)
        *pppi = ppiCurrent->ppiNext;

    /* Give up the clipboard data this process made and never handed to the clipboard */
    UserClipDataProcessExit(ppiCurrent);

    /* Cleanup GDI info */
    GdiProcessDestroy(Process);

    /* Cleanup USER info */
    UserProcessDestroy(Process);

    /* The process is dying */
    PsSetProcessWin32Process(Process, NULL, ppiCurrent);
    ppiCurrent->peProcess = NULL;

    /* Finally, dereference */
    IntDereferenceProcessInfo(ppiCurrent);

    return STATUS_SUCCESS;
}

NTSTATUS
APIENTRY
Win32kProcessCallback(PEPROCESS Process,
                      BOOLEAN Initialize)
{
    NTSTATUS Status;

    ASSERT(Process->Peb);

    TRACE_CH(UserProcess, "Win32kProcessCallback -->\n");

    UserEnterExclusive();

    if (Initialize)
    {
        Status = InitProcessCallback(Process);
    }
    else
    {
        Status = ExitProcessCallback(Process);
    }

    UserLeave();

    TRACE_CH(UserProcess, "<-- Win32kProcessCallback\n");

    return Status;
}



NTSTATUS
AllocW32Thread(IN  PETHREAD Thread,
               OUT PTHREADINFO* W32Thread)
{
    PTHREADINFO ptiCurrent;

    TRACE_CH(UserThread, "In AllocW32Thread(0x%p)\n", Thread);

    /* Check that we were not called with an already existing Win32 thread info */
    ptiCurrent = PsGetThreadWin32Thread(Thread);
    NT_ASSERT(ptiCurrent == NULL);

    /* Allocate a new Win32 thread info */
    ptiCurrent = ExAllocatePoolWithTag(NonPagedPool,
                                       sizeof(*ptiCurrent),
                                       USERTAG_THREADINFO);
    if (ptiCurrent == NULL)
    {
        ERR_CH(UserThread, "Failed to allocate pti for TID:0x%lx\n",
               HandleToUlong(Thread->Cid.UniqueThread));
        return STATUS_NO_MEMORY;
    }

    TRACE_CH(UserThread, "Allocated pti 0x%p for TID:0x%lx\n",
             ptiCurrent, HandleToUlong(Thread->Cid.UniqueThread));

    RtlZeroMemory(ptiCurrent, sizeof(*ptiCurrent));

    PsSetThreadWin32Thread(Thread, ptiCurrent, NULL);
    ObReferenceObject(Thread);
    IntReferenceThreadInfo(ptiCurrent);

    *W32Thread = ptiCurrent;
    return STATUS_SUCCESS;
}

/*
 * Called from IntDereferenceThreadInfo
 */
VOID
UserDeleteW32Thread(PTHREADINFO pti)
{
   PPROCESSINFO ppi = pti->ppi;

   TRACE_CH(UserThread, "UserDeleteW32Thread pti 0x%p\n",pti);

   /* Free the message queue */
   if (pti->MessageQueue)
   {
      MsqDestroyMessageQueue(pti);
   }

   MsqCleanupThreadMsgs(pti);

   /* This runs under the USER lock (the last reference to the THREADINFO can go
      in any NtUser call). If it is also the last reference to the thread, the
      thread, then its process, then the process's job go away, and leaving the
      job takes the job lock, which the job callouts hold while they wait for the
      USER lock (SetInformationJobObject, AssignProcessToJobObject): a deadlock.
      Let a worker delete the thread, outside the USER lock. */
   ObDereferenceObjectDeferDelete(pti->pEThread);

   ExFreePoolWithTag(pti, USERTAG_THREADINFO);

   IntDereferenceProcessInfo(ppi);

   {
      // Find another queue for mouse cursor.
      MSG msg;
      msg.message = WM_MOUSEMOVE;
      msg.wParam = UserGetMouseButtonsState();
      msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
      msg.pt = gpsi->ptCursor;
      /* A move the system makes up: no low-level hook sees it (it is not input) */
      co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);
   }
}

NTSTATUS
UserThreadCreate(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}

NTSTATUS
UserThreadDestroy(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
InitThreadCallback(PETHREAD Thread)
{
    PEPROCESS Process;
    PCLIENTINFO pci;
    PTHREADINFO ptiCurrent;
    int i;
    NTSTATUS Status = STATUS_SUCCESS;
    PTEB pTeb;
    USER_STARTUP_COPY ProcessParams;
    PKL pDefKL;
    BOOLEAN bFirstThread;

    Process = Thread->ThreadsProcess;

    pTeb = NtCurrentTeb();
    ASSERT(pTeb);

    UserCaptureStartupParameters(pTeb, NULL, &ProcessParams);

    /* Allocate a new Win32 thread info */
    Status = AllocW32Thread(Thread, &ptiCurrent);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserThread, "Failed to allocate pti for TID:0x%lx\n",
               HandleToUlong(Thread->Cid.UniqueThread));
        return Status;
    }

    /* Initialize the THREADINFO */
    ptiCurrent->pEThread = Thread;
    ptiCurrent->ppi = PsGetProcessWin32Process(Process);
    IntReferenceProcessInfo(ptiCurrent->ppi);
    pTeb->Win32ThreadInfo = ptiCurrent;
    ptiCurrent->pClientInfo = (PCLIENTINFO)pTeb->Win32ClientInfo;
    ptiCurrent->pcti = &ptiCurrent->cti;
    bFirstThread = !(ptiCurrent->ppi->W32PF_flags & W32PF_THREADCONNECTED);

    /* Mark the process as having threads */
    ptiCurrent->ppi->W32PF_flags |= W32PF_THREADCONNECTED;

    InitializeListHead(&ptiCurrent->WindowListHead);
    InitializeListHead(&ptiCurrent->W32CallbackListHead);
    InitializeListHead(&ptiCurrent->PostedMessagesListHead);
    InitializeListHead(&ptiCurrent->SentMessagesListHead);
    InitializeListHead(&ptiCurrent->PtiLink);
    for (i = 0; i < NB_HOOKS; i++)
    {
        InitializeListHead(&ptiCurrent->aphkStart[i]);
    }
    ptiCurrent->ptiSibling = ptiCurrent->ppi->ptiList;
    ptiCurrent->ppi->ptiList = ptiCurrent;
    ptiCurrent->ppi->cThreads++;

    ptiCurrent->hEventQueueClient = NULL;
    Status = ZwCreateEvent(&ptiCurrent->hEventQueueClient, EVENT_ALL_ACCESS,
                            NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserThread, "Event creation failed, Status 0x%08x.\n", Status);
        goto error;
    }
    Status = ObReferenceObjectByHandle(ptiCurrent->hEventQueueClient, 0,
                                       *ExEventObjectType, UserMode,
                                       (PVOID*)&ptiCurrent->pEventQueueServer, NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR_CH(UserThread, "Failed referencing the event object, Status 0x%08x.\n", Status);
        ObCloseHandle(ptiCurrent->hEventQueueClient, UserMode);
        ptiCurrent->hEventQueueClient = NULL;
        goto error;
    }

    ptiCurrent->pcti->timeLastRead = EngGetTickCount32();

    ptiCurrent->MessageQueue = MsqCreateMessageQueue(ptiCurrent);
    if (ptiCurrent->MessageQueue == NULL)
    {
        ERR_CH(UserThread, "Failed to allocate message loop\n");
        Status = STATUS_NO_MEMORY;
        goto error;
    }

    pDefKL = W32kGetDefaultKeyLayout();
    UserAssignmentLock((PVOID*)&(ptiCurrent->KeyboardLayout), pDefKL);

    ptiCurrent->TIF_flags &= ~TIF_INCLEANUP;

    // FIXME: Flag SYSTEM threads with... TIF_SYSTEMTHREAD !!

    /* CSRSS threads have some special features */
    if (Process == gpepCSRSS || !gpepCSRSS)
        ptiCurrent->TIF_flags = TIF_CSRSSTHREAD | TIF_DONTATTACHQUEUE;

    /* A thread of a process that is in a job restricting the UI is restricted
       from the moment it appears, not from the next time the job is touched */
    if (ptiCurrent->ppi->W32PF_flags & W32PF_JOBRESTRICTED)
        ptiCurrent->TIF_flags |= TIF_JOBRESTRICTED;

    /* Initialize the CLIENTINFO */
    pci = (PCLIENTINFO)pTeb->Win32ClientInfo;
    RtlZeroMemory(pci, sizeof(*pci));
    pci->ppi = ptiCurrent->ppi;
    pci->fsHooks = ptiCurrent->fsHooks;
    pci->dwTIFlags = ptiCurrent->TIF_flags;
    if (pDefKL)
    {
        pci->hKL = pDefKL->hkl;
        pci->CodePage = pDefKL->CodePage;
    }

    /* Populate dwExpWinVer */
    if (Process->Peb)
        ptiCurrent->dwExpWinVer = RtlGetExpWinVer(Process->SectionBaseAddress);
    else
        ptiCurrent->dwExpWinVer = WINVER_WINNT4;
    pci->dwExpWinVer = ptiCurrent->dwExpWinVer;

    /* Need to pass the user Startup Information to the current process. */
    /* The values are zero when the process parameters are missing or cannot be read */
    {
       if ( ptiCurrent->ppi->usi.cb == 0 )      // Not initialized yet.
       {
          if ( ProcessParams.WindowFlags != 0 ) // Need window flags set.
          {
             ptiCurrent->ppi->usi.cb          = sizeof(USERSTARTUPINFO);
             ptiCurrent->ppi->usi.dwX         = ProcessParams.StartingX;
             ptiCurrent->ppi->usi.dwY         = ProcessParams.StartingY;
             ptiCurrent->ppi->usi.dwXSize     = ProcessParams.CountX;
             ptiCurrent->ppi->usi.dwYSize     = ProcessParams.CountY;
             ptiCurrent->ppi->usi.dwFlags     = ProcessParams.WindowFlags;
             ptiCurrent->ppi->usi.wShowWindow = (WORD)ProcessParams.ShowWindowFlags;
             ptiCurrent->ppi->usiDefault = ptiCurrent->ppi->usi;
          }
       }

        if (bFirstThread)
        {
            /* Note: Only initialize once so it can be set back to 0 after being used */
            if (ProcessParams.WindowFlags & STARTF_USEHOTKEY)
                ptiCurrent->ppi->dwHotkey = HandleToUlong(ProcessParams.StandardInput);
            /* TODO:
            else if (ProcessParams.ShellInfo.Buffer)
                ..->dwHotkey = ParseShellInfo(ProcessParams.ShellInfo.Buffer, L"hotkey.");
            */

            if (ProcessParams.WindowFlags & STARTF_SHELLPRIVATE)
            {
              /* We need to validate this handle because it can also be a HICON */
                HMONITOR hMonitor = (HMONITOR)ProcessParams.StandardOutput;
                if (hMonitor && UserGetMonitorObject(hMonitor))
                    ptiCurrent->ppi->hMonitor = hMonitor;
            }
        }
    }

    /*
     * Assign a default window station and desktop to the process.
     * Do not try to open a desktop or window station before the very first
     * (interactive) window station has been created by Winlogon.
     */
    if (!(ptiCurrent->TIF_flags & (TIF_SYSTEMTHREAD | TIF_CSRSSTHREAD)) &&
        ptiCurrent->ppi->hdeskStartup == NULL &&
        InputWindowStation != NULL)
    {
        HWINSTA hWinSta = NULL, hWinStaHeld = NULL;
        HDESK hDesk = NULL, hDeskHeld = NULL;
        BOOLEAN bOpenedByName = FALSE;
        UNICODE_STRING DesktopPath;
        PDESKTOP pdesk;

        /*
         * Inherit the thread desktop and process window station (if not yet inherited)
         * from the process startup info structure. See documentation of CreateProcess().
         */
        Status = STATUS_UNSUCCESSFUL;
        if (ProcessParams.DesktopInfo.Length > 0)
        {
            Status = UserCopyStartupString(&ProcessParams.DesktopInfo, &DesktopPath);
        }
        if (!NT_SUCCESS(Status))
        {
            RtlInitUnicodeString(&DesktopPath, NULL);
        }

        /* The handles the process holds already (inherited ones): the resolution can hand them back, and a failed
           start must not close them */
        ObFindHandleForObject(Process, NULL, ExWindowStationObjectType, NULL, (PHANDLE)&hWinStaHeld);
        ObFindHandleForObject(Process, NULL, ExDesktopObjectType, NULL, (PHANDLE)&hDeskHeld);

        Status = IntResolveDesktop(Process,
                                   &DesktopPath,
                                   !!(ProcessParams.WindowFlags & STARTF_INHERITDESKTOP),
                                   &hWinSta,
                                   &hDesk,
                                   &bOpenedByName);

        if (DesktopPath.Buffer)
            ExFreePoolWithTag(DesktopPath.Buffer, TAG_STRING);

        if (!NT_SUCCESS(Status))
        {
            ERR_CH(UserThread, "Failed to assign default desktop and winsta to process\n");
            /* The process does not get the desktop that CreateProcess kept open for it */
            IntReleaseStartupDesktopPin(Process->UniqueProcessId);
            goto error;
        }

        /* Validate the new desktop before anything of the process is changed. A process connects to its startup desktop
           only with read access to its objects: the desktop heap that it gets mapped shows all of them. The holder of less
           than that, such as an administrator on the Winlogon desktop, gets no thread on it.
           A desktop opened here by its name (the one STARTUPINFO names, or the default one) needs write access to its
           objects too. Measured on Windows (10.0.19045, x64 and x86, admin and standard user) with a DACL that gives the
           user one mask: a process of the caller's token, and a Low one, start exactly when the access granted to them
           holds DESKTOP_READOBJECTS and DESKTOP_WRITEOBJECTS, otherwise they end with STATUS_DLL_INIT_FAILED;
           DESKTOP_CREATEWINDOW is not needed to start, only to make a window. A Low process gets no write access to a
           desktop without a Low label (no write up), so it does not start there. An inherited handle and a desktop
           made here (a service desktop) are not measured: they keep the read rule, and a missing write access is
           traced */
        Status = IntValidateDesktopHandle(hDesk, UserMode, bOpenedByName ? DESKTOP_START_ACCESS : DESKTOP_READOBJECTS,
                                          &pdesk);
        if (!NT_SUCCESS(Status) && bOpenedByName)
        {
            ERR_CH(UserThread, "Process 0x%lx lacks the start access to its desktop, Status 0x%08lx\n",
                   HandleToUlong(Process->UniqueProcessId), Status);
        }
        else if (NT_SUCCESS(Status) && !bOpenedByName)
        {
            PDESKTOP pdeskStart;

            if (NT_SUCCESS(ObReferenceObjectByHandle(hDesk, DESKTOP_START_ACCESS, ExDesktopObjectType, UserMode,
                                                     (PVOID*)&pdeskStart, NULL)))
            {
                ObDereferenceObject(pdeskStart);
            }
            else
            {
                WARN_CH(UserThread, "Process 0x%lx lacks the start access to its inherited or new desktop\n",
                        HandleToUlong(Process->UniqueProcessId));
            }
        }

        if (!NT_SUCCESS(Status))
        {
            ERR_CH(UserThread, "Failed to validate initial desktop handle\n");
        }
        else if (!UserSetProcessWindowStation(hWinSta))
        {
            ObDereferenceObject(pdesk);
            Status = STATUS_UNSUCCESSFUL;
            ERR_CH(UserThread, "Failed to set initial process winsta\n");
        }

        if (!NT_SUCCESS(Status))
        {
            /* A failed start leaves the process as it was: the handles that the resolution opened for it are closed
               (a process that survives the failure, e.g. one that loads user32 itself, may try again), and so is the
               desktop that CreateProcess kept open for it */
            if (hDesk && hDesk != hDeskHeld)
                ObCloseHandle(hDesk, UserMode);
            if (hWinSta && hWinSta != hWinStaHeld && hWinSta != ptiCurrent->ppi->hwinsta)
                ObCloseHandle(hWinSta, UserMode);
            IntReleaseStartupDesktopPin(Process->UniqueProcessId);
            goto error;
        }

        /* Store the parsed desktop as the initial desktop */
        ASSERT(ptiCurrent->ppi->hdeskStartup == NULL);
        ASSERT(Process->UniqueProcessId != gpidLogon);
        ptiCurrent->ppi->hdeskStartup = hDesk;
        ptiCurrent->ppi->rpdeskStartup = pdesk;

        /* The process holds its desktop now: what CreateProcess kept open for it is not needed any more */
        IntReleaseStartupDesktopPin(Process->UniqueProcessId);
    }

    if (ptiCurrent->ppi->hdeskStartup != NULL)
    {
        if (!IntSetThreadDesktop(ptiCurrent->ppi->hdeskStartup, FALSE))
        {
            ERR_CH(UserThread, "Failed to set thread desktop\n");
            Status = STATUS_UNSUCCESSFUL;
            goto error;
        }
    }

    /* Mark the thread as fully initialized */
    ptiCurrent->TIF_flags |= TIF_GUITHREADINITIALIZED;

    if (!(ptiCurrent->ppi->W32PF_flags & (W32PF_ALLOWFOREGROUNDACTIVATE | W32PF_APPSTARTING)) &&
         (gptiForeground && gptiForeground->ppi == ptiCurrent->ppi ))
    {
        ptiCurrent->TIF_flags |= TIF_ALLOWFOREGROUNDACTIVATE;
    }
    ptiCurrent->pClientInfo->dwTIFlags = ptiCurrent->TIF_flags;

    /* Create the default input context */
    if (IS_IMM_MODE())
    {
        (VOID)UserCreateInputContext(0);
    }

    /* Last things to do only if we are not a SYSTEM or CSRSS thread */
    if (!(ptiCurrent->TIF_flags & (TIF_SYSTEMTHREAD | TIF_CSRSSTHREAD)))
    {
        /* Callback to User32 Client Thread Setup */
        TRACE_CH(UserThread, "Call co_IntClientThreadSetup...\n");
        Status = co_IntClientThreadSetup();
        if (!NT_SUCCESS(Status))
        {
            ERR_CH(UserThread, "ClientThreadSetup failed with Status 0x%08lx\n", Status);
            goto error;
        }
        TRACE_CH(UserThread, "co_IntClientThreadSetup succeeded!\n");
    }
    else
    {
        TRACE_CH(UserThread, "co_IntClientThreadSetup cannot be called...\n");
    }

    TRACE_CH(UserThread, "UserCreateW32Thread pti 0x%p\n", ptiCurrent);
    return STATUS_SUCCESS;

error:
    ERR_CH(UserThread, "InitThreadCallback failed! Freeing pti 0x%p for TID:0x%lx\n",
           ptiCurrent, HandleToUlong(Thread->Cid.UniqueThread));
    ExitThreadCallback(Thread);
    return Status;
}

VOID
UserDisplayNotifyShutdown(PPROCESSINFO ppiCurrent);

NTSTATUS
NTAPI
ExitThreadCallback(PETHREAD Thread)
{
    PTHREADINFO *ppti;
    PSINGLE_LIST_ENTRY psle;
    PPROCESSINFO ppiCurrent;
    PEPROCESS Process;
    PTHREADINFO ptiCurrent;
    PWINDOWLIST pwl, pwlNext;
    BOOLEAN bCsrssLast;

    Process = Thread->ThreadsProcess;

    /* Get the Win32 Thread */
    ptiCurrent = PsGetThreadWin32Thread(Thread);
    ASSERT(ptiCurrent);

    TRACE_CH(UserThread, "Destroying pti 0x%p eThread 0x%p\n", ptiCurrent, Thread);

    ptiCurrent->TIF_flags |= TIF_INCLEANUP;
    ptiCurrent->pClientInfo->dwTIFlags = ptiCurrent->TIF_flags;

    ppiCurrent = ptiCurrent->ppi;
    ASSERT(ppiCurrent);

    /* Walks of a peek that called out and never came back (the thread ends inside a hook) */
    MsqRundownHardwareWalks(ptiCurrent);

    /* Activations that called out and never came back: the windows they marked (possibly of another
       thread of the queue) can be activated again */
    IntRundownActivations(ptiCurrent);

    /* Shell window registrations that called out and never came back: their window station can take another */
    IntRundownShellWindowSetting(ptiCurrent);

    /* Menu loops that called out and never came back: their trackers are on this thread's stack */
    IntRundownMenuTrackers(ptiCurrent);

    MsqWithdrawSentMessagesOf(ptiCurrent);

    IsRemoveAttachThread(ptiCurrent);

    UserRawInputThreadCleanup(ptiCurrent);

    if (gpwlList)
    {
        for (pwl = gpwlList; pwl; pwl = pwlNext)
        {
            pwlNext = pwl->pNextList;
            if (pwl->pti == ptiCurrent)
                IntFreeHwndList(pwl);
        }
    }

    IntCleanupThreadPrint(ptiCurrent);

    ptiCurrent->TIF_flags |= TIF_DONTATTACHQUEUE;
    ptiCurrent->pClientInfo->dwTIFlags = ptiCurrent->TIF_flags;

    UserCloseClipboard();

    /* Decrement thread count and check if its 0 */
    ppiCurrent->cThreads--;

    /* The last Win32 thread of CSRSS: its desktop thread's windows go once this thread's
       own windows (a console window is a child of the desktop window) are destroyed */
    bCsrssLast = (ppiCurrent->cThreads == 0 && gptiDesktopThread &&
                  gptiDesktopThread->ppi == ppiCurrent);

    if (ptiCurrent->TIF_flags & TIF_GUITHREADINITIALIZED)
    {
        /* Do now some process cleanup that requires a valid win32 thread */
        if (ptiCurrent->ppi->cThreads == 0)
        {
            /* Check if we have registered the user api hook */
            if (ptiCurrent->ppi == ppiUahServer)
            {
                /* Unregister the api hook */
                UserUnregisterUserApiHook();
            }

            /* Notify logon application to restart shell if needed */
            if (ptiCurrent->pDeskInfo)
            {
                if (ptiCurrent->pDeskInfo->ppiShellProcess == ppiCurrent)
                {
                    DWORD ExitCode = PsGetProcessExitStatus(Process);

                   TRACE_CH(UserProcess, "Shell process is exiting (%lu)\n", ExitCode);

                    UserPostMessage(hwndSAS,
                                    WM_LOGONNOTIFY,
                                    LN_SHELL_EXITED,
                                    ExitCode);

                    ptiCurrent->pDeskInfo->ppiShellProcess = NULL;
                }
            }
        }

        DceFreeThreadDCE(ptiCurrent);
        DestroyTimersForThread(ptiCurrent);
        KeSetEvent(ptiCurrent->pEventQueueServer, IO_NO_INCREMENT, FALSE);
        UnregisterThreadHotKeys(ptiCurrent);

        if (!UserDestroyObjectsForOwner(gHandleTable, ptiCurrent))
        {
            DPRINT1("Failed to delete objects belonging to thread %p. This is VERY BAD!.\n", ptiCurrent);
            ASSERT(FALSE);
            return STATUS_UNSUCCESSFUL;
        }
        /* The events queued for the hooks of this thread name them, and the hooks hold this THREADINFO */
        MsqFreeEventPacks(ptiCurrent);
        UserAssignmentUnlock((PVOID*)&ptiCurrent->spDefaultImc);

        if (bCsrssLast)
        {
            IntDesktopThreadProcessExit(ppiCurrent);
            bCsrssLast = FALSE;
        }

        if (ppiCurrent && ppiCurrent->ptiList == ptiCurrent && !ptiCurrent->ptiSibling &&
            ppiCurrent->W32PF_flags & W32PF_CLASSESREGISTERED)
        {
            TRACE_CH(UserThread, "DestroyProcessClasses\n");
            /* no process windows should exist at this point, or the function will assert! */
            DestroyProcessClasses(ppiCurrent);
            ppiCurrent->W32PF_flags &= ~W32PF_CLASSESREGISTERED;
        }

        IntBlockInput(ptiCurrent, FALSE);
        IntCleanupThreadCallbacks(ptiCurrent);

        /* menus held across messages that never came back */
        IntReleaseMenuHolds(ptiCurrent);

        /* cleanup user object references stack */
        psle = PopEntryList(&ptiCurrent->ReferencesList);
        while (psle)
        {
            PUSER_REFERENCE_ENTRY ref = CONTAINING_RECORD(psle, USER_REFERENCE_ENTRY, Entry);
            TRACE_CH(UserThread, "thread clean: remove reference obj 0x%p\n",ref->obj);
            if (UserObjectType(ref->obj) == TYPE_MENU)
                IntReleaseHeldMenu(ref->obj); /* finishes a destruction asked for while the thread held it */
            else
                UserDereferenceObject(ref->obj);

            psle = PopEntryList(&ptiCurrent->ReferencesList);
#if DBG
            ptiCurrent->cRefObjectCo--;
#endif
        }

        /* Pool blocks held across a callback by kernel frames that will never run again (the thread
           ends inside the callback) */
        psle = PopEntryList(&ptiCurrent->HeldPoolList);
        while (psle)
        {
            PUSER_HELD_POOL_ENTRY Held = CONTAINING_RECORD(psle, USER_HELD_POOL_ENTRY, Entry);
            TRACE_CH(UserThread, "thread clean: free held pool block 0x%p\n", Held->pv);
            UserFreeHeldBlock(Held->pv, Held->Tag);
            psle = PopEntryList(&ptiCurrent->HeldPoolList);
        }
    }

    if (ptiCurrent->cEnterCount)
    {
       KeSetKernelStackSwapEnable(TRUE);
       ptiCurrent->cEnterCount = 0;
    }

    /* The last thread of CSRSS never became a GUI thread: it has no windows or
       classes of its own to wait for, but the desktop thread's windows and CSRSS's
       classes still go with it */
    if (bCsrssLast)
    {
        IntDesktopThreadProcessExit(ppiCurrent);

        if (ppiCurrent->ptiList == ptiCurrent && !ptiCurrent->ptiSibling &&
            (ppiCurrent->W32PF_flags & W32PF_CLASSESREGISTERED))
        {
            DestroyProcessClasses(ppiCurrent);
            ppiCurrent->W32PF_flags &= ~W32PF_CLASSESREGISTERED;
        }
    }

    /* Find the THREADINFO in the PROCESSINFO's list */
    ppti = &ppiCurrent->ptiList;
    while (*ppti != NULL && *ppti != ptiCurrent)
    {
        ppti = &((*ppti)->ptiSibling);
    }

    /* we must have found it */
    ASSERT(*ppti == ptiCurrent);

    /* Remove it from the list */
    *ppti = ptiCurrent->ptiSibling;

    if (!UserAssignmentUnlock((PVOID*)&(ptiCurrent->KeyboardLayout)))
        ptiCurrent->pClientInfo->hKL = NULL;

    if (gptiForeground == ptiCurrent)
    {
//       IntNotifyWinEvent(EVENT_OBJECT_FOCUS, NULL, OBJID_CLIENT, CHILDID_SELF, 0);
//       IntNotifyWinEvent(EVENT_SYSTEM_FOREGROUND, NULL, OBJID_WINDOW, CHILDID_SELF, 0);

       gptiForeground = NULL;
    }

    /* Restore display mode when we are the last thread, and we changed the display mode */
    if (ppiCurrent->cThreads == 0)
        UserDisplayNotifyShutdown(ppiCurrent);


    // Fixes CORE-6384 & CORE-7030.
/*    if (ptiLastInput == ptiCurrent)
    {
       if (!ppiCurrent->ptiList)
          ptiLastInput = gptiForeground;
       else
          ptiLastInput = ppiCurrent->ptiList;
       ERR_CH(UserThread, "DTI: ptiLastInput is Cleared!!\n");
    }
*/
    TRACE_CH(UserThread, "Freeing pti 0x%p\n", ptiCurrent);

    IntSetThreadDesktop(NULL, TRUE);
    IntThreadDesktopHandleExit(ptiCurrent);

    if (ptiCurrent->hEventQueueClient != NULL)
    {
       ObCloseHandle(ptiCurrent->hEventQueueClient, UserMode);
       ObDereferenceObject(ptiCurrent->pEventQueueServer);
    }
    ptiCurrent->hEventQueueClient = NULL;
    /* The THREADINFO can outlive this (its windows, hooks, a queue other attached threads keep): a wake of the
       thread from then on must not reach the event (MsqWakeQueue and the timers check it) */
    ptiCurrent->pEventQueueServer = NULL;

    ASSERT(ptiCurrent->cRefObjectCo == 0);

    /* The thread is dying */
    PsSetThreadWin32Thread(Thread /*ptiCurrent->pEThread*/, NULL, ptiCurrent);

    /* Dereference the THREADINFO */
    IntDereferenceThreadInfo(ptiCurrent);

    return STATUS_SUCCESS;
}

NTSTATUS
APIENTRY
Win32kThreadCallback(PETHREAD Thread,
                     PSW32THREADCALLOUTTYPE Type)
{
    NTSTATUS Status;

    ASSERT(NtCurrentTeb());

    UserEnterExclusive();

    if (Type == PsW32ThreadCalloutInitialize)
    {
        ASSERT(PsGetThreadWin32Thread(Thread) == NULL);
        Status = InitThreadCallback(Thread);
    }
    else // if (Type == PsW32ThreadCalloutExit)
    {
        ASSERT(PsGetThreadWin32Thread(Thread) != NULL);
        Status = ExitThreadCallback(Thread);
    }

    UserLeave();

    return Status;
}

_Function_class_(DRIVER_UNLOAD)
VOID NTAPI
DriverUnload(IN PDRIVER_OBJECT DriverObject)
{
    // TODO: Do more cleanup!

    FreeFontSupport();
    REGION_FreeEdgeCache();
    ResetCsrApiPort();
    ResetCsrProcess();
    IntWin32PowerManagementCleanup();
}

// Return on failure
#define NT_ROF(x) \
{ \
    Status = (x); \
    if (!NT_SUCCESS(Status)) \
    { \
        DPRINT1("Failed '%s' (0x%lx)\n", #x, Status); \
        return Status; \
    } \
}

// Lock & return on failure
#define USERLOCK_AND_ROF(x)         \
{                                   \
    UserEnterExclusive();           \
    Status = (x);                   \
    UserLeave();                    \
    if (!NT_SUCCESS(Status))        \
    { \
        DPRINT1("Failed '%s' (0x%lx)\n", #x, Status); \
        return Status; \
    } \
}



/*
 * This definition doesn't work
 */
CODE_SEG("INIT")
NTSTATUS
APIENTRY
DriverEntry(
    IN PDRIVER_OBJECT  DriverObject,
    IN PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;
    BOOLEAN Result;
    WIN32_CALLOUTS_FPNS CalloutData = {0};
    PVOID GlobalUserHeapBase = NULL;

    /*
     * Register user mode call interface
     * (system service table index = 1)
     */
    Result = KeAddSystemServiceTable(Win32kSSDT,
                                     NULL,
                                     Win32kNumberOfSysCalls,
                                     Win32kSSPT,
                                     1);
    if (Result == FALSE)
    {
        DPRINT1("Adding system services failed!\n");
        return STATUS_UNSUCCESSFUL;
    }

    hModuleWin = MmPageEntireDriver(DriverEntry);
    DPRINT("Win32k hInstance 0x%p!\n", hModuleWin);

    DriverObject->DriverUnload = DriverUnload;

    /* Register Object Manager Callbacks */
    CalloutData.ProcessCallout = Win32kProcessCallback;
    CalloutData.ThreadCallout = Win32kThreadCallback;
    CalloutData.GlobalAtomTableCallout = UserGetJobAtomTable;
    CalloutData.PowerEventCallout = IntHandlePowerEvent;
    CalloutData.PowerStateCallout = IntHandlePowerState;
    CalloutData.JobCallout = Win32kJobCallout;
    CalloutData.BatchFlushRoutine = NtGdiFlushUserBatch;
    CalloutData.DesktopOpenProcedure = IntDesktopObjectOpen;
    CalloutData.DesktopOkToCloseProcedure = IntDesktopOkToClose;
    CalloutData.DesktopCloseProcedure = IntDesktopObjectClose;
    CalloutData.DesktopDeleteProcedure = IntDesktopObjectDelete;
    CalloutData.WindowStationOkToCloseProcedure = IntWinStaOkToClose;
    // CalloutData.WindowStationCloseProcedure = NULL;
    CalloutData.WindowStationDeleteProcedure = IntWinStaObjectDelete;
    CalloutData.WindowStationParseProcedure = IntWinStaObjectParse;
    // CalloutData.WindowStationOpenProcedure = NULL;

    /* Register our per-process and per-thread structures. */
    PsEstablishWin32Callouts(&CalloutData);

    /* Register service hook callbacks */
#if DBG && defined(KDBG)
    KdSystemDebugControl('CsoR', DbgPreServiceHook, ID_Win32PreServiceHook, 0, 0, 0, 0);
    KdSystemDebugControl('CsoR', DbgPostServiceHook, ID_Win32PostServiceHook, 0, 0, 0, 0);

    /* Register the !gdi.* KDBG commands once, here. This used to sit in
       InitProcessCallback, i.e. once per GUI process, and never unregistered
       (win32k does not unload), so the 10-entry table filled with copies. */
    KdRosRegisterCliCallback(DbgGdiKdbgCliCallback);
#endif

    /* Create the global USER heap */
    GlobalUserHeap = UserCreateHeap(&GlobalUserHeapSection,
                                    &GlobalUserHeapBase,
                                    4 * 1024 * 1024, /* the user handle table alone takes up to 0.4 / 0.8 MB (i386 / amd64) */
                                    PAGE_SIZE);
    if (GlobalUserHeap == NULL)
    {
        DPRINT1("Failed to initialize the global heap!\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* Init the global user lock */
    ExInitializeResourceLite(&UserLock);

    /* Lock while we use the heap (UserHeapAlloc asserts on this) */
    UserEnterExclusive();

    /* Allocate global server info structure */
    gpsi = UserHeapAlloc(sizeof(*gpsi));
    UserLeave();
    if (!gpsi)
    {
        DPRINT1("Failed allocate server info structure!\n");
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(gpsi, sizeof(*gpsi));
    DPRINT("Global Server Data -> %p\n", gpsi);

    NT_ROF(InitGdiHandleTable());
    NT_ROF(InitPaletteImpl());

    /* Create stock objects, ie. precreated objects commonly
       used by win32 applications */
    CreateStockObjects();
    CreateSysColorObjects();

    NT_ROF(InitBrushImpl());
    NT_ROF(InitPDEVImpl());
    NT_ROF(InitLDEVImpl());
    NT_ROF(InitDeviceImpl());
    NT_ROF(InitDcImpl());
    USERLOCK_AND_ROF(InitUserImpl());
    NT_ROF(InitWindowStationImpl());
    NT_ROF(InitDesktopImpl());
    NT_ROF(InitInputImpl());
    NT_ROF(InitKeyboardImpl());
    NT_ROF(InitRawInputImpl());
    NT_ROF(MsqInitializeImpl());
    NT_ROF(InitTimerImpl());
    NT_ROF(InitDCEImpl());

    return STATUS_SUCCESS;
}

/* EOF */

/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ps/kill.c
 * PURPOSE:         Process Manager: Process and Thread Termination
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Filip Navara (xnavara@reactos.org)
 *                  Thomas Weidenmueller (w3seek@reactos.org
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

LIST_ENTRY PspReaperListHead = { NULL, NULL };
WORK_QUEUE_ITEM PspReaperWorkItem;
LARGE_INTEGER ShortTime = {{-10 * 100 * 1000, -1}};

/* PRIVATE FUNCTIONS *********************************************************/

VOID
NTAPI
PspCatchCriticalBreak(IN PCHAR Message,
                      IN PVOID ProcessOrThread,
                      IN PCHAR ImageName)
{
    CHAR Action[2];
    BOOLEAN Handled = FALSE;
    PAGED_CODE();

    /* Check if a debugger is enabled */
    if (KdDebuggerEnabled)
    {
        /* Print out the message */
        DbgPrint(Message, ProcessOrThread, ImageName);
        do
        {
            /* If a debugger isn't present, don't prompt */
            if (KdDebuggerNotPresent) break;

            /* A debugger is active, prompt for action */
            DbgPrompt("Break, or Ignore (bi)? ", Action, sizeof(Action));
            switch (Action[0])
            {
                /* Break */
                case 'B': case 'b':
                    DbgBreakPoint();
                    /* Fall through */

                /* Ignore: Handle it */
                case 'I': case 'i':
                    Handled = TRUE;

                /* Unrecognized: Prompt again */
                default:
                    break;
            }
        } while (!Handled);
    }

    /* Did we ultimately handle this? */
    if (!Handled)
    {
        /* We didn't, bugcheck */
        KeBugCheckEx(CRITICAL_OBJECT_TERMINATION,
                     ((PKPROCESS)ProcessOrThread)->Header.Type,
                     (ULONG_PTR)ProcessOrThread,
                     (ULONG_PTR)ImageName,
                     (ULONG_PTR)Message);
    }
}

/*
 * Records the status of a request to terminate the whole process. The first
 * request decides: a later one with another status does not replace it. The
 * last thread to exit makes it the exit status of the process (PspExitThread),
 * also when that thread was exiting by itself with a status of its own while
 * the request came in. Recorded before any thread is told to terminate, so
 * the last thread cannot have counted itself out before it is set.
 */
static
VOID
PspSetProcessTerminateStatus(IN PEPROCESS Process,
                             IN NTSTATUS ExitStatus)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);
    if (!Process->TerminateStatusSet)
    {
        Process->TerminateStatus = ExitStatus;
        Process->TerminateStatusSet = TRUE;
    }
    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();
}

NTSTATUS
NTAPI
PspTerminateProcess(IN PEPROCESS Process,
                    IN NTSTATUS ExitStatus)
{
    PETHREAD Thread;
    NTSTATUS Status = STATUS_NOTHING_TO_TERMINATE;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG,
            "Process: %p ExitStatus: %d\n", Process, ExitStatus);
    PSREFTRACE(Process);

    /* Check if this is a Critical Process */
    if (Process->BreakOnTermination)
    {
        /* Break to debugger */
        PspCatchCriticalBreak("Terminating critical process 0x%p (%s)\n",
                              Process,
                              Process->ImageFileName);
    }

    /* Record the status before any thread is told to exit */
    PspSetProcessTerminateStatus(Process, ExitStatus);

    /* Set the delete flag */
    InterlockedOr((PLONG)&Process->Flags, PSF_PROCESS_DELETE_BIT);

    /* Get the first thread */
    Thread = PsGetNextProcessThread(Process, NULL);
    while (Thread)
    {
        /* Kill it */
        PspTerminateThreadByPointer(Thread, ExitStatus, FALSE);
        Thread = PsGetNextProcessThread(Process, Thread);

        /* We had at least one thread, so termination is OK */
        Status = STATUS_SUCCESS;
    }

    /* Check if there was nothing to terminate or if we have a debug port */
    if ((Status == STATUS_NOTHING_TO_TERMINATE) || (Process->DebugPort))
    {
        /* Clear the handle table anyway */
        ObClearProcessHandleTable(Process);
    }

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
PsTerminateProcess(IN PEPROCESS Process,
                   IN NTSTATUS ExitStatus)
{
    /* Call the internal API */
    return PspTerminateProcess(Process, ExitStatus);
}

VOID
NTAPI
PsShutdownSystem(VOID)
{
    PEPROCESS Process = NULL;

    /* Loop every process */
    Process = PsGetNextProcess(Process);
    while (Process)
    {
        /* Make sure this isn't the idle or initial process */
        if ((Process != PsInitialSystemProcess) && (Process != PsIdleProcess))
        {
            /* Kill it */
            PspTerminateProcess(Process, STATUS_SYSTEM_SHUTDOWN);
        }

        /* Get the next process */
        Process = PsGetNextProcess(Process);
    }
}

VOID
NTAPI
PspExitApcRundown(IN PKAPC Apc)
{
    PAGED_CODE();

    /* Free the APC */
    ExFreePool(Apc);
}

VOID
NTAPI
PspReapRoutine(IN PVOID Context)
{
    PSINGLE_LIST_ENTRY NextEntry;
    PETHREAD Thread;
    PSTRACE(PS_KILL_DEBUG, "Context: %p\n", Context);

    /* Start main loop */
    do
    {
        /* Write magic value and return the next entry to process */
        NextEntry = InterlockedExchangePointer((PVOID*)&PspReaperListHead.Flink,
                                               (PVOID)1);
        ASSERT((NextEntry != NULL) && (NextEntry != (PVOID)1));

        /* Start inner loop */
        do
        {
            /* Get the first Thread Entry */
            Thread = CONTAINING_RECORD(NextEntry, ETHREAD, ReaperLink);

            /* The processor that switched away from it may still be on the stack */
            while (*(volatile UCHAR*)&Thread->Tcb.SwapBusy)
                YieldProcessor();

            /* Delete this entry's kernel stack */
            MmDeleteKernelStack((PVOID)Thread->Tcb.StackBase,
                                Thread->Tcb.LargeStack);
            Thread->Tcb.InitialStack = NULL;

            /* Move to the next entry */
            NextEntry = NextEntry->Next;

            /* Dereference this thread */
            ObDereferenceObject(Thread);
        } while ((NextEntry != NULL) && (NextEntry != (PVOID)1));

        /* Remove magic value, keep looping if it got changed */
    } while (InterlockedCompareExchangePointer((PVOID*)&PspReaperListHead.Flink,
                                               NULL,
                                               (PVOID)1) != (PVOID)1);
}

#if DBG
VOID
NTAPI
PspCheckProcessList(VOID)
{
    PLIST_ENTRY Entry;

    KeAcquireGuardedMutex(&PspActiveProcessMutex);
    DbgPrint("# checking PsActiveProcessHead @ %p\n", &PsActiveProcessHead);
    for (Entry = PsActiveProcessHead.Flink;
         Entry != &PsActiveProcessHead;
         Entry = Entry->Flink)
    {
        PEPROCESS Process = CONTAINING_RECORD(Entry, EPROCESS, ActiveProcessLinks);
        POBJECT_HEADER Header;
        PVOID Info, HeaderLocation;

        /* Get the header and assume this is what we'll free */
        Header = OBJECT_TO_OBJECT_HEADER(Process);
        HeaderLocation = Header;

        /* To find the header, walk backwards from how we allocated */
        if ((Info = OBJECT_HEADER_TO_CREATOR_INFO(Header)))
        {
            HeaderLocation = Info;
        }
        if ((Info = OBJECT_HEADER_TO_NAME_INFO(Header)))
        {
            HeaderLocation = Info;
        }
        if ((Info = OBJECT_HEADER_TO_HANDLE_INFO(Header)))
        {
            HeaderLocation = Info;
        }
        if ((Info = OBJECT_HEADER_TO_QUOTA_INFO(Header)))
        {
            HeaderLocation = Info;
        }

        ExpCheckPoolAllocation(HeaderLocation, NonPagedPool, 'corP');
    }

    KeReleaseGuardedMutex(&PspActiveProcessMutex);
}
#endif

VOID
NTAPI
PspDeleteProcess(IN PVOID ObjectBody)
{
    PEPROCESS Process = (PEPROCESS)ObjectBody;
    KAPC_STATE ApcState;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "ObjectBody: %p\n", ObjectBody);
    PSREFTRACE(Process);

    /* Check if it has an Active Process Link */
    if (Process->ActiveProcessLinks.Flink)
    {
        /* Remove it from the Active List */
        KeAcquireGuardedMutex(&PspActiveProcessMutex);
        RemoveEntryList(&Process->ActiveProcessLinks);
        Process->ActiveProcessLinks.Flink = NULL;
        Process->ActiveProcessLinks.Blink = NULL;
        KeReleaseGuardedMutex(&PspActiveProcessMutex);
    }

    /* Check for Auditing information */
    if (Process->SeAuditProcessCreationInfo.ImageFileName)
    {
        /* Free it */
        ExFreePoolWithTag(Process->SeAuditProcessCreationInfo.ImageFileName,
                          TAG_SEPA);
        Process->SeAuditProcessCreationInfo.ImageFileName = NULL;
    }

    /* Check if we have a job */
    if (Process->Job)
    {
        /* Remove the process from the job */
        PspRemoveProcessFromJob(Process);

        /* Dereference it */
        ObDereferenceObject(Process->Job);
        Process->Job = NULL;
    }

    /* Increase the stack count */
    Process->Pcb.StackCount++;

    /* Check if we have a debug port */
    if (Process->DebugPort)
    {
        /* Deference the Debug Port */
        ObDereferenceObject(Process->DebugPort);
        Process->DebugPort = NULL;
    }

    /* Check if we have an exception port */
    if (Process->ExceptionPort)
    {
        /* Deference the Exception Port */
        ObDereferenceObject(Process->ExceptionPort);
        Process->ExceptionPort = NULL;
    }

    /* Check if we have a section object */
    if (Process->SectionObject)
    {
        /* Deference the Section Object */
        ObDereferenceObject(Process->SectionObject);
        Process->SectionObject = NULL;
    }

#if defined(_X86_)
    /* Clean Ldt and Vdm objects */
    PspDeleteLdt(Process);
    PspDeleteVdmObjects(Process);
#endif

    /* Delete the Object Table */
    if (Process->ObjectTable)
    {
        /* Attach to the process */
        KeStackAttachProcess(&Process->Pcb, &ApcState);

        /* Kill the Object Info */
        ObKillProcess(Process);

        /* Detach */
        KeUnstackDetachProcess(&ApcState);
    }

    /* Check if we have an address space, and clean it */
    if (Process->HasAddressSpace)
    {
        /* Attach to the process */
        KeStackAttachProcess(&Process->Pcb, &ApcState);

        /* Clean the Address Space */
        PspExitProcess(FALSE, Process);

        /* Detach */
        KeUnstackDetachProcess(&ApcState);

        /* Completely delete the Address Space */
        MmDeleteProcessAddressSpace(Process);
    }

    /* See if we have a PID */
    if (Process->UniqueProcessId)
    {
        /* Delete the PID */
        if (!(ExDestroyHandle(PspCidTable, Process->UniqueProcessId, NULL)))
        {
            /* Something wrong happened, bugcheck */
            KeBugCheck(CID_HANDLE_DELETION);
        }
    }

    /* Cleanup security information */
    PspDeleteProcessSecurity(Process);

    /* Check if we have kept information on the Working Set */
    if (Process->WorkingSetWatch)
    {
        /* Free it */
        ExFreePool(Process->WorkingSetWatch);

        /* And return the quota it was taking up */
        PsReturnProcessNonPagedPoolQuota(Process, 0x2000);
    }

    /* Dereference the Device Map */
    ObDereferenceDeviceMap(Process);

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    /* Check if this is a WOW64 process */
    if (Process->Wow64Process)
    {
        /* Free WOW64_PROCESS structure */
        ExFreePoolWithTag(Process->Wow64Process, TAG_PS_WOW64);
        Process->Wow64Process = NULL;

        PsReturnProcessNonPagedPoolQuota(Process, sizeof(WOW64_PROCESS));
    }
#endif

    /*
     * Dereference the quota block, the function
     * will invoke a quota block cleanup if the
     * block itself is no longer used by anybody.
     */
    PspDereferenceQuotaBlock(Process, Process->QuotaBlock);
}

VOID
NTAPI
PspDeleteThread(IN PVOID ObjectBody)
{
    PETHREAD Thread = (PETHREAD)ObjectBody;
    PEPROCESS Process = Thread->ThreadsProcess;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "ObjectBody: %p\n", ObjectBody);
    PSREFTRACE(Thread);
    ASSERT(Thread->Tcb.Win32Thread == NULL);

    /* Check if we have a stack */
    if (Thread->Tcb.InitialStack)
    {
        /* Release it */
        MmDeleteKernelStack((PVOID)Thread->Tcb.StackBase,
                            Thread->Tcb.LargeStack);
    }

    /* Check if we have a CID Handle */
    if (Thread->Cid.UniqueThread)
    {
        /* Delete the CID Handle */
        if (!(ExDestroyHandle(PspCidTable, Thread->Cid.UniqueThread, NULL)))
        {
            /* Something wrong happened, bugcheck */
            KeBugCheck(CID_HANDLE_DELETION);
        }
    }

    /* Cleanup impersonation information */
    PspDeleteThreadSecurity(Thread);

    /* Free the thread name if set */
    if (Thread->ThreadName)
    {
        ExFreePoolWithTag(Thread->ThreadName, TAG_THREAD_NAME);
        Thread->ThreadName = NULL;
    }

    /* Make sure the thread was inserted, before continuing */
    if (!Process)
        return;

    /* Check if the thread list is valid */
    if (Thread->ThreadListEntry.Flink)
    {
        /* Lock the thread's process */
        KeEnterCriticalRegion();
        ExAcquirePushLockExclusive(&Process->ProcessLock);

        /* Remove us from the list */
        RemoveEntryList(&Thread->ThreadListEntry);

        /* Release the lock */
        ExReleasePushLockExclusive(&Process->ProcessLock);
        KeLeaveCriticalRegion();
    }

    /* Dereference the Process */
    ObDereferenceObject(Process);
}

#if DBG
/*
 * Debug builds only, for the tests (ntdll_apitest NtRegisterThreadTerminatePort): a thread
 * whose termination port is connected to a port whose name starts with PsDbgExitReentry is
 * ended once more by PspExitThread, right after its termination ports were notified, with
 * the status PSP_DBG_EXIT_REENTRY_STATUS. That is what user code does that the rest of the
 * exit calls back (a procedure called from the win32k thread cleanup) when it ends the
 * thread or its process (NtTerminateThread, or NtTerminateProcess from the unhandled
 * exception filter). A name that starts with PsDbgExitReentryProcess ends the thread's
 * process instead, with NtTerminateProcess on the current process (the call of the
 * unhandled exception filter and of ExitProcess).
 */
#define PSP_DBG_EXIT_REENTRY_STATUS ((NTSTATUS)0x0EE7DEAD)
#define PSP_DBG_EXIT_REENTRY_THREAD 1
#define PSP_DBG_EXIT_REENTRY_PROCESS 2

static
ULONG
PspDbgIsExitReentryPort(
    _In_ PVOID Port)
{
    static const UNICODE_STRING Prefix = RTL_CONSTANT_STRING(L"PsDbgExitReentry");
    static const UNICODE_STRING ProcessPrefix = RTL_CONSTANT_STRING(L"PsDbgExitReentryProcess");
    PLPCP_PORT_OBJECT ConnectionPort;
    POBJECT_HEADER_NAME_INFO NameInfo;
    UNICODE_STRING Name;
    ULONG Match = 0;

    /* A disconnect clears and releases the connection port under the LPC lock */
    KeAcquireGuardedMutex(&LpcpLock);
    ConnectionPort = ((PLPCP_PORT_OBJECT)Port)->ConnectionPort;
    if (ConnectionPort)
        ObReferenceObject(ConnectionPort);
    KeReleaseGuardedMutex(&LpcpLock);
    if (!ConnectionPort)
        return 0;

    NameInfo = ObpReferenceNameInfo(OBJECT_TO_OBJECT_HEADER(ConnectionPort));
    if (NameInfo)
    {
        Name.Buffer = NameInfo->Name.Buffer;
        if (NameInfo->Name.Length >= ProcessPrefix.Length)
        {
            Name.Length = Name.MaximumLength = ProcessPrefix.Length;
            if (RtlEqualUnicodeString(&Name, &ProcessPrefix, TRUE))
                Match = PSP_DBG_EXIT_REENTRY_PROCESS;
        }
        if (!Match && (NameInfo->Name.Length >= Prefix.Length))
        {
            Name.Length = Name.MaximumLength = Prefix.Length;
            if (RtlEqualUnicodeString(&Name, &Prefix, TRUE))
                Match = PSP_DBG_EXIT_REENTRY_THREAD;
        }
        ObpDereferenceNameInfo(NameInfo);
    }

    ObDereferenceObject(ConnectionPort);
    return Match;
}
#endif

/*
 * Reads what the exit of a thread needs from its TEB. The TEB is user memory: the process, or another one that
 * holds it open, can take the access to the page away at any time. Then nothing is known: no stack is freed and
 * no handle closed for this thread, both stay until the process ends.
 * The values are the process's own. The free and the close they go to are checked as its own requests are.
 */
static
DECLSPEC_NOINLINE
VOID
PspReadTebAtExit(
    _In_ PTEB Teb,
    _Out_ PBOOLEAN FreeStack,
    _Out_ PVOID *DeallocationStack,
    _Out_ PHANDLE DebugHandle)
{
    _SEH2_TRY
    {
        *FreeStack = (Teb->FreeStackOnTermination != 0);
        *DeallocationStack = Teb->DeallocationStack;
        *DebugHandle = Teb->DbgSsReserved[1];
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        *FreeStack = FALSE;
        *DeallocationStack = NULL;
        *DebugHandle = NULL;
    }
    _SEH2_END;
}

/*
 * FUNCTION: Terminates the current thread
 * See "Windows Internals" - Chapter 13, Page 50-53
 */
VOID
NTAPI
PspExitThread(IN NTSTATUS ExitStatus)
{
    CLIENT_DIED_MSG TerminationMsg;
    NTSTATUS Status;
    PTEB Teb;
    PEPROCESS CurrentProcess;
    PETHREAD Thread, OtherThread, PreviousThread = NULL;
    PVOID DeallocationStack;
    BOOLEAN FreeStack;
    HANDLE DebugHandle;
    SIZE_T Dummy;
    BOOLEAN Last = FALSE;
    PTERMINATION_PORT TerminationPort, NextPort;
    PLIST_ENTRY FirstEntry, CurrentEntry;
    PKAPC Apc;
    PTOKEN PrimaryToken;
    KIRQL OldIrql;
    LONGLONG IoBudget = IOP_THREAD_IO_BUDGET;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    BOOLEAN FreeNativeStack = TRUE;
#endif
#if DBG
    ULONG DbgExitReentry = 0, DbgPortReentry;
#endif
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "ExitStatus: %d\n", ExitStatus);

    /* Get the Current Thread and Process */
    Thread = PsGetCurrentThread();
    CurrentProcess = Thread->ThreadsProcess;
    ASSERT((Thread) == PsGetCurrentThread());

    /* Can't terminate a thread if it attached another process */
    if (KeIsAttachedProcess())
    {
        /* Bugcheck */
        KeBugCheckEx(INVALID_PROCESS_ATTACH_ATTEMPT,
                     (ULONG_PTR)CurrentProcess,
                     (ULONG_PTR)Thread->Tcb.ApcState.Process,
                     (ULONG_PTR)Thread->Tcb.ApcStateIndex,
                     (ULONG_PTR)Thread);
    }

    /* Lower to Passive Level */
    KeLowerIrql(PASSIVE_LEVEL);

    /* Can't be a worker thread */
    if (Thread->ActiveExWorker)
    {
        /* Bugcheck */
        KeBugCheckEx(ACTIVE_EX_WORKER_THREAD_TERMINATION,
                     (ULONG_PTR)Thread,
                     0,
                     0,
                     0);
    }

    /* Can't have pending APCs */
    if (Thread->Tcb.CombinedApcDisable != 0)
    {
        /* Bugcheck */
        KeBugCheckEx(KERNEL_APC_PENDING_DURING_EXIT,
                     0,
                     Thread->Tcb.CombinedApcDisable,
                     0,
                     1);
    }

    /* Lock the thread */
    ExWaitForRundownProtectionRelease(&Thread->RundownProtect);

    /* Cleanup the power state */
    PopCleanupPowerState((PPOWER_STATE)&Thread->Tcb.PowerState);

    /* Call the WMI Callback for Threads */
    //WmiTraceThread(Thread, NULL, FALSE);

    /* Run Thread Notify Routines before we desintegrate the thread */
    PspRunCreateThreadNotifyRoutines(Thread, FALSE);

    /* Release the driver reference of an IoCreateSystemThread thread */
    if (IopSystemThreadCount) IopSystemThreadExit(Thread);

    /* Lock the Process before we modify its thread entries */
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CurrentProcess->ProcessLock);

    /* Decrease the active thread count, and check if it's 0 */
    if (!(--CurrentProcess->ActiveThreads))
    {
        /* Set the delete flag */
        InterlockedOr((PLONG)&CurrentProcess->Flags, PSF_PROCESS_DELETE_BIT);

        /* Remember we are last */
        Last = TRUE;

        /* A request to terminate the process decides its status, also
           when this thread was exiting by itself with a status of its own */
        if (CurrentProcess->TerminateStatusSet)
        {
            CurrentProcess->ExitStatus = CurrentProcess->TerminateStatus;
        }
        /* Check if this termination is due to the thread dying */
        else if (ExitStatus == STATUS_THREAD_IS_TERMINATING)
        {
            /* Check if the last thread was pending */
            if (CurrentProcess->ExitStatus == STATUS_PENDING)
            {
                /* Use the last exit status */
                CurrentProcess->ExitStatus = CurrentProcess->
                                             LastThreadExitStatus;
            }
        }
        else
        {
            /* Just a normal exit, write the code */
            CurrentProcess->ExitStatus = ExitStatus;
        }

        /* Loop all the current threads */
        FirstEntry = &CurrentProcess->ThreadListHead;
        CurrentEntry = FirstEntry->Flink;
        while (FirstEntry != CurrentEntry)
        {
            /* Get the thread on the list */
            OtherThread = CONTAINING_RECORD(CurrentEntry,
                                            ETHREAD,
                                            ThreadListEntry);

            /* Check if it's a thread that's still alive */
            if ((OtherThread != Thread) &&
                !(KeReadStateThread(&OtherThread->Tcb)) &&
                (ObReferenceObjectSafe(OtherThread)))
            {
                /* It's a live thread and we referenced it, unlock process */
                ExReleasePushLockExclusive(&CurrentProcess->ProcessLock);
                KeLeaveCriticalRegion();

                /* Wait on the thread */
                KeWaitForSingleObject(OtherThread,
                                      Executive,
                                      KernelMode,
                                      FALSE,
                                      NULL);

                /* Check if we had a previous thread to dereference */
                if (PreviousThread) ObDereferenceObject(PreviousThread);

                /* Remember the thread and re-lock the process */
                PreviousThread = OtherThread;
                KeEnterCriticalRegion();
                ExAcquirePushLockExclusive(&CurrentProcess->ProcessLock);
            }

            /* Go to the next thread */
            CurrentEntry = CurrentEntry->Flink;
        }
    }
    else if (ExitStatus != STATUS_THREAD_IS_TERMINATING)
    {
        /* Write down the exit status of the last thread to get killed */
        CurrentProcess->LastThreadExitStatus = ExitStatus;
    }

    /* Unlock the Process */
    ExReleasePushLockExclusive(&CurrentProcess->ProcessLock);
    KeLeaveCriticalRegion();

    /* Check if we had a previous thread to dereference */
    if (PreviousThread) ObDereferenceObject(PreviousThread);

    /* Check if the process has a debug port and if this is a user thread */
    if ((CurrentProcess->DebugPort) && !(Thread->SystemThread))
    {
        /* Notify the Debug API. */
        Last ? DbgkExitProcess(CurrentProcess->ExitStatus) :
               DbgkExitThread(ExitStatus);
    }

    /* Check if this is a Critical Thread */
    if ((KdDebuggerEnabled) && (Thread->BreakOnTermination))
    {
        /* Break to debugger */
        PspCatchCriticalBreak("Critical thread 0x%p (in %s) exited\n",
                              Thread,
                              CurrentProcess->ImageFileName);
    }

    /* Check if it's the last thread and this is a Critical Process */
    if ((Last) && (CurrentProcess->BreakOnTermination))
    {
        /* Check if a debugger is here to handle this */
        if (KdDebuggerEnabled)
        {
            /* Break to debugger */
            PspCatchCriticalBreak("Critical process 0x%p (%s) exited\n",
                                  CurrentProcess,
                                  CurrentProcess->ImageFileName);
        }
        else
        {
            /* Bugcheck, we can't allow this */
            KeBugCheckEx(CRITICAL_PROCESS_DIED,
                         (ULONG_PTR)CurrentProcess,
                         0,
                         0,
                         0);
        }
    }

    /* Sanity check */
    ASSERT(Thread->Tcb.CombinedApcDisable == 0);

    /* Process the Termination Ports */
    TerminationPort = Thread->TerminationPort;
    if (TerminationPort)
    {
        /* The entries are sent, released and freed below: none may stay on the thread */
        Thread->TerminationPort = NULL;

        /* Setup the message header */
        RtlZeroMemory(&TerminationMsg, sizeof(TerminationMsg));
        TerminationMsg.h.u2.s2.Type = LPC_CLIENT_DIED;
        TerminationMsg.h.u1.s1.TotalLength = sizeof(TerminationMsg);
        TerminationMsg.h.u1.s1.DataLength = sizeof(TerminationMsg) -
                                            sizeof(PORT_MESSAGE);

        /* Loop each port */
        do
        {
            /* Save the Create Time */
            TerminationMsg.CreateTime = Thread->CreateTime;

            /* Loop trying to send message */
            while (TRUE)
            {
                /* Send the LPC Message */
                Status = LpcRequestPort(TerminationPort->Port,
                                        &TerminationMsg.h);
                if ((Status == STATUS_NO_MEMORY) ||
                    (Status == STATUS_INSUFFICIENT_RESOURCES))
                {
                    /* Wait a bit and try again */
                    KeDelayExecutionThread(KernelMode, FALSE, &ShortTime);
                    continue;
                }
                break;
            }

#if DBG
            DbgPortReentry = PspDbgIsExitReentryPort(TerminationPort->Port);
            if (DbgPortReentry > DbgExitReentry)
                DbgExitReentry = DbgPortReentry;
#endif

            /* Dereference this LPC Port */
            ObDereferenceObject(TerminationPort->Port);

            /* Move to the next one */
            NextPort = TerminationPort->Next;

            /* Free the Termination Port Object */
            ExFreePoolWithTag(TerminationPort, '=TsP');

            /* Keep looping as long as there is a port */
            TerminationPort = NextPort;
        } while (TerminationPort);
    }
    else if (((ExitStatus == STATUS_THREAD_IS_TERMINATING) &&
              (Thread->DeadThread)) ||
             !(Thread->DeadThread))
    {
        /*
         * This case is special and deserves some extra comments. What
         * basically happens here is that this thread doesn't have a termination
         * port, which means that it died before being fully created. Since we
         * still have to notify an LPC Server, we'll use the exception port,
         * which we know exists. However, we need to know how far the thread
         * actually got created. We have three possibilities:
         *
         *  - NtCreateThread returned an error really early: DeadThread is set.
         *  - NtCreateThread managed to create the thread: DeadThread is off.
         *  - NtCreateThread was creating the thread (with DeadThread set,
         *    but the thread got killed prematurely: STATUS_THREAD_IS_TERMINATING
         *    is our exit code.)
         *
         * For the 2 & 3rd scenarios, the thread has been created far enough to
         * warrant notification to the LPC Server.
         */

        /* Setup the message header */
        RtlZeroMemory(&TerminationMsg, sizeof(TerminationMsg));
        TerminationMsg.h.u2.s2.Type = LPC_CLIENT_DIED;
        TerminationMsg.h.u1.s1.TotalLength = sizeof(TerminationMsg);
        TerminationMsg.h.u1.s1.DataLength = sizeof(TerminationMsg) -
                                            sizeof(PORT_MESSAGE);

        /* Make sure the process has an exception port */
        if (CurrentProcess->ExceptionPort)
        {
            /* Save the Create Time */
            TerminationMsg.CreateTime = Thread->CreateTime;

            /* Loop trying to send message */
            while (TRUE)
            {
                /* Send the LPC Message */
                Status = LpcRequestPort(CurrentProcess->ExceptionPort,
                                        &TerminationMsg.h);
                if ((Status == STATUS_NO_MEMORY) ||
                    (Status == STATUS_INSUFFICIENT_RESOURCES))
                {
                    /* Wait a bit and try again */
                    KeDelayExecutionThread(KernelMode, FALSE, &ShortTime);
                    continue;
                }
                break;
            }
        }
    }

#if DBG
    /* The tests only, see PspDbgIsExitReentryPort; once, not from the exit it starts */
    if ((DbgExitReentry == PSP_DBG_EXIT_REENTRY_PROCESS) && (ExitStatus != PSP_DBG_EXIT_REENTRY_STATUS))
    {
        DPRINT1("Ending the process of thread %p during its exit (test port)\n", Thread);
        ZwTerminateProcess(NtCurrentProcess(), PSP_DBG_EXIT_REENTRY_STATUS);
    }
    else if (DbgExitReentry && (ExitStatus != PSP_DBG_EXIT_REENTRY_STATUS))
    {
        DPRINT1("Ending thread %p once more during its exit (test port)\n", Thread);
        ZwTerminateThread(NtCurrentThread(), PSP_DBG_EXIT_REENTRY_STATUS);
    }
#endif

    /* Rundown Win32 Thread if there is one */
    if (Thread->Tcb.Win32Thread) PspW32ThreadCallout(Thread,
                                                     PsW32ThreadCalloutExit);

    /* If we are the last thread and have a W32 Process */
    if ((Last) && (CurrentProcess->Win32Process))
    {
        /* Run it down too */
        PspW32ProcessCallout(CurrentProcess, FALSE);
    }

    /* Make sure Stack Swap is enabled */
    if (!Thread->Tcb.EnableStackSwap)
    {
        /* Stack swap really shouldn't be disabled during exit! */
        KeBugCheckEx(KERNEL_STACK_LOCKED_AT_EXIT, 0, 0, 0, 0);
    }

    /* Cancel I/O for the thread, or leave its port-only requests pending (IopDetachThreadIrp) */
    PspSetCrossThreadFlag(Thread, CT_TERMINATED_BIT);
    IopCancelThreadIo(Thread, &IoBudget);

    /* The last thread also ends the requests that outlived the others, before the address space goes */
    if (Last) IopRundownDetachedIrps(CurrentProcess);

    /* Rundown Timers */
    ExTimerRundown();

    /* Rundown Registry Notifications (NtNotifyChangeKey) */
    CmNotifyRunDown(Thread);

    /* Rundown Mutexes */
    KeRundownThread();

    /* Check if we have a TEB */
    Teb = Thread->Tcb.Teb;
    if (Teb)
    {
        /* Check if the thread is still alive */
        if (!Thread->DeadThread)
        {
            PspReadTebAtExit(Teb, &FreeStack, &DeallocationStack, &DebugHandle);

#if (NTDDI_VERSION < NTDDI_LONGHORN)
            /*
             * See Geoff's comment on FreeStackOnTermination here.
             * https://www.geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/pebteb/teb/index.htm
             */
            /* Check if we need to free its stack */
            if (FreeStack)
            {
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
                FreeNativeStack = FALSE;
#endif
                /* Free the Thread's Stack, the TEB's Deallocation Stack is the Base Address */
                Dummy = 0;
                ZwFreeVirtualMemory(NtCurrentProcess(),
                                    &DeallocationStack,
                                    &Dummy,
                                    MEM_RELEASE);
            }
            else if (Thread->CreationStackAllocation &&
                     !(Thread->CrossThreadFlags & CT_ENDED_BY_PROCESS_EXIT_BIT)
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
                     /* the stacks of a WoW64 thread are released below */
                     && !CurrentProcess->Wow64Process
#endif
                    )
            {
                /*
                 * A thread ended without asking for its stack to go (TerminateThread, or
                 * NtTerminateThread without FreeStackOnTermination): release the stack it was
                 * created with, as Windows does at once (measured on Windows 10, 32-bit and
                 * 64-bit). This runs in the exiting thread, which never returns to user mode.
                 * The base comes from the kernel's record of the creation, and it is released
                 * only while the TEB still names it: a thread that moved to another stack
                 * (fibers) or replaced its stack keeps today's behaviour (nothing is released).
                 * The free is checked as the process's own NtFreeVirtualMemory is (private
                 * memory only, from the base of its allocation, never the PEB or a TEB).
                 */
                if (DeallocationStack == Thread->CreationStackAllocation)
                {
                    Dummy = 0;
                    ZwFreeVirtualMemory(NtCurrentProcess(),
                                        &DeallocationStack,
                                        &Dummy,
                                        MEM_RELEASE);
                }
            }
#endif
            /* Free the debug handle */
            if (DebugHandle) ObCloseHandle(DebugHandle, UserMode);
        }

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (CurrentProcess->Wow64Process && !Thread->DeadThread)
        {
            PVOID NativeStack = NULL, GuestStack = NULL;
            /* Both stacks belong to this thread. The native stack cannot be
             * released by guest ExitThread; forced exits also arrive here.
             * Not those of a thread whose creation failed after it was
             * inserted: the caller of NtCreateThread still owns them and
             * releases them, and other memory can be at the address by now. */
            _SEH2_TRY
            {
                /* RtlExitUserThread on a native helper already released this
                 * allocation above. Do not release a new allocation which
                 * another thread may have placed at the same address. */
                NativeStack = Teb->DeallocationStack;
                GuestStack = UlongToPtr(PS_GET_TEB32_FROM_TEB(Teb)->DeallocationStack);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { }
            _SEH2_END;
            /* A thread that the exit of its process ended keeps both stacks:
             * the DLL detach of the exit still runs, and the stacks go with
             * the address space (as on Windows, measured on Windows 10). A
             * thread that ended itself or was ended by TerminateThread in a
             * process that goes on loses them here, as on Windows. */
            if (Thread->CrossThreadFlags & CT_ENDED_BY_PROCESS_EXIT_BIT)
                GuestStack = NativeStack = NULL;
            Dummy = 0;
            if (GuestStack && GuestStack != NativeStack)
                ZwFreeVirtualMemory(NtCurrentProcess(), &GuestStack, &Dummy, MEM_RELEASE);
            Dummy = 0;
            if (NativeStack && FreeNativeStack)
                ZwFreeVirtualMemory(NtCurrentProcess(), &NativeStack, &Dummy, MEM_RELEASE);
        }
#endif
        /* Decommit the TEB */
        MmDeleteTeb(CurrentProcess, Teb);

        /* NtCurrentTeb() reads the TEB pointer of the PCR, which the context
           switch loaded from the thread: clear both, or kernel code that runs
           later in this thread (object deletion from ObKillProcess, for one)
           would write its last error into the freed TEB */
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        Thread->Tcb.Teb = NULL;
#ifdef _M_IX86
        /* also the GDT entry of the TEB selector (fs:), as the context switch does */
        KiSetTebBase(KeGetPcr(), NULL);
#else
        KeGetPcr()->NtTib.Self = NULL;
#endif
        KeLowerIrql(OldIrql);
    }

    /* Free LPC Data */
    LpcExitThread(Thread);

    /* Save the exit status and exit time */
    Thread->ExitStatus = ExitStatus;
    KeQuerySystemTime(&Thread->ExitTime);

    /* Sanity check */
    ASSERT(Thread->Tcb.CombinedApcDisable == 0);

    /* Check if this is the final thread or not */
    if (Last)
    {
        /* Set the process exit time */
        CurrentProcess->ExitTime = Thread->ExitTime;

        /* Exit the process */
        PspExitProcess(TRUE, CurrentProcess);

        /* Get the process token and check if we need to audit */
        PrimaryToken = PsReferencePrimaryToken(CurrentProcess);
        if (SeDetailedAuditingWithToken(PrimaryToken))
        {
            /* Audit the exit */
            SeAuditProcessExit(CurrentProcess);
        }

        /* Dereference the process token */
        ObFastDereferenceObject(&CurrentProcess->Token, PrimaryToken);

        /* Check if this is a VDM Process and rundown the VDM DPCs if so */
        if (CurrentProcess->VdmObjects) { /* VdmRundownDpcs(CurrentProcess); */ }

        /* Kill the process in the Object Manager */
        ObKillProcess(CurrentProcess);

        /* Check if we have a section object */
        if (CurrentProcess->SectionObject)
        {
            /* Dereference and clear the Section Object */
            ObDereferenceObject(CurrentProcess->SectionObject);
            CurrentProcess->SectionObject = NULL;
        }
    }

    /*
     * Requests this thread issued since IoCancelThreadIo above (a driver that
     * builds an IRP while the handles are closed, and does not wait for it)
     * are still on its list. Once APC queueing is off below, their completion
     * could not reach the thread, and they would stay linked to it after it is
     * gone: cancel and wait for them again while the thread still takes APCs,
     * within what is left of the budget of the first drain. Only this thread
     * adds to its list, so it stays empty from here on.
     */
    if (!IsListEmpty(&Thread->IrpList)) IopCancelThreadIo(Thread, &IoBudget);

    /* Disable APCs */
    KeEnterCriticalRegion();

    /* Disable APC queueing, force a resumption */
    Thread->Tcb.ApcQueueable = FALSE;
    KeForceResumeThread(&Thread->Tcb);

    /* Re-enable APCs */
    KeLeaveCriticalRegion();

    /* Flush the User APCs */
    FirstEntry = KeFlushQueueApc(&Thread->Tcb, UserMode);
    if (FirstEntry)
    {
        /* Start with the first entry */
        CurrentEntry = FirstEntry;
        do
        {
           /* Get the APC */
           Apc = CONTAINING_RECORD(CurrentEntry, KAPC, ApcListEntry);

           /* Move to the next one */
           CurrentEntry = CurrentEntry->Flink;

           /* Rundown the APC or de-allocate it */
           if (Apc->RundownRoutine)
           {
              /* Call its own routine */
              Apc->RundownRoutine(Apc);
           }
           else
           {
              /* Do it ourselves */
              ExFreePool(Apc);
           }
        }
        while (CurrentEntry != FirstEntry);
    }

    /* Clean address space if this was the last thread */
    if (Last) MmCleanProcessAddressSpace(CurrentProcess);

    /* Tell the job only now: a waiter on its completion port must find the
       image file of the exited process no longer mapped and deletable */
    if (Last && CurrentProcess->Job)
    {
        /* Remove the process from the job */
        PspExitProcessFromJob(CurrentProcess);
    }

    /* Call the Lego routine */
    if (Thread->Tcb.LegoData) PspRunLegoRoutine(&Thread->Tcb);

    /* Flush the APC queue, which should be empty */
    FirstEntry = KeFlushQueueApc(&Thread->Tcb, KernelMode);
    if ((FirstEntry) || (Thread->Tcb.CombinedApcDisable != 0))
    {
        /* Bugcheck time */
        KeBugCheckEx(KERNEL_APC_PENDING_DURING_EXIT,
                     (ULONG_PTR)FirstEntry,
                     Thread->Tcb.CombinedApcDisable,
                     KeGetCurrentIrql(),
                     0);
    }

    /* Signal the process if this was the last thread */
    if (Last) KeSetProcess(&CurrentProcess->Pcb, 0, FALSE);

    /* Terminate the Thread from the Scheduler */
    KeTerminateThread(0);
}

VOID
NTAPI
PsExitSpecialApc(IN PKAPC Apc,
                 IN OUT PKNORMAL_ROUTINE* NormalRoutine,
                 IN OUT PVOID* NormalContext,
                 IN OUT PVOID* SystemArgument1,
                 IN OUT PVOID* SystemArgument2)
{
    NTSTATUS Status;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG,
            "Apc: %p SystemArgument2: %p\n", Apc, SystemArgument2);

    /* Don't do anything unless we are in User-Mode */
    if (Apc->SystemArgument2)
    {
        /* Free the APC */
        Status = PtrToUlong(Apc->NormalContext);
        PspExitApcRundown(Apc);

        /* Terminate the Thread */
        PspExitThread(Status);
    }
}

VOID
NTAPI
PspExitNormalApc(IN PVOID NormalContext,
                 IN PVOID SystemArgument1,
                 IN PVOID SystemArgument2)
{
    PKAPC Apc = (PKAPC)SystemArgument1;
    PETHREAD Thread = PsGetCurrentThread();
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "SystemArgument2: %p\n", SystemArgument2);

    /* This should never happen */
    ASSERT(!(((ULONG_PTR)SystemArgument2) & 1));

    /* If we're here, this is not a System Thread, so kill it from User-Mode */
    KeInitializeApc(Apc,
                    &Thread->Tcb,
                    OriginalApcEnvironment,
                    PsExitSpecialApc,
                    PspExitApcRundown,
                    PspExitNormalApc,
                    UserMode,
                    NormalContext);

    /* Now insert the APC with the User-Mode Flag */
    if (!(KeInsertQueueApc(Apc,
                           Apc,
                           (PVOID)((ULONG_PTR)SystemArgument2 | 1),
                           2)))
    {
        /* Failed to insert, free the APC */
        PspExitApcRundown(Apc);
    }

    /* Set the APC Pending flag */
    Thread->Tcb.ApcState.UserApcPending = TRUE;
}

/*
 * See "Windows Internals" - Chapter 13, Page 49
 */
NTSTATUS
NTAPI
PspTerminateThreadByPointer(IN PETHREAD Thread,
                            IN NTSTATUS ExitStatus,
                            IN BOOLEAN bSelf)
{
    PKAPC Apc;
    NTSTATUS Status = STATUS_SUCCESS;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "Thread: %p ExitStatus: %d\n", Thread, ExitStatus);
    PSREFTRACE(Thread);

    /* Check if this is a Critical Thread, and Bugcheck */
    if (Thread->BreakOnTermination)
    {
        /* Break to debugger */
        PspCatchCriticalBreak("Terminating critical thread 0x%p (in %s)\n",
                              Thread,
                              Thread->ThreadsProcess->ImageFileName);
    }

    /* Check if we are already inside the thread */
    if ((bSelf) || (PsGetCurrentThread() == Thread))
    {
        /* This should only happen at passive */
        ASSERT_IRQL_EQUAL(PASSIVE_LEVEL);

        /*
         * The exit of this thread runs already when it waited for the thread's
         * rundown protection, which nothing else does. Code that the exit calls
         * back, user code from the win32k thread cleanup, may still end the
         * thread or its process: the exit must not start again from there (it
         * would release the thread's resources twice and never return to the
         * first one). It goes on when the callback returns.
         */
        if (PspIsThreadExitStarted(Thread))
            return STATUS_THREAD_IS_TERMINATING;

        /* Mark it as terminated */
        PspSetCrossThreadFlag(Thread, CT_TERMINATED_BIT);

        /* Directly terminate the thread */
        PspExitThread(ExitStatus);
    }

    /* This shouldn't be a system thread */
    if (Thread->SystemThread) return STATUS_ACCESS_DENIED;

    /* Allocate the APC */
    Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), TAG_TERMINATE_APC);
    if (!Apc) return STATUS_INSUFFICIENT_RESOURCES;

    /* Set the Terminated Flag atomically (a bit another thread sets at the same time stays set),
       and check if it was already set while we were running */
    if (!(PspSetCrossThreadFlag(Thread, CT_TERMINATED_BIT) & CT_TERMINATED_BIT))
    {
        /* Initialize a Kernel Mode APC to Kill the Thread */
        KeInitializeApc(Apc,
                        &Thread->Tcb,
                        OriginalApcEnvironment,
                        PsExitSpecialApc,
                        PspExitApcRundown,
                        PspExitNormalApc,
                        KernelMode,
                        UlongToPtr(ExitStatus));

        /* Insert it into the APC Queue */
        if (!KeInsertQueueApc(Apc, Apc, NULL, 2))
        {
            /* The APC was already in the queue, fail */
            Status = STATUS_UNSUCCESSFUL;
        }
        else
        {
            /*
             * Forcefully resume the thread so a suspended target runs its
             * kill APC. A resume alone does not wake a thread blocked in an
             * *alertable* wait inside a critical or guarded region
             * (KernelApcDisable != 0): KiInsertQueueApc correctly defers the
             * normal exit APC while APCs are disabled, and nothing else breaks
             * the wait, so the thread never leaves its region, never runs the
             * deferred exit APC, and never exits. A driver may park a worker in
             * an alertable KernelMode wait (for example a user-mode file-system
             * server blocked in its IOQ) and rely on termination interrupting
             * it. Alert the terminating thread so any such alertable wait
             * returns STATUS_ALERTED, letting the thread break out of its
             * critical region so its deferred exit-APC can run. KeAlertThread
             * only unwaits a thread already in an alertable wait of a
             * compatible mode; otherwise it just records the alert, so
             * non-alertable waiters are untouched.
             */
            KeForceResumeThread(&Thread->Tcb);
            KeAlertThread(&Thread->Tcb, KernelMode);

            /*
             * A terminating thread only has its kernel exit path left to run
             * (the exit APC, handle and address space teardown), but it can
             * run it only when the scheduler gives it a CPU. A thread of an
             * idle or background priority class (Firefox runs its content
             * processes that way) that is ready while normal-priority threads
             * keep every CPU busy waits in its ready queue for the balance
             * set manager, which boosts a few threads per CPU per scan, so
             * TerminateProcess on a process with many such threads could leave
             * it alive for minutes. Raise the thread to the lowest real-time
             * priority so that it exits promptly; it does not decay, and the
             * thread never returns to user mode.
             */
            KeSetPriorityThread(&Thread->Tcb, LOW_REALTIME_PRIORITY);
            return Status;
        }
    }

    /* We failed, free the APC */
    ExFreePoolWithTag(Apc, TAG_TERMINATE_APC);

    /* Return Status */
    return Status;
}

/*
 * Terminates the current process from a context that holds a critical region
 * (for example an object CloseProcedure, which the object manager always
 * invokes inside ObpCloseHandle's critical region). PspExitThread must run on
 * the current thread at PASSIVE_LEVEL with APCs enabled, so it cannot be
 * called directly here: doing so exits the thread with CombinedApcDisable != 0
 * and bugchecks 0x20 (KERNEL_APC_PENDING_DURING_EXIT).
 *
 * Instead the other threads are terminated the usual way (queuing their kill
 * APCs is safe), and the current thread is terminated through a queued kernel
 * APC. That APC is delivered only once the caller's critical region unwinds
 * and APCs are re-enabled, after which it exits this thread cleanly, mirroring
 * how a thread kills another thread but applied to ourselves.
 */
NTSTATUS
NTAPI
PspTerminateCurrentProcessDeferred(IN NTSTATUS ExitStatus)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PETHREAD CurrentThread = PsGetCurrentThread();
    PETHREAD Thread;
    PKAPC Apc;
    PAGED_CODE();

    /* Record the status before any thread is told to exit */
    PspSetProcessTerminateStatus(Process, ExitStatus);

    /* Flag the process for deletion */
    InterlockedOr((PLONG)&Process->Flags, PSF_PROCESS_DELETE_BIT);

    /* Terminate every other thread now; their kill APCs fire in their own
       context, so queuing them while we hold a critical region is fine */
    Thread = PsGetNextProcessThread(Process, NULL);
    while (Thread)
    {
        if (Thread != CurrentThread)
            PspTerminateThreadByPointer(Thread, ExitStatus, FALSE);
        Thread = PsGetNextProcessThread(Process, Thread);
    }

    /* Queue our own exit as a kernel APC instead of exiting inline */
    Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), TAG_TERMINATE_APC);
    if (!Apc) return STATUS_INSUFFICIENT_RESOURCES;

    /* Set the Terminated flag atomically, unless somebody already did */
    if (!(PspSetCrossThreadFlag(CurrentThread, CT_TERMINATED_BIT) & CT_TERMINATED_BIT))
    {
        /* Initialize the kill APC and queue it to ourselves */
        KeInitializeApc(Apc,
                        &CurrentThread->Tcb,
                        OriginalApcEnvironment,
                        PsExitSpecialApc,
                        PspExitApcRundown,
                        PspExitNormalApc,
                        KernelMode,
                        UlongToPtr(ExitStatus));

        if (KeInsertQueueApc(Apc, Apc, NULL, 2))
        {
            /* Queued: it is delivered once the caller leaves its critical
               region, exiting this thread then */
            return STATUS_SUCCESS;
        }
    }

    /* Already terminating or the APC could not be queued; drop the APC */
    ExFreePoolWithTag(Apc, TAG_TERMINATE_APC);
    return STATUS_SUCCESS;
}

BOOLEAN
NTAPI
PspIsProcessExiting(IN PEPROCESS Process)
{
    return Process->Flags & PSF_PROCESS_EXITING_BIT;
}

VOID
NTAPI
PspExitProcess(IN BOOLEAN LastThread,
               IN PEPROCESS Process)
{
    ULONG Actual;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG,
            "LastThread: %u Process: %p\n", LastThread, Process);
    PSREFTRACE(Process);

    /* Set Process Exit flag */
    InterlockedOr((PLONG)&Process->Flags, PSF_PROCESS_EXITING_BIT);

    /* Check if we are the last thread */
    if (LastThread)
    {
        /* Notify the WMI Process Callback */
        //WmiTraceProcess(Process, FALSE);

        /* Run the Notification Routines */
        PspRunCreateProcessNotifyRoutines(Process, FALSE);
    }

    /* Cleanup the power state */
    PopCleanupPowerState((PPOWER_STATE)&Process->Pcb.PowerState);

    /* Clear the security port */
    if (!Process->SecurityPort)
    {
        /* So we don't double-dereference */
        Process->SecurityPort = (PVOID)1;
    }
    else if (Process->SecurityPort != (PVOID)1)
    {
        /* Dereference it */
        ObDereferenceObject(Process->SecurityPort);
        Process->SecurityPort = (PVOID)1;
    }

    /* Check if we are the last thread */
    if (LastThread)
    {
        /* Check if we have to set the Timer Resolution */
        if (Process->SetTimerResolution)
        {
            /* Set it to default */
            ZwSetTimerResolution(KeMaximumIncrement, 0, &Actual);
        }

        if (Process->Job)
        {
            ExEnterCriticalRegionAndAcquireResourceExclusive(&Process->Job->JobLock);

            /* Check if we are part of a job that has a completion port
               and do I/O completion if needed */
            if (Process->Job->CompletionPort &&
                !FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE))
            {
                (VOID)PspSendJobMessageLocked(Process->Job,
                                              JOB_OBJECT_MSG_EXIT_PROCESS,
                                              Process->UniqueProcessId,
                                              FALSE);
            }

            ExReleaseResourceAndLeaveCriticalRegion(&Process->Job->JobLock);
        }

        /* FIXME: Notify the Prefetcher */
    }
    else
    {
        /* Clear process' address space here */
        MmCleanProcessAddressSpace(Process);
    }
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsTerminateSystemThread(IN NTSTATUS ExitStatus)
{
    PETHREAD Thread = PsGetCurrentThread();

    /* Make sure this is a system thread */
    if (!Thread->SystemThread) return STATUS_INVALID_PARAMETER;

    /* Terminate it for real */
    return PspTerminateThreadByPointer(Thread, ExitStatus, TRUE);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtTerminateProcess(IN HANDLE ProcessHandle OPTIONAL,
                   IN NTSTATUS ExitStatus)
{
    NTSTATUS Status;
    PEPROCESS Process, CurrentProcess = PsGetCurrentProcess();
    PETHREAD Thread, CurrentThread = PsGetCurrentThread();
    BOOLEAN KillByHandle;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG,
            "ProcessHandle: %p ExitStatus: %d\n", ProcessHandle, ExitStatus);

    /* Were we passed a process handle? */
    if (ProcessHandle)
    {
        /* Yes we were, use it */
        KillByHandle = TRUE;
    }
    else
    {
        /* We weren't... we assume this is suicide */
        KillByHandle = FALSE;
        ProcessHandle = NtCurrentProcess();
    }

    /* Get the Process Object */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_TERMINATE,
                                       PsProcessType,
                                       KeGetPreviousMode(),
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status)) return(Status);

    /* Check if this is a Critical Process, and Bugcheck */
    if (Process->BreakOnTermination)
    {
        /* Break to debugger */
        PspCatchCriticalBreak("Terminating critical process 0x%p (%s)\n",
                              Process,
                              Process->ImageFileName);
    }

    /* Lock the Process */
    if (!ExAcquireRundownProtection(&Process->RundownProtect))
    {
        /* Failed to lock, fail */
        ObDereferenceObject(Process);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    /* Set the delete flag, unless the process is comitting suicide */
    if (KillByHandle)
    {
        /*
         * Record the status before any thread is told to exit. Not for the
         * call without a handle: it ends only the other threads (ExitProcess
         * makes it before the DLLs are told), and the process goes on.
         */
        PspSetProcessTerminateStatus(Process, ExitStatus);
        PspSetProcessFlag(Process, PSF_PROCESS_DELETE_BIT);
    }

    /* Get the first thread */
    Status = STATUS_NOTHING_TO_TERMINATE;
    Thread = PsGetNextProcessThread(Process, NULL);
    if (Thread)
    {
        /* We know we have at least a thread */
        Status = STATUS_SUCCESS;

        /* Loop and kill the others */
        do
        {
            /* Ensure it's not ours*/
            if (Thread != CurrentThread)
            {
                /*
                 * The call without a handle is the first step of a process
                 * exit: the DLLs of the process are told afterwards, and may
                 * still use what lies in the stacks of the threads ended here
                 * (Windows keeps those stacks mapped until the address space
                 * goes). Mark the thread so that its exit leaves its stacks.
                 */
                if (!KillByHandle)
                    PspSetCrossThreadFlag(Thread, CT_ENDED_BY_PROCESS_EXIT_BIT);

                /* Kill it */
                PspTerminateThreadByPointer(Thread, ExitStatus, FALSE);
            }

            /* Move to the next thread */
            Thread = PsGetNextProcessThread(Process, Thread);
        } while (Thread);
    }

    /* Unlock the process */
    ExReleaseRundownProtection(&Process->RundownProtect);

    /* Check if we are killing ourselves */
    if (Process == CurrentProcess)
    {
        /* Also make sure the caller gave us our handle */
        if (KillByHandle)
        {
            /* Dereference the process */
            ObDereferenceObject(Process);

            /* Terminate ourselves */
            PspTerminateThreadByPointer(CurrentThread, ExitStatus, TRUE);

            /*
             * That returns only when the exit of this thread runs already (code
             * that the exit called back ended its process): the other threads
             * were told to end, and this one goes on with its exit. The rest of
             * this function still uses the process and drops the reference
             * once more: take it back. The thread holds a reference on its
             * process, so the object is still there.
             */
            ObReferenceObject(Process);
        }
    }
    else if (ExitStatus == DBG_TERMINATE_PROCESS)
    {
        /* Disable debugging on this process */
        DbgkClearProcessDebugObject(Process, NULL);
    }

    /* Check if there was nothing to terminate, or if we have a Debug Port */
    if ((Status == STATUS_NOTHING_TO_TERMINATE) ||
        ((Process->DebugPort) && (KillByHandle)))
    {
        /* Clear the handle table */
        ObClearProcessHandleTable(Process);

        /* Return status now */
        Status = STATUS_SUCCESS;
    }

    /* Decrease the reference count we added */
    ObDereferenceObject(Process);

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
NtTerminateThread(IN HANDLE ThreadHandle,
                  IN NTSTATUS ExitStatus)
{
    PETHREAD Thread;
    PETHREAD CurrentThread = PsGetCurrentThread();
    NTSTATUS Status;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG,
            "ThreadHandle: %p ExitStatus: %d\n", ThreadHandle, ExitStatus);

    /* Handle the special NULL case */
    if (!ThreadHandle)
    {
        /* Check if we're the only thread left */
        if (PsGetCurrentProcess()->ActiveThreads == 1)
        {
            /* This is invalid */
            return STATUS_CANT_TERMINATE_SELF;
        }

        /* Terminate us directly */
        goto TerminateSelf;
    }
    else if (ThreadHandle == NtCurrentThread())
    {
TerminateSelf:
        /* Terminate this thread */
        return PspTerminateThreadByPointer(CurrentThread,
                                           ExitStatus,
                                           TRUE);
    }

    /* We are terminating another thread, get the Thread Object */
    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       THREAD_TERMINATE,
                                       PsThreadType,
                                       KeGetPreviousMode(),
                                       (PVOID*)&Thread,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Check to see if we're running in the same thread */
    if (Thread != CurrentThread)
    {
        /* Terminate it */
        Status = PspTerminateThreadByPointer(Thread, ExitStatus, FALSE);

        /* Dereference the Thread and return */
        ObDereferenceObject(Thread);
    }
    else
    {
        /* Dereference the thread and terminate ourselves */
        ObDereferenceObject(Thread);
        goto TerminateSelf;
    }

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
NtRegisterThreadTerminatePort(IN HANDLE PortHandle)
{
    NTSTATUS Status;
    PTERMINATION_PORT TerminationPort;
    PVOID TerminationLpcPort;
    PETHREAD Thread;
    PAGED_CODE();
    PSTRACE(PS_KILL_DEBUG, "PortHandle: %p\n", PortHandle);

    /* Get the Port */
    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_ALL_ACCESS,
                                       LpcPortObjectType,
                                       KeGetPreviousMode(),
                                       &TerminationLpcPort,
                                       NULL);
    if (!NT_SUCCESS(Status)) return(Status);

    /* Allocate the Port and make sure it suceeded */
    TerminationPort = ExAllocatePoolWithTag(NonPagedPool,
                                            sizeof(TERMINATION_PORT),
                                            '=TsP');
    if(TerminationPort)
    {
        /* Associate the Port */
        Thread = PsGetCurrentThread();
        TerminationPort->Port = TerminationLpcPort;
        TerminationPort->Next = Thread->TerminationPort;
        Thread->TerminationPort = TerminationPort;

        /* Return success */
        return STATUS_SUCCESS;
    }

    /* Dereference and Fail */
    ObDereferenceObject(TerminationLpcPort);
    return STATUS_INSUFFICIENT_RESOURCES;
}

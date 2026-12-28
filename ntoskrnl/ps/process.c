/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ps/process.c
 * PURPOSE:         Process Manager: Process Management
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Thomas Weidenmueller (w3seek@reactos.org
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* How many times a create into another session picks a member of it before giving up */
#define PSP_SESSION_JOIN_TRIES 3

/* GLOBALS *******************************************************************/

extern ULONG PsMinimumWorkingSet, PsMaximumWorkingSet;

POBJECT_TYPE PsProcessType = NULL;

LIST_ENTRY PsActiveProcessHead;
KGUARDED_MUTEX PspActiveProcessMutex;

LARGE_INTEGER ShortPsLockDelay;

ULONG PsRawPrioritySeparation;
ULONG PsPrioritySeparation;
CHAR PspForegroundQuantum[3];

/*
 * The process that owns the foreground window, as the window manager reports it through
 * PsSetProcessPriorityByClass. Not referenced: win32k holds a reference on it until it
 * reports another process (or none) here. Other requests for the foreground or background
 * class (CSRSS: new process, console focus changes) do not change it.
 */
PEPROCESS volatile PspForegroundWindowProcess;

/* Fixed quantum table */
CHAR PspFixedQuantums[6] =
{
    /* Short quantums */
    3 * 6, /* Level 1 */
    3 * 6, /* Level 2 */
    3 * 6, /* Level 3 */

    /* Long quantums */
    6 * 6, /* Level 1 */
    6 * 6, /* Level 2 */
    6 * 6  /* Level 3 */
};

/* Variable quantum table */
CHAR PspVariableQuantums[6] =
{
    /* Short quantums */
    1 * 6, /* Level 1 */
    2 * 6, /* Level 2 */
    3 * 6, /* Level 3 */

    /* Long quantums */
    2 * 6, /* Level 1 */
    4 * 6, /* Level 2 */
    6 * 6  /* Level 3 */
};

/* Priority table */
KPRIORITY PspPriorityTable[PROCESS_PRIORITY_CLASS_ABOVE_NORMAL + 1] =
{
    8,
    4,
    8,
    13,
    24,
    6,
    10
};

/* PRIVATE FUNCTIONS *********************************************************/

NTSTATUS
NTAPI
PspProcessOpen(
    _In_ OB_OPEN_REASON Reason,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_opt_ PEPROCESS Process,
    _In_ PVOID ObjectBody,
    _Inout_ PACCESS_MASK GrantedAccess,
    _In_ ULONG HandleCount)
{
    if (*GrantedAccess & PROCESS_QUERY_INFORMATION)
    {
        *GrantedAccess |= PROCESS_QUERY_LIMITED_INFORMATION;
    }
    else if ((*GrantedAccess & (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)) == (PROCESS_VM_OPERATION | PROCESS_VM_WRITE))
    {
        /*
         * Measured on Windows Server 2022 (OpenProcess for every combination of the 14 rights that are
         * specific to a process): the pair of PROCESS_VM_OPERATION and PROCESS_VM_WRITE also carries
         * PROCESS_QUERY_LIMITED_INFORMATION, neither right alone does. GENERIC_WRITE (0x20bea) is
         * granted as 0x23bea for that reason (and for PROCESS_SET_LIMITED_INFORMATION, 0x2000).
         */
        *GrantedAccess |= PROCESS_QUERY_LIMITED_INFORMATION;
    }

    /* As on Windows 8 and later (measured on Windows Server 2022: PROCESS_SET_INFORMATION is granted as 0x2200):
     * the set right carries PROCESS_SET_LIMITED_INFORMATION */
    if (*GrantedAccess & PROCESS_SET_INFORMATION)
    {
        *GrantedAccess |= PROCESS_SET_LIMITED_INFORMATION;
    }

    return STATUS_SUCCESS;
}

PETHREAD
NTAPI
PsGetNextProcessThread(IN PEPROCESS Process,
                       IN PETHREAD Thread OPTIONAL)
{
    PETHREAD FoundThread = NULL;
    PLIST_ENTRY ListHead, Entry;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "Process: %p Thread: %p\n", Process, Thread);

    /* Lock the process */
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&Process->ProcessLock);

    /* Check if we're already starting somewhere */
    if (Thread)
    {
        /* Start where we left off */
        Entry = Thread->ThreadListEntry.Flink;
    }
    else
    {
        /* Start at the beginning */
        Entry = Process->ThreadListHead.Flink;
    }

    /* Set the list head and start looping */
    ListHead = &Process->ThreadListHead;
    while (ListHead != Entry)
    {
        /* Get the Thread */
        FoundThread = CONTAINING_RECORD(Entry, ETHREAD, ThreadListEntry);

        /* Safe reference the thread */
        if (ObReferenceObjectSafe(FoundThread)) break;

        /* Nothing found, keep looping */
        FoundThread = NULL;
        Entry = Entry->Flink;
    }

    /* Unlock the process */
    ExReleasePushLockShared(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    /* Check if we had a starting thread, and dereference it */
    if (Thread) ObDereferenceObject(Thread);

    /* Return what we found */
    return FoundThread;
}

static
PEPROCESS
NTAPI
PsGetNextProcessEx(_In_opt_ PEPROCESS OldProcess, _In_ BOOLEAN Reverse)
{
    PLIST_ENTRY Entry;
    PEPROCESS FoundProcess = NULL;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p\n", OldProcess);

    /* Acquire the Active Process Lock */
    KeAcquireGuardedMutex(&PspActiveProcessMutex);

    /* Check if we're already starting somewhere */
    if (OldProcess)
    {
        /* Start where we left off and move to the next/previous process */
        Entry = Reverse ? OldProcess->ActiveProcessLinks.Blink :
                          OldProcess->ActiveProcessLinks.Flink;
    }
    else
    {
        /* Start at the beginning (or end) */
        Entry = Reverse ? PsActiveProcessHead.Blink :
                          PsActiveProcessHead.Flink;
    }

    /* Loop the process list */
    while (Entry != &PsActiveProcessHead)
    {
        /* Get the process */
        FoundProcess = CONTAINING_RECORD(Entry, EPROCESS, ActiveProcessLinks);

        /* Reference the process */
        if (ObReferenceObjectSafe(FoundProcess)) break;

        /* Nothing found, keep trying */
        FoundProcess = NULL;
        Entry = Reverse ? Entry->Blink : Entry->Flink;
    }

    /* Release the lock */
    KeReleaseGuardedMutex(&PspActiveProcessMutex);

    /* Dereference the Process we had referenced earlier */
    if (OldProcess) ObDereferenceObject(OldProcess);
    return FoundProcess;
}

PEPROCESS
NTAPI
PsGetNextProcess(_In_opt_ PEPROCESS OldProcess)
{
    return PsGetNextProcessEx(OldProcess, FALSE);
}

KPRIORITY
NTAPI
PspComputeQuantumAndPriority(IN PEPROCESS Process,
                             IN PSPROCESSPRIORITYMODE Mode,
                             OUT PUCHAR Quantum)
{
    ULONG i;
    UCHAR LocalQuantum, MemoryPriority;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p Mode: %lx\n", Process, Mode);

    /* Check if this is a foreground process */
    if (Mode == PsProcessPriorityForeground)
    {
        /* Set the memory priority and use priority separation */
        MemoryPriority = MEMORY_PRIORITY_FOREGROUND;
        i = PsPrioritySeparation;
    }
    else
    {
        /* Set the background memory priority and no separation */
        MemoryPriority = MEMORY_PRIORITY_BACKGROUND;
        i = 0;
    }

    /* Make sure that the process mode isn't spinning */
    if (Mode != PsProcessPrioritySpinning)
    {
        /* Set the priority */
        MmSetMemoryPriorityProcess(Process, MemoryPriority);
    }

    /* Make sure that the process isn't idle */
    if (Process->PriorityClass != PROCESS_PRIORITY_CLASS_IDLE)
    {
        /* Does the process have a job? */
        if ((Process->Job) && (PspUseJobSchedulingClasses))
        {
            /* Use job quantum */
            LocalQuantum = PspJobSchedulingClasses[Process->Job->
                                                   SchedulingClass];
        }
        else
        {
            /* Use calculated quantum */
            LocalQuantum = PspForegroundQuantum[i];
        }
    }
    else
    {
        /* Process is idle, use default quantum */
        LocalQuantum = 6;
    }

    /* Return quantum to caller */
    *Quantum = LocalQuantum;

    /* Return priority */
    return PspPriorityTable[Process->PriorityClass];
}

VOID
NTAPI
PsChangeQuantumTable(IN BOOLEAN Immediate,
                     IN ULONG PrioritySeparation)
{
    PEPROCESS Process = NULL;
    ULONG i;
    UCHAR Quantum;
    PCHAR QuantumTable;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "%lx PrioritySeparation: %lx\n", Immediate, PrioritySeparation);

    /* Write the current priority separation */
    PsPrioritySeparation = PspPrioritySeparationFromMask(PrioritySeparation);

    /* Normalize it if it was too high */
    if (PsPrioritySeparation == 3) PsPrioritySeparation = 2;

    /* Get the quantum table to use */
    if (PspQuantumTypeFromMask(PrioritySeparation) == PSP_VARIABLE_QUANTUMS)
    {
        /* Use a variable table */
        QuantumTable = PspVariableQuantums;
    }
    else if (PspQuantumTypeFromMask(PrioritySeparation) == PSP_FIXED_QUANTUMS)
    {
        /* Use fixed table */
        QuantumTable = PspFixedQuantums;
    }
    else
    {
        /* Use default for the type of system we're on */
        QuantumTable = MmIsThisAnNtAsSystem() ? PspFixedQuantums : PspVariableQuantums;
    }

    /* Now check if we should use long or short */
    if (PspQuantumLengthFromMask(PrioritySeparation) == PSP_LONG_QUANTUMS)
    {
        /* Use long quantums */
        QuantumTable += 3;
    }
    else if (PspQuantumLengthFromMask(PrioritySeparation) == PSP_SHORT_QUANTUMS)
    {
        /* Keep existing table */
        NOTHING;
    }
    else
    {
        /* Use default for the type of system we're on */
        QuantumTable += MmIsThisAnNtAsSystem() ? 3 : 0;
    }

    /* Check if we're using long fixed quantums */
    if (QuantumTable == &PspFixedQuantums[3])
    {
        /* Use Job scheduling classes */
         PspUseJobSchedulingClasses = TRUE;
    }
    else
    {
        /* Otherwise, we don't */
        PspUseJobSchedulingClasses = FALSE;
    }

    /* Copy the selected table into the Foreground Quantum table */
    RtlCopyMemory(PspForegroundQuantum,
                  QuantumTable,
                  sizeof(PspForegroundQuantum));

    /* Check if we should apply these changes real-time */
    if (Immediate)
    {
        /* We are...loop every process */
        Process = PsGetNextProcess(Process);
        while (Process)
        {
            /* Use the priority separation if this is a foreground process */
            i = (Process->Vm.Flags.MemoryPriority ==
                 MEMORY_PRIORITY_BACKGROUND) ?
                 0: PsPrioritySeparation;

            /* Make sure that the process isn't idle */
            if (Process->PriorityClass != PROCESS_PRIORITY_CLASS_IDLE)
            {
                /* Does the process have a job? */
                if ((Process->Job) && (PspUseJobSchedulingClasses))
                {
                    /* Use job quantum */
                    Quantum = PspJobSchedulingClasses[Process->Job->SchedulingClass];
                }
                else
                {
                    /* Use calculated quantum */
                    Quantum = PspForegroundQuantum[i];
                }
            }
            else
            {
                /* Process is idle, use default quantum */
                Quantum = 6;
            }

            /* Now set the quantum */
            KeSetQuantumProcess(&Process->Pcb, Quantum);

            /* Get the next process */
            Process = PsGetNextProcess(Process);
        }
    }
}

NTSTATUS
NTAPI
PspCreateProcess(OUT PHANDLE ProcessHandle,
                 IN ACCESS_MASK DesiredAccess,
                 IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                 IN HANDLE ParentProcess OPTIONAL,
                 IN ULONG Flags,
                 IN HANDLE SectionHandle OPTIONAL,
                 IN HANDLE DebugPort OPTIONAL,
                 IN HANDLE ExceptionPort OPTIONAL,
                 IN BOOLEAN InJob,
                 IN PHANDLE HandleList OPTIONAL,
                 IN SIZE_T HandleCount,
                 IN PEPROCESS SessionMember OPTIONAL)
{
    HANDLE hProcess;
    PEPROCESS Process, Parent;
    PVOID ExceptionPortObject;
    PDEBUG_OBJECT DebugObject;
    PSECTION SectionObject;
    NTSTATUS Status, AccessStatus;
    ULONG_PTR DirectoryTableBase[2] = {0,0};
    KAFFINITY Affinity;
    HANDLE_TABLE_ENTRY CidEntry;
    PETHREAD CurrentThread = PsGetCurrentThread();
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    ULONG MinWs, MaxWs;
    ACCESS_STATE LocalAccessState;
    PACCESS_STATE AccessState = &LocalAccessState;
    AUX_ACCESS_DATA AuxData;
    UCHAR Quantum;
    BOOLEAN Result, SdAllocated;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    BOOLEAN NeedsPeb = FALSE;
    POBJECT_HEADER ObjectHeader;
    BOOLEAN CallerDescriptor;
    INITIAL_PEB InitialPeb;
    BOOLEAN SessionJoinFailed = FALSE;

    PAGED_CODE();

    PSTRACE(PS_PROCESS_DEBUG,
            "ProcessHandle: %p Parent: %p\n", ProcessHandle, ParentProcess);

    /* Validate flags */
    if (Flags & ~PROCESS_CREATE_FLAGS_LEGAL_MASK) return STATUS_INVALID_PARAMETER;

    /* Check for parent */
    if (ParentProcess)
    {
        /* Reference it */
        Status = ObReferenceObjectByHandle(ParentProcess,
                                           PROCESS_CREATE_PROCESS,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Parent,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;

        /* If this process should be in a job but the parent isn't */
        if ((InJob) && (!Parent->Job))
        {
            /* This is illegal. Dereference the parent and fail */
            ObDereferenceObject(Parent);
            return STATUS_INVALID_PARAMETER;
        }

        /* Inherit Parent process's Affinity. */
        Affinity = Parent->Pcb.Affinity;
    }
    else
    {
        /* We have no parent */
        Parent = NULL;
        Affinity = KeActiveProcessors;
    }

    /* Save working set data */
    MinWs = PsMinimumWorkingSet;
    MaxWs = PsMaximumWorkingSet;

    /* Create the Object */
    Status = ObCreateObject(PreviousMode,
                            PsProcessType,
                            ObjectAttributes,
                            PreviousMode,
                            NULL,
                            sizeof(EPROCESS),
                            0,
                            0,
                            (PVOID*)&Process);
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* Clean up the Object */
    RtlZeroMemory(Process, sizeof(EPROCESS));

    /* Initialize pushlock and rundown protection */
    ExInitializeRundownProtection(&Process->RundownProtect);
    Process->ProcessLock.Value = 0;

    /* Setup the Thread List Head */
    InitializeListHead(&Process->ThreadListHead);

    /* Initialize the job process list entry */
    InitializeListHead(&Process->JobLinks);

    /* Set up the Quota Block from the Parent */
    PspInheritQuota(Process, Parent);

    /* Set up Dos Device Map from the Parent */
    ObInheritDeviceMap(Parent, Process);

    /* Check if we have a parent */
    if (Parent)
    {
        /* Inherit PID and hard-error processing */
        Process->InheritedFromUniqueProcessId = Parent->UniqueProcessId;
        Process->DefaultHardErrorProcessing = Parent->DefaultHardErrorProcessing;
    }
    else
    {
        /* Use default hard-error processing */
        Process->DefaultHardErrorProcessing = SEM_FAILCRITICALERRORS;
    }

    /* Check for a section handle */
    if (SectionHandle)
    {
        /* Get a pointer to it */
        Status = ObReferenceObjectByHandle(SectionHandle,
                                           SECTION_MAP_EXECUTE,
                                           MmSectionObjectType,
                                           PreviousMode,
                                           (PVOID*)&SectionObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }
    else
    {
        /* Assume no section object */
        SectionObject = NULL;

        /* Is the parent the initial process?
         * Check for NULL also, as at initialization PsInitialSystemProcess is NULL */
        if (Parent != PsInitialSystemProcess && (Parent != NULL))
        {
            /* It's not, so acquire the process rundown */
            if (ExAcquireRundownProtection(&Parent->RundownProtect))
            {
                /* If the parent has a section, use it */
                SectionObject = Parent->SectionObject;
                if (SectionObject) ObReferenceObject(SectionObject);

                /* Release process rundown */
                ExReleaseRundownProtection(&Parent->RundownProtect);
            }

            /* If we don't have a section object */
            if (!SectionObject)
            {
                /* Then the process is in termination, so fail */
                Status = STATUS_PROCESS_IS_TERMINATING;
                goto CleanupWithRef;
            }
        }
    }

    /* Save the pointer to the section object */
    Process->SectionObject = SectionObject;

    /* Check for the debug port */
    if (DebugPort)
    {
        /* Reference it */
        Status = ObReferenceObjectByHandle(DebugPort,
                                           DEBUG_OBJECT_ADD_REMOVE_PROCESS,
                                           DbgkDebugObjectType,
                                           PreviousMode,
                                           (PVOID*)&DebugObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;

        /* Save the debug object */
        Process->DebugPort = DebugObject;

        /* Check if the caller doesn't want the debug stuff inherited */
        if (Flags & PROCESS_CREATE_FLAGS_NO_DEBUG_INHERIT)
        {
            /* Set the process flag */
            InterlockedOr((PLONG)&Process->Flags, PSF_NO_DEBUG_INHERIT_BIT);
        }
    }
    else
    {
        /* Do we have a parent? Copy his debug port */
        if (Parent) DbgkCopyProcessDebugPort(Process, Parent);
    }

    /* Now check for an exception port */
    if (ExceptionPort)
    {
        /* Reference it */
        Status = ObReferenceObjectByHandle(ExceptionPort,
                                           PORT_ALL_ACCESS,
                                           LpcPortObjectType,
                                           PreviousMode,
                                           (PVOID*)&ExceptionPortObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;

        /* Save the exception port */
        Process->ExceptionPort = ExceptionPortObject;
    }

    /* Save the pointer to the section object */
    Process->SectionObject = SectionObject;

    /* Set default exit code */
    Process->ExitStatus = STATUS_PENDING;

    /* Check if this is the initial process being built */
    if (Parent)
    {
        /*
         * Create the address space for the child. In another session: attached to a process
         * of that session, so that the child joins it (MiSessionAddProcess takes the current session)
         */
        if (SessionMember)
        {
            KAPC_STATE SessionApcState;
            BOOLEAN Created = FALSE;

            Status = MmAttachSession(SessionMember, &SessionApcState);
            if (NT_SUCCESS(Status))
            {
                Created = MmCreateProcessAddressSpace(MinWs, Process, DirectoryTableBase);
                MmDetachSession(SessionMember, &SessionApcState);
            }
            else
            {
                /* The session went away since it was looked up: as for one that does not exist */
                Status = STATUS_ACCESS_DENIED;
            }
            if (!Created)
            {
                if (NT_SUCCESS(Status)) Status = STATUS_INSUFFICIENT_RESOURCES;
                goto CleanupWithRef;
            }

            /*
             * The process looked up can leave the session after the lookup (it exits), and the session can
             * lose its last process: then the child did not join it (MiSessionAddProcess joins only a live
             * session, from the attached process's membership). The address space is built, so it is
             * finished below (empty) and freed with the process; the create fails, as for a session that does
             * not exist. SessionMember->Session stays valid: the process looked up is pinned by our object
             * reference, it never clears its Session, and holds ProcessReferenceToSession until it is deleted.
             * A NULL Session on either side is a failure too (a refused child has none), never a match.
             */
            if (!Process->Session || (Process->Session != SessionMember->Session)) SessionJoinFailed = TRUE;
        }
        else if (!MmCreateProcessAddressSpace(MinWs,
                                              Process,
                                              DirectoryTableBase))
        {
            /* Failed */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto CleanupWithRef;
        }
    }
    else
    {
        /* Otherwise, we are the boot process, we're already semi-initialized */
        Process->ObjectTable = CurrentProcess->ObjectTable;
        Status = MmInitializeHandBuiltProcess(Process, DirectoryTableBase);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }

    /* We now have an address space */
    InterlockedOr((PLONG)&Process->Flags, PSF_HAS_ADDRESS_SPACE_BIT);

    /* Set the maximum WS */
    Process->Vm.MaximumWorkingSetSize = MaxWs;

    /* Now initialize the Kernel Process */
    KeInitializeProcess(&Process->Pcb,
                        PROCESS_PRIORITY_NORMAL,
                        Affinity,
                        DirectoryTableBase,
                        BooleanFlagOn(Process->DefaultHardErrorProcessing,
                                      SEM_NOALIGNMENTFAULTEXCEPT));

    /* The child is not in the session that was asked for. Fail closed */
    if (SessionJoinFailed)
    {
        ULONG NoFlags = 0;

        /*
         * Finish the address space empty (no image, as for a child of the System process), so that the
         * process deletion frees all its pages: one left at phase 1 keeps them (MmDeleteProcessAddressSpace)
         */
        Status = MmInitializeProcessAddressSpace(Process, NULL, NULL, &NoFlags, NULL);
        if (!NT_SUCCESS(Status))
        {
            /* Not enough resources to finish it (the creator is detached again): the create fails either way */
            DPRINT1("Empty address space for a refused session join failed: 0x%lx\n", Status);
        }

        /*
         * STATUS_RETRY is internal: the caller looks the session up again (the process it picked left, the
         * session may still have others) and turns it into access denied when there is none
         */
        Status = STATUS_RETRY;
        goto CleanupWithRef;
    }

    /* Duplicate Parent Token */
    Status = PspInitializeProcessSecurity(Process, Parent);
    if (!NT_SUCCESS(Status)) goto CleanupWithRef;

    /* Set default priority class */
    Process->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;

    /* Check if we have a parent */
    if (Parent)
    {
        /* Check our priority class */
        if (Parent->PriorityClass == PROCESS_PRIORITY_CLASS_IDLE ||
            Parent->PriorityClass == PROCESS_PRIORITY_CLASS_BELOW_NORMAL)
        {
            /* Normalize it */
            Process->PriorityClass = Parent->PriorityClass;
        }

        /* Initialize object manager for the process */
        Status = ObInitProcess(Flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES ?
                               Parent : NULL,
                               Process, HandleList, HandleCount);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }
    else
    {
        /* Do the second part of the boot process memory setup */
        Status = MmInitializeHandBuiltProcess2(Process);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }

    /* Set success for now */
    Status = STATUS_SUCCESS;

    /* Check if this is a real user-mode process */
    if (SectionHandle)
    {
        /* Initialize the address space */
        Status = MmInitializeProcessAddressSpace(Process,
                                                 NULL,
                                                 SectionObject,
                                                 &Flags,
                                                 &Process->
                                                 SeAuditProcessCreationInfo.
                                                 ImageFileName);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;

        /* The image is known now: protected when it is one of the protected system images started by one */
        PspInheritProcessProtection(Process, Parent);

        //
        // We need a PEB
        //
        NeedsPeb = TRUE;
    }
    else if (Parent)
    {
        /* Check if this is a child of the system process */
        if (Parent != PsInitialSystemProcess)
        {
            //
            // We need a PEB
            //
            NeedsPeb = TRUE;

            /* This is a clone! */
            ASSERTMSG("No support for cloning yet\n", FALSE);
        }
        else
        {
            /* This is the initial system process */
            Flags &= ~PROCESS_CREATE_FLAGS_LARGE_PAGES;
            Status = MmInitializeProcessAddressSpace(Process,
                                                     NULL,
                                                     NULL,
                                                     &Flags,
                                                     NULL);
            if (!NT_SUCCESS(Status)) goto CleanupWithRef;

            /* Create a dummy image file name */
            Process->SeAuditProcessCreationInfo.ImageFileName =
                ExAllocatePoolWithTag(PagedPool,
                                      sizeof(OBJECT_NAME_INFORMATION),
                                      TAG_SEPA);
            if (!Process->SeAuditProcessCreationInfo.ImageFileName)
            {
                /* Fail */
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto CleanupWithRef;
            }

            /* Zero it out */
            RtlZeroMemory(Process->SeAuditProcessCreationInfo.ImageFileName,
                          sizeof(OBJECT_NAME_INFORMATION));
        }
    }

#if MI_TRACE_PFNS
    /* Copy the process name now that we have it */
    memcpy(MiGetPfnEntry(Process->Pcb.DirectoryTableBase[0] >> PAGE_SHIFT)->ProcessName, Process->ImageFileName, 16);
    if (Process->Pcb.DirectoryTableBase[1]) memcpy(MiGetPfnEntry(Process->Pcb.DirectoryTableBase[1] >> PAGE_SHIFT)->ProcessName, Process->ImageFileName, 16);
    if (Process->WorkingSetPage) memcpy(MiGetPfnEntry(Process->WorkingSetPage)->ProcessName, Process->ImageFileName, 16);
#endif

    /* Check if we have a section object and map the system DLL */
    if (SectionObject) PspMapSystemDll(Process, NULL, FALSE);

    /* Create a handle for the Process */
    CidEntry.Object = Process;
    CidEntry.GrantedAccess = 0;
    Process->UniqueProcessId = ExCreateHandle(PspCidTable, &CidEntry);
    if (!Process->UniqueProcessId)
    {
        /* Fail */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto CleanupWithRef;
    }

    /* Set the handle table PID */
    Process->ObjectTable->UniqueProcessId = Process->UniqueProcessId;

    /* Check if we need to audit */
    if (SeDetailedAuditingWithToken(NULL)) SeAuditProcessCreate(Process);

    /*
     * Attach the process to the jobs of its parent if the parent has a job.
     * The new process leaves the jobs that allow it (silent breakaway, or
     * breakaway when the caller asked for it) and joins the first one that
     * does not, together with that job's parents.
     */
    if (Parent && Parent->Job)
    {
        PEJOB TargetJob;

        Status = PspSelectJobForNewProcess(Parent->Job,
                                           FlagOn(Flags, PROCESS_CREATE_FLAGS_BREAKAWAY) != 0,
                                           &TargetJob);
        if (!NT_SUCCESS(Status))
        {
            goto CleanupWithRef;
        }

        if (TargetJob != NULL)
        {
            Status = PspAssignProcessToJob(Process, TargetJob);
            if (!NT_SUCCESS(Status))
            {
                goto CleanupWithRef;
            }
        }
    }

    /* Create PEB only for User-Mode Processes */
    if ((Parent) && (NeedsPeb))
    {
        //
        // Set up the initial PEB
        //
        RtlZeroMemory(&InitialPeb, sizeof(INITIAL_PEB));
        InitialPeb.Mutant = (HANDLE)-1;
        InitialPeb.ImageUsesLargePages = 0; // FIXME: Not yet supported

        //
        // Create it only if we have an image section
        //
        if (SectionHandle)
        {
            //
            // Create it
            //
            Status = MmCreatePeb(Process, &InitialPeb, &Process->Peb);
            if (!NT_SUCCESS(Status)) goto CleanupWithRef;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
            /* MmCreatePeb identified a WOW64 process: map its i386 ntdll as well */
            Status = PspMapSystemDll32(Process);
            if (!NT_SUCCESS(Status)) goto CleanupWithRef;
#endif
        }
        else
        {
            //
            // We have to clone it
            //
            ASSERTMSG("No support for cloning yet\n", FALSE);
        }

    }

    /* The process can now be activated */
    KeAcquireGuardedMutex(&PspActiveProcessMutex);
    InsertTailList(&PsActiveProcessHead, &Process->ActiveProcessLinks);
    KeReleaseGuardedMutex(&PspActiveProcessMutex);

    /*
     * Create an access state. The descriptor of the new process comes from the creator's own primary token (its
     * owner, primary group and default DACL), also when the creating thread impersonates, as Windows gives it; so the
     * subject has no client token then. A descriptor that the caller gave (captured in the create information) is
     * assigned with the thread's subject, the impersonation token included.
     */
    ObjectHeader = OBJECT_TO_OBJECT_HEADER(Process);
    CallerDescriptor = (ObjectHeader->Flags & OB_FLAG_CREATE_INFO) &&
                       (ObjectHeader->ObjectCreateInfo != NULL) &&
                       (ObjectHeader->ObjectCreateInfo->SecurityDescriptor != NULL);
    Status = SeCreateAccessStateEx(CallerDescriptor ? CurrentThread : NULL,
                                   ((Parent) &&
                                   (Parent == PsInitialSystemProcess)) ?
                                    Parent : CurrentProcess,
                                   &LocalAccessState,
                                   &AuxData,
                                   DesiredAccess,
                                   &PsProcessType->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status)) goto CleanupWithRef;

    /* Insert the Process into the Object Directory */
    Status = ObInsertObject(Process,
                            AccessState,
                            DesiredAccess,
                            1,
                            NULL,
                            &hProcess);

    /* Free the access state */
    if (AccessState) SeDeleteAccessState(AccessState);

    /* Cleanup on failure */
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* Compute Quantum and Priority */
    ASSERT(IsListEmpty(&Process->ThreadListHead) == TRUE);
    Process->Pcb.BasePriority =
        (SCHAR)PspComputeQuantumAndPriority(Process,
                                            PsProcessPriorityBackground,
                                            &Quantum);
    Process->Pcb.QuantumReset = Quantum;

    /* Check if we have a parent other then the initial system process */
    Process->GrantedAccess = PROCESS_TERMINATE;
    if ((Parent) && (Parent != PsInitialSystemProcess))
    {
        /* Get the process's SD */
        Status = ObGetObjectSecurity(Process,
                                     &SecurityDescriptor,
                                     &SdAllocated);
        if (!NT_SUCCESS(Status))
        {
            /* We failed, close the handle and clean up */
            ObCloseHandle(hProcess, PreviousMode);
            goto CleanupWithRef;
        }

        /* Create the subject context */
        SubjectContext.ProcessAuditId = Process;
        SubjectContext.PrimaryToken = PsReferencePrimaryToken(Process);
        SubjectContext.ClientToken = NULL;

        /* Do the access check */
        Result = SeAccessCheck(SecurityDescriptor,
                               &SubjectContext,
                               FALSE,
                               MAXIMUM_ALLOWED,
                               0,
                               NULL,
                               &PsProcessType->TypeInfo.GenericMapping,
                               PreviousMode,
                               &Process->GrantedAccess,
                               &AccessStatus);

        /* Dereference the token and let go the SD */
        ObFastDereferenceObject(&Process->Token,
                                SubjectContext.PrimaryToken);
        ObReleaseObjectSecurity(SecurityDescriptor, SdAllocated);

        /* Remove access if it failed */
        if (!Result) Process->GrantedAccess = 0;

        /* Give the process some basic access */
        Process->GrantedAccess |= (PROCESS_VM_OPERATION |
                                   PROCESS_VM_READ |
                                   PROCESS_VM_WRITE |
                                   PROCESS_QUERY_INFORMATION |
                                   PROCESS_QUERY_LIMITED_INFORMATION |
                                   PROCESS_TERMINATE |
                                   PROCESS_CREATE_THREAD |
                                   PROCESS_DUP_HANDLE |
                                   PROCESS_CREATE_PROCESS |
                                   PROCESS_SET_INFORMATION |
                                   STANDARD_RIGHTS_ALL |
                                   PROCESS_SET_QUOTA);
    }
    else
    {
        /* Set full granted access */
        Process->GrantedAccess = PROCESS_ALL_ACCESS;
    }

    /* Set the Creation Time */
    KeQuerySystemTime(&Process->CreateTime);

    /*
     * A process never starts before its parent. The creation times are system times, and the system time
     * can be set back after the parent was created (a time synchronisation on a machine whose clock holds
     * local time, a changed time zone, the user setting the clock). csrss refuses to register a process
     * that is older than its creator, so without this every program the parent starts afterwards would
     * fail with "Access is denied".
     */
    if (Parent && (Process->CreateTime.QuadPart < Parent->CreateTime.QuadPart))
        Process->CreateTime = Parent->CreateTime;

    /* Protect against bad user-mode pointer */
    _SEH2_TRY
    {
        /* Hacky way of returning the PEB to the user-mode creator */
        if ((Process->Peb) && (CurrentThread->Tcb.Teb))
        {
            CurrentThread->Tcb.Teb->NtTib.ArbitraryUserPointer = Process->Peb;
        }

        /* Save the process handle */
       *ProcessHandle = hProcess;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Get the exception code */
       Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Run the Notification Routines */
    PspRunCreateProcessNotifyRoutines(Process, TRUE);

    /* If 12 processes have been created, enough of user-mode is ready */
    if (++ProcessCount == 12) Ki386PerfEnd();

CleanupWithRef:
    /*
     * Dereference the process. For failures, kills the process and does
     * cleanup present in PspDeleteProcess. For success, kills the extra
     * reference added by ObInsertObject.
     */
    ObDereferenceObject(Process);

Cleanup:
    /* Dereference the parent */
    if (Parent) ObDereferenceObject(Parent);

    /* Return status to caller */
    return Status;
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsCreateSystemProcess(OUT PHANDLE ProcessHandle,
                      IN ACCESS_MASK DesiredAccess,
                      IN POBJECT_ATTRIBUTES ObjectAttributes)
{
    /* Call the internal API */
    return PspCreateProcess(ProcessHandle,
                            DesiredAccess,
                            ObjectAttributes,
                            NULL,
                            0,
                            NULL,
                            NULL,
                            NULL,
                            FALSE, NULL, 0, NULL);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsLookupProcessByProcessId(IN HANDLE ProcessId,
                           OUT PEPROCESS *Process)
{
    PHANDLE_TABLE_ENTRY CidEntry;
    PEPROCESS FoundProcess;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "ProcessId: %p\n", ProcessId);
    KeEnterCriticalRegion();

    /* Get the CID Handle Entry */
    CidEntry = ExMapHandleToPointer(PspCidTable, ProcessId);
    if (CidEntry)
    {
        /* Get the Process */
        FoundProcess = CidEntry->Object;

        /* Make sure it's really a process */
        if (FoundProcess->Pcb.Header.Type == ProcessObject)
        {
            /* Safe Reference and return it */
            if (ObReferenceObjectSafe(FoundProcess))
            {
                *Process = FoundProcess;
                Status = STATUS_SUCCESS;
            }
        }

        /* Unlock the Entry */
        ExUnlockHandleTableEntry(PspCidTable, CidEntry);
    }

    /* Return to caller */
    KeLeaveCriticalRegion();
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsLookupProcessThreadByCid(IN PCLIENT_ID Cid,
                           OUT PEPROCESS *Process OPTIONAL,
                           OUT PETHREAD *Thread)
{
    PHANDLE_TABLE_ENTRY CidEntry;
    PETHREAD FoundThread;
    NTSTATUS Status = STATUS_INVALID_CID;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Cid: %p\n", Cid);
    KeEnterCriticalRegion();

    /* Get the CID Handle Entry */
    CidEntry = ExMapHandleToPointer(PspCidTable, Cid->UniqueThread);
    if (CidEntry)
    {
        /* Get the Process */
        FoundThread = CidEntry->Object;

        /* Make sure it's really a thread and this process' */
        if ((FoundThread->Tcb.Header.Type == ThreadObject) &&
            (FoundThread->Cid.UniqueProcess == Cid->UniqueProcess))
        {
            /* Safe Reference and return it */
            if (ObReferenceObjectSafe(FoundThread))
            {
                *Thread = FoundThread;
                Status = STATUS_SUCCESS;

                /* Check if we should return the Process too */
                if (Process)
                {
                    /* Return it and reference it */
                    *Process = FoundThread->ThreadsProcess;
                    ObReferenceObject(*Process);
                }
            }
        }

        /* Unlock the Entry */
        ExUnlockHandleTableEntry(PspCidTable, CidEntry);
    }

    /* Return to caller */
    KeLeaveCriticalRegion();
    return Status;
}

/*
 * @implemented
 */
LARGE_INTEGER
NTAPI
PsGetProcessExitTime(VOID)
{
    return PsGetCurrentProcess()->ExitTime;
}

/*
 * @implemented
 */
LONGLONG
NTAPI
PsGetProcessCreateTimeQuadPart(PEPROCESS Process)
{
    return Process->CreateTime.QuadPart;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessDebugPort(PEPROCESS Process)
{
    return Process->DebugPort;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsGetProcessExitProcessCalled(PEPROCESS Process)
{
    return (BOOLEAN)Process->ProcessExiting;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsGetProcessExitStatus(PEPROCESS Process)
{
    return Process->ExitStatus;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetProcessId(PEPROCESS Process)
{
    return (HANDLE)Process->UniqueProcessId;
}

/*
 * @implemented
 */
LPSTR
NTAPI
PsGetProcessImageFileName(PEPROCESS Process)
{
    return (LPSTR)Process->ImageFileName;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetProcessInheritedFromUniqueProcessId(PEPROCESS Process)
{
    return Process->InheritedFromUniqueProcessId;
}

/*
 * @implemented
 */
PEJOB
NTAPI
PsGetProcessJob(PEPROCESS Process)
{
    return Process->Job;
}

/*
 * @implemented
 */
PPEB
NTAPI
PsGetProcessPeb(PEPROCESS Process)
{
    return Process->Peb;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessPriorityClass(PEPROCESS Process)
{
    return Process->PriorityClass;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetCurrentProcessId(VOID)
{
    return (HANDLE)PsGetCurrentProcess()->UniqueProcessId;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetCurrentProcessSessionId(VOID)
{
    return MmGetSessionId(PsGetCurrentProcess());
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessSectionBaseAddress(PEPROCESS Process)
{
    return Process->SectionBaseAddress;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessSecurityPort(PEPROCESS Process)
{
    return Process->SecurityPort;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessSessionId(IN PEPROCESS Process)
{
    return MmGetSessionId(Process);
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessSessionIdEx(IN PEPROCESS Process)
{
    return MmGetSessionIdEx(Process);
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetCurrentProcessWin32Process(VOID)
{
    return PsGetCurrentProcess()->Win32Process;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessWin32Process(PEPROCESS Process)
{
    return Process->Win32Process;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessWin32WindowStation(PEPROCESS Process)
{
    return Process->Win32WindowStation;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsIsProcessBeingDebugged(PEPROCESS Process)
{
    return Process->DebugPort != NULL;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsIsSystemProcess(IN PEPROCESS Process)
{
    /* Return if this is the System Process */
    return Process == PsInitialSystemProcess;
}

/*
 * @implemented
 */
VOID
NTAPI
PsSetProcessPriorityClass(PEPROCESS Process,
                          ULONG PriorityClass)
{
    Process->PriorityClass = (UCHAR)PriorityClass;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsSetProcessSecurityPort(PEPROCESS Process,
                         PVOID SecurityPort)
{
    Process->SecurityPort = SecurityPort;
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsSetProcessWin32Process(
    _Inout_ PEPROCESS Process,
    _In_opt_ PVOID Win32Process,
    _In_opt_ PVOID OldWin32Process)
{
    NTSTATUS Status;

    /* Assume success */
    Status = STATUS_SUCCESS;

    /* Lock the process */
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);

    /* Check if we set a new win32 process */
    if (Win32Process != NULL)
    {
        /* Check if the process is in the right state */
        if (((Process->Flags & PSF_PROCESS_DELETE_BIT) == 0) &&
            (Process->Win32Process == NULL))
        {
            /* Set the new win32 process */
            Process->Win32Process = Win32Process;
        }
        else
        {
            /* Otherwise fail */
            Status = STATUS_PROCESS_IS_TERMINATING;
        }
    }
    else
    {
        /* Reset the win32 process, did the caller specify the correct old value? */
        if (Process->Win32Process == OldWin32Process)
        {
            /* Yes, so reset the win32 process to NULL */
            Process->Win32Process = NULL;
        }
        else
        {
            /* Otherwise fail */
            Status = STATUS_UNSUCCESSFUL;
        }
    }

    /* Unlock the process */
    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    return Status;
}

/*
 * @implemented
 */
VOID
NTAPI
PsSetProcessWindowStation(PEPROCESS Process,
                          PVOID WindowStation)
{
    Process->Win32WindowStation = WindowStation;
}

/* Apply the quantum and base priority of a process priority mode to a process */
VOID
NTAPI
PspApplyProcessPriorityMode(IN PEPROCESS Process,
                            IN PSPROCESSPRIORITYMODE Mode)
{
    UCHAR Quantum;
    ULONG Priority;
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p Mode: %lx\n", Process, Mode);

    /* Compute quantum and priority */
    Priority = PspComputeQuantumAndPriority(Process, Mode, &Quantum);

    /* Set them */
    KeSetPriorityAndQuantumProcess(&Process->Pcb, Priority, Quantum);
}

BOOLEAN
NTAPI
PspIsForegroundWindowProcess(IN PEPROCESS Process)
{
    return PspForegroundWindowProcess == Process;
}

/*
 * @implemented
 *
 * The window manager's entry point: the process that owns the foreground window
 * runs with the foreground quantum, the one it replaces goes back to background.
 */
VOID
NTAPI
PsSetProcessPriorityByClass(IN PEPROCESS Process,
                            IN PSPROCESSPRIORITYMODE Type)
{
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p Type: %lx\n", Process, Type);

    /* Remember which process owns the foreground window */
    if (Type == PsProcessPriorityForeground)
    {
        InterlockedExchangePointer((PVOID volatile *)&PspForegroundWindowProcess, Process);
    }
    else
    {
        InterlockedCompareExchangePointer((PVOID volatile *)&PspForegroundWindowProcess, NULL, Process);
    }

    PspApplyProcessPriorityMode(Process, Type);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtCreateProcessEx(OUT PHANDLE ProcessHandle,
                  IN ACCESS_MASK DesiredAccess,
                  IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                  IN HANDLE ParentProcess,
                  IN ULONG Flags,
                  IN HANDLE SectionHandle OPTIONAL,
                  IN HANDLE DebugPort OPTIONAL,
                  IN HANDLE ExceptionPort OPTIONAL,
                  IN BOOLEAN InJob)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "ParentProcess: %p Flags: %lx\n", ParentProcess, Flags);

    /* Check if we came from user mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Probe process handle */
            ProbeForWriteHandle(ProcessHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Make sure there's a parent process */
    if (!ParentProcess)
    {
        /* Can't create System Processes like this */
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        /* Create a user Process */
        Status = PspCreateProcess(ProcessHandle,
                                  DesiredAccess,
                                  ObjectAttributes,
                                  ParentProcess,
                                  Flags,
                                  SectionHandle,
                                  DebugPort,
                                  ExceptionPort,
                                  InJob, NULL, 0, NULL);
    }

    /* Return Status */
    return Status;
}

/* Sort captured handle values without subtraction (which could overflow). */
static int __cdecl
PspCompareHandleValues(const void *Left, const void *Right)
{
    ULONG_PTR A = *(const ULONG_PTR *)Left;
    ULONG_PTR B = *(const ULONG_PTR *)Right;
    return (A > B) - (A < B);
}

/*
 * ReactOS-private process-only counterpart of the PS_ATTRIBUTE_LIST input to
 * NtCreateUserProcess. Keep the old native creation entry points unchanged.
 */
NTSTATUS
NTAPI
NtCreateProcessWithAttributes(OUT PHANDLE ProcessHandle,
                              IN ACCESS_MASK DesiredAccess,
                              IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                              IN HANDLE ParentProcess,
                              IN ULONG Flags,
                              IN HANDLE SectionHandle OPTIONAL,
                              IN HANDLE DebugPort OPTIONAL,
                              IN HANDLE ExceptionPort OPTIONAL,
                              IN BOOLEAN InJob,
                              IN PROS_PS_ATTRIBUTE_LIST AttributeList)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ROS_PS_ATTRIBUTE Captured[ROS_PS_MAX_ATTRIBUTES];
    SIZE_T TotalLength = 0, AttributeCount = 0;
    PROS_PS_ATTRIBUTE HandleAttribute = NULL;
    BOOLEAN HaveSession = FALSE;
    ULONG TargetSession = 0;
    PEPROCESS SessionMember = NULL;
    ULONG SessionTries = 0;
    PHANDLE Handles = NULL;
    SIZE_T Count = 0, CaptureSize = 0, i;
    BOOLEAN Empty = FALSE;
    BOOLEAN QuotaCharged = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    PAGED_CODE();

    if (!ParentProcess)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        /* The list: a length, then one or two attributes, each type at most once */
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteHandle(ProcessHandle);
            ProbeForRead(AttributeList, FIELD_OFFSET(ROS_PS_ATTRIBUTE_LIST, Attributes), sizeof(ULONG_PTR));
        }
        TotalLength = AttributeList->TotalLength;
        if (TotalLength < FIELD_OFFSET(ROS_PS_ATTRIBUTE_LIST, Attributes) + sizeof(ROS_PS_ATTRIBUTE) ||
            TotalLength > FIELD_OFFSET(ROS_PS_ATTRIBUTE_LIST, Attributes) + ROS_PS_MAX_ATTRIBUTES * sizeof(ROS_PS_ATTRIBUTE) ||
            (TotalLength - FIELD_OFFSET(ROS_PS_ATTRIBUTE_LIST, Attributes)) % sizeof(ROS_PS_ATTRIBUTE))
        {
            Status = STATUS_INVALID_PARAMETER;
            _SEH2_LEAVE;
        }
        AttributeCount = (TotalLength - FIELD_OFFSET(ROS_PS_ATTRIBUTE_LIST, Attributes)) / sizeof(ROS_PS_ATTRIBUTE);
        if (PreviousMode != KernelMode)
            ProbeForRead(AttributeList, TotalLength, sizeof(ULONG_PTR));
        RtlCopyMemory(Captured, AttributeList->Attributes, AttributeCount * sizeof(ROS_PS_ATTRIBUTE));

        for (i = 0; i < AttributeCount; i++)
        {
            if (Captured[i].ReturnLength)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            if (Captured[i].Attribute == ROS_PS_ATTRIBUTE_HANDLE_LIST && !HandleAttribute)
            {
                HandleAttribute = &Captured[i];
            }
            else if (Captured[i].Attribute == ROS_PS_ATTRIBUTE_SESSION_ID && !HaveSession &&
                     Captured[i].Size == sizeof(ULONG))
            {
                if (PreviousMode != KernelMode)
                    ProbeForRead(Captured[i].ValuePtr, sizeof(ULONG), sizeof(ULONG));
                TargetSession = *(PULONG)Captured[i].ValuePtr;
                HaveSession = TRUE;
            }
            else
            {
                /* Unknown, malformed or repeated */
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
        }
        if (!NT_SUCCESS(Status))
            _SEH2_LEAVE;

        /* An explicit handle list needs handle inheritance */
        if (HandleAttribute)
        {
            if (!(Flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES) ||
                HandleAttribute->Size % sizeof(HANDLE) ||
                HandleAttribute->Size / sizeof(HANDLE) > ROS_PS_MAX_HANDLE_COUNT)
            {
                Status = STATUS_INVALID_PARAMETER;
                _SEH2_LEAVE;
            }
            Count = HandleAttribute->Size / sizeof(HANDLE);
            if (PreviousMode != KernelMode)
                ProbeForRead(HandleAttribute->ValuePtr, HandleAttribute->Size, sizeof(HANDLE));
            /* Allocate a sentinel for an explicit empty list, distinct from
             * NULL, which means the legacy inherit-all path. Charge explicitly:
             * ExAllocatePoolWithQuotaTag does not charge page-sized allocations. */
            CaptureSize = Count ? HandleAttribute->Size : sizeof(HANDLE);
            Status = PsChargeProcessPagedPoolQuota(PsGetCurrentProcess(), CaptureSize);
            if (NT_SUCCESS(Status))
            {
                QuotaCharged = TRUE;
                Handles = ExAllocatePoolWithTag(PagedPool, CaptureSize, 'lHsP');
                if (!Handles)
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                else if (Count)
                    RtlCopyMemory(Handles, HandleAttribute->ValuePtr, HandleAttribute->Size);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /*
     * Another session than the creator's: only for a kernel-mode caller or one holding
     * SeTcbPrivilege, and only into a session that exists and is not going away
     */
    if (NT_SUCCESS(Status) && HaveSession && (TargetSession != PsGetCurrentProcessSessionId()))
    {
        if ((PreviousMode != KernelMode) && !SeSinglePrivilegeCheck(SeTcbPrivilege, PreviousMode))
        {
            Status = STATUS_PRIVILEGE_NOT_HELD;
        }
        else
        {
            /* A session that does not exist or is going away: access denied, as on Windows */
            SessionMember = MmGetSessionById(TargetSession);
            if (!SessionMember) Status = STATUS_ACCESS_DENIED;
        }
    }
    SessionTries = 0;

    if (NT_SUCCESS(Status) && Handles)
    {
        /* Native handles permit two tag bits; reject pseudo/kernel handles. */
        for (i = 0; i < Count; ++i)
        {
            if (!Handles[i]) Empty = TRUE;
            if ((LONG_PTR)Handles[i] < 0)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Handles[i] = (HANDLE)((ULONG_PTR)Handles[i] & ~(ULONG_PTR)3);
        }
        if (NT_SUCCESS(Status))
        {
            /* A NULL entry selects an empty table on both reference systems. */
            if (Empty) Count = 0;
            qsort(Handles, Count, sizeof(HANDLE), PspCompareHandleValues);
            for (i = 1; i < Count; ++i)
            {
                if (Handles[i] == Handles[i - 1])
                {
                    Status = STATUS_INVALID_PARAMETER;
                    break;
                }
            }
        }
    }
    while (NT_SUCCESS(Status))
    {
        Status = PspCreateProcess(ProcessHandle, DesiredAccess, ObjectAttributes,
                                  ParentProcess, Flags, SectionHandle, DebugPort,
                                  ExceptionPort, InJob, Handles, Count, SessionMember);
        if (!SessionMember || (Status != STATUS_RETRY)) break;

        /*
         * The child did not join: the process of the session we picked left it before we attached. If the
         * session still has members this is not a denial (a CreateProcessAsUser into a live session must not
         * fail on a race), so pick again, a few times; a session that is gone is access denied.
         */
        MmQuitNextSession(SessionMember);
        SessionMember = NULL;
        Status = STATUS_ACCESS_DENIED;
        if (++SessionTries >= PSP_SESSION_JOIN_TRIES) break;
        SessionMember = MmGetSessionById(TargetSession);
        if (!SessionMember) break;
        Status = STATUS_SUCCESS;
    }
    if (SessionMember) MmQuitNextSession(SessionMember);
    if (Handles) ExFreePoolWithTag(Handles, 'lHsP');
    if (QuotaCharged)
        PsReturnProcessPagedPoolQuota(PsGetCurrentProcess(), CaptureSize);
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtCreateProcess(OUT PHANDLE ProcessHandle,
                IN ACCESS_MASK DesiredAccess,
                IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                IN HANDLE ParentProcess,
                IN BOOLEAN InheritObjectTable,
                IN HANDLE SectionHandle OPTIONAL,
                IN HANDLE DebugPort OPTIONAL,
                IN HANDLE ExceptionPort OPTIONAL)
{
    ULONG Flags = 0;
    PSTRACE(PS_PROCESS_DEBUG,
            "Parent: %p Attributes: %p\n", ParentProcess, ObjectAttributes);

    /* Set new-style flags */
    if ((ULONG_PTR)SectionHandle & 1) Flags |= PROCESS_CREATE_FLAGS_BREAKAWAY;
    if ((ULONG_PTR)DebugPort & 1) Flags |= PROCESS_CREATE_FLAGS_NO_DEBUG_INHERIT;
    if (InheritObjectTable) Flags |= PROCESS_CREATE_FLAGS_INHERIT_HANDLES;

    /* Call the new API */
    return NtCreateProcessEx(ProcessHandle,
                             DesiredAccess,
                             ObjectAttributes,
                             ParentProcess,
                             Flags,
                             SectionHandle,
                             DebugPort,
                             ExceptionPort,
                             FALSE);
}

/*
 * Protected system processes. System, smss, csrss, wininit and services are protected, as on Windows 10: a
 * caller that is not itself protected (as strongly) gets only the limited rights, whatever its token and
 * privileges say; PROCESS_QUERY_INFORMATION, VM access, handle duplication, thread creation, termination,
 * the security descriptor and MAXIMUM_ALLOWED are refused (measured on Windows 10 22H2, protection levels
 * 0x72 for System and 0x61 for the others; the process rights granted there are SYNCHRONIZE,
 * PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_SET_LIMITED_INFORMATION and PROCESS_SUSPEND_RESUME).
 *
 * There is no image signing here, so a process is protected when it descends from a protected process (the
 * System process is the root) or from winlogon, and runs one of these images from a system32 directory.
 * Callers running as LocalSystem are not held back (Windows holds them back too): the services of this
 * system, such as the LSA server opening its clients and debuggers run as SYSTEM, open these processes with
 * wider rights. Windows is stricter here; this is the one place where the behaviour is deliberately looser.
 */
extern LUID SeSystemAuthenticationId;

static const WCHAR PspProtectedImages[][13] =
{
    L"smss.exe", L"csrss.exe", L"wininit.exe", L"services.exe"
};

/* TRUE if the image of Process is one of Names from a system32 directory */
static BOOLEAN
PspIsSystem32Image(
    _In_ PEPROCESS Process,
    _In_ const WCHAR (*Names)[13],
    _In_ ULONG Count)
{
    PUNICODE_STRING Name;
    USHORT Length, Chars;
    PWSTR Leaf;
    ULONG i;

    if (!Process->SeAuditProcessCreationInfo.ImageFileName) return FALSE;
    Name = &Process->SeAuditProcessCreationInfo.ImageFileName->Name;
    Length = Name->Length / sizeof(WCHAR);
    if (!Name->Buffer || !Length) return FALSE;

    /* the leaf, and the directory before it must be system32 */
    for (Leaf = Name->Buffer + Length; Leaf > Name->Buffer && Leaf[-1] != L'\\'; Leaf--);
    Chars = (USHORT)(Name->Buffer + Length - Leaf);
    if (Leaf == Name->Buffer || (Leaf - Name->Buffer) < 10) return FALSE;
    if (_wcsnicmp(Leaf - 10, L"\\system32\\", 10) != 0) return FALSE;

    for (i = 0; i < Count; i++)
    {
        if (Chars == wcslen(Names[i]) && !_wcsnicmp(Leaf, Names[i], Chars))
            return TRUE;
    }
    return FALSE;
}

/* TRUE if the primary token of Process is LocalSystem's */
static BOOLEAN
PspIsLocalSystemProcess(
    _In_ PEPROCESS Process)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    LUID Luid;
    BOOLEAN Result = FALSE;

    if (NT_SUCCESS(SeQueryAuthenticationIdToken(Token, &Luid)) &&
        RtlEqualLuid(&Luid, &SeSystemAuthenticationId))
        Result = TRUE;
    PsDereferencePrimaryToken(Token);
    return Result;
}

VOID
NTAPI
PspInheritProcessProtection(
    _In_ PEPROCESS Process,
    _In_opt_ PEPROCESS Parent)
{
    static const WCHAR Winlogon[1][13] = { L"winlogon.exe" };

    if (!Parent) return;

    /* the protected processes start others; so does winlogon, which starts services.exe here (wininit
     * does on Windows) and is not protected itself, as on Windows */
    if (!Parent->Protection &&
        !(PspIsSystem32Image(Parent, Winlogon, 1) && PspIsLocalSystemProcess(Parent)))
        return;

    if (PspIsSystem32Image(Process, PspProtectedImages, RTL_NUMBER_OF(PspProtectedImages)))
        Process->Protection = PS_PROTECTION(PS_PROTECTED_TYPE_LIGHT, PS_PROTECTED_SIGNER_WINTCB);
}

/* TRUE if the caller may not open Target with DesiredAccess (the open then fails with access denied) */
BOOLEAN
NTAPI
PspProtectedOpenDenied(
    _In_ PEPROCESS Target,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ ACCESS_MASK AllowedAccess)
{
    PEPROCESS Caller = PsGetCurrentProcess();
    UCHAR Own, Prot = Target->Protection;

    if (!Prot || Target == Caller) return FALSE;

    /* a caller protected as strongly (smss opening csrss) is not held back */
    Own = Caller->Protection;
    if (Own &&
        PS_PROTECTION_TYPE(Own) >= PS_PROTECTION_TYPE(Prot) &&
        PS_PROTECTION_SIGNER(Own) >= PS_PROTECTION_SIGNER(Prot))
        return FALSE;

    /* LocalSystem: see above */
    if (PspIsLocalSystemProcess(Caller)) return FALSE;

    if (DesiredAccess & MAXIMUM_ALLOWED) return TRUE;
    RtlMapGenericMask(&DesiredAccess, GenericMapping);
    return (DesiredAccess & ~AllowedAccess) != 0;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtOpenProcess(OUT PHANDLE ProcessHandle,
              IN ACCESS_MASK DesiredAccess,
              IN POBJECT_ATTRIBUTES ObjectAttributes,
              IN PCLIENT_ID ClientId)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    CLIENT_ID SafeClientId;
    ULONG Attributes = 0;
    HANDLE hProcess;
    BOOLEAN HasObjectName = FALSE;
    PETHREAD Thread = NULL;
    PEPROCESS Process = NULL;
    NTSTATUS Status;
    ACCESS_STATE AccessState;
    AUX_ACCESS_DATA AuxData;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "ClientId: %p Attributes: %p\n", ClientId, ObjectAttributes);

    /* Check if we were called from user mode */
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH for probing */
        _SEH2_TRY
        {
            /* Probe the thread handle */
            ProbeForWriteHandle(ProcessHandle);

            /* Check for a CID structure */
            if (ClientId)
            {
                /* Probe and capture it */
                ProbeForRead(ClientId, sizeof(CLIENT_ID), sizeof(ULONG));
                SafeClientId = *ClientId;
                ClientId = &SafeClientId;
            }

            /*
             * Just probe the object attributes structure, don't capture it
             * completely. This is done later if necessary
             */
            ProbeForRead(ObjectAttributes,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));
            HasObjectName = (ObjectAttributes->ObjectName != NULL);

            /* Validate user attributes */
            Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, PreviousMode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Otherwise just get the data directly */
        HasObjectName = (ObjectAttributes->ObjectName != NULL);

        /* Still have to sanitize attributes */
        Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, PreviousMode);
    }

    /* Can't pass both, fail */
    if ((HasObjectName) && (ClientId)) return STATUS_INVALID_PARAMETER_MIX;

    /* Create an access state */
    Status = SeCreateAccessState(&AccessState,
                                 &AuxData,
                                 DesiredAccess,
                                 &PsProcessType->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status)) return Status;

    /* Check if this is a debugger */
    if (SeSinglePrivilegeCheck(SeDebugPrivilege, PreviousMode))
    {
        /* Did he want full access? */
        if (AccessState.RemainingDesiredAccess & MAXIMUM_ALLOWED)
        {
            /* Give it to him */
            AccessState.PreviouslyGrantedAccess |= PROCESS_ALL_ACCESS;
        }
        else
        {
            /* Otherwise just give every other access he could want */
            AccessState.PreviouslyGrantedAccess |=
                AccessState.RemainingDesiredAccess;
        }

        /* The caller desires nothing else now */
        AccessState.RemainingDesiredAccess = 0;
    }

    /* Open by name if one was given */
    if (HasObjectName)
    {
        /* Open it */
        Status = ObOpenObjectByName(ObjectAttributes,
                                    PsProcessType,
                                    PreviousMode,
                                    &AccessState,
                                    0,
                                    NULL,
                                    &hProcess);

        /* Get rid of the access state */
        SeDeleteAccessState(&AccessState);
    }
    else if (ClientId)
    {
        /* Open by Thread ID */
        if (ClientId->UniqueThread)
        {
            /* Get the Process */
            Status = PsLookupProcessThreadByCid(ClientId, &Process, &Thread);
        }
        else
        {
            /* Get the Process */
            Status = PsLookupProcessByProcessId(ClientId->UniqueProcess,
                                                &Process);
        }

        /* Check if we didn't find anything */
        if (!NT_SUCCESS(Status))
        {
            /* NT6+ reports an unknown process ID as an invalid client ID */
            if ((Status == STATUS_INVALID_PARAMETER) && (NtMajorVersion >= 6))
                Status = STATUS_INVALID_CID;

            /* Get rid of the access state and return */
            SeDeleteAccessState(&AccessState);
            return Status;
        }

        /* The id is not valid yet if the creator has not inserted the process */
        if (!PspIsObjectInserted(Process))
        {
            SeDeleteAccessState(&AccessState);
            if (Thread) ObDereferenceObject(Thread);
            ObDereferenceObject(Process);
            return STATUS_INVALID_CID;
        }

        /* A protected process gives a caller outside the protection only the limited rights */
        if (PreviousMode != KernelMode &&
            PspProtectedOpenDenied(Process,
                                   DesiredAccess,
                                   &PsProcessType->TypeInfo.GenericMapping,
                                   PS_PROTECTED_PROCESS_ALLOWED_ACCESS))
        {
            SeDeleteAccessState(&AccessState);
            if (Thread) ObDereferenceObject(Thread);
            ObDereferenceObject(Process);
            return STATUS_ACCESS_DENIED;
        }

        /* Open the Process Object */
        Status = ObOpenObjectByPointer(Process,
                                       Attributes,
                                       &AccessState,
                                       0,
                                       PsProcessType,
                                       PreviousMode,
                                       &hProcess);

        /* Delete the access state */
        SeDeleteAccessState(&AccessState);

        /* Dereference the thread if we used it */
        if (Thread) ObDereferenceObject(Thread);

        /* Dereference the Process */
        ObDereferenceObject(Process);
    }
    else
    {
        /* neither an object name nor a client id was passed */
        return STATUS_INVALID_PARAMETER_MIX;
    }

    /* Check for success */
    if (NT_SUCCESS(Status))
    {
        /* Use SEH for write back */
        _SEH2_TRY
        {
            /* Write back the handle */
            *ProcessHandle = hProcess;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Get the exception code */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Return status */
    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
ULONG64
PsQueryTotalCycleTimeProcess(
    _Inout_ PEPROCESS Process,
    _Out_ PULONG64 CycleTimeStamp)
{
    ULONG64 CurrentCycleTime, TotalCycleTime;
    KIRQL OldIrql;

    /* Raise IRQL, so we stay on the same processor */
    OldIrql = KeRaiseIrqlToDpcLevel();

#ifdef CONFIG_SMP
    // FIXME should send an IPI to all processors running this process to update
    // their cycle times.
#endif

    /* Get the current cycle time */
    CurrentCycleTime = KxQueryProcessorCycleTime();

    /* Get the process' cycle time */
    TotalCycleTime = Process->CycleTime;

    /* Check if this is the current process */
    if (Process == PsGetCurrentProcess())
    {
        /* Add the additional cycle time from the current thread */
        TotalCycleTime += CurrentCycleTime - KeGetCurrentPrcb()->StartCycles;
    }

    /* Lower IRQL */
    KeLowerIrql(OldIrql);

    /* Return the current cycle time as the time stamp */
    if (CycleTimeStamp)
    {
        *CycleTimeStamp = CurrentCycleTime;
    }

    /* Return the total cycle time */
    return TotalCycleTime;
}

NTSTATUS
NTAPI
NtGetNextProcess(
    _In_opt_ HANDLE ProcessHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_ ULONG Flags,
    _Out_ PHANDLE NewProcessHandle)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PEPROCESS Process, NextProcess;
    HANDLE NextProcessHandle;
    BOOLEAN Reverse = FALSE;
    NTSTATUS Status;
    PAGED_CODE();

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWriteHandle(NewProcessHandle);
        *NewProcessHandle = NULL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewProcessHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Only allowed flag is PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS */
    if (Flags & ~PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS)
    {
        DPRINT1("Invalid flags %lx\n", Flags);
        return STATUS_INVALID_PARAMETER;
    }

    Reverse = BooleanFlagOn(Flags, PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS);

    /* Validate handle attributes */
    HandleAttributes = ObpValidateAttributes(HandleAttributes, PreviousMode);

    /* Check if the user passed a process handle */
    if (ProcessHandle != NULL)
    {
        /* Reference the process: the walk only needs a handle, it asks no access of it, as on Windows */
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           0,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to reference process handle 0x%p\n", ProcessHandle);
            return Status;
        }
    }
    else
    {
        Process = NULL;
    }

    /* Get the next process (this will dereference the previous process) */
    NextProcess = PsGetNextProcessEx(Process, Reverse);

    for (;;)
    {
        /* Skip a process that its creator has not inserted yet */
        while (NextProcess != NULL && !PspIsObjectInserted(NextProcess))
        {
            NextProcess = PsGetNextProcessEx(NextProcess, Reverse);
        }

        /* Fail, if no process was found */
        if (NextProcess == NULL)
        {
            return STATUS_NO_MORE_ENTRIES;
        }

        /* Open the process object */
        Status = ObOpenObjectByPointer(NextProcess,
                                       HandleAttributes,
                                       NULL,
                                       DesiredAccess,
                                       PsProcessType,
                                       PreviousMode,
                                       &NextProcessHandle);
        if (NT_SUCCESS(Status))
        {
            /* Dereference the next process */
            ObDereferenceObject(NextProcess);
            break;
        }

        /*
         * A process the caller may not open with this access is not an error of the walk:
         * it is passed over, as it is on Windows (the walk ends with STATUS_NO_MORE_ENTRIES).
         * Any other failure is returned.
         */
        if (Status != STATUS_ACCESS_DENIED)
        {
            ObDereferenceObject(NextProcess);
            DPRINT1("Failed to open next process object\n");
            return Status;
        }

        /* Get the process after the denied one (this will dereference the denied one) */
        NextProcess = PsGetNextProcessEx(NextProcess, Reverse);
    }

    /* Return the new process handle */
    _SEH2_TRY
    {
        *NewProcessHandle = NextProcessHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* The handle is in the caller's table: another thread of it may have closed the value and had it
           reused by now, so it is not closed by its value here. The caller gets the exception code. */
        DPRINT1("Exception while accessing NewProcessHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtGetNextThread(
    _In_ HANDLE ProcessHandle,
    _In_opt_ HANDLE ThreadHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_opt_ _Reserved_ ULONG Flags,
    _Out_ PHANDLE NewThreadHandle)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PEPROCESS Process;
    PETHREAD Thread, NextThread;
    HANDLE NextThreadHandle;
    NTSTATUS Status;
    PAGED_CODE();

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWriteHandle(NewThreadHandle);
        *NewThreadHandle = NULL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewThreadHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Flags is reserved and must be 0 */
    if (Flags != 0)
    {
        DPRINT1("Warning: NtGetNextThread Flags %lx\n", Flags);
        return STATUS_INVALID_PARAMETER;
    }

    /* Validate handle attributes */
    HandleAttributes = ObpValidateAttributes(HandleAttributes, PreviousMode);

    /* Reference the processs */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_INFORMATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to reference process handle 0x%p\n", ProcessHandle);
        return Status;
    }

    /* Check if the user passed a thread handle */
    if (ThreadHandle != NULL)
    {
        /* Reference the thread */
        Status = ObReferenceObjectByHandle(ThreadHandle,
                                           THREAD_QUERY_LIMITED_INFORMATION,
                                           PsThreadType,
                                           PreviousMode,
                                           (PVOID*)&Thread,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to reference thread handle 0x%p\n", ThreadHandle);
            ObDereferenceObject(Process);
            return Status;
        }
    }
    else
    {
        Thread = NULL;
    }

    /*
     * Reject a starting thread that does not belong to the queried process.
     * PsGetNextProcessThread() resumes the walk from Thread->ThreadListEntry but
     * terminates on Process->ThreadListHead; a thread from another process links
     * into a foreign list, so the helper would eventually treat that process's
     * list head as an ETHREAD (CONTAINING_RECORD type confusion) and reference a
     * fabricated object header. Release both references on rejection.
     */
    if (Thread != NULL && Thread->ThreadsProcess != Process)
    {
        DPRINT1("Thread %p does not belong to process %p\n", Thread, Process);
        ObDereferenceObject(Thread);
        ObDereferenceObject(Process);
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * Walk the threads until one can be opened with the requested access.
     * A thread that cannot be opened because access is denied (e.g. a zero
     * access request) is skipped, like Windows does.
     */
    for (;;)
    {
        /* Get the next thread (this will dereference the previous thread) */
        NextThread = PsGetNextProcessThread(Process, Thread);

        /* Fail, if no thread was found */
        if (NextThread == NULL)
        {
            ObDereferenceObject(Process);
            return STATUS_NO_MORE_ENTRIES;
        }

        /* Skip a thread that its creator has not inserted yet */
        if (!PspIsObjectInserted(NextThread))
        {
            Thread = NextThread;
            continue;
        }

        /* Open the Thread Object */
        Status = ObOpenObjectByPointer(NextThread,
                                       HandleAttributes,
                                       NULL,
                                       DesiredAccess,
                                       PsThreadType,
                                       PreviousMode,
                                       &NextThreadHandle);
        if (Status != STATUS_ACCESS_DENIED)
            break;

        /* Skip this thread and continue from it */
        Thread = NextThread;
    }

    /* Dereference the next thread and the process */
    ObDereferenceObject(NextThread);
    ObDereferenceObject(Process);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open next thread object\n");
        return Status;
    }

    /* Return the new thread handle */
    _SEH2_TRY
    {
        *NewThreadHandle = NextThreadHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* The handle is in the caller's table: another thread of it may have closed the value and had it
           reused by now, so it is not closed by its value here. The caller gets the exception code. */
        DPRINT1("Exception while accessing NewThreadHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

/* EOF */

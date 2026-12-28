/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/ex/sysinfo.c
 * PURPOSE:         System information functions
 *
 * PROGRAMMERS:     David Welch (welch@mcmail.com)
 *                  Aleksey Bragin (aleksey@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#include <wmidata.h>
#include <wmistr.h>
#define NDEBUG
#include <debug.h>

/* The maximum size of an environment value (in bytes) */
#define MAX_ENVVAL_SIZE 1024

#define SIG_ACPI 0x41435049
#define SIG_FIRM 0x4649524D
#define SIG_RSMB 0x52534D42

extern LIST_ENTRY HandleTableListHead;
extern EX_PUSH_LOCK HandleTableListLock;

FAST_MUTEX ExpEnvironmentLock;
ERESOURCE ExpFirmwareTableResource;
LIST_ENTRY ExpFirmwareTableProviderListHead;

FORCEINLINE
NTSTATUS
ExpConvertLdrModuleToRtlModule(IN ULONG ModuleCount,
                               IN PLDR_DATA_TABLE_ENTRY LdrEntry,
                               OUT PRTL_PROCESS_MODULE_INFORMATION ModuleInfo)
{
    PCHAR p;
    NTSTATUS Status;
    ANSI_STRING ModuleName;

    /* Fill it out */
    ModuleInfo->MappedBase = NULL;
    ModuleInfo->ImageBase = LdrEntry->DllBase;
    ModuleInfo->ImageSize = LdrEntry->SizeOfImage;
    ModuleInfo->Flags = LdrEntry->Flags;
    ModuleInfo->LoadCount = LdrEntry->LoadCount;
    ModuleInfo->LoadOrderIndex = (USHORT)ModuleCount;
    ModuleInfo->InitOrderIndex = 0;

    /* Setup name */
    RtlInitEmptyAnsiString(&ModuleName,
                           ModuleInfo->FullPathName,
                           sizeof(ModuleInfo->FullPathName));

    /* Convert it */
    Status = RtlUnicodeStringToAnsiString(&ModuleName,
                                          &LdrEntry->FullDllName,
                                          FALSE);
    if ((NT_SUCCESS(Status)) || (Status == STATUS_BUFFER_OVERFLOW))
    {
        /* Calculate offset to name */
        p = ModuleName.Buffer + ModuleName.Length;
        while ((p > ModuleName.Buffer) && (*--p))
        {
            /* Check if we found the separator */
            if (*p == OBJ_NAME_PATH_SEPARATOR)
            {
                /* We did, break out */
                p++;
                break;
            }
        }

        /* Set the offset */
        ModuleInfo->OffsetToFileName = (USHORT)(p - ModuleName.Buffer);
    }
    else
    {
        /* Return empty name */
        ModuleInfo->FullPathName[0] = ANSI_NULL;
        ModuleInfo->OffsetToFileName = 0;
    }

    return Status;
}

NTSTATUS
NTAPI
ExpQueryModuleInformation(IN PLIST_ENTRY KernelModeList,
                          IN PLIST_ENTRY UserModeList,
                          OUT PRTL_PROCESS_MODULES Modules,
                          IN ULONG Length,
                          OUT PULONG ReturnLength)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG RequiredLength;
    PRTL_PROCESS_MODULE_INFORMATION ModuleInfo;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    ULONG ModuleCount = 0;
    PLIST_ENTRY NextEntry;

    /* Setup defaults */
    RequiredLength = FIELD_OFFSET(RTL_PROCESS_MODULES, Modules);
    ModuleInfo = &Modules->Modules[0];

    /* Loop the kernel list */
    NextEntry = KernelModeList->Flink;
    while (NextEntry != KernelModeList)
    {
        /* Get the entry */
        LdrEntry = CONTAINING_RECORD(NextEntry,
                                     LDR_DATA_TABLE_ENTRY,
                                     InLoadOrderLinks);

        /* Update size and check if we can manage one more entry */
        RequiredLength += sizeof(RTL_PROCESS_MODULE_INFORMATION);
        if (Length >= RequiredLength)
        {
            Status = ExpConvertLdrModuleToRtlModule(ModuleCount,
                                                    LdrEntry,
                                                    ModuleInfo);

            /* Go to the next module */
            ModuleInfo++;
        }
        else
        {
            /* Set error code */
            Status = STATUS_INFO_LENGTH_MISMATCH;
        }

        /* Update count and move to next entry */
        ModuleCount++;
        NextEntry = NextEntry->Flink;
    }

    /* Check if caller also wanted user modules */
    if (UserModeList)
    {
        NextEntry = UserModeList->Flink;
        while (NextEntry != UserModeList)
        {
            /* Get the entry */
            LdrEntry = CONTAINING_RECORD(NextEntry,
                                         LDR_DATA_TABLE_ENTRY,
                                         InLoadOrderLinks);

            /* Update size and check if we can manage one more entry */
            RequiredLength += sizeof(RTL_PROCESS_MODULE_INFORMATION);
            if (Length >= RequiredLength)
            {
                Status = ExpConvertLdrModuleToRtlModule(ModuleCount,
                                                        LdrEntry,
                                                        ModuleInfo);

                /* Go to the next module */
                ModuleInfo++;
            }
            else
            {
                /* Set error code */
                Status = STATUS_INFO_LENGTH_MISMATCH;
            }

            /* Update count and move to next entry */
            ModuleCount++;
            NextEntry = NextEntry->Flink;
        }
    }

    /* Update return length */
    if (ReturnLength) *ReturnLength = RequiredLength;

    /* Validate the length again */
    if (Length >= FIELD_OFFSET(RTL_PROCESS_MODULES, Modules))
    {
        /* Set the final count */
        Modules->NumberOfModules = ModuleCount;
    }
    else
    {
        /* Otherwise, we failed */
        Status = STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Done */
    return Status;
}

VOID
NTAPI
ExUnlockUserBuffer(PMDL Mdl)
{
    MmUnlockPages(Mdl);
    ExFreePoolWithTag(Mdl, TAG_MDL);
}

NTSTATUS
NTAPI
ExLockUserBuffer(
    PVOID BaseAddress,
    ULONG Length,
    KPROCESSOR_MODE AccessMode,
    LOCK_OPERATION Operation,
    PVOID *MappedSystemVa,
    PMDL *OutMdl)
{
    PMDL Mdl;
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);

    *MappedSystemVa = NULL;
    *OutMdl = NULL;

    /* Allocate an MDL for the buffer */
    Mdl = IoAllocateMdl(BaseAddress, Length, FALSE, TRUE, NULL);
    if (Mdl == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        MmProbeAndLockPages(Mdl, AccessMode, Operation);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(Mdl, TAG_MDL);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Return the safe kernel mode buffer */
    *MappedSystemVa = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    if (*MappedSystemVa == NULL)
    {
        ExUnlockUserBuffer(Mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Return the MDL */
    *OutMdl = Mdl;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
ExpGetRawSMBiosTable(
    _Out_opt_ PVOID Buffer,
    _Out_ ULONG * OutSize,
    _In_ ULONG BufferSize)
{
    NTSTATUS Status;
    PVOID DataBlockObject;
    PWNODE_ALL_DATA AllData;
    ULONG WMIBufSize;

    ASSERT(OutSize != NULL);
    *OutSize = 0;

    /* Open the data block object for the SMBIOS table */
    Status = IoWMIOpenBlock(&MSSmBios_RawSMBiosTables_GUID,
                            WMIGUID_QUERY,
                            &DataBlockObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IoWMIOpenBlock failed: 0x%08lx\n", Status);
        return Status;
    }

    /* Query the required buffer size */
    WMIBufSize = 0;
    Status = IoWMIQueryAllData(DataBlockObject, &WMIBufSize, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IoWMIOpenBlock failed: 0x%08lx\n", Status);
        ObDereferenceObject(DataBlockObject);
        return Status;
    }

    AllData = ExAllocatePoolWithTag(PagedPool, WMIBufSize, 'itfS');
    if (AllData == NULL)
    {
        DPRINT1("Failed to allocate %lu bytes for SMBIOS tables\n", WMIBufSize);
        ObDereferenceObject(DataBlockObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Query the buffer data */
    Status = IoWMIQueryAllData(DataBlockObject, &WMIBufSize, AllData);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IoWMIOpenBlock failed: 0x%08lx\n", Status);
        ExFreePoolWithTag(AllData, 'itfS');
        ObDereferenceObject(DataBlockObject);
        return Status;
    }

    /* Drop the reference IoWMIOpenBlock gave us */
    ObDereferenceObject(DataBlockObject);

    Status = STATUS_SUCCESS;
    *OutSize = AllData->FixedInstanceSize;
    if (Buffer != NULL)
    {
        if (BufferSize >= *OutSize)
        {
            RtlMoveMemory(Buffer, AllData + 1, *OutSize);
        }
        else
        {
            Status = STATUS_BUFFER_TOO_SMALL;
        }
    }

    /* Free the buffer */
    ExFreePoolWithTag(AllData, 'itfS');
    return Status;
}

/* FUNCTIONS *****************************************************************/

/*
 * @implemented
 */
VOID
NTAPI
ExGetCurrentProcessorCpuUsage(PULONG CpuUsage)
{
    PKPRCB Prcb;
    ULONG TotalTime;
    ULONGLONG ScaledIdle;

    Prcb = KeGetCurrentPrcb();

    ScaledIdle = (ULONGLONG)Prcb->IdleThread->KernelTime * 100;
    TotalTime = Prcb->KernelTime + Prcb->UserTime;
    if (TotalTime != 0)
        *CpuUsage = (ULONG)(100 - (ScaledIdle / TotalTime));
    else
        *CpuUsage = 0;
}

/*
 * @implemented
 */
VOID
NTAPI
ExGetCurrentProcessorCounts(PULONG IdleTime,
                            PULONG KernelAndUserTime,
                            PULONG ProcessorNumber)
{
    PKPRCB Prcb;

    Prcb = KeGetCurrentPrcb();

    *IdleTime = Prcb->IdleThread->KernelTime;
    *KernelAndUserTime = Prcb->KernelTime + Prcb->UserTime;
    *ProcessorNumber = (ULONG)Prcb->Number;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
ExIsProcessorFeaturePresent(IN ULONG ProcessorFeature)
{
    /* Quick check to see if it exists at all */
    if (ProcessorFeature >= PROCESSOR_FEATURE_MAX) return(FALSE);

    /* Return our support for it */
    return(SharedUserData->ProcessorFeatures[ProcessorFeature]);
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
ExVerifySuite(SUITE_TYPE SuiteType)
{
    if (SuiteType == Personal) return TRUE;
    return FALSE;
}

NTSTATUS
NTAPI
NtQuerySystemEnvironmentValue(IN PUNICODE_STRING VariableName,
                              OUT PWSTR ValueBuffer,
                              IN ULONG ValueBufferLength,
                              IN OUT PULONG ReturnLength OPTIONAL)
{
    ANSI_STRING AName;
    UNICODE_STRING WName;
    ARC_STATUS Result;
    PCH AnsiValueBuffer;
    ANSI_STRING AValue;
    UNICODE_STRING WValue;
    KPROCESSOR_MODE PreviousMode;
    NTSTATUS Status;
    PAGED_CODE();

    /* Check if the call came from user mode */
    PreviousMode = ExGetPreviousMode();
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Probe the input and output buffers */
            ProbeForRead(VariableName, sizeof(UNICODE_STRING), sizeof(ULONG));
            ProbeForWrite(ValueBuffer, ValueBufferLength, sizeof(WCHAR));
            if (ReturnLength != NULL) ProbeForWriteUlong(ReturnLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* According to NTInternals the SeSystemEnvironmentName privilege is required! */
    if (!SeSinglePrivilegeCheck(SeSystemEnvironmentPrivilege, PreviousMode))
    {
        DPRINT1("NtQuerySystemEnvironmentValue: Caller requires the SeSystemEnvironmentPrivilege privilege!\n");
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* Copy the name to kernel space if necessary */
    Status = ProbeAndCaptureUnicodeString(&WName, PreviousMode, VariableName);
    if (!NT_SUCCESS(Status)) return Status;

    /* Convert the name to ANSI and release the captured UNICODE string */
    Status = RtlUnicodeStringToAnsiString(&AName, &WName, TRUE);
    ReleaseCapturedUnicodeString(&WName, PreviousMode);
    if (!NT_SUCCESS(Status)) return Status;

    /* Allocate a buffer for the ANSI environment variable */
    AnsiValueBuffer = ExAllocatePoolWithTag(NonPagedPool, MAX_ENVVAL_SIZE, 'rvnE');
    if (AnsiValueBuffer == NULL)
    {
        RtlFreeAnsiString(&AName);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Get the environment variable and free the ANSI name */
    Result = HalGetEnvironmentVariable(AName.Buffer,
                                       MAX_ENVVAL_SIZE,
                                       AnsiValueBuffer);
    RtlFreeAnsiString(&AName);

    /* Check if we had success */
    if (Result == ESUCCESS)
    {
        /* Copy the result back to the caller. */
        _SEH2_TRY
        {
            /* Initialize ANSI string from the result */
            RtlInitAnsiString(&AValue, AnsiValueBuffer);

            /* Initialize a UNICODE string from the callers buffer */
            RtlInitEmptyUnicodeString(&WValue, ValueBuffer, (USHORT)ValueBufferLength);

            /* Convert the result to UNICODE */
            Status = RtlAnsiStringToUnicodeString(&WValue, &AValue, FALSE);

            if (ReturnLength != NULL)
                *ReturnLength = WValue.Length;
        }
        _SEH2_EXCEPT(ExSystemExceptionFilter())
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        Status = STATUS_UNSUCCESSFUL;
    }

    /* Free the allocated ANSI value buffer */
    ExFreePoolWithTag(AnsiValueBuffer, 'rvnE');

    return Status;
}


NTSTATUS
NTAPI
NtSetSystemEnvironmentValue(IN PUNICODE_STRING VariableName,
                            IN PUNICODE_STRING Value)
{
    UNICODE_STRING CapturedName, CapturedValue;
    ANSI_STRING AName, AValue;
    KPROCESSOR_MODE PreviousMode;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /*
     * Copy the strings to kernel space if necessary
     */
    Status = ProbeAndCaptureUnicodeString(&CapturedName,
                                          PreviousMode,
                                          VariableName);
    if (NT_SUCCESS(Status))
    {
        Status = ProbeAndCaptureUnicodeString(&CapturedValue,
                                              PreviousMode,
                                              Value);
        if (NT_SUCCESS(Status))
        {
            /*
             * according to ntinternals the SeSystemEnvironmentName privilege is required!
             */
            if (SeSinglePrivilegeCheck(SeSystemEnvironmentPrivilege,
                                       PreviousMode))
            {
                /*
                 * convert the strings to ANSI
                 */
                Status = RtlUnicodeStringToAnsiString(&AName,
                                                      &CapturedName,
                                                      TRUE);
                if (NT_SUCCESS(Status))
                {
                    Status = RtlUnicodeStringToAnsiString(&AValue,
                                                          &CapturedValue,
                                                          TRUE);
                    if (NT_SUCCESS(Status))
                    {
                        ARC_STATUS Result = HalSetEnvironmentVariable(AName.Buffer,
                                                                      AValue.Buffer);

                        Status = (Result ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
                    }
                }
            }
            else
            {
                DPRINT1("NtSetSystemEnvironmentValue: Caller requires the SeSystemEnvironmentPrivilege privilege!\n");
                Status = STATUS_PRIVILEGE_NOT_HELD;
            }

            ReleaseCapturedUnicodeString(&CapturedValue,
                                         PreviousMode);
        }

        ReleaseCapturedUnicodeString(&CapturedName,
                                     PreviousMode);
    }

    return Status;
}

extern BOOLEAN ExpBootedViaEfi;

NTSTATUS
NTAPI
NtEnumerateSystemEnvironmentValuesEx(IN ULONG InformationClass,
                                     IN PVOID Buffer,
                                     IN ULONG BufferLength)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtQuerySystemEnvironmentValueEx(
    _In_ PUNICODE_STRING VariableName,
    _In_ LPGUID VendorGuid,
    _Out_opt_ PVOID Value,
    _Inout_ PULONG ReturnLength,
    _Out_opt_ PULONG Attributes)
{
    /*
     * Firmware variables do not exist on a legacy BIOS computer: the call fails with
     * ERROR_INVALID_FUNCTION there. On a UEFI computer it needs SeSystemEnvironmentPrivilege
     * and fails with an error that is specific to the firmware: GetFirmwareEnvironmentVariable
     * documents this as the way to tell the two apart (a dummy name and GUID: ERROR_INVALID_FUNCTION on
     * BIOS, another error on UEFI). The UEFI variable services are not used yet: no variable is found.
     */
    if (!ExpBootedViaEfi)
        return STATUS_NOT_IMPLEMENTED;

    if (!SeSinglePrivilegeCheck(SeSystemEnvironmentPrivilege, ExGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;

    UNIMPLEMENTED;
    return STATUS_VARIABLE_NOT_FOUND;
}

NTSTATUS
NTAPI
NtSetSystemEnvironmentValueEx(
    _In_ PUNICODE_STRING VariableName,
    _In_ LPGUID VendorGuid,
    _In_reads_bytes_opt_(ValueLength) PVOID Value,
    _In_ ULONG ValueLength,
    _In_ ULONG Attributes)
{
    /* Same order of checks as NtQuerySystemEnvironmentValueEx; writing is not implemented */
    if (ExpBootedViaEfi &&
        !SeSinglePrivilegeCheck(SeSystemEnvironmentPrivilege, ExGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;

    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/* --- Query/Set System Information --- */

/*
 * NOTE: QSI_DEF(n) and SSI_DEF(n) define _cdecl function symbols
 * so the stack is popped only in one place on x86 platform.
 */
#define QSI_USE(n) QSI##n
#define QSI_DEF(n) \
static NTSTATUS QSI_USE(n) (PVOID Buffer, ULONG Size, PULONG ReqSize)

#define SSI_USE(n) SSI##n
#define SSI_DEF(n) \
static NTSTATUS SSI_USE(n) (PVOID Buffer, ULONG Size)

VOID
NTAPI
ExQueryPoolUsage(OUT PULONG PagedPoolPages,
                 OUT PULONG NonPagedPoolPages,
                 OUT PULONG PagedPoolAllocs,
                 OUT PULONG PagedPoolFrees,
                 OUT PULONG PagedPoolLookasideHits,
                 OUT PULONG NonPagedPoolAllocs,
                 OUT PULONG NonPagedPoolFrees,
                 OUT PULONG NonPagedPoolLookasideHits);

/* Class 0 - Basic Information */
QSI_DEF(SystemBasicInformation)
{
    PSYSTEM_BASIC_INFORMATION Sbi
        = (PSYSTEM_BASIC_INFORMATION) Buffer;

    *ReqSize = sizeof(SYSTEM_BASIC_INFORMATION);

    /* Check user buffer's size */
    if (Size != sizeof(SYSTEM_BASIC_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    RtlZeroMemory(Sbi, Size);
    Sbi->Reserved = 0;
    Sbi->TimerResolution = KeMaximumIncrement;
    Sbi->PageSize = PAGE_SIZE;
    Sbi->NumberOfPhysicalPages = MmNumberOfPhysicalPages;
    Sbi->LowestPhysicalPageNumber = (ULONG)MmLowestPhysicalPage;
    Sbi->HighestPhysicalPageNumber = (ULONG)MmHighestPhysicalPage;
    Sbi->AllocationGranularity = MM_VIRTMEM_GRANULARITY; /* hard coded on Intel? */
    Sbi->MinimumUserModeAddress = 0x10000; /* Top of 64k */
    Sbi->MaximumUserModeAddress = (ULONG_PTR)MmHighestUserAddress;
    Sbi->ActiveProcessorsAffinityMask = KeActiveProcessors;
    Sbi->NumberOfProcessors = KeNumberProcessors;

    return STATUS_SUCCESS;
}

/* Class 1 - Processor Information */
QSI_DEF(SystemProcessorInformation)
{
    PSYSTEM_PROCESSOR_INFORMATION Spi
        = (PSYSTEM_PROCESSOR_INFORMATION) Buffer;

    *ReqSize = sizeof(SYSTEM_PROCESSOR_INFORMATION);

    /* Check user buffer's size */
    if (Size < sizeof(SYSTEM_PROCESSOR_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    Spi->ProcessorArchitecture = KeProcessorArchitecture;
    Spi->ProcessorLevel = KeProcessorLevel;
    Spi->ProcessorRevision = KeProcessorRevision;
#if (NTDDI_VERSION < NTDDI_WIN8)
    Spi->Reserved = 0;
#else
    Spi->MaximumProcessors = 0;
#endif

    /* According to Geoff Chappell, on Win 8.1 x64 / Win 10 x86, where this
       field is extended to 64 bits, it continues to produce only the low 32
       bits. For the full value, use SYSTEM_PROCESSOR_FEATURES_INFORMATION.
       See https://www.geoffchappell.com/studies/windows/km/ntoskrnl/api/ex/sysinfo/processor.htm
     */
    Spi->ProcessorFeatureBits = (ULONG)KeFeatureBits;

    DPRINT("Arch %u Level %u Rev 0x%x\n", Spi->ProcessorArchitecture,
        Spi->ProcessorLevel, Spi->ProcessorRevision);

    return STATUS_SUCCESS;
}

/* Class 2 - Performance Information */
QSI_DEF(SystemPerformanceInformation)
{
    LONG i;
    ULONG IdleUser, IdleKernel;
    PKPRCB Prcb;
    PSYSTEM_PERFORMANCE_INFORMATION Spi
        = (PSYSTEM_PERFORMANCE_INFORMATION) Buffer;

    PEPROCESS TheIdleProcess;

    *ReqSize = sizeof(SYSTEM_PERFORMANCE_INFORMATION);

    /* Check user buffer's size */
    if (Size < sizeof(SYSTEM_PERFORMANCE_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    TheIdleProcess = PsIdleProcess;

    IdleKernel = KeQueryRuntimeProcess(&TheIdleProcess->Pcb, &IdleUser);
    Spi->IdleProcessTime.QuadPart = UInt32x32To64(IdleKernel, KeMaximumIncrement);
    Spi->IoReadTransferCount = IoReadTransferCount;
    Spi->IoWriteTransferCount = IoWriteTransferCount;
    Spi->IoOtherTransferCount = IoOtherTransferCount;
    Spi->IoReadOperationCount = IoReadOperationCount;
    Spi->IoWriteOperationCount = IoWriteOperationCount;
    Spi->IoOtherOperationCount = IoOtherOperationCount;
    for (i = 0; i < KeNumberProcessors; i ++)
    {
        Prcb = KiProcessorBlock[i];
        if (Prcb)
        {
            Spi->IoReadTransferCount.QuadPart += Prcb->IoReadTransferCount.QuadPart;
            Spi->IoWriteTransferCount.QuadPart += Prcb->IoWriteTransferCount.QuadPart;
            Spi->IoOtherTransferCount.QuadPart += Prcb->IoOtherTransferCount.QuadPart;
            Spi->IoReadOperationCount += Prcb->IoReadOperationCount;
            Spi->IoWriteOperationCount += Prcb->IoWriteOperationCount;
            Spi->IoOtherOperationCount += Prcb->IoOtherOperationCount;
        }
    }

    Spi->AvailablePages = (ULONG)MmAvailablePages;

    /* Commit charge and limit, in pages. The limit is the one the calling process can charge against
     * (physical memory plus the paging files, less the resident headroom and the kernel reserve, see
     * MiGetChargeableCommitLimit): the available commit (GlobalMemoryStatusEx ullAvailPageFile, the
     * performance counters) is this limit less the charge, so a commitment of that size is granted and a
     * larger one is refused, as on Windows. Never report less than is committed. */
    Spi->CommittedPages = MmTotalCommittedPages;
    Spi->CommitLimit = max(MiGetChargeableCommitLimit(), MmTotalCommittedPages);

    Spi->PeakCommitment = MmPeakCommitment;
    /* The memory manager counts faults and paging I/O per processor (see MI_PRCB_COUNT_ADD); sum them */
    Spi->PageFaultCount = 0;
    Spi->CopyOnWriteCount = 0;
    Spi->TransitionCount = 0;
    Spi->CacheTransitionCount = 0; /* no separate system cache faults: the cache manager maps views */
    Spi->DemandZeroCount = 0;
    Spi->PageReadCount = 0;
    Spi->PageReadIoCount = 0;
    Spi->CacheReadCount = 0;
    Spi->CacheIoCount = 0;
    Spi->DirtyPagesWriteCount = 0;
    Spi->DirtyWriteIoCount = 0;
    Spi->MappedPagesWriteCount = 0;
    Spi->MappedWriteIoCount = 0;
    for (i = 0; i < KeNumberProcessors; i++)
    {
        Prcb = KiProcessorBlock[i];
        if (Prcb)
        {
            Spi->PageFaultCount += Prcb->MmPageFaultCount;
            Spi->CopyOnWriteCount += Prcb->MmCopyOnWriteCount;
            Spi->TransitionCount += Prcb->MmTransitionCount;
            Spi->DemandZeroCount += Prcb->MmDemandZeroCount;
            Spi->PageReadCount += Prcb->MmPageReadCount;
            Spi->PageReadIoCount += Prcb->MmPageReadIoCount;
            Spi->DirtyPagesWriteCount += Prcb->MmDirtyPagesWriteCount;
            Spi->DirtyWriteIoCount += Prcb->MmDirtyWriteIoCount;
            Spi->MappedPagesWriteCount += Prcb->MmMappedPagesWriteCount;
            Spi->MappedWriteIoCount += Prcb->MmMappedWriteIoCount;
        }
    }

    Spi->PagedPoolPages = 0;
    Spi->NonPagedPoolPages = 0;
    Spi->PagedPoolAllocs = 0;
    Spi->PagedPoolFrees = 0;
    Spi->PagedPoolLookasideHits = 0;
    Spi->NonPagedPoolAllocs = 0;
    Spi->NonPagedPoolFrees = 0;
    Spi->NonPagedPoolLookasideHits = 0;
    ExQueryPoolUsage(&Spi->PagedPoolPages,
                     &Spi->NonPagedPoolPages,
                     &Spi->PagedPoolAllocs,
                     &Spi->PagedPoolFrees,
                     &Spi->PagedPoolLookasideHits,
                     &Spi->NonPagedPoolAllocs,
                     &Spi->NonPagedPoolFrees,
                     &Spi->NonPagedPoolLookasideHits);
    Spi->FreeSystemPtes = MiQueryFreeSystemPtes();

    Spi->ResidentSystemCodePage = 0; /* FIXME */

    Spi->TotalSystemDriverPages = 0; /* FIXME */
    Spi->Spare3Count = 0; /* FIXME */

    Spi->ResidentSystemCachePage = MiMemoryConsumers[MC_USER].PagesUsed; /* FIXME */
    Spi->ResidentPagedPoolPage = 0; /* FIXME */

    Spi->ResidentSystemDriverPage = 0; /* FIXME */
    Spi->CcFastReadNoWait = 0; /* FIXME */
    Spi->CcFastReadWait = 0; /* FIXME */
    Spi->CcFastReadResourceMiss = 0; /* FIXME */
    Spi->CcFastReadNotPossible = 0; /* FIXME */

    Spi->CcFastMdlReadNoWait = 0; /* FIXME */
    Spi->CcFastMdlReadWait = 0; /* FIXME */
    Spi->CcFastMdlReadResourceMiss = 0; /* FIXME */
    Spi->CcFastMdlReadNotPossible = 0; /* FIXME */

    Spi->CcMapDataNoWait = CcMapDataNoWait;
    Spi->CcMapDataWait = CcMapDataWait;
    Spi->CcMapDataNoWaitMiss = 0; /* FIXME */
    Spi->CcMapDataWaitMiss = 0; /* FIXME */

    Spi->CcPinMappedDataCount = CcPinMappedDataCount;
    Spi->CcPinReadNoWait = CcPinReadNoWait;
    Spi->CcPinReadWait = CcPinReadWait;
    Spi->CcPinReadNoWaitMiss = 0; /* FIXME */
    Spi->CcPinReadWaitMiss = 0; /* FIXME */
    Spi->CcCopyReadNoWait = 0; /* FIXME */
    Spi->CcCopyReadWait = 0; /* FIXME */
    Spi->CcCopyReadNoWaitMiss = 0; /* FIXME */
    Spi->CcCopyReadWaitMiss = 0; /* FIXME */

    Spi->CcMdlReadNoWait = 0; /* FIXME */
    Spi->CcMdlReadWait = 0; /* FIXME */
    Spi->CcMdlReadNoWaitMiss = 0; /* FIXME */
    Spi->CcMdlReadWaitMiss = 0; /* FIXME */
    Spi->CcReadAheadIos = 0; /* FIXME */
    Spi->CcLazyWriteIos = CcLazyWriteIos;
    Spi->CcLazyWritePages = CcLazyWritePages;
    Spi->CcDataFlushes = CcDataFlushes;
    Spi->CcDataPages = CcDataPages;

    Spi->ContextSwitches = 0;
    Spi->FirstLevelTbFills = 0;
    Spi->SecondLevelTbFills = 0;
    Spi->SystemCalls = 0;
    for (i = 0; i < KeNumberProcessors; i ++)
    {
        Prcb = KiProcessorBlock[i];
        if (Prcb)
        {
            Spi->ContextSwitches += KeGetContextSwitches(Prcb);
            Spi->FirstLevelTbFills += Prcb->KeFirstLevelTbFills;
            Spi->SecondLevelTbFills += Prcb->KeSecondLevelTbFills;
            Spi->SystemCalls += Prcb->KeSystemCalls;
        }
    }

    return STATUS_SUCCESS;
}

/* Class 3 - Time Of Day Information */
QSI_DEF(SystemTimeOfDayInformation)
{
    SYSTEM_TIMEOFDAY_INFORMATION Sti;
    LARGE_INTEGER CurrentTime, LocalTime;

    /* Set amount of written information to 0 */
    *ReqSize = 0;

    /* Check user buffer's size */
    if (Size > sizeof(SYSTEM_TIMEOFDAY_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Get current time */
    KeQuerySystemTime(&CurrentTime);

    /* Zero local buffer */
    RtlZeroMemory(&Sti, sizeof(SYSTEM_TIMEOFDAY_INFORMATION));

    /* Fill local time structure */
    Sti.BootTime= KeBootTime;
    Sti.CurrentTime = CurrentTime;
    /* One read of the bias, so that it cannot tear */
    ExSystemTimeToLocalTime(&CurrentTime, &LocalTime);
    Sti.TimeZoneBias.QuadPart = CurrentTime.QuadPart - LocalTime.QuadPart;
    Sti.TimeZoneId = ExpTimeZoneId;
    Sti.Reserved = 0;

    /* Copy as much as requested by caller */
    RtlCopyMemory(Buffer, &Sti, Size);

    /* Set amount of information we copied */
    *ReqSize = Size;

    return STATUS_SUCCESS;
}

/* Class 4 - Path Information (DEPRECATED) */
QSI_DEF(SystemPathInformation)
{
    /*
     * Since NT 3.51, this information class is trivially implemented.
     * The path to the NT directory is now stored in KUSER_SHARED_DATA
     * as the NtSystemRoot member.
     * Windows Checked builds show the following message and break to
     * the debugger before failing the function as not implemented.
     */
#if DBG
    DPRINT1("EX: SystemPathInformation now available via SharedUserData\n");
    // DbgBreakPoint(); // Not needed in ReactOS.
#endif
    return STATUS_NOT_IMPLEMENTED;
}

static
BOOLEAN
ExpIsCallerBelowMedium(VOID);

/*
 * The process lists (classes 5, 53 and 57), as measured on Windows 10 22H2 x64 (W6): a caller below Medium
 * integrity, by its effective token, is not refused. It gets the idle process and the processes whose
 * primary token is at its level or below and that have a token (a Low caller: its own process, its console host and the other
 * Low processes; not System, not Medium or High processes; a High process whose thread impersonates a
 * Low token: not its own process either), and in class 57 the kernel stack limits of the threads are 0.
 * No kernel address is in the buffer of such a caller: the start address of a thread (of the idle process)
 * that is a kernel address is reported as 0. Not measured: the same for an AppContainer caller, a Medium
 * caller of a standard user, and the stack limits of the threads of another Low process (reported as 0).
 */
/* Class 5 - Process Information / 57 - SystemExtendedProcessInformation  */
static
NTSTATUS
ExpQuerySystemProcessInformation(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size,
    _Out_ PULONG ReqSize,
    _In_ BOOLEAN Extended,
    _In_ ULONG SessionFilter)
{
    const ULONG ThreadInfoSize = Extended ? sizeof(SYSTEM_EXTENDED_THREAD_INFORMATION) : sizeof(SYSTEM_THREAD_INFORMATION);
    PSYSTEM_PROCESS_INFORMATION SpiCurrent;
    /* Tracks the last entry actually written to the buffer, so that the
     * terminating NextEntryOffset = 0 is applied to the real last entry even
     * when the enumeration ends on a skipped (zombie/exiting) process. Without
     * this, a trailing zombie leaves the real last entry's NextEntryOffset
     * pointing at offset == ReturnLength, and a consumer that asserts
     * offset < ReturnLength (e.g. Firefox ProcInfo_win.cpp) overruns/crashes. */
    PSYSTEM_PROCESS_INFORMATION SpiLast = NULL;
    PSYSTEM_THREAD_INFORMATION ThreadInfo;
    PSYSTEM_EXTENDED_THREAD_INFORMATION ThreadInfoEx;
    _SEH2_VOLATILE PEPROCESS Process = NULL;
    PEPROCESS SystemProcess;
    PETHREAD CurrentThread;
    ANSI_STRING ImageName;
    ULONG CurrentSize;
    USHORT ImageNameMaximumLength; // image name length in bytes
    USHORT ImageNameLength;
    PLIST_ENTRY CurrentEntry;
    ULONG TotalSize = 0, ThreadsCount;
    ULONG TotalUser, TotalKernel;
    PUCHAR Current;
    NTSTATUS Status = STATUS_SUCCESS;
    PUNICODE_STRING TempProcessImageName;
    _SEH2_VOLATILE PUNICODE_STRING ProcessImageName = NULL;
    PWCHAR szSrc;
    BOOLEAN Overflow = FALSE;
    SIZE_T CommitCharge;
    ULONG NameBytes;
    /* Kernel-side buffer the fallback image name is composed in.
     * EPROCESS::ImageFileName is CHAR[16], so 16 WCHARs always suffice. */
    WCHAR KernelImageName[sizeof(Process->ImageFileName)];
    UNICODE_STRING KernelImageNameString;
    PWCHAR DestImageName;
    /* Set only while this function owns Process->ProcessLock, so that the
     * exception handler knows whether it has to drop the lock. */
    _SEH2_VOLATILE BOOLEAN ProcessLockHeld = FALSE;
    /* A caller below Medium integrity sees the processes of its own level and below, and no kernel address */
    const BOOLEAN Restricted = ExpIsCallerBelowMedium();
    const ULONG CallerLevel = Restricted ? SeGetCurrentEffectiveIntegrityLevel() : MAXULONG;
    BOOLEAN Hidden;
    ULONG ProcessLevel;

    _SEH2_TRY
    {
        /* scan the process list */

        PSYSTEM_PROCESS_INFORMATION Spi
            = (PSYSTEM_PROCESS_INFORMATION) Buffer;

        *ReqSize = sizeof(SYSTEM_PROCESS_INFORMATION);

        /* Check for overflow */
        if (Size < sizeof(SYSTEM_PROCESS_INFORMATION))
        {
            Overflow = TRUE;
        }

        /* Zero user's buffer */
        if (!Overflow) RtlZeroMemory(Spi, Size);

        SystemProcess = PsIdleProcess;
        Process = SystemProcess;
        Current = (PUCHAR) Spi;

        do
        {
            SpiCurrent = (PSYSTEM_PROCESS_INFORMATION) Current;

            /* A restricted caller does not see a process of a higher level than its own, nor one without a
               token (the idle process is shown). The level is read before the lock of the process is taken:
               getting the token takes that lock itself */
            Hidden = Restricted && (Process != PsIdleProcess) &&
                     (!SeQueryProcessIntegrityLevel(Process, &ProcessLevel) || (ProcessLevel > CallerLevel));

            /* Lock the Process */
            KeEnterCriticalRegion();
            ExAcquirePushLockShared(&Process->ProcessLock);
            ProcessLockHeld = TRUE;

            if ((Process->ProcessExiting) &&
                (Process->Pcb.Header.SignalState) &&
                !(Process->ActiveThreads) &&
                (IsListEmpty(&Process->Pcb.ThreadListHead)))
            {
                DPRINT1("Process %p (%s:%p) is a zombie\n",
                        Process, Process->ImageFileName, Process->UniqueProcessId);
                CurrentSize = 0;
                ImageNameMaximumLength = 0;

                /* Unlock the Process */
                ExReleasePushLockShared(&Process->ProcessLock);
                KeLeaveCriticalRegion();
                ProcessLockHeld = FALSE;
                goto Skip;
            }

            /* SystemSessionProcessInformation: only the processes of one session,
               by the same session id the entries report */
            if (Hidden ||
                ((SessionFilter != MAXULONG) &&
                 (MmGetSessionId(Process) != SessionFilter)))
            {
                CurrentSize = 0;
                ImageNameMaximumLength = 0;

                /* Unlock the Process */
                ExReleasePushLockShared(&Process->ProcessLock);
                KeLeaveCriticalRegion();
                ProcessLockHeld = FALSE;
                goto Skip;
            }

            ThreadsCount = 0;
            CurrentEntry = Process->Pcb.ThreadListHead.Flink;
            while (CurrentEntry != &Process->Pcb.ThreadListHead)
            {
                CurrentThread = CONTAINING_RECORD(CurrentEntry, ETHREAD, Tcb.ThreadListEntry);
                ThreadsCount++;
                CurrentEntry = CurrentEntry->Flink;
            }

            // size of the structure for every process
            CurrentSize = sizeof(SYSTEM_PROCESS_INFORMATION) + ThreadInfoSize * ThreadsCount;
            NameBytes = 0;
            Status = SeLocateProcessImageName(Process, &TempProcessImageName);
            ProcessImageName = TempProcessImageName;
            szSrc = NULL;
            if (NT_SUCCESS(Status) && (ProcessImageName->Length > 0))
            {
              szSrc = (PWCHAR)((PCHAR)ProcessImageName->Buffer + ProcessImageName->Length);
              /* Loop the file name*/
              while (szSrc > ProcessImageName->Buffer)
              {
                /* Make sure this isn't a backslash */
                if (*--szSrc == OBJ_NAME_PATH_SEPARATOR)
                {
                    szSrc++;
                    break;
                }
                else
                {
                    NameBytes += sizeof(WCHAR);
                }
              }
            }
            if (!NameBytes && Process != PsIdleProcess)
            {
              NameBytes = (ULONG)strnlen(Process->ImageFileName,
                                         sizeof(Process->ImageFileName)) * sizeof(WCHAR);
            }

            /* Truncate so that the rounded up maximum length still fits in
             * the USHORT fields of the UNICODE_STRING. */
            if (NameBytes > (MAXUSHORT & ~7UL) - 8)
                NameBytes = (MAXUSHORT & ~7UL) - 8;
            ImageNameLength = (USHORT)NameBytes;

            /* Round up the image name length as NT does */
            if (ImageNameLength > 0)
                ImageNameMaximumLength = ROUND_UP(ImageNameLength + sizeof(WCHAR), 8);
            else
                ImageNameMaximumLength = 0;

            TotalSize += CurrentSize + ImageNameMaximumLength;

            /* Check for overflow */
            if (TotalSize > Size)
            {
                Overflow = TRUE;
            }

            /* Fill system information */
            if (!Overflow)
            {
                SpiCurrent->NextEntryOffset = CurrentSize + ImageNameMaximumLength; // relative offset to the beginning of the next structure
                SpiLast = SpiCurrent; // remember the last entry actually written
                SpiCurrent->NumberOfThreads = ThreadsCount;
                SpiCurrent->CreateTime = Process->CreateTime;
                /* The cycles of the process' threads, as of their last context switch */
                SpiCurrent->CycleTime = (ULONG64)InterlockedCompareExchange64((PLONG64)&Process->CycleTime, 0, 0);

                /*
                 * The UNICODE_STRING header lives in the caller's buffer, so
                 * it is write-only for us: another thread can change it at any
                 * time. Everything is composed from kernel-side values and
                 * stored once; nothing is ever read back from SpiCurrent.
                 */
                DestImageName = (PWCHAR)(Current + CurrentSize);
                if (Process != PsIdleProcess)
                {
                    if (szSrc)
                    {
                        /* The source is kernel pool, the length a kernel local */
                        RtlCopyMemory(DestImageName, szSrc, ImageNameLength);
                    }
                    else
                    {
                        /* Compose the name in kernel memory, then copy it out */
                        RtlInitAnsiString(&ImageName, Process->ImageFileName);
                        ImageName.Length = (USHORT)(NameBytes / sizeof(WCHAR));
                        KernelImageNameString.Buffer = KernelImageName;
                        KernelImageNameString.Length = 0;
                        KernelImageNameString.MaximumLength = sizeof(KernelImageName);
                        Status = RtlAnsiStringToUnicodeString(&KernelImageNameString,
                                                              &ImageName,
                                                              FALSE);
                        if (NT_SUCCESS(Status) &&
                            KernelImageNameString.Length <= ImageNameLength)
                        {
                            ImageNameLength = KernelImageNameString.Length;
                            RtlCopyMemory(DestImageName,
                                          KernelImageName,
                                          ImageNameLength);
                        }
                        else
                        {
                            ImageNameLength = 0;
                        }
                    }

                    SpiCurrent->ImageName.Length = ImageNameLength;
                    SpiCurrent->ImageName.MaximumLength = ImageNameMaximumLength;
                    SpiCurrent->ImageName.Buffer = DestImageName;
                }
                else
                {
                    SpiCurrent->ImageName.Length = 0;
                    SpiCurrent->ImageName.MaximumLength = 0;
                    SpiCurrent->ImageName.Buffer = NULL;
                }

                SpiCurrent->BasePriority = Process->Pcb.BasePriority;
                SpiCurrent->UniqueProcessId = Process->UniqueProcessId;
                /* The Mm session; processes outside any session report 0 */
                SpiCurrent->SessionId = MmGetSessionId(Process);
                SpiCurrent->InheritedFromUniqueProcessId = Process->InheritedFromUniqueProcessId;

                /* PsIdleProcess shares its handle table with PsInitialSystemProcess,
                 * so return the handle count for System only, not Idle one. */
                SpiCurrent->HandleCount = (Process == PsIdleProcess) ? 0 : ObGetProcessHandleCount(Process);

                SpiCurrent->PeakVirtualSize = Process->PeakVirtualSize;
                SpiCurrent->VirtualSize = Process->VirtualSize;
                SpiCurrent->PageFaultCount = Process->Vm.PageFaultCount;
                /* The working set counters are in pages, the information class gives bytes */
                SpiCurrent->PeakWorkingSetSize = (SIZE_T)Process->Vm.PeakWorkingSetSize << PAGE_SHIFT;
                SpiCurrent->WorkingSetSize = (SIZE_T)Process->Vm.WorkingSetSize << PAGE_SHIFT;
                SpiCurrent->QuotaPeakPagedPoolUsage = Process->QuotaPeak[PsPagedPool];
                SpiCurrent->QuotaPagedPoolUsage = Process->QuotaUsage[PsPagedPool];
                SpiCurrent->QuotaPeakNonPagedPoolUsage = Process->QuotaPeak[PsNonPagedPool];
                SpiCurrent->QuotaNonPagedPoolUsage = Process->QuotaUsage[PsNonPagedPool];
                /* The private commit charge, in bytes despite the field names */
                CommitCharge = Process->CommitCharge;
                SpiCurrent->PagefileUsage = CommitCharge << PAGE_SHIFT;
                SpiCurrent->PeakPagefileUsage = Process->CommitChargePeak << PAGE_SHIFT;
                SpiCurrent->PrivatePageCount = CommitCharge << PAGE_SHIFT;

                /* Now do the threads */
                ThreadInfo = (PSYSTEM_THREAD_INFORMATION)(SpiCurrent + 1);
                for (CurrentEntry = Process->Pcb.ThreadListHead.Flink;
                     CurrentEntry != &Process->Pcb.ThreadListHead;
                     CurrentEntry = CurrentEntry->Flink)
                {
                    CurrentThread = CONTAINING_RECORD(CurrentEntry, ETHREAD, Tcb.ThreadListEntry);

                    ThreadInfo->KernelTime.QuadPart = UInt32x32To64(CurrentThread->Tcb.KernelTime, KeMaximumIncrement);
                    ThreadInfo->UserTime.QuadPart = UInt32x32To64(CurrentThread->Tcb.UserTime, KeMaximumIncrement);
                    ThreadInfo->CreateTime.QuadPart = CurrentThread->CreateTime.QuadPart;
                    ThreadInfo->WaitTime = CurrentThread->Tcb.WaitTime;
                    ThreadInfo->StartAddress = (PVOID) CurrentThread->StartAddress;
                    if (Restricted && ((ULONG_PTR)ThreadInfo->StartAddress > (ULONG_PTR)MmHighestUserAddress))
                        ThreadInfo->StartAddress = NULL;
                    ThreadInfo->ClientId = CurrentThread->Cid;
                    ThreadInfo->Priority = CurrentThread->Tcb.Priority;
                    ThreadInfo->BasePriority = CurrentThread->Tcb.BasePriority;
                    ThreadInfo->ContextSwitches = CurrentThread->Tcb.ContextSwitches;
                    ThreadInfo->ThreadState = CurrentThread->Tcb.State;
                    ThreadInfo->WaitReason = CurrentThread->Tcb.WaitReason;
                    if (Extended)
                    {
                        ThreadInfoEx = (PSYSTEM_EXTENDED_THREAD_INFORMATION)ThreadInfo;
                        ThreadInfoEx->StackBase = CurrentThread->Tcb.StackBase;
                        ThreadInfoEx->StackLimit = (PVOID)CurrentThread->Tcb.StackLimit;
                        ThreadInfoEx->Win32StartAddress = (CurrentThread->Win32StartAddress ?
                            CurrentThread->Win32StartAddress : CurrentThread->StartAddress);
                        ThreadInfoEx->TebBase = CurrentThread->Tcb.Teb;
                        if (Restricted)
                        {
                            /* The kernel stack of a thread is not for a caller below Medium */
                            ThreadInfoEx->StackBase = NULL;
                            ThreadInfoEx->StackLimit = NULL;
                            if ((ULONG_PTR)ThreadInfoEx->Win32StartAddress > (ULONG_PTR)MmHighestUserAddress)
                                ThreadInfoEx->Win32StartAddress = NULL;
                        }
                    }

                    ThreadInfo = (PSYSTEM_THREAD_INFORMATION)((PUCHAR)ThreadInfo + ThreadInfoSize);
                }

                /* Query total user/kernel times of a process */
                TotalKernel = KeQueryRuntimeProcess(&Process->Pcb, &TotalUser);
                SpiCurrent->UserTime.QuadPart = UInt32x32To64(TotalUser, KeMaximumIncrement);
                SpiCurrent->KernelTime.QuadPart = UInt32x32To64(TotalKernel, KeMaximumIncrement);
            }

            if (ProcessImageName)
            {
                /* Release the memory allocated by SeLocateProcessImageName */
                ExFreePoolWithTag(ProcessImageName, TAG_SEPA);
                ProcessImageName = NULL;
            }

            /* Unlock the Process */
            ExReleasePushLockShared(&Process->ProcessLock);
            KeLeaveCriticalRegion();
            ProcessLockHeld = FALSE;

            /* Handle idle process entry */
Skip:
            if (Process == PsIdleProcess) Process = NULL;

            Process = PsGetNextProcess(Process);
            ThreadsCount = 0;
            if ((Process == SystemProcess) || (Process == NULL))
            {
                /* Terminate the chain on the last entry that was actually
                 * written, not on SpiCurrent: when the enumeration ends on a
                 * skipped (zombie) process, SpiCurrent points at an un-written
                 * slot and the real last entry would otherwise keep a non-zero
                 * NextEntryOffset pointing at offset == *ReqSize. */
                if (!Overflow && SpiLast != NULL)
                    SpiLast->NextEntryOffset = 0;
                break;
            }
            else
                Current += CurrentSize + ImageNameMaximumLength;
          }  while ((Process != SystemProcess) && (Process != NULL));

          if(Process != NULL)
            ObDereferenceObject(Process);
          Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* A store to the user buffer faulted while the process was locked:
         * drop the lock and leave the critical region, or the process could
         * never be locked exclusively again and kernel APCs would stay
         * disabled for this thread. */
        if (ProcessLockHeld)
        {
            ExReleasePushLockShared(&Process->ProcessLock);
            KeLeaveCriticalRegion();
            ProcessLockHeld = FALSE;
        }

        /* The idle process is never referenced by PsGetNextProcess */
        if (Process != NULL && Process != PsIdleProcess)
            ObDereferenceObject(Process);
        if (ProcessImageName)
        {
            /* Release the memory allocated by SeLocateProcessImageName */
            ExFreePoolWithTag(ProcessImageName, TAG_SEPA);
        }

        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END

    if (Overflow)
        Status = STATUS_INFO_LENGTH_MISMATCH;

    *ReqSize = TotalSize;
    return Status;
}

/* Class 5 - Process Information */
QSI_DEF(SystemProcessInformation)
{
    return ExpQuerySystemProcessInformation(Buffer, Size, ReqSize, FALSE, MAXULONG);
}

/* Class 6 - Call Count Information */
QSI_DEF(SystemCallCountInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemCallCountInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 7 - Device Information */
QSI_DEF(SystemDeviceInformation)
{
    PSYSTEM_DEVICE_INFORMATION Sdi
        = (PSYSTEM_DEVICE_INFORMATION) Buffer;
    PCONFIGURATION_INFORMATION ConfigInfo;

    *ReqSize = sizeof(SYSTEM_DEVICE_INFORMATION);

    /* Check user buffer's size */
    if (Size < sizeof(SYSTEM_DEVICE_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    ConfigInfo = IoGetConfigurationInformation();

    Sdi->NumberOfDisks = ConfigInfo->DiskCount;
    Sdi->NumberOfFloppies = ConfigInfo->FloppyCount;
    Sdi->NumberOfCdRoms = ConfigInfo->CdRomCount;
    Sdi->NumberOfTapes = ConfigInfo->TapeCount;
    Sdi->NumberOfSerialPorts = ConfigInfo->SerialCount;
    Sdi->NumberOfParallelPorts = ConfigInfo->ParallelCount;

    return STATUS_SUCCESS;
}

/* Class 8 - Processor Performance Information */
QSI_DEF(SystemProcessorPerformanceInformation)
{
    PSYSTEM_PROCESSOR_PERFORMANCE_INFORMATION Spi
        = (PSYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) Buffer;

    LONG i;
    ULONG TotalTime;
    PKPRCB Prcb;

    *ReqSize = KeNumberProcessors * sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION);

    /* Check user buffer's size */
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    for (i = 0; i < KeNumberProcessors; i++)
    {
        /* Get the PRCB on this processor */
        Prcb = KiProcessorBlock[i];

        /* Calculate total user and kernel times */
        TotalTime = Prcb->IdleThread->KernelTime + Prcb->IdleThread->UserTime;
        Spi->IdleTime.QuadPart = UInt32x32To64(TotalTime, KeMaximumIncrement);
        Spi->KernelTime.QuadPart =  UInt32x32To64(Prcb->KernelTime, KeMaximumIncrement);
        Spi->UserTime.QuadPart = UInt32x32To64(Prcb->UserTime, KeMaximumIncrement);
        Spi->DpcTime.QuadPart = UInt32x32To64(Prcb->DpcTime, KeMaximumIncrement);
        Spi->InterruptTime.QuadPart = UInt32x32To64(Prcb->InterruptTime, KeMaximumIncrement);
        Spi->InterruptCount = Prcb->InterruptCount;
        Spi++;
    }

    return STATUS_SUCCESS;
}

/* Class 9 - Flags Information */
QSI_DEF(SystemFlagsInformation)
{
#if (NTDDI_VERSION >= NTDDI_VISTA)
    *ReqSize = sizeof(SYSTEM_FLAGS_INFORMATION);
#endif

    if (sizeof(SYSTEM_FLAGS_INFORMATION) != Size)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    ((PSYSTEM_FLAGS_INFORMATION) Buffer)->Flags = NtGlobalFlag;
#if (NTDDI_VERSION < NTDDI_VISTA)
    *ReqSize = sizeof(SYSTEM_FLAGS_INFORMATION);
#endif

    return STATUS_SUCCESS;
}

SSI_DEF(SystemFlagsInformation)
{
    if (sizeof(SYSTEM_FLAGS_INFORMATION) != Size)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    if (!SeSinglePrivilegeCheck(SeDebugPrivilege, ExGetPreviousMode()))
    {
#if (NTDDI_VERSION < NTDDI_WIN7)
        /* NT 6.1 and later report the missing privilege (VERBUMP B5) */
        if (NtMajorVersion > 6 || (NtMajorVersion == 6 && NtMinorVersion >= 1))
            return STATUS_ACCESS_DENIED;
        return STATUS_ACCESS_VIOLATION;
#else
        return STATUS_ACCESS_DENIED;
#endif
    }

    NtGlobalFlag = ((PSYSTEM_FLAGS_INFORMATION) Buffer)->Flags;
    return STATUS_SUCCESS;
}

/* Class 10 - Call Time Information */
QSI_DEF(SystemCallTimeInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemCallTimeInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 11 - Module Information */
/*
 * The module list (class 11) and the handle lists (classes 16 and 64) give the address of kernel objects, so a
 * caller below Medium integrity is refused with STATUS_ACCESS_DENIED. For the module lists (classes 11 and 77)
 * and the handle lists (classes 16 and 64) the length the caller gave is left as it is
 * (NtQuerySystemInformation). Measured on
 * Windows 10 22H2 x64, for a Low process and for a High process whose thread impersonates a Low token: the
 * effective token decides, so the level is that of the calling thread (the impersonation token, bounded by
 * the primary token, see SeGetCurrentEffectiveIntegrityLevel), and a High token with every privilege removed
 * is not refused. A caller in kernel mode is never refused. The order of the tests differs by class and is
 * kept at each call site: the module list refuses before any test of the buffer (no buffer, 16 bytes and
 * 1 MiB all get the refusal), the handle lists test the size first and refuse a buffer for the whole list.
 */
static
BOOLEAN
ExpIsCallerBelowMedium(VOID)
{
    return (ExGetPreviousMode() != KernelMode) &&
           (SeGetCurrentEffectiveIntegrityLevel() < SECURITY_MANDATORY_MEDIUM_RID);
}

QSI_DEF(SystemModuleInformation)
{
    NTSTATUS Status;

    /* The list shows load addresses: not for a caller below Medium integrity */
    if (ExpIsCallerBelowMedium())
    {
        *ReqSize = 0;
        return STATUS_ACCESS_DENIED;
    }

    /* Acquire system module list lock */
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&PsLoadedModuleResource, TRUE);

    /* The handler writes the caller's buffer: give up the lock also when a write raises */
    _SEH2_TRY
    {
        /* Call the generic handler with the system module list */
        Status = ExpQueryModuleInformation(&PsLoadedModuleList,
                                           &MmLoadedUserImageList,
                                           (PRTL_PROCESS_MODULES)Buffer,
                                           Size,
                                           ReqSize);
    }
    _SEH2_FINALLY
    {
        ExReleaseResourceLite(&PsLoadedModuleResource);
        KeLeaveCriticalRegion();
    }
    _SEH2_END;

    return Status;
}

/* Class 12 - Locks Information */
QSI_DEF(SystemLocksInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemLocksInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 13 - Stack Trace Information */
QSI_DEF(SystemStackTraceInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemStackTraceInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 14 - Paged Pool Information */
QSI_DEF(SystemPagedPoolInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemPagedPoolInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 15 - Non Paged Pool Information */
QSI_DEF(SystemNonPagedPoolInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemNonPagedPoolInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/*
 * Whether a handle table on the handle table list holds handles of objects: the tables of processes and the
 * kernel handle table. The other tables on the list (the Client ID table and the atom tables) keep other data
 * behind the same entry layout; the system handle lists skip them and no object header is read for them.
 *
 * This relies on HANDLE_TABLE::QuotaProcess being set only for the object tables of processes, by
 * ObInitProcess, when it creates or duplicates the table. A table created for other data must be created
 * without a quota process, or this test has to be changed with it.
 */
static
BOOLEAN
ExpIsObjectHandleTable(
    _In_ PHANDLE_TABLE HandleTable)
{
    return (HandleTable == ObpKernelHandleTable) || (HandleTable->QuotaProcess != NULL);
}

/*
 * The handle lists: the order of the two tests, as measured on Windows 10 x64: the size test comes first, the
 * refusal second. A buffer of 0, 4, 8, 16 or 24 bytes gets STATUS_INFO_LENGTH_MISMATCH with the length of the
 * header and one entry (32 for class 16, 56 for class 64); a buffer for the whole list gets
 * STATUS_ACCESS_DENIED, no byte of the buffer is written and the length the caller gave is left as it is. The same
 * for a thread that impersonates a Low token inside a High or Medium process, and for a 32-bit caller with a
 * buffer for the whole list. A 32-bit caller with a short buffer also gets STATUS_INFO_LENGTH_MISMATCH with a
 * length set (the value is not measured; the 32-bit path of class 16 still refuses a Low caller first).
 * Not measured: a low caller with a buffer between the header and one entry and the full list (the code answers
 * STATUS_ACCESS_DENIED from the size of the header and one entry on), and a Low process whose thread impersonates
 * a token of a higher level (the level is bounded by that of the process, so it is refused). A caller of the lists
 * in an AppContainer has a Low token and is refused.
 */

/*
 * The index of the type of the object that a handle table entry points to, as NtQueryObject reports it.
 * Only the entries of an object handle table (see ExpIsObjectHandleTable) hold object headers; for any
 * other table no header is read and the index is 0.
 */
static
ULONG
ExpGetHandleObjectTypeIndex(
    _In_ PHANDLE_TABLE HandleTable,
    _In_ POBJECT_HEADER ObjectHeader)
{
    if (!ExpIsObjectHandleTable(HandleTable))
        return 0;

    return ObjectHeader->Type->Index;
}

/* Class 16 - Handle Information */
QSI_DEF(SystemHandleInformation)
{
    PSYSTEM_HANDLE_INFORMATION HandleInformation;
    PLIST_ENTRY NextTableEntry;
    PHANDLE_TABLE HandleTable;
    PHANDLE_TABLE_ENTRY HandleTableEntry;
    EXHANDLE Handle;
    ULONG Index = 0;
    NTSTATUS Status;
    PMDL Mdl;
    PAGED_CODE();

    DPRINT("NtQuerySystemInformation - SystemHandleInformation\n");

    /* The list shows object addresses: not for a caller below Medium integrity */
    if (ExpIsCallerBelowMedium())
    {
        ULONG Needed = FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION, Handles) + sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO);

        /* A short buffer is told the size of the header and one entry */
        *ReqSize = (Size < Needed) ? Needed : 0;
        return (Size < Needed) ? STATUS_INFO_LENGTH_MISMATCH : STATUS_ACCESS_DENIED;
    }

    /* Set initial required buffer size */
    *ReqSize = FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION, Handles);

    /* Check user's buffer size */
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* We need to lock down the memory */
    Status = ExLockUserBuffer(Buffer,
                              Size,
                              ExGetPreviousMode(),
                              IoWriteAccess,
                              (PVOID*)&HandleInformation,
                              &Mdl);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to lock the user buffer: 0x%lx\n", Status);
        return Status;
    }

    /* Reset of count of handles */
    HandleInformation->NumberOfHandles = 0;

    /* Enter a critical region */
    KeEnterCriticalRegion();

    /* Acquire the handle table lock */
    ExAcquirePushLockShared(&HandleTableListLock);

    /* Enumerate all system handles */
    for (NextTableEntry = HandleTableListHead.Flink;
         NextTableEntry != &HandleTableListHead;
         NextTableEntry = NextTableEntry->Flink)
    {
        /* Get current handle table */
        HandleTable = CONTAINING_RECORD(NextTableEntry, HANDLE_TABLE, HandleTableList);

        /* Only the tables of objects are listed; the entries counted and filled below come from the same tables */
        if (!ExpIsObjectHandleTable(HandleTable))
            continue;

        /* Set the initial value and loop the entries */
        Handle.Value = 0;
        while ((HandleTableEntry = ExpLookupHandleTableEntry(HandleTable, Handle)))
        {
            /* Validate the entry */
            if ((HandleTableEntry->Object) &&
                (HandleTableEntry->NextFreeTableEntry != -2))
            {
                /* Increase of count of handles */
                ++HandleInformation->NumberOfHandles;

                /* Lock the entry */
                if (ExpLockHandleTableEntry(HandleTable, HandleTableEntry))
                {
                    /* Increase required buffer size */
                    *ReqSize += sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO);

                    /* Check user's buffer size */
                    if (*ReqSize > Size)
                    {
                        Status = STATUS_INFO_LENGTH_MISMATCH;
                    }
                    else
                    {
                        POBJECT_HEADER ObjectHeader = ObpGetHandleObject(HandleTableEntry);

                        /* Filling handle information */
                        HandleInformation->Handles[Index].UniqueProcessId =
                            (USHORT)(ULONG_PTR) HandleTable->UniqueProcessId;

                        HandleInformation->Handles[Index].CreatorBackTraceIndex = 0;

                        /* The index of the object's type: the one NtQueryObject reports for it */
                        HandleInformation->Handles[Index].ObjectTypeIndex =
                            (UCHAR) ExpGetHandleObjectTypeIndex(HandleTable, ObjectHeader);

                        HandleInformation->Handles[Index].HandleAttributes =
                            HandleTableEntry->ObAttributes & OBJ_HANDLE_ATTRIBUTES;

                        HandleInformation->Handles[Index].HandleValue =
                            (USHORT)(ULONG_PTR) Handle.GenericHandleOverlay;

                        HandleInformation->Handles[Index].Object = &ObjectHeader->Body;

                        /* Report the granted access only, not the internal bit */
                        HandleInformation->Handles[Index].GrantedAccess =
                            HandleTableEntry->GrantedAccess & ~ObpAccessProtectCloseBit;

                        ++Index;
                    }

                    /* Unlock it */
                    ExUnlockHandleTableEntry(HandleTable, HandleTableEntry);
                }
            }

            /* Go to the next entry */
            Handle.Index++;
        }
    }

    /* Entries whose lock failed (handle closed meanwhile) were counted but never filled: report the filled count only,
       so callers walking NumberOfHandles do not read stale data past the written entries */
    HandleInformation->NumberOfHandles = Index;

    /* Release the lock */
    ExReleasePushLockShared(&HandleTableListLock);

    /* Leave the critical region */
    KeLeaveCriticalRegion();

    /* Release the locked user buffer */
    ExUnlockUserBuffer(Mdl);

    return Status;
}

/* Class 17 -  Information */
QSI_DEF(SystemObjectInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemObjectInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 18 -  Information */
QSI_DEF(SystemPageFileInformation)
{
    return MmQueryPagingFileInformation((PSYSTEM_PAGEFILE_INFORMATION)Buffer, Size, ReqSize);
}

/* Class 19 - Vdm Instemul Information */
QSI_DEF(SystemVdmInstemulInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemVdmInstemulInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 20 - Vdm Bop Information */
QSI_DEF(SystemVdmBopInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemVdmBopInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 21 - File Cache Information */
static
NTSTATUS
ExpQueryFileCacheInformation(
    _Out_ SYSTEM_FILECACHE_INFORMATION *Sci,
    _In_ ULONG Size,
    _Out_ PULONG ReqSize)
{
    *ReqSize = sizeof(SYSTEM_FILECACHE_INFORMATION);

    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    RtlZeroMemory(Sci, sizeof(SYSTEM_FILECACHE_INFORMATION));

    /* Return the Byte size not the page size. */
    Sci->CurrentSize = MiMemoryConsumers[MC_USER].PagesUsed; /* FIXME */
    Sci->PeakSize = MiMemoryConsumers[MC_USER].PagesUsed; /* FIXME */
    /* Taskmgr multiplies this one by page size right away */
    Sci->CurrentSizeIncludingTransitionInPages = MiMemoryConsumers[MC_USER].PagesUsed; /* FIXME: Should be */
    /* system working set and standby pages. */
    Sci->PageFaultCount = 0; /* FIXME */
    /* The cache working set limits are in pages. Windows reports a 1 MB minimum and
     * (on 64-bit) a 16 TB maximum with no hard limit flags (measured on Windows 10). */
    Sci->MinimumWorkingSet = (1024 * 1024) / PAGE_SIZE;
#ifdef _WIN64
    Sci->MaximumWorkingSet = (SIZE_T)1 << 32;
#else
    Sci->MaximumWorkingSet = 0xFFFFF;
#endif
    Sci->Flags = 0;

    return STATUS_SUCCESS;
}

QSI_DEF(SystemFileCacheInformation)
{
    return ExpQueryFileCacheInformation((SYSTEM_FILECACHE_INFORMATION *)Buffer, Size, ReqSize);
}

/*
 * Class 80 - Memory list information. NitroPager only: without it the class
 * answers as it did before it existed (query: not implemented, set: invalid
 * class). The set commands need SeProfileSingleProcessPrivilege.
 */
QSI_DEF(SystemMemoryListInformation)
{
    if (MiNitroPagerMode == 0)
        return STATUS_NOT_IMPLEMENTED;

    *ReqSize = sizeof(SYSTEM_MEMORY_LIST_INFORMATION);
    if (Size < sizeof(SYSTEM_MEMORY_LIST_INFORMATION))
        return STATUS_INFO_LENGTH_MISMATCH;

    return MmQueryMemoryListInformation((PSYSTEM_MEMORY_LIST_INFORMATION)Buffer);
}

SSI_DEF(SystemMemoryListInformation)
{
    ULONG Command;
    PVOID Address = NULL;

    if (MiNitroPagerMode == 0)
        return STATUS_INVALID_INFO_CLASS;

    /* As Windows (oracle): less than the command is a length mismatch, more is accepted */
    if (Size < sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Probed by the caller, which also catches a fault here */
    Command = *(volatile ULONG *)Buffer;
    if ((Size == 2 * sizeof(ULONG64)) && (MiNitroPagerDebug != 0))
    {
        /* NitroPagerDebug test command: a command and the user page it is for */
        Address = (PVOID)(ULONG_PTR)((volatile ULONG64 *)Buffer)[1];
    }

    return MmSetMemoryListInformation(Command, Address, ExGetPreviousMode());
}

/* Class 81 - File Cache Information Ex (same layout; used by GetSystemFileCacheSize) */
QSI_DEF(SystemFileCacheInformationEx)
{
    return ExpQueryFileCacheInformation((SYSTEM_FILECACHE_INFORMATION *)Buffer, Size, ReqSize);
}

SSI_DEF(SystemFileCacheInformation)
{
    if (Size < sizeof(SYSTEM_FILECACHE_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemFileCacheInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 22 - Pool Tag Information */
QSI_DEF(SystemPoolTagInformation)
{
    if (Size < sizeof(SYSTEM_POOLTAG_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
    return ExGetPoolTagInfo(Buffer, Size, ReqSize);
}

/* Class 23 - Interrupt Information for all processors */
QSI_DEF(SystemInterruptInformation)
{
    PKPRCB Prcb;
    LONG i;
    ULONG ti;
    PSYSTEM_INTERRUPT_INFORMATION sii = (PSYSTEM_INTERRUPT_INFORMATION)Buffer;

    *ReqSize = KeNumberProcessors * sizeof(SYSTEM_INTERRUPT_INFORMATION);
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    ti = KeQueryTimeIncrement();

    for (i = 0; i < KeNumberProcessors; i++)
    {
        Prcb = KiProcessorBlock[i];
        sii->ContextSwitches = KeGetContextSwitches(Prcb);
        sii->DpcCount = Prcb->DpcData[DPC_NORMAL].DpcCount;
        sii->DpcRate = Prcb->DpcRequestRate;
        sii->TimeIncrement = ti;
        sii->DpcBypassCount = 0;
        sii->ApcBypassCount = 0;
        sii++;
    }

    return STATUS_SUCCESS;
}

/* Class 24 - DPC Behaviour Information */
QSI_DEF(SystemDpcBehaviorInformation)
{
    PSYSTEM_DPC_BEHAVIOR_INFORMATION sdbi = (PSYSTEM_DPC_BEHAVIOR_INFORMATION)Buffer;

    if (Size < sizeof(SYSTEM_DPC_BEHAVIOR_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    sdbi->DpcQueueDepth = KiMaximumDpcQueueDepth;
    sdbi->MinimumDpcRate = KiMinimumDpcRate;
    sdbi->AdjustDpcThreshold = KiAdjustDpcThreshold;
    sdbi->IdealDpcRate = KiIdealDpcRate;

    return STATUS_SUCCESS;
}

SSI_DEF(SystemDpcBehaviorInformation)
{
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemDpcBehaviorInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 25 - Full Memory Information */
QSI_DEF(SystemFullMemoryInformation)
{
    PULONG Spi = (PULONG) Buffer;

    PEPROCESS TheIdleProcess;

    *ReqSize = sizeof(ULONG);

    if (sizeof(ULONG) != Size)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    DPRINT("SystemFullMemoryInformation\n");

    TheIdleProcess = PsIdleProcess;

    DPRINT("PID: %p, KernelTime: %u PFFree: %lu PFUsed: %lu\n",
           TheIdleProcess->UniqueProcessId,
           TheIdleProcess->Pcb.KernelTime,
           MiFreeSwapPages,
           MiUsedSwapPages);

    *Spi = MiMemoryConsumers[MC_USER].PagesUsed;

    return STATUS_SUCCESS;
}

/* Class 26 - Load Image */
SSI_DEF(SystemLoadGdiDriverInformation)
{
    PSYSTEM_GDI_DRIVER_INFORMATION DriverInfo = (PVOID)Buffer;
    UNICODE_STRING ImageName;
    PVOID ImageBase;
    PVOID SectionPointer;
    ULONG_PTR EntryPoint;
    NTSTATUS Status;
    ULONG DirSize;
    PIMAGE_NT_HEADERS NtHeader;

    /* Validate size */
    if (Size != sizeof(SYSTEM_GDI_DRIVER_INFORMATION))
    {
        /* Incorrect buffer length, fail */
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Only kernel mode can call this function */
    if (ExGetPreviousMode() != KernelMode) return STATUS_PRIVILEGE_NOT_HELD;

    /* Load the driver: a session image of the caller's session when win32k is one (it binds to that win32k) */
    ImageName = DriverInfo->DriverName;
    Status = MmLoadSystemImage(&ImageName,
                               NULL,
                               NULL,
                               (MmGetWin32kSessionImage() && PsGetCurrentProcess()->ProcessInSession) ? 1 : 0,
                               &SectionPointer,
                               &ImageBase);
    if (!NT_SUCCESS(Status)) return Status;

    /* Return the export pointer */
    DriverInfo->ExportSectionPointer =
        RtlImageDirectoryEntryToData(ImageBase,
                                     TRUE,
                                     IMAGE_DIRECTORY_ENTRY_EXPORT,
                                     &DirSize);

    /* Get the entrypoint */
    NtHeader = RtlImageNtHeader(ImageBase);
    EntryPoint = NtHeader->OptionalHeader.AddressOfEntryPoint;
    EntryPoint += (ULONG_PTR)ImageBase;

    /* Save other data */
    DriverInfo->ImageAddress = ImageBase;
    DriverInfo->SectionPointer = SectionPointer;
    DriverInfo->EntryPoint = (PVOID)EntryPoint;
    DriverInfo->ImageLength = NtHeader->OptionalHeader.SizeOfImage;

    /* All is good */
    return STATUS_SUCCESS;
}

/* Class 27 - Unload Image */
SSI_DEF(SystemUnloadGdiDriverInformation)
{
    PVOID *SectionPointer = Buffer;

    /* Validate size */
    if (Size != sizeof(PVOID))
    {
        /* Incorrect length, fail */
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Only kernel mode can call this function */
    if (ExGetPreviousMode() != KernelMode) return STATUS_PRIVILEGE_NOT_HELD;

    /* Unload the image */
    MmUnloadSystemImage(*SectionPointer);
    return STATUS_SUCCESS;
}

/* Class 28 - Time Adjustment Information */
QSI_DEF(SystemTimeAdjustmentInformation)
{
    PSYSTEM_QUERY_TIME_ADJUST_INFORMATION TimeInfo =
        (PSYSTEM_QUERY_TIME_ADJUST_INFORMATION)Buffer;

    /* Check if enough storage was provided */
    *ReqSize = sizeof(SYSTEM_QUERY_TIME_ADJUST_INFORMATION);
    if (Size != *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Give time values to our caller */
    TimeInfo->TimeIncrement = KeMaximumIncrement;
    TimeInfo->TimeAdjustment = KeTimeAdjustment;
    TimeInfo->Enable = !KiTimeAdjustmentEnabled;

    return STATUS_SUCCESS;
}

SSI_DEF(SystemTimeAdjustmentInformation)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PSYSTEM_SET_TIME_ADJUST_INFORMATION TimeInfo =
        (PSYSTEM_SET_TIME_ADJUST_INFORMATION)Buffer;

    /* Check size of a buffer, it must match our expectations */
    if (sizeof(SYSTEM_SET_TIME_ADJUST_INFORMATION) != Size)
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Check who is calling */
    if (PreviousMode != KernelMode)
    {
        /* Check access rights */
        if (!SeSinglePrivilegeCheck(SeSystemtimePrivilege, PreviousMode))
        {
            return STATUS_PRIVILEGE_NOT_HELD;
        }
    }

    /* FIXME: behaviour suggests the member be named 'Disable' */
    if (TimeInfo->Enable)
    {
        /* Disable time adjustment and set default value */
        KiTimeAdjustmentEnabled = FALSE;
        KeTimeAdjustment = KeMaximumIncrement;
    }
    else
    {
        ULONG Adjustment = TimeInfo->TimeAdjustment;

        /* NT 6.1 and later divide by the value (VERBUMP B5) and cap it */
        if (NtMajorVersion > 6 || (NtMajorVersion == 6 && NtMinorVersion >= 1))
        {
            if (Adjustment == 0) return STATUS_INTEGER_DIVIDE_BY_ZERO;
            if (Adjustment > 0x7076cc) Adjustment = 0x7076cc;
        }
        else
        {
            /* Check if a valid time adjustment value is given */
            if (Adjustment == 0) return STATUS_INVALID_PARAMETER_2;
        }

        /* Enable time adjustment and set the adjustment value */
        KiTimeAdjustmentEnabled = TRUE;
        KeTimeAdjustment = Adjustment;
    }

    return STATUS_SUCCESS;
}

/* Class 29 - Summary Memory Information */
QSI_DEF(SystemSummaryMemoryInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemSummaryMemoryInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 30 - Memory mirroring Information */
QSI_DEF(SystemMirrorMemoryInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemMirrorMemoryInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 31 */
QSI_DEF(SystemPerformanceTraceInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemPerformanceTraceInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 32 - Obsolete (previously: Crash Dump Information) */
QSI_DEF(SystemObsolete0)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemObsolete0 not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 33 - Exception Information */
QSI_DEF(SystemExceptionInformation)
{
    PSYSTEM_EXCEPTION_INFORMATION ExceptionInformation =
        (PSYSTEM_EXCEPTION_INFORMATION)Buffer;
    PKPRCB Prcb;
    ULONG AlignmentFixupCount = 0, ExceptionDispatchCount = 0;
    ULONG FloatingEmulationCount = 0, ByteWordEmulationCount = 0;
    CHAR i;

    /* Check size of a buffer, it must match our expectations */
    if (sizeof(SYSTEM_EXCEPTION_INFORMATION) != Size)
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Sum up exception count information from all processors */
    for (i = 0; i < KeNumberProcessors; i++)
    {
        Prcb = KiProcessorBlock[i];
        if (Prcb)
        {
            AlignmentFixupCount += Prcb->KeAlignmentFixupCount;
            ExceptionDispatchCount += Prcb->KeExceptionDispatchCount;
#ifndef _M_ARM
            FloatingEmulationCount += Prcb->KeFloatingEmulationCount;
#endif // _M_ARM
        }
    }

    /* Save information in user's buffer */
    ExceptionInformation->AlignmentFixupCount = AlignmentFixupCount;
    ExceptionInformation->ExceptionDispatchCount = ExceptionDispatchCount;
    ExceptionInformation->FloatingEmulationCount = FloatingEmulationCount;
    ExceptionInformation->ByteWordEmulationCount = ByteWordEmulationCount;

    return STATUS_SUCCESS;
}

/* Class 34 - Crash Dump State Information */
QSI_DEF(SystemCrashDumpStateInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemCrashDumpStateInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 35 - Kernel Debugger Information */
QSI_DEF(SystemKernelDebuggerInformation)
{
    PSYSTEM_KERNEL_DEBUGGER_INFORMATION skdi = (PSYSTEM_KERNEL_DEBUGGER_INFORMATION) Buffer;

#if (NTDDI_VERSION >= NTDDI_VISTA)
    *ReqSize = sizeof(SYSTEM_KERNEL_DEBUGGER_INFORMATION);
#endif

    if (Size < sizeof(SYSTEM_KERNEL_DEBUGGER_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    skdi->KernelDebuggerEnabled = KD_DEBUGGER_ENABLED;
    skdi->KernelDebuggerNotPresent = KD_DEBUGGER_NOT_PRESENT;

#if (NTDDI_VERSION < NTDDI_VISTA)
    *ReqSize = sizeof(SYSTEM_KERNEL_DEBUGGER_INFORMATION);
#endif

    return STATUS_SUCCESS;
}

/* Class 36 - Context Switch Information */
QSI_DEF(SystemContextSwitchInformation)
{
    PSYSTEM_CONTEXT_SWITCH_INFORMATION ContextSwitchInformation =
        (PSYSTEM_CONTEXT_SWITCH_INFORMATION)Buffer;
    ULONG ContextSwitches;
    PKPRCB Prcb;
    CHAR i;

    /* Check size of a buffer, it must match our expectations */
    if (sizeof(SYSTEM_CONTEXT_SWITCH_INFORMATION) != Size)
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Calculate total value of context switches across all processors */
    ContextSwitches = 0;
    for (i = 0; i < KeNumberProcessors; i ++)
    {
        Prcb = KiProcessorBlock[i];
        if (Prcb)
        {
            ContextSwitches += KeGetContextSwitches(Prcb);
        }
    }

    ContextSwitchInformation->ContextSwitches = ContextSwitches;

    /* FIXME */
    ContextSwitchInformation->FindAny = 0;
    ContextSwitchInformation->FindLast = 0;
    ContextSwitchInformation->FindIdeal = 0;
    ContextSwitchInformation->IdleAny = 0;
    ContextSwitchInformation->IdleCurrent = 0;
    ContextSwitchInformation->IdleLast = 0;
    ContextSwitchInformation->IdleIdeal = 0;
    ContextSwitchInformation->PreemptAny = 0;
    ContextSwitchInformation->PreemptCurrent = 0;
    ContextSwitchInformation->PreemptLast = 0;
    ContextSwitchInformation->SwitchToIdle = 0;

    return STATUS_SUCCESS;
}

/* Class 37 - Registry Quota Information */
QSI_DEF(SystemRegistryQuotaInformation)
{
    PSYSTEM_REGISTRY_QUOTA_INFORMATION srqi = (PSYSTEM_REGISTRY_QUOTA_INFORMATION) Buffer;

    *ReqSize = sizeof(SYSTEM_REGISTRY_QUOTA_INFORMATION);
    if (Size < sizeof(SYSTEM_REGISTRY_QUOTA_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    DPRINT1("Faking max registry size of 32 MB\n");
    srqi->RegistryQuotaAllowed = 0x2000000;
    srqi->RegistryQuotaUsed = 0x200000;
    srqi->PagedPoolSize = 0x200000;

    return STATUS_SUCCESS;
}

SSI_DEF(SystemRegistryQuotaInformation)
{
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemRegistryQuotaInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 38 - Load And Call Image */
SSI_DEF(SystemExtendServiceTableInformation)
{
    UNICODE_STRING ImageName;
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PLDR_DATA_TABLE_ENTRY ModuleObject;
    NTSTATUS Status;
    PIMAGE_NT_HEADERS NtHeader;
    DRIVER_OBJECT Win32k;
    PDRIVER_INITIALIZE DriverInit;
    PVOID ImageBase;
    ULONG_PTR EntryPoint;

    /* Validate the size */
    if (Size != sizeof(UNICODE_STRING)) return STATUS_INFO_LENGTH_MISMATCH;

    /* Check who is calling */
    if (PreviousMode != KernelMode)
    {
        static const UNICODE_STRING Win32kName =
            RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\win32k.sys");

        /* Make sure we can load drivers */
        if (!SeSinglePrivilegeCheck(SeLoadDriverPrivilege, UserMode))
        {
            /* FIXME: We can't, fail */
            return STATUS_PRIVILEGE_NOT_HELD;
        }

        _SEH2_TRY
        {
            /* Probe and copy the unicode string */
            ProbeForRead(Buffer, sizeof(ImageName), 1);
            ImageName = *(PUNICODE_STRING)Buffer;

            /* Probe the string buffer */
            ProbeForRead(ImageName.Buffer, ImageName.Length, sizeof(WCHAR));

            /* Check if we have the correct name (nothing else is allowed!) */
            if (!RtlEqualUnicodeString(&ImageName, &Win32kName, FALSE))
            {
                _SEH2_YIELD(return STATUS_PRIVILEGE_NOT_HELD);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        /* Recursively call the function, so that we are from kernel mode */
        return ZwSetSystemInformation(SystemExtendServiceTableInformation,
                                      (PVOID)&Win32kName,
                                      sizeof(Win32kName));
    }

    /*
     * Load the image as a session image of the caller's session (smss, attached to the session it
     * starts), so that every session has a win32k of its own at the same address
     */
    Status = MmLoadSystemImage((PUNICODE_STRING)Buffer,
                               NULL,
                               NULL,
                               PsGetCurrentProcess()->ProcessInSession ? 1 : 0,
                               (PVOID)&ModuleObject,
                               &ImageBase);

    if (!NT_SUCCESS(Status)) return Status;
    MmSetWin32kSessionImage(ModuleObject);

    /* Get the headers */
    NtHeader = RtlImageNtHeader(ImageBase);
    if (!NtHeader)
    {
        /* Fail */
        MmUnloadSystemImage(ModuleObject);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    /* Get the entrypoint */
    EntryPoint = NtHeader->OptionalHeader.AddressOfEntryPoint;
    EntryPoint += (ULONG_PTR)ImageBase;
    DriverInit = (PDRIVER_INITIALIZE)EntryPoint;

    /* Create a dummy device */
    RtlZeroMemory(&Win32k, sizeof(Win32k));
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Win32k.DriverStart = ImageBase;

    /* Call it */
    Status = (DriverInit)(&Win32k, NULL);
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    /* Unload if we failed */
    if (!NT_SUCCESS(Status)) MmUnloadSystemImage(ModuleObject);
    else if (MmIsSessionImage(ModuleObject)) MmSetWin32kLoadedInCurrentSession();
    return Status;
}

/* Class 39 - Priority Separation */
SSI_DEF(SystemPrioritySeperation)
{
    /* Check if the size is correct */
    if (Size != sizeof(ULONG))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* We need the TCB privilege */
    if (!SeSinglePrivilegeCheck(SeTcbPrivilege, ExGetPreviousMode()))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* Modify the quantum table */
    PsChangeQuantumTable(TRUE, *(PULONG)Buffer);

    return STATUS_SUCCESS;
}

/* Class 40 */
QSI_DEF(SystemVerifierAddDriverInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemVerifierAddDriverInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 41 */
QSI_DEF(SystemVerifierRemoveDriverInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemVerifierRemoveDriverInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 42 - Power Information */
QSI_DEF(SystemProcessorIdleInformation)
{
    *ReqSize = sizeof(PROCESSOR_POWER_INFORMATION) * KeNumberProcessors;

    if (sizeof(PROCESSOR_POWER_INFORMATION) * KeNumberProcessors > Size)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemPowerInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 43 */
QSI_DEF(SystemLegacyDriverInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemLegacyDriverInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 44 - Current Time Zone Information */
QSI_DEF(SystemCurrentTimeZoneInformation)
{
    RTL_TIME_ZONE_INFORMATION TimeZoneInformation;

    *ReqSize = sizeof(RTL_TIME_ZONE_INFORMATION);

    if (sizeof(RTL_TIME_ZONE_INFORMATION) != Size)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Copy the time zone information struct */
    ExpQueryTimeZoneInformation(&TimeZoneInformation);
    memcpy(Buffer,
           &TimeZoneInformation,
           sizeof(RTL_TIME_ZONE_INFORMATION));

    return STATUS_SUCCESS;
}

SSI_DEF(SystemCurrentTimeZoneInformation)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /*
     * User mode changes the zone with SystemDynamicTimeZoneInformation; this
     * class is not available to it, whatever it holds (measured on Windows 10:
     * STATUS_INVALID_INFO_CLASS, before the length and the privilege).
     */
    if (PreviousMode != KernelMode)
    {
        return STATUS_INVALID_INFO_CLASS;
    }

    /* Check the buffer's size */
    if (Size < sizeof(RTL_TIME_ZONE_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    return ExpSetTimeZoneInformation((PRTL_TIME_ZONE_INFORMATION)Buffer);
}

/* Class 102 - Dynamic Time Zone Information */
SSI_DEF(SystemDynamicTimeZoneInformation)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /* The length is checked before the privilege (Windows 10) */
    if (Size < sizeof(RTL_DYNAMIC_TIME_ZONE_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /*
     * Changing the time zone needs SeTimeZonePrivilege (NT 6); SeSystemtimePrivilege is not enough.
     * The kernel then writes the registry itself: the caller need not be able to.
     */
    if (PreviousMode != KernelMode &&
        !SeSinglePrivilegeCheck(SeTimeZonePrivilege, PreviousMode))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    return ExpSetDynamicTimeZoneInformation((PRTL_DYNAMIC_TIME_ZONE_INFORMATION)Buffer);
}

static
VOID
ExpCopyLookasideInformation(
    PSYSTEM_LOOKASIDE_INFORMATION *InfoPointer,
    PULONG RemainingPointer,
    PLIST_ENTRY ListHead,
    BOOLEAN ListUsesMisses)

{
    PSYSTEM_LOOKASIDE_INFORMATION Info;
    PGENERAL_LOOKASIDE LookasideList;
    PLIST_ENTRY ListEntry;
    ULONG Remaining;

    /* Get info pointer and remaining count of free array element */
    Info = *InfoPointer;
    Remaining = *RemainingPointer;

    /* Loop as long as we have lookaside lists and free array elements */
    for (ListEntry = ListHead->Flink;
         (ListEntry != ListHead) && (Remaining > 0);
         ListEntry = ListEntry->Flink, Info++, Remaining--)
    {
        LookasideList = CONTAINING_RECORD(ListEntry, GENERAL_LOOKASIDE, ListEntry);

        /* Fill the next array element */
        Info->CurrentDepth = LookasideList->Depth;
        Info->MaximumDepth = LookasideList->MaximumDepth;
        Info->TotalAllocates = LookasideList->TotalAllocates;
        Info->TotalFrees = LookasideList->TotalFrees;
        Info->Type = LookasideList->Type;
        Info->Tag = LookasideList->Tag;
        Info->Size = LookasideList->Size;

        /* Check how the lists track misses/hits */
        if (ListUsesMisses)
        {
            /* Copy misses */
            Info->AllocateMisses = LookasideList->AllocateMisses;
            Info->FreeMisses = LookasideList->FreeMisses;
        }
        else
        {
            /* Calculate misses */
            Info->AllocateMisses = LookasideList->TotalAllocates
                                   - LookasideList->AllocateHits;
            Info->FreeMisses = LookasideList->TotalFrees
                               - LookasideList->FreeHits;
        }
    }

    /* Return the updated pointer and remaining count */
    *InfoPointer = Info;
    *RemainingPointer = Remaining;
}

/*
 * Like ExpCopyLookasideInformation for the pool lookaside lists, but folds the
 * true per-processor nonpaged list counters into the matching shared ("system")
 * entry so the reported figures include per-CPU activity.  The pool lists track
 * hits, so misses are derived (total - hits).
 */
static
VOID
ExpCopyPoolLookasideInformation(
    PSYSTEM_LOOKASIDE_INFORMATION *InfoPointer,
    PULONG RemainingPointer)
{
    PSYSTEM_LOOKASIDE_INFORMATION Info = *InfoPointer;
    ULONG Remaining = *RemainingPointer;
    PLIST_ENTRY ListEntry;

    for (ListEntry = ExPoolLookasideListHead.Flink;
         (ListEntry != &ExPoolLookasideListHead) && (Remaining > 0);
         ListEntry = ListEntry->Flink, Info++, Remaining--)
    {
        PGENERAL_LOOKASIDE LookasideList =
            CONTAINING_RECORD(ListEntry, GENERAL_LOOKASIDE, ListEntry);
        ULONG TotalAllocates = LookasideList->TotalAllocates;
        ULONG AllocateHits = LookasideList->AllocateHits;
        ULONG TotalFrees = LookasideList->TotalFrees;
        ULONG FreeHits = LookasideList->FreeHits;

        /* Fold in the per-processor nonpaged list of the same size class */
        if (LookasideList->Type == NonPagedPool)
        {
            ULONG Index = LookasideList->Size / 8;
            if ((Index >= 1) && (Index <= NUMBER_POOL_LOOKASIDE_LISTS))
            {
                ULONG c;
                Index--;
                for (c = 0; c < EX_PERCPU_LOOKASIDE_MAX_CPU; c++)
                {
                    PGENERAL_LOOKASIDE Pc =
                        &ExpSmallNPagedPoolLookasideListsPerCpu[c][Index];
                    TotalAllocates += Pc->TotalAllocates;
                    AllocateHits += Pc->AllocateHits;
                    TotalFrees += Pc->TotalFrees;
                    FreeHits += Pc->FreeHits;
                }
            }
        }

        Info->CurrentDepth = LookasideList->Depth;
        Info->MaximumDepth = LookasideList->MaximumDepth;
        Info->TotalAllocates = TotalAllocates;
        Info->TotalFrees = TotalFrees;
        Info->Type = LookasideList->Type;
        Info->Tag = LookasideList->Tag;
        Info->Size = LookasideList->Size;
        Info->AllocateMisses = TotalAllocates - AllocateHits;
        Info->FreeMisses = TotalFrees - FreeHits;
    }

    *InfoPointer = Info;
    *RemainingPointer = Remaining;
}

/* Class 45 - Lookaside Information */
QSI_DEF(SystemLookasideInformation)
{
    KPROCESSOR_MODE PreviousMode;
    PSYSTEM_LOOKASIDE_INFORMATION Info;
    PMDL Mdl;
    ULONG MaxCount, Remaining;
    KIRQL OldIrql;
    NTSTATUS Status;

    /* Calculate how many items we can store */
    Remaining = MaxCount = Size / sizeof(SYSTEM_LOOKASIDE_INFORMATION);
    if (Remaining == 0)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* First we need to lock down the memory, since we are going to access it
       at high IRQL */
    PreviousMode = ExGetPreviousMode();
    Status = ExLockUserBuffer(Buffer,
                              Size,
                              PreviousMode,
                              IoWriteAccess,
                              (PVOID*)&Info,
                              &Mdl);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to lock the user buffer: 0x%lx\n", Status);
        return Status;
    }

    /* Copy info from pool lookaside lists (folds in per-processor nonpaged lists) */
    ExpCopyPoolLookasideInformation(&Info, &Remaining);
    if (Remaining == 0)
    {
        goto Leave;
    }

    /* Copy info from system lookaside lists */
    ExpCopyLookasideInformation(&Info,
                                &Remaining,
                                &ExSystemLookasideListHead,
                                TRUE);
    if (Remaining == 0)
    {
        goto Leave;
    }

    /* Acquire spinlock for ExpNonPagedLookasideListHead */
    KeAcquireSpinLock(&ExpNonPagedLookasideListLock, &OldIrql);

    /* Copy info from non-paged lookaside lists */
    ExpCopyLookasideInformation(&Info,
                                &Remaining,
                                &ExpNonPagedLookasideListHead,
                                TRUE);

    /* Release spinlock for ExpNonPagedLookasideListHead */
    KeReleaseSpinLock(&ExpNonPagedLookasideListLock, OldIrql);

    if (Remaining == 0)
    {
        goto Leave;
    }

    /* Acquire spinlock for ExpPagedLookasideListHead */
    KeAcquireSpinLock(&ExpPagedLookasideListLock, &OldIrql);

    /* Copy info from paged lookaside lists */
    ExpCopyLookasideInformation(&Info,
                                &Remaining,
                                &ExpPagedLookasideListHead,
                                TRUE);

    /* Release spinlock for ExpPagedLookasideListHead */
    KeReleaseSpinLock(&ExpPagedLookasideListLock, OldIrql);

Leave:

    /* Release the locked user buffer */
    ExUnlockUserBuffer(Mdl);

    /* Return the size of the actually written data */
    *ReqSize = (MaxCount - Remaining) * sizeof(SYSTEM_LOOKASIDE_INFORMATION);
    return STATUS_SUCCESS;
}

/* Class 46 - Set time slip event */
SSI_DEF(SystemTimeSlipNotification)
{
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemTimeSlipNotification not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
MmSessionCreate(OUT PULONG SessionId);

NTSTATUS
NTAPI
MmSessionDelete(IN ULONG SessionId);

/* Class 47 - Create a new session (TSE) */
SSI_DEF(SystemSessionCreate)
{
    ULONG SessionId;
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    NTSTATUS Status;

    if (Size != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;

    if (PreviousMode != KernelMode)
    {
        if (!SeSinglePrivilegeCheck(SeLoadDriverPrivilege, PreviousMode))
        {
            return STATUS_PRIVILEGE_NOT_HELD;
        }

        ProbeForWriteUlong(Buffer);
    }

    Status = MmSessionCreate(&SessionId);
    if (NT_SUCCESS(Status)) *(PULONG)Buffer = SessionId;

    return Status;
}

/* Class 48 - Delete an existing session (TSE) */
SSI_DEF(SystemSessionDetach)
{
    ULONG SessionId;
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();

    if (Size != sizeof(ULONG)) return STATUS_INFO_LENGTH_MISMATCH;

    if (PreviousMode != KernelMode)
    {
        if (!SeSinglePrivilegeCheck(SeLoadDriverPrivilege, PreviousMode))
        {
            return STATUS_PRIVILEGE_NOT_HELD;
        }
    }

    SessionId = *(PULONG)Buffer;

    return MmSessionDelete(SessionId);
}

/* Class 49 - UNKNOWN */
QSI_DEF(SystemSessionInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemSessionInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 50 - System range start address */
QSI_DEF(SystemRangeStartInformation)
{
    /* Check user buffer's size */
    if (Size != sizeof(ULONG_PTR)) return STATUS_INFO_LENGTH_MISMATCH;

    *(PULONG_PTR)Buffer = (ULONG_PTR)MmSystemRangeStart;

    if (ReqSize) *ReqSize = sizeof(ULONG_PTR);

    return STATUS_SUCCESS;
}

/* Class 51 - Driver verifier information */
QSI_DEF(SystemVerifierInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemVerifierInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

SSI_DEF(SystemVerifierInformation)
{
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemVerifierInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 52 */
SSI_DEF(SystemVerifierThunkExtend)
{
    /* FIXME */
    DPRINT1("NtSetSystemInformation - SystemVerifierThunkExtend not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 53 - A session's processes */
QSI_DEF(SystemSessionProcessInformation)
{
    SYSTEM_SESSION_PROCESS_INFORMATION Request;

    /* The caller passes a request, the process data goes to its buffer */
    if (Size != sizeof(SYSTEM_SESSION_PROCESS_INFORMATION))
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Capture the request once: the caller can change it at any time.
       Faults land in NtQuerySystemInformation's handler */
    Request = *(volatile SYSTEM_SESSION_PROCESS_INFORMATION *)Buffer;

    /* The output buffer is a pointer of the caller's choosing */
    if (ExGetPreviousMode() != KernelMode)
        ProbeForWrite(Request.Buffer, Request.SizeOfBuf, TYPE_ALIGNMENT(ULONG));

    /* Same data and rules as SystemProcessInformation, one session only.
       Any session can be asked for: every process is visible through
       SystemProcessInformation already */
    return ExpQuerySystemProcessInformation(Request.Buffer,
                                            Request.SizeOfBuf,
                                            ReqSize,
                                            FALSE,
                                            Request.SessionId);
}

/* Class 54 - Load & map in system space */
SSI_DEF(SystemLoadGdiDriverInSystemSpace)
{
    /* Similar to SystemLoadGdiDriverInformation */
    return SSI_USE(SystemLoadGdiDriverInformation)(Buffer, Size);
}

/* Class 55 - NUMA processor information */
QSI_DEF(SystemNumaProcessorMap)
{
    ULONG MaxEntries, Node;
    PSYSTEM_NUMA_INFORMATION NumaInformation = (PSYSTEM_NUMA_INFORMATION)Buffer;

    /* Validate input size */
    if (Size < sizeof(ULONG))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Return highest node */
    NumaInformation->HighestNodeNumber = KeNumberNodes - 1;

    /* Compute how much entries we will be able to put in output structure */
    MaxEntries = (Size - FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, ActiveProcessorsAffinityMask)) / sizeof(ULONGLONG);
    /* Make sure we don't overflow KeNodeBlock */
    if (MaxEntries > KeNumberNodes)
    {
        MaxEntries = KeNumberNodes;
    }

    /* If we have entries to write, and room for it */
    if (Size >= FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, ActiveProcessorsAffinityMask) &&
        MaxEntries != 0)
    {
        /* Already set size we return */
        *ReqSize = FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, ActiveProcessorsAffinityMask) +
                   MaxEntries * sizeof(ULONGLONG);

        /* For each node, return processor mask */
        for (Node = 0; Node < MaxEntries; ++Node)
        {
            NumaInformation->ActiveProcessorsAffinityMask[Node] = KeNodeBlock[Node]->ProcessorMask;
        }
    }
    else
    {
        /* We only returned highest node number */
        *ReqSize = sizeof(ULONG);
    }

    return STATUS_SUCCESS;
}

/* Class 56 - Prefetcher information */
QSI_DEF(SystemPrefetcherInformation)
{
    /* FIXME */
    DPRINT1("NtQuerySystemInformation - SystemPrefetcherInformation not implemented\n");
    return STATUS_NOT_IMPLEMENTED;
}

/* Class 57 - Extended process information */
QSI_DEF(SystemExtendedProcessInformation)
{
    return ExpQuerySystemProcessInformation(Buffer, Size, ReqSize, TRUE, MAXULONG);
}

/* Class 58 - Recommended shared data alignment */
QSI_DEF(SystemRecommendedSharedDataAlignment)
{
    PULONG Alignment = (PULONG)Buffer;

    /* Check user buffer's size */
    *ReqSize = sizeof(ULONG);
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    *Alignment = KeGetRecommendedSharedDataAlignment();
    return STATUS_SUCCESS;
}

/* Class 60 - NUMA memory information */
QSI_DEF(SystemNumaAvailableMemory)
{
    ULONG MaxEntries, Node;
    PSYSTEM_NUMA_INFORMATION NumaInformation = (PSYSTEM_NUMA_INFORMATION)Buffer;

    /* Validate input size */
    if (Size < sizeof(ULONG))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Return highest node */
    NumaInformation->HighestNodeNumber = KeNumberNodes - 1;

    /* Compute how much entries we will be able to put in output structure */
    MaxEntries = (Size - FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, AvailableMemory)) / sizeof(ULONGLONG);
    /* Make sure we don't overflow KeNodeBlock */
    if (MaxEntries > KeNumberNodes)
    {
        MaxEntries = KeNumberNodes;
    }

    /* If we have entries to write, and room for it */
    if (Size >= FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, AvailableMemory) &&
        MaxEntries != 0)
    {
        /* Already set size we return */
        *ReqSize = FIELD_OFFSET(SYSTEM_NUMA_INFORMATION, AvailableMemory) +
                   MaxEntries * sizeof(ULONGLONG);

        /* If we have a single entry (us), directly return MM information */
        if (MaxEntries == 1)
        {
            NumaInformation->AvailableMemory[0] = MmAvailablePages << PAGE_SHIFT;
        }
        else
        {
            /* Otherwise, for each node, return available bytes */
            for (Node = 0; Node < MaxEntries; ++Node)
            {
                NumaInformation->AvailableMemory[Node] = (KeNodeBlock[Node]->FreeCount[0] + KeNodeBlock[Node]->FreeCount[1]) << PAGE_SHIFT;
            }
        }
    }
    else
    {
        /* We only returned highest node number */
        *ReqSize = sizeof(ULONG);
    }

    return STATUS_SUCCESS;
}

/* Class 62 - Emulation Basic Information */
QSI_DEF(SystemEmulationBasicInformation)
{
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    PSYSTEM_BASIC_INFORMATION Sbi = (PSYSTEM_BASIC_INFORMATION)Buffer;

    *ReqSize = sizeof(SYSTEM_BASIC_INFORMATION);

    /* Check user buffer's size */
    if (Size != sizeof(SYSTEM_BASIC_INFORMATION))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    RtlZeroMemory(Sbi, Size);
    Sbi->Reserved = 0;
    Sbi->TimerResolution = KeMaximumIncrement;
    Sbi->PageSize = PAGE_SIZE;
    Sbi->NumberOfPhysicalPages = MmNumberOfPhysicalPages;
    Sbi->LowestPhysicalPageNumber = (ULONG)MmLowestPhysicalPage;
    Sbi->HighestPhysicalPageNumber = (ULONG)MmHighestPhysicalPage;
    Sbi->AllocationGranularity = MM_VIRTMEM_GRANULARITY; /* hard coded on Intel? */
    Sbi->MinimumUserModeAddress = 0x10000; /* Top of 64k */
    Sbi->MaximumUserModeAddress = (ULONG_PTR)0xFFFFFFFF; /* FIXME */
    Sbi->ActiveProcessorsAffinityMask = KeActiveProcessors;
    Sbi->NumberOfProcessors = KeNumberProcessors;

    return STATUS_SUCCESS;
#else
    return QSISystemBasicInformation(Buffer, Size, ReqSize);
#endif
}

/* Class 63 - Emulation Processor Information */
QSI_DEF(SystemEmulationProcessorInformation)
{
    NTSTATUS Status;

    /* Query native information */
    Status = QSISystemProcessorInformation(Buffer, Size, ReqSize);
#if defined(_M_AMD64) || defined(_M_ARM64)
    if (NT_SUCCESS(Status))
    {
        PSYSTEM_PROCESSOR_INFORMATION Spi = (PSYSTEM_PROCESSOR_INFORMATION)Buffer;
#if defined(_M_AMD64)
        Spi->ProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
#elif defined(_M_ARM64)
        Spi->ProcessorArchitecture = PROCESSOR_ARCHITECTURE_ARM;
#endif /* _M_AMD64 | _M_ARM64 */
    }
#endif /* defined(_M_AMD64) || defined(_M_ARM64) */

    return Status;
}

/* Class 64 - Extended handle information */
QSI_DEF(SystemExtendedHandleInformation)
{
    PSYSTEM_HANDLE_INFORMATION_EX HandleInformation;
    PLIST_ENTRY NextTableEntry;
    PHANDLE_TABLE HandleTable;
    PHANDLE_TABLE_ENTRY HandleTableEntry;
    EXHANDLE Handle;
    ULONG Index = 0;
    NTSTATUS Status;
    PMDL Mdl;
    PAGED_CODE();

    DPRINT("NtQuerySystemInformation - SystemExtendedHandleInformation\n");

    /* The list shows object addresses: not for a caller below Medium integrity */
    if (ExpIsCallerBelowMedium())
    {
        ULONG Needed = FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION_EX, Handles) + sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX);

        /* A short buffer is told the size of the header and one entry */
        *ReqSize = (Size < Needed) ? Needed : 0;
        return (Size < Needed) ? STATUS_INFO_LENGTH_MISMATCH : STATUS_ACCESS_DENIED;
    }

    /* Set initial required buffer size */
    *ReqSize = FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION_EX, Handles);

    /* Check user's buffer size */
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* We need to lock down the memory */
    Status = ExLockUserBuffer(Buffer,
                              Size,
                              ExGetPreviousMode(),
                              IoWriteAccess,
                              (PVOID*)&HandleInformation,
                              &Mdl);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to lock the user buffer: 0x%lx\n", Status);
        return Status;
    }

    /* Reset of count of handles */
    HandleInformation->NumberOfHandles = 0;

    /* Enter a critical region */
    KeEnterCriticalRegion();

    /* Acquire the handle table lock */
    ExAcquirePushLockShared(&HandleTableListLock);

    /* Enumerate all system handles */
    for (NextTableEntry = HandleTableListHead.Flink;
         NextTableEntry != &HandleTableListHead;
         NextTableEntry = NextTableEntry->Flink)
    {
        /* Get current handle table */
        HandleTable = CONTAINING_RECORD(NextTableEntry, HANDLE_TABLE, HandleTableList);

        /* Only the tables of objects are listed; the entries counted and filled below come from the same tables */
        if (!ExpIsObjectHandleTable(HandleTable))
            continue;

        /* Set the initial value and loop the entries */
        Handle.Value = 0;
        while ((HandleTableEntry = ExpLookupHandleTableEntry(HandleTable, Handle)))
        {
            /* Validate the entry */
            if ((HandleTableEntry->Object) &&
                (HandleTableEntry->NextFreeTableEntry != -2))
            {
                /* Increase of count of handles */
                ++HandleInformation->NumberOfHandles;

                /* Lock the entry */
                if (ExpLockHandleTableEntry(HandleTable, HandleTableEntry))
                {
                    /* Increase required buffer size */
                    *ReqSize += sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX);

                    /* Check user's buffer size */
                    if (*ReqSize > Size)
                    {
                        Status = STATUS_INFO_LENGTH_MISMATCH;
                    }
                    else
                    {
                        POBJECT_HEADER ObjectHeader = ObpGetHandleObject(HandleTableEntry);

                        /* Filling handle information */
                        /* The owner and the handle value are pointer sized in this class: store them whole */
                        HandleInformation->Handles[Index].UniqueProcessId =
                            (ULONG_PTR) HandleTable->UniqueProcessId;

                        HandleInformation->Handles[Index].CreatorBackTraceIndex = 0;

                        /* The index of the object's type: the one NtQueryObject reports for it */
                        HandleInformation->Handles[Index].ObjectTypeIndex =
                            (USHORT) ExpGetHandleObjectTypeIndex(HandleTable, ObjectHeader);

                        HandleInformation->Handles[Index].HandleAttributes =
                            HandleTableEntry->ObAttributes & OBJ_HANDLE_ATTRIBUTES;

                        HandleInformation->Handles[Index].HandleValue =
                            (ULONG_PTR) Handle.GenericHandleOverlay;

                        HandleInformation->Handles[Index].Object = &ObjectHeader->Body;

                        /* Report the granted access only, not the internal bit */
                        HandleInformation->Handles[Index].GrantedAccess =
                            HandleTableEntry->GrantedAccess & ~ObpAccessProtectCloseBit;

                        HandleInformation->Handles[Index].Reserved = 0;

                        ++Index;
                    }

                    /* Unlock it */
                    ExUnlockHandleTableEntry(HandleTable, HandleTableEntry);
                }
            }

            /* Go to the next entry */
            Handle.Index++;
        }
    }

    /* Entries whose lock failed (handle closed meanwhile) were counted but never filled: report the filled count only,
       so callers walking NumberOfHandles do not read stale data past the written entries */
    HandleInformation->NumberOfHandles = Index;

    /* Release the lock */
    ExReleasePushLockShared(&HandleTableListLock);

    /* Leave the critical region */
    KeLeaveCriticalRegion();

    /* Release the locked user buffer */
    ExUnlockUserBuffer(Mdl);

    return Status;
}

/* Class 70 - System object security mode information */
QSI_DEF(SystemObjectSecurityMode)
{
    PULONG ObjectSecurityInfo = (PULONG)Buffer;

    /* Validate input size */
    if (Size != sizeof(ULONG))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    *ObjectSecurityInfo = ObpObjectSecurityMode;

    return STATUS_SUCCESS;
}

/* Physical package (socket) of a processor: its initial APIC ID without the bits that number the
 * logical processors of a package (CPUID 1 EBX[23:16], rounded up to a power of two). */
static
ULONG
ExpGetProcessorPackageId(
    _In_ PKPRCB Prcb)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    ULONG Shift = 0;

    while ((Shift < 8) && ((1UL << Shift) < Prcb->LogicalProcessorsPerPhysicalProcessor))
        Shift++;

    return Prcb->InitialApicId >> Shift;
#else
    UNREFERENCED_PARAMETER(Prcb);
    return 0;
#endif
}

/* One cache of a processor as the CPUID instruction describes it, and the number of the low APIC id bits that
 * tell the logical processors sharing one such cache apart from the others */
typedef struct _EXP_CPU_CACHE
{
    CACHE_DESCRIPTOR Descriptor;
    ULONG ShareShift;
} EXP_CPU_CACHE, *PEXP_CPU_CACHE;

#define EXP_MAX_CPU_CACHES 8

#if defined(_M_IX86) || defined(_M_AMD64)

static
ULONG
ExpCacheShiftForIds(
    _In_ ULONG Ids)
{
    ULONG Shift = 0;

    while ((Shift < 16) && ((1UL << Shift) < Ids))
        Shift++;
    return Shift;
}

static
BYTE
ExpAmdCacheAssociativity(
    _In_ ULONG Encoded)
{
    /* The associativity field of CPUID 0x80000006 */
    static const UCHAR Ways[16] = {0, 1, 2, 0, 4, 0, 8, 0, 16, 0, 32, 48, 64, 96, 128, 0xFF};

    return Ways[Encoded & 0xF];
}

/* Read the caches from the executing processor: CPUID leaf 4 (Intel and others) or 0x8000001D (AMD, Hygon), and
 * 0x80000005/6 on an AMD processor without it. They are the same on all processors. */
static
ULONG
ExpQueryCpuCaches(
    _Out_writes_(EXP_MAX_CPU_CACHES) PEXP_CPU_CACHE Caches)
{
    int Regs[4];
    ULONG MaxLeaf, MaxExtLeaf, Leaf, SubLeaf, Count = 0, Type, Ids, Ways, Partitions, Sets, Line;
    BOOLEAN Amd;

    __cpuid(Regs, 0);
    MaxLeaf = Regs[0];
    Amd = (Regs[1] == 0x68747541 /* Auth */) || (Regs[1] == 0x6F677948 /* Hygo */);

    __cpuid(Regs, 0x80000000);
    MaxExtLeaf = Regs[0];

    Leaf = 0;
    if (Amd)
    {
        if (MaxExtLeaf >= 0x8000001D)
        {
            __cpuid(Regs, 0x80000001);
            if (Regs[2] & (1 << 22)) /* TopologyExtensions */
                Leaf = 0x8000001D;
        }
    }
    else if (MaxLeaf >= 4)
    {
        Leaf = 4;
    }

    if (Leaf)
    {
        for (SubLeaf = 0; Count < EXP_MAX_CPU_CACHES; SubLeaf++)
        {
            __cpuidex(Regs, Leaf, SubLeaf);
            Type = Regs[0] & 0x1F;
            if (!Type)
                break;
            if (Type > 3)
                continue;

            Ids = ((Regs[0] >> 14) & 0xFFF) + 1;
            Line = (Regs[1] & 0xFFF) + 1;
            Partitions = ((Regs[1] >> 12) & 0x3FF) + 1;
            Ways = ((Regs[1] >> 22) & 0x3FF) + 1;
            Sets = (ULONG)Regs[2] + 1;

            RtlZeroMemory(&Caches[Count], sizeof(Caches[Count]));
            Caches[Count].Descriptor.Level = (UCHAR)((Regs[0] >> 5) & 7);
            Caches[Count].Descriptor.Type = (Type == 1) ? CacheData :
                                            (Type == 2) ? CacheInstruction : CacheUnified;
            Caches[Count].Descriptor.LineSize = (USHORT)Line;
            Caches[Count].Descriptor.Associativity = (Regs[0] & (1 << 9)) ? 0xFF : (UCHAR)min(Ways, 0xFE);
            Caches[Count].Descriptor.Size = Ways * Partitions * Line * Sets;
            Caches[Count].ShareShift = ExpCacheShiftForIds(Ids);
            Count++;
        }
    }
    else if (Amd && (MaxExtLeaf >= 0x80000005))
    {
        /* The legacy information does not say what is shared: Windows reports every one of these caches (the L3
         * too) per core, so do we */
        /* L1 data and instruction */
        __cpuid(Regs, 0x80000005);
        for (SubLeaf = 0; SubLeaf < 2; SubLeaf++)
        {
            ULONG Value = (ULONG)Regs[SubLeaf ? 3 : 2];

            if (!(Value >> 24))
                continue;
            RtlZeroMemory(&Caches[Count], sizeof(Caches[Count]));
            Caches[Count].Descriptor.Level = 1;
            Caches[Count].Descriptor.Type = SubLeaf ? CacheInstruction : CacheData;
            Caches[Count].Descriptor.Associativity = (UCHAR)((Value >> 16) & 0xFF);
            Caches[Count].Descriptor.LineSize = (USHORT)(Value & 0xFF);
            Caches[Count].Descriptor.Size = (Value >> 24) * 1024;
            Count++;
        }

        /* L2 and L3 */
        if (MaxExtLeaf >= 0x80000006)
        {
            ULONG L2, L3;

            __cpuid(Regs, 0x80000006);
            L2 = (ULONG)Regs[2];
            L3 = (ULONG)Regs[3];
            if ((L2 >> 16) && ExpAmdCacheAssociativity(L2 >> 12))
            {
                RtlZeroMemory(&Caches[Count], sizeof(Caches[Count]));
                Caches[Count].Descriptor.Level = 2;
                Caches[Count].Descriptor.Type = CacheUnified;
                Caches[Count].Descriptor.Associativity = ExpAmdCacheAssociativity(L2 >> 12);
                Caches[Count].Descriptor.LineSize = (USHORT)(L2 & 0xFF);
                Caches[Count].Descriptor.Size = (L2 >> 16) * 1024;
                Count++;
            }
            if ((L3 >> 18) && ExpAmdCacheAssociativity(L3 >> 12))
            {
                RtlZeroMemory(&Caches[Count], sizeof(Caches[Count]));
                Caches[Count].Descriptor.Level = 3;
                Caches[Count].Descriptor.Type = CacheUnified;
                Caches[Count].Descriptor.Associativity = ExpAmdCacheAssociativity(L3 >> 12);
                Caches[Count].Descriptor.LineSize = (USHORT)(L3 & 0xFF);
                Caches[Count].Descriptor.Size = (L3 >> 18) * 512 * 1024;
                Count++;
            }
        }
    }

    return Count;
}

#else

static
ULONG
ExpQueryCpuCaches(
    _Out_writes_(EXP_MAX_CPU_CACHES) PEXP_CPU_CACHE Caches)
{
    UNREFERENCED_PARAMETER(Caches);
    return 0;
}

#endif

/* The active processors that share a cache of the processor with the given index */
static
KAFFINITY
ExpGetCacheSharingMask(
    _In_ ULONG ProcessorIndex,
    _In_ ULONG ShareShift)
{
    KAFFINITY Mask = 0;
    ULONG i, Id;

    Id = KiProcessorBlock[ProcessorIndex]->InitialApicId >> ShareShift;
    for (i = 0; i < sizeof(KAFFINITY) * 8; i++)
    {
        if ((KeActiveProcessors & AFFINITY_MASK(i)) &&
            ((ULONG)(KiProcessorBlock[i]->InitialApicId >> ShareShift) == Id))
        {
            Mask |= AFFINITY_MASK(i);
        }
    }

    /* Never empty: the processor itself shares with itself */
    return Mask | AFFINITY_MASK(ProcessorIndex);
}

/* Class 73 - Logical processor information */
QSI_DEF(SystemLogicalProcessorInformation)
{
    LONG i;
    PKPRCB Prcb;
    KAFFINITY CurrentProc, Remaining, PackageMask;
    ULONG PackageId;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG DataSize = 0, ProcessorFlags;
    PSYSTEM_LOGICAL_PROCESSOR_INFORMATION CurrentInfo;
    EXP_CPU_CACHE Caches[EXP_MAX_CPU_CACHES];
    ULONG CacheCount, c;
    KAFFINITY CoreMask, CacheMask;
    LONG j;

    /* The caches are the same on all processors: read them from the one executing */
    CacheCount = ExpQueryCpuCaches(Caches);

    /* First, browse active processors, thanks to the map */
    i = 0;
    CurrentInfo = Buffer;
    CurrentProc = KeActiveProcessors;
    do
    {
        /* If current processor is active and is main in case of HT/MC, return it */
        Prcb = KiProcessorBlock[i];
        if ((CurrentProc & 1) &&
            Prcb == Prcb->MultiThreadSetMaster)
        {
            /* Assume processor can do HT or multicore */
            ProcessorFlags = 1;

            /* If set is the same for PRCB and multithread, then
             * actually, the processor is single core
             */
            if (Prcb->SetMember == Prcb->MultiThreadProcessorSet)
            {
                ProcessorFlags = 0;
            }

            /* Check we have enough room to return */
            DataSize += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
            if (DataSize > Size)
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
            }
            else
            {
                /* Zero output and return */
                RtlZeroMemory(CurrentInfo, sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
                CurrentInfo->ProcessorMask = Prcb->MultiThreadProcessorSet;

                /* Processor core needs 1 if HT/MC is supported */
                CurrentInfo->Relationship = RelationProcessorCore;
                CurrentInfo->ProcessorCore.Flags = ProcessorFlags;
                ++CurrentInfo;
            }

            /* Then the caches of its processors, each once, with the processor that has the lowest number
             * among those that share it (Windows: the data, instruction and unified caches of a core, and
             * the shared ones with the first core) */
            CoreMask = Prcb->MultiThreadProcessorSet & KeActiveProcessors;
            for (j = 0; j < (LONG)(sizeof(KAFFINITY) * 8); ++j)
            {
                if (!(CoreMask & AFFINITY_MASK(j)))
                    continue;

                for (c = 0; c < CacheCount; ++c)
                {
                    CacheMask = ExpGetCacheSharingMask(j, Caches[c].ShareShift);
                    if (!(CacheMask & AFFINITY_MASK(j)) ||
                        (CacheMask & (AFFINITY_MASK(j) - 1)))
                    {
                        /* Owned by a processor with a lower number */
                        continue;
                    }

                    DataSize += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
                    if (DataSize > Size)
                    {
                        Status = STATUS_INFO_LENGTH_MISMATCH;
                    }
                    else
                    {
                        RtlZeroMemory(CurrentInfo, sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
                        CurrentInfo->ProcessorMask = CacheMask;
                        CurrentInfo->Relationship = RelationCache;
                        CurrentInfo->Cache = Caches[c].Descriptor;
                        ++CurrentInfo;
                    }
                }
            }
        }

        /* Move to the next proc */
        CurrentProc >>= 1;
        ++i;
    /* Loop while there's someone in the bitmask */
    } while (CurrentProc != 0);

    /* Then the processor packages, one entry per package with the mask of its processors. Windows
     * returns them, and the Microsoft C++ runtime's std::thread::hardware_concurrency() counts the
     * processors of the package entries (none: 0, and thread pools sized by it get no threads). */
    Remaining = KeActiveProcessors;
    while (Remaining != 0)
    {
        /* The lowest processor not yet in a package starts the next one */
        for (i = 0; !(Remaining & AFFINITY_MASK(i)); ++i);
        PackageId = ExpGetProcessorPackageId(KiProcessorBlock[i]);

        PackageMask = 0;
        for (; i < (LONG)(sizeof(KAFFINITY) * 8); ++i)
        {
            if ((Remaining & AFFINITY_MASK(i)) &&
                (ExpGetProcessorPackageId(KiProcessorBlock[i]) == PackageId))
            {
                PackageMask |= AFFINITY_MASK(i);
            }
        }
        Remaining &= ~PackageMask;

        /* Check we have enough room to return */
        DataSize += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
        if (DataSize > Size)
        {
            Status = STATUS_INFO_LENGTH_MISMATCH;
        }
        else
        {
            RtlZeroMemory(CurrentInfo, sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
            CurrentInfo->ProcessorMask = PackageMask;
            CurrentInfo->Relationship = RelationProcessorPackage;
            ++CurrentInfo;
        }
    }

    /* Now, return the NUMA nodes */
    for (i = 0; i < KeNumberNodes; ++i)
    {
        /* Check we have enough room to return */
        DataSize += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
        if (DataSize > Size)
        {
            Status = STATUS_INFO_LENGTH_MISMATCH;
        }
        else
        {
            /* Zero output and return */
            RtlZeroMemory(CurrentInfo, sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
            CurrentInfo->ProcessorMask = KeActiveProcessors;

            /* NUMA node needs its ID */
            CurrentInfo->Relationship = RelationNumaNode;
            CurrentInfo->NumaNode.NodeNumber = i;
            ++CurrentInfo;
        }
    }

    *ReqSize = DataSize;

    return Status;
}

/* Class 76 - System firmware table information */
QSI_DEF(SystemFirmwareTableInformation)
{
    PSYSTEM_FIRMWARE_TABLE_INFORMATION SysFirmwareInfo = (PSYSTEM_FIRMWARE_TABLE_INFORMATION)Buffer;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG DataBufSize;
    ULONG DataSize = 0;
    ULONG TableCount = 0;

    DPRINT("NtQuerySystemInformation - SystemFirmwareTableInformation\n");

    /* Set initial required buffer size */
    *ReqSize = FIELD_OFFSET(SYSTEM_FIRMWARE_TABLE_INFORMATION, TableBuffer);

    /* Check user's buffer size */
    if (Size < *ReqSize)
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    DataBufSize = Size - *ReqSize;
    switch (SysFirmwareInfo->ProviderSignature)
    {
        /*
         * ExpFirmwareTableResource and ExpFirmwareTableProviderListHead
         * variables should be used there somehow...
         */
        case SIG_ACPI:
        {
            /* FIXME: Not implemented yet */
            DPRINT1("ACPI provider not implemented\n");
            Status = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case SIG_FIRM:
        {
            /* FIXME: Not implemented yet */
            DPRINT1("FIRM provider not implemented\n");
            Status = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case SIG_RSMB:
        {
            Status = ExpGetRawSMBiosTable(NULL, &DataSize, 0);
            if (DataSize > 0)
            {
                TableCount = 1;
                if (SysFirmwareInfo->Action == SystemFirmwareTable_Enumerate)
                {
                    DataSize = TableCount * sizeof(ULONG);
                    if (DataSize <= DataBufSize)
                    {
                        *(ULONG *)SysFirmwareInfo->TableBuffer = 0;
                    }
                }
                else if (SysFirmwareInfo->Action == SystemFirmwareTable_Get
                         && DataSize <= DataBufSize)
                {
                    Status = ExpGetRawSMBiosTable(SysFirmwareInfo->TableBuffer, &DataSize, DataBufSize);
                }
                SysFirmwareInfo->TableBufferLength = DataSize;
                *ReqSize += DataSize;
            }
            break;
        }
        default:
        {
            DPRINT1("SystemFirmwareTableInformation: Unsupported provider (0x%x)\n",
                    SysFirmwareInfo->ProviderSignature);
            *ReqSize = 0;
            Status = STATUS_NOT_IMPLEMENTED;
        }
    }

    if (NT_SUCCESS(Status))
    {
        switch (SysFirmwareInfo->Action)
        {
            case SystemFirmwareTable_Enumerate:
            case SystemFirmwareTable_Get:
            {
                if (SysFirmwareInfo->TableBufferLength > DataBufSize)
                {
                    Status = STATUS_BUFFER_TOO_SMALL;
                }
                break;
            }
            default:
            {
                DPRINT1("SystemFirmwareTableInformation: Unsupported action (0x%x)\n",
                        SysFirmwareInfo->Action);
                Status = STATUS_ILLEGAL_FUNCTION;
            }
        }
    }
    else
    {
        SysFirmwareInfo->TableBufferLength = 0;
    }
    return Status;
}

/*
 * The extended module list: entries of RTL_PROCESS_MODULE_INFORMATION_EX one behind the other, each
 * starting with the distance to the next, and behind the last one a zero distance. The list is the
 * one of class 11. A buffer that is too small gets the length of the whole list, and as many whole
 * entries as fit with the zero distance behind them (nothing if not even that fits).
 */
static
NTSTATUS
ExpQueryModuleInformationEx(
    _In_ PLIST_ENTRY KernelModeList,
    _In_ PLIST_ENTRY UserModeList,
    _Out_writes_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ReturnLength)
{
    const ULONG EntrySize = sizeof(RTL_PROCESS_MODULE_INFORMATION_EX);
    const USHORT Terminator = 0;
    PLIST_ENTRY Lists[2] = { KernelModeList, UserModeList };
    PLIST_ENTRY NextEntry;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    RTL_PROCESS_MODULE_INFORMATION_EX Entry;
    ULONG ModuleCount = 0, Fit, RequiredLength, Written = 0, i, List;

    C_ASSERT(sizeof(USHORT) < sizeof(RTL_PROCESS_MODULE_INFORMATION_EX));

    /* Count the modules */
    for (List = 0; List < RTL_NUMBER_OF(Lists); List++)
    {
        for (NextEntry = Lists[List]->Flink; NextEntry != Lists[List]; NextEntry = NextEntry->Flink)
            ModuleCount++;
    }

    /* The length of the list, without an overflow */
    if (ModuleCount > (MAXULONG - sizeof(USHORT)) / EntrySize)
        return STATUS_INTEGER_OVERFLOW;
    RequiredLength = ModuleCount * EntrySize + sizeof(USHORT);
    *ReturnLength = RequiredLength;

    /* How many whole entries fit in front of the zero distance */
    if (Length < sizeof(USHORT))
        Fit = 0;
    else
        Fit = min(ModuleCount, (Length - sizeof(USHORT)) / EntrySize);

    /* Write them: every entry is built in full, so that nothing but what is set goes to the caller */
    i = 0;
    for (List = 0; List < RTL_NUMBER_OF(Lists) && i < Fit; List++)
    {
        for (NextEntry = Lists[List]->Flink; NextEntry != Lists[List] && i < Fit; NextEntry = NextEntry->Flink)
        {
            LdrEntry = CONTAINING_RECORD(NextEntry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

            RtlZeroMemory(&Entry, sizeof(Entry));
            Entry.NextOffset = (USHORT)EntrySize;
            ExpConvertLdrModuleToRtlModule(i, LdrEntry, &Entry.BaseInfo);
            Entry.ImageCheckSum = LdrEntry->CheckSum;
            RtlCopyMemory((PUCHAR)Buffer + i * EntrySize, &Entry, sizeof(Entry));
            i++;
        }
    }
    Written = Fit * EntrySize;
    if (Length >= sizeof(USHORT))
        RtlCopyMemory((PUCHAR)Buffer + Written, &Terminator, sizeof(Terminator));

    return (Length >= RequiredLength) ? STATUS_SUCCESS : STATUS_INFO_LENGTH_MISMATCH;
}

/* Class 77 - Extended module information */
QSI_DEF(SystemModuleInformationEx)
{
    NTSTATUS Status;

    /* The list shows load addresses: not for a caller below Medium integrity, as for class 11 */
    if (ExpIsCallerBelowMedium())
    {
        *ReqSize = 0;
        return STATUS_ACCESS_DENIED;
    }

    /* Acquire system module list lock */
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&PsLoadedModuleResource, TRUE);

    /* The caller's buffer is written in here: give up the lock also when a write raises */
    _SEH2_TRY
    {
        Status = ExpQueryModuleInformationEx(&PsLoadedModuleList,
                                             &MmLoadedUserImageList,
                                             Buffer,
                                             Size,
                                             ReqSize);
    }
    _SEH2_FINALLY
    {
        ExReleaseResourceLite(&PsLoadedModuleResource);
        KeLeaveCriticalRegion();
    }
    _SEH2_END;

    return Status;
}

/* Class 83 - Processor Idle Cycles */
QSI_DEF(SystemProcessorIdleCycleTimeInformation)
{
    PSYSTEM_PROCESSOR_IDLE_CYCLE_TIME_INFORMATION Info =
            (PSYSTEM_PROCESSOR_IDLE_CYCLE_TIME_INFORMATION)Buffer;
    ULONG ProcessorIndex, Count;
    PKPRCB Prcb;

    *ReqSize = KeNumberProcessors * sizeof(*Info);
    if (Size < sizeof(*Info))
        return STATUS_BUFFER_TOO_SMALL;

    /* A short buffer gets the processors that fit */
    Count = min(Size / sizeof(*Info), (ULONG)KeNumberProcessors);
    for (ProcessorIndex = 0; ProcessorIndex < Count; ++ProcessorIndex)
    {
        Prcb = KiProcessorBlock[ProcessorIndex];
        Info[ProcessorIndex].CycleTime = KeQueryTotalCycleTimeThread(Prcb->IdleThread, NULL);
    }

    return (Count < (ULONG)KeNumberProcessors) ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
}

/* Class 105 - Processor Brand String */
QSI_DEF(SystemProcessorBrandString)
{
    CHAR BrandString[128];
    NTSTATUS Status;

    /* Call hal to query the brand string */
    Status = HalQuerySystemInformation(HalProcessorBrandString,
                                       sizeof(BrandString),
                                       BrandString,
                                       ReqSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("HalQuerySystemInformation failed: 0x%lx\n", Status);
        return Status;
    }

    if (Size < *ReqSize)
    {
        DPRINT1("Buffer too small for processor brand string\n");
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    /* Copy the brand string to the user buffer */
    RtlCopyMemory(Buffer, BrandString, *ReqSize);

    return STATUS_SUCCESS;
}


/*
 * FIRMWARE_TYPE and SYSTEM_BOOT_ENVIRONMENT_INFORMATION are gated behind
 * NTDDI_VISTA / NTDDI_LONGHORN in the NDK/XDK headers, but ntoskrnl is built
 * at a lower NTDDI level. Provide local definitions so we can service the
 * Win8-era SystemBootEnvironmentInformation class without raising the global
 * build target. These mirror the public SDK layout exactly.
 */
#if (NTDDI_VERSION < NTDDI_VISTA)
typedef enum _FIRMWARE_TYPE
{
    FirmwareTypeUnknown,
    FirmwareTypeBios,
    FirmwareTypeUefi,
    FirmwareTypeMax
} FIRMWARE_TYPE, *PFIRMWARE_TYPE;
#endif

#if (NTDDI_VERSION < NTDDI_LONGHORN)
typedef struct _SYSTEM_BOOT_ENVIRONMENT_INFORMATION
{
    GUID BootIdentifier;
    FIRMWARE_TYPE FirmwareType;
    ULONGLONG BootFlags;
} SYSTEM_BOOT_ENVIRONMENT_INFORMATION, *PSYSTEM_BOOT_ENVIRONMENT_INFORMATION;
#endif

/* Class 90 - Boot Environment Information */
QSI_DEF(SystemBootEnvironmentInformation)
{
    PSYSTEM_BOOT_ENVIRONMENT_INFORMATION BootInfo =
        (PSYSTEM_BOOT_ENVIRONMENT_INFORMATION)Buffer;

    /* Report the full size we can supply */
    if (ReqSize)
        *ReqSize = sizeof(SYSTEM_BOOT_ENVIRONMENT_INFORMATION);

    /*
     * Accept any buffer large enough to hold at least through FirmwareType.
     * The trailing BootFlags field is Win8+, so callers compiled for an
     * older target pass a smaller structure; tolerate that instead of
     * failing (GetFirmwareType only needs FirmwareType).
     */
    if (Size < (FIELD_OFFSET(SYSTEM_BOOT_ENVIRONMENT_INFORMATION, FirmwareType) +
                sizeof(FIRMWARE_TYPE)))
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Zero only what the caller provided */
    RtlZeroMemory(BootInfo, Size);

    /*
     * The loader tells whether the system was started by UEFI firmware
     * (LOADER_PARAMETER_BLOCK, see ExpInitializeExecutive); otherwise the
     * machine booted through the legacy BIOS. This is the value that
     * GetFirmwareType() returns.
     */
    BootInfo->FirmwareType = (ExpBootedViaEfi ? FirmwareTypeUefi : FirmwareTypeBios);

    return STATUS_SUCCESS;
}

/* Query/Set Calls Table */
typedef
struct _QSSI_CALLS
{
    NTSTATUS (* Query) (PVOID,ULONG,PULONG);
    NTSTATUS (* Set) (PVOID,ULONG);
} QSSI_CALLS;

// QS    Query & Set
// QX    Query
// XS    Set
// XX    unknown behaviour
//
#define SI_QS(n) [n] = {QSI_USE(n),SSI_USE(n)}
#define SI_QX(n) [n] = {QSI_USE(n),NULL}
#define SI_XS(n) [n] = {NULL,SSI_USE(n)}
#define SI_XX(n) [n] = {NULL,NULL}

static
QSSI_CALLS
CallQS[] =
{
    SI_QX(SystemBasicInformation),
    SI_QX(SystemProcessorInformation),
    SI_QX(SystemPerformanceInformation),
    SI_QX(SystemTimeOfDayInformation),
    SI_QX(SystemPathInformation),
    SI_QX(SystemProcessInformation),
    SI_QX(SystemCallCountInformation),
    SI_QX(SystemDeviceInformation),
    SI_QX(SystemProcessorPerformanceInformation),
    SI_QS(SystemFlagsInformation),
    SI_QX(SystemCallTimeInformation), /* should be SI_XX */
    SI_QX(SystemModuleInformation),
    SI_QX(SystemLocksInformation),
    SI_QX(SystemStackTraceInformation), /* should be SI_XX */
    SI_QX(SystemPagedPoolInformation), /* should be SI_XX */
    SI_QX(SystemNonPagedPoolInformation), /* should be SI_XX */
    SI_QX(SystemHandleInformation),
    SI_QX(SystemObjectInformation),
    SI_QX(SystemPageFileInformation),
    SI_QX(SystemVdmInstemulInformation),
    SI_QX(SystemVdmBopInformation), /* it should be SI_XX */
    SI_QS(SystemFileCacheInformation),
    SI_QX(SystemPoolTagInformation),
    SI_QX(SystemInterruptInformation),
    SI_QS(SystemDpcBehaviorInformation),
    SI_QX(SystemFullMemoryInformation), /* it should be SI_XX */
    SI_XS(SystemLoadGdiDriverInformation),
    SI_XS(SystemUnloadGdiDriverInformation),
    SI_QS(SystemTimeAdjustmentInformation),
    SI_QX(SystemSummaryMemoryInformation), /* it should be SI_XX */
    SI_QX(SystemMirrorMemoryInformation), /* it should be SI_XX */
    SI_QX(SystemPerformanceTraceInformation), /* it should be SI_XX */
    SI_QX(SystemObsolete0),
    SI_QX(SystemExceptionInformation),
    SI_QX(SystemCrashDumpStateInformation),
    SI_QX(SystemKernelDebuggerInformation),
    SI_QX(SystemContextSwitchInformation),
    SI_QS(SystemRegistryQuotaInformation),
    SI_XS(SystemExtendServiceTableInformation),
    SI_XS(SystemPrioritySeperation),
    SI_QX(SystemVerifierAddDriverInformation), /* it should be SI_XX */
    SI_QX(SystemVerifierRemoveDriverInformation), /* it should be SI_XX */
    SI_QX(SystemProcessorIdleInformation), /* it should be SI_XX */
    SI_QX(SystemLegacyDriverInformation), /* it should be SI_XX */
    SI_QS(SystemCurrentTimeZoneInformation), /* it should be SI_QX */
    SI_QX(SystemLookasideInformation),
    SI_XS(SystemTimeSlipNotification),
    SI_XS(SystemSessionCreate),
    SI_XS(SystemSessionDetach),
    SI_QX(SystemSessionInformation), /* it should be SI_XX */
    SI_QX(SystemRangeStartInformation),
    SI_QS(SystemVerifierInformation),
    SI_XS(SystemVerifierThunkExtend),
    SI_QX(SystemSessionProcessInformation),
    SI_XS(SystemLoadGdiDriverInSystemSpace),
    SI_QX(SystemNumaProcessorMap),
    SI_QX(SystemPrefetcherInformation),
    SI_QX(SystemExtendedProcessInformation),
    SI_QX(SystemRecommendedSharedDataAlignment),
    SI_XX(SystemComPlusPackage),
    SI_QX(SystemNumaAvailableMemory),
    SI_XX(SystemProcessorPowerInformation), /* FIXME: not implemented */
    SI_QX(SystemEmulationBasicInformation),
    SI_QX(SystemEmulationProcessorInformation),
    SI_QX(SystemExtendedHandleInformation),
    SI_XX(SystemLostDelayedWriteInformation), /* FIXME: not implemented */
    SI_XX(SystemBigPoolInformation), /* FIXME: not implemented */
    SI_XX(SystemSessionPoolTagInformation), /* FIXME: not implemented */
    SI_XX(SystemSessionMappedViewInformation), /* FIXME: not implemented */
    SI_XX(SystemHotpatchInformation), /* FIXME: not implemented */
    SI_QX(SystemObjectSecurityMode),
    SI_XX(SystemWatchdogTimerHandler), /* FIXME: not implemented */
    SI_XX(SystemWatchdogTimerInformation), /* FIXME: not implemented */
    SI_QX(SystemLogicalProcessorInformation),
    SI_XX(SystemWow64SharedInformationObsolete), /* FIXME: not implemented */
    SI_XX(SystemRegisterFirmwareTableInformationHandler), /* FIXME: not implemented */
    SI_QX(SystemFirmwareTableInformation),

    // Vista and later
    SI_QX(SystemModuleInformationEx),
    SI_QS(SystemMemoryListInformation),
    SI_QX(SystemFileCacheInformationEx),
    SI_QX(SystemProcessorIdleCycleTimeInformation),
    SI_QX(SystemBootEnvironmentInformation),
    SI_XS(SystemDynamicTimeZoneInformation),
    SI_QX(SystemProcessorBrandString),
};

C_ASSERT(SystemBasicInformation == 0);
#define MIN_SYSTEM_INFO_CLASS (SystemBasicInformation)
#define MAX_SYSTEM_INFO_CLASS RTL_NUMBER_OF(CallQS)

/*
 * @implemented
 */
__kernel_entry
NTSTATUS
NTAPI
NtQuerySystemInformation(
    _In_ SYSTEM_INFORMATION_CLASS SystemInformationClass,
    _Out_writes_bytes_to_opt_(SystemInformationLength, *ReturnLength) PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength)
{
    NTSTATUS Status = STATUS_NOT_IMPLEMENTED;
    ULONG CapturedResultLength = 0;
    ULONG CallerReturnLength = 0;
    ULONG Alignment = TYPE_ALIGNMENT(ULONG);
    KPROCESSOR_MODE PreviousMode;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    _SEH2_TRY
    {
#if (NTDDI_VERSION >= NTDDI_VISTA)
        /*
         * Check whether the request is valid.
         */
        if (SystemInformationClass < MIN_SYSTEM_INFO_CLASS ||
            SystemInformationClass >= MAX_SYSTEM_INFO_CLASS)
        {
            _SEH2_YIELD(return STATUS_INVALID_INFO_CLASS);
        }
#endif

        if (PreviousMode != KernelMode)
        {
            /* SystemKernelDebuggerInformation needs only BOOLEAN alignment */
            if (SystemInformationClass == SystemKernelDebuggerInformation)
                Alignment = TYPE_ALIGNMENT(BOOLEAN);

            ProbeForWrite(SystemInformation, SystemInformationLength, Alignment);
            if (ReturnLength != NULL)
                ProbeForWriteUlong(ReturnLength);
        }

        if (ReturnLength)
        {
            /* What the caller had in it, for the refusal of the module and handle lists */
            CallerReturnLength = *ReturnLength;
            *ReturnLength = 0;
        }

#if (NTDDI_VERSION < NTDDI_VISTA)
        /*
         * Check whether the request is valid.
         */
        if (SystemInformationClass < MIN_SYSTEM_INFO_CLASS ||
            SystemInformationClass >= MAX_SYSTEM_INFO_CLASS)
        {
            _SEH2_YIELD(return STATUS_INVALID_INFO_CLASS);
        }
#endif

        if (CallQS[SystemInformationClass].Query != NULL)
        {
            /* Hand the request to a subhandler */
            Status = CallQS[SystemInformationClass].Query(SystemInformation,
                                                          SystemInformationLength,
                                                          &CapturedResultLength);

            /* Save the result length to the caller. The module lists and the handle lists refuse a caller below
               Medium integrity without touching the length the caller gave */
            if (ReturnLength)
            {
                if (Status == STATUS_ACCESS_DENIED &&
                    (SystemInformationClass == SystemModuleInformation ||
                     SystemInformationClass == SystemModuleInformationEx ||
                     SystemInformationClass == SystemHandleInformation ||
                     SystemInformationClass == SystemExtendedHandleInformation))
                {
                    *ReturnLength = CallerReturnLength;
                }
                else
                {
                    *ReturnLength = CapturedResultLength;
                }
            }
        }
    }
    _SEH2_EXCEPT(ExSystemExceptionFilter())
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

__kernel_entry
NTSTATUS
NTAPI
NtSetSystemInformation(
    _In_ SYSTEM_INFORMATION_CLASS SystemInformationClass,
    _In_reads_bytes_(SystemInformationLength) PVOID SystemInformation,
    _In_ ULONG SystemInformationLength)
{
    NTSTATUS Status = STATUS_INVALID_INFO_CLASS;
    KPROCESSOR_MODE PreviousMode;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    _SEH2_TRY
    {
        /*
         * If called from user mode, check possible unsafe arguments.
         */
        if (PreviousMode != KernelMode)
        {
            ProbeForRead(SystemInformation, SystemInformationLength, sizeof(ULONG));
        }

        /*
         * Check whether the request is valid.
         */
        if ((SystemInformationClass >= MIN_SYSTEM_INFO_CLASS) &&
            (SystemInformationClass < MAX_SYSTEM_INFO_CLASS))
        {
            if (CallQS[SystemInformationClass].Set != NULL)
            {
                /* Hand the request to a subhandler */
                Status = CallQS[SystemInformationClass].Set(SystemInformation,
                                                            SystemInformationLength);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

ULONG
NTAPI
NtGetCurrentProcessorNumber(VOID)
{
    /* Just use Ke */
    return KeGetCurrentProcessorNumber();
}

#undef ExGetPreviousMode
KPROCESSOR_MODE
NTAPI
ExGetPreviousMode(VOID)
{
    /* Just use Ke */
    return KeGetPreviousMode();
}

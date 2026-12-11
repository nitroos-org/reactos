/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver for KeApcLost: the APC state of a thread and the request state of every processor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include <kmt_test.h>
#include "KeApcLost.h"

#define NDEBUG
#include <debug.h>

static KMT_MESSAGE_HANDLER TestMessageHandler;

typedef struct _CPU_SAMPLE
{
    PKTHREAD Target;
    PKEAPCLOST_STATE State;
} CPU_SAMPLE, *PCPU_SAMPLE;

#ifdef _M_AMD64
#define LOCAL_APIC_VA 0xFFFFFFFFFFFE0000ULL
#else
#define LOCAL_APIC_VA 0xFFFE0000UL
#endif

static
ULONG
ApicRead(ULONG Mode, ULONG Offset)
{
    if (Mode == 2)
        return (ULONG)__readmsr(0x800 + (Offset >> 4));
    if (Mode == 1)
        return *(volatile ULONG *)(ULONG_PTR)(LOCAL_APIC_VA + Offset);
    return 0;
}

/* Runs on every processor at IPI_LEVEL */
static
ULONG_PTR
NTAPI
SampleCpu(
    _In_ ULONG_PTR Argument)
{
    PCPU_SAMPLE Sample = (PCPU_SAMPLE)Argument;
    PKPRCB Prcb = KeGetCurrentPrcb();
    ULONG64 ApicBase = __readmsr(0x1B);
    PKEAPCLOST_CPU Cpu;
    ULONG Mode;

    if (Prcb->Number >= KEAPCLOST_MAX_CPUS)
        return 0;
    Cpu = &Sample->State->Cpu[Prcb->Number];
    Mode = !(ApicBase & (1 << 11)) ? 0 : (ApicBase & (1 << 10)) ? 2 : 1;
    Cpu->Number = Prcb->Number;
    Cpu->RunsThread = (Prcb->CurrentThread == Sample->Target);
#ifdef _M_AMD64
    Cpu->IpiSummary = (ULONG)Prcb->RequestMailbox[0].RequestSummary;
#else
    Cpu->IpiSummary = (ULONG)Prcb->RequestSummary;
#endif
    Cpu->ApicMode = Mode;
    Cpu->Tpr = ApicRead(Mode, 0x80);
    Cpu->Isr0 = ApicRead(Mode, 0x100);
    Cpu->Isr1 = ApicRead(Mode, 0x110);
    Cpu->Isr7 = ApicRead(Mode, 0x170);
    Cpu->Irr0 = ApicRead(Mode, 0x200);
    Cpu->Irr1 = ApicRead(Mode, 0x210);
    Cpu->Irr7 = ApicRead(Mode, 0x270);
    return 0;
}

static
VOID
NTAPI
PokeKernelRoutine(
    _In_ PKAPC Apc,
    _Inout_ PKNORMAL_ROUTINE *NormalRoutine,
    _Inout_ PVOID *NormalContext,
    _Inout_ PVOID *SystemArgument1,
    _Inout_ PVOID *SystemArgument2)
{
    UNREFERENCED_PARAMETER(NormalRoutine);
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    ExFreePoolWithTag(Apc, 'lApK');
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    *DeviceName = L"KeApcLost";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;
    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);
    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(DriverObject);
}

static
NTSTATUS
TestMessageHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    PETHREAD Thread;
    PKTHREAD T;
    NTSTATUS Status;
    CPU_SAMPLE Sample;
    PKEAPCLOST_STATE State;
    PKAPC Apc;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(DeviceObject);

    if (!Buffer || InLength < sizeof(ULONG))
    {
        *OutLength = 0;
        return STATUS_INVALID_PARAMETER;
    }
    Status = PsLookupThreadByThreadId(ULongToHandle(*(PULONG)Buffer), &Thread);
    if (!NT_SUCCESS(Status))
    {
        *OutLength = 0;
        return Status;
    }
    T = &Thread->Tcb;

    switch (ControlCode)
    {
        case IOCTL_KEAPCLOST_STATE:
            if (*OutLength < sizeof(KEAPCLOST_STATE))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                *OutLength = 0;
                break;
            }
            State = Buffer;
            RtlZeroMemory(State, sizeof(*State));
            State->Found = 1;
            State->State = T->State;
            State->NextProcessor = T->NextProcessor;
            State->KernelApcPending = T->ApcState.KernelApcPending;
            State->UserApcPending = T->ApcState.UserApcPending;
            State->KernelApcInProgress = T->ApcState.KernelApcInProgress;
            State->KernelListEmpty = IsListEmpty(&T->ApcState.ApcListHead[KernelMode]);
            State->UserListEmpty = IsListEmpty(&T->ApcState.ApcListHead[UserMode]);
            State->KernelApcDisable = T->KernelApcDisable;
            State->SpecialApcDisable = T->SpecialApcDisable;
            State->WaitIrql = T->WaitIrql;
            State->ContextSwitches = T->ContextSwitches;
            State->ApcQueueable = T->ApcQueueable;
            State->Cpus = KeNumberProcessors;
            Sample.Target = T;
            Sample.State = State;
            KeIpiGenericCall(SampleCpu, (ULONG_PTR)&Sample);
            *OutLength = sizeof(*State);
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_KEAPCLOST_POKE:
            *OutLength = 0;
            Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Apc), 'lApK');
            if (!Apc)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            KeInitializeApc(Apc, T, OriginalApcEnvironment, PokeKernelRoutine, NULL, NULL, KernelMode, NULL);
            if (!KeInsertQueueApc(Apc, NULL, NULL, 0))
            {
                ExFreePoolWithTag(Apc, 'lApK');
                Status = STATUS_UNSUCCESSFUL;
            }
            else
                Status = STATUS_SUCCESS;
            break;

        default:
            *OutLength = 0;
            Status = STATUS_NOT_SUPPORTED;
            break;
    }
    ObDereferenceObject(Thread);
    return Status;
}

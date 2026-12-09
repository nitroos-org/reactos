/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver that calls back into user mode from the thread notify routine
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * For the threads of one process (the test's child, which has a callback table of its own):
 * - a thread of the process creates a thread: KeUserModeCallback in the creating thread, which is not exiting;
 * - a thread of the process exits: KeUserModeCallback in the exiting thread, from inside its exit.
 * The status and the answer of each call are kept for the user-mode part.
 */

#include <kmt_test.h>
#include "PsExitCallback.h"

#define NDEBUG
#include <debug.h>

static KMT_MESSAGE_HANDLER TestMessageHandler;
static BOOLEAN NotifyRegistered;
static volatile LONG Armed;
static HANDLE TargetProcessId;
static HANDLE SkipThreadId;
static volatile LONG CreateSlots;
static volatile LONG ExitSlots;
static PSEXITCB_RESULTS Results;

static
VOID
CallBack(
    _Out_ PPSEXITCB_CALL Call)
{
    NTSTATUS Status;
    ULONG Argument, Answer = 0;
    PVOID Output = NULL;
    ULONG OutputLength = 0;

    Call->ThreadId = HandleToULong(PsGetCurrentThreadId());
    Argument = Call->ThreadId;
    Call->Argument = Argument;

    if (ExGetPreviousMode() != UserMode ||
        KeGetCurrentIrql() != PASSIVE_LEVEL ||
        KeAreAllApcsDisabled() ||
        !PsGetCurrentThreadWin32Thread())
    {
        /* not a context to call back from (a callback needs the large kernel stack of a GUI thread): say so */
        Call->Status = STATUS_INVALID_DEVICE_STATE;
        return;
    }

    Status = KeUserModeCallback(PSEXITCB_INDEX, &Argument, sizeof(Argument), &Output, &OutputLength);
    if (NT_SUCCESS(Status) && Output && OutputLength >= sizeof(ULONG))
    {
        _SEH2_TRY
        {
            ProbeForRead(Output, sizeof(ULONG), 1);
            Answer = *(volatile ULONG *)Output;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Answer = 0;
        }
        _SEH2_END;
    }
    Call->Answer = Answer;
    Call->Status = Status;
}

static
VOID
NTAPI
ThreadNotify(
    _In_ HANDLE ProcessId,
    _In_ HANDLE ThreadId,
    _In_ BOOLEAN Create)
{
    LONG Slot;

    if (!Armed || ProcessId != TargetProcessId || PsGetCurrentProcessId() != TargetProcessId)
        return;

    if (Create)
    {
        /* in the creating thread, a thread of the same process */
        Slot = InterlockedIncrement(&CreateSlots) - 1;
        if (Slot >= PSEXITCB_MAX_CALLS)
            return;
        CallBack(&Results.Create[Slot]);
        InterlockedIncrement((PLONG)&Results.CreateCalls);
    }
    else
    {
        /* in the exiting thread */
        if (ThreadId == SkipThreadId || ThreadId != PsGetCurrentThreadId())
            return;
        Slot = InterlockedIncrement(&ExitSlots) - 1;
        if (Slot >= PSEXITCB_MAX_CALLS)
            return;
        CallBack(&Results.Exit[Slot]);
        InterlockedIncrement((PLONG)&Results.ExitCalls);
    }
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    NTSTATUS Status;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    *DeviceName = L"PsExitCallback";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;

    Status = PsSetCreateThreadNotifyRoutine(ThreadNotify);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return Status;
    NotifyRegistered = TRUE;

    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);

    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    InterlockedExchange(&Armed, 0);
    if (NotifyRegistered)
        PsRemoveCreateThreadNotifyRoutine(ThreadNotify);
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
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (ControlCode)
    {
        case IOCTL_PSEXITCB_ARM:
        {
            PPSEXITCB_ARM Arm = Buffer;

            *OutLength = 0;
            if (!Buffer || InLength < sizeof(*Arm))
                return STATUS_INVALID_PARAMETER;
            InterlockedExchange(&Armed, 0);
            RtlZeroMemory(&Results, sizeof(Results));
            CreateSlots = 0;
            ExitSlots = 0;
            TargetProcessId = ULongToHandle(Arm->ProcessId);
            SkipThreadId = ULongToHandle(Arm->SkipThreadId);
            InterlockedExchange(&Armed, 1);
            return STATUS_SUCCESS;
        }
        case IOCTL_PSEXITCB_RESULT:
        {
            InterlockedExchange(&Armed, 0);
            if (!Buffer || *OutLength < sizeof(Results))
            {
                *OutLength = 0;
                return STATUS_INVALID_PARAMETER;
            }
            RtlCopyMemory(Buffer, &Results, sizeof(Results));
            *OutLength = sizeof(Results);
            return STATUS_SUCCESS;
        }
        default:
            *OutLength = 0;
            return STATUS_NOT_SUPPORTED;
    }
}

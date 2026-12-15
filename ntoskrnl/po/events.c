/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/po/events.c
 * PURPOSE:         Power Manager
 * PROGRAMMERS:     Hervé Poussineau (hpoussin@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

typedef struct _SYS_BUTTON_CONTEXT
{
    PDEVICE_OBJECT DeviceObject;
    PIO_WORKITEM WorkItem;
    KEVENT Event;
    IO_STATUS_BLOCK IoStatusBlock;
    ULONG SysButton;
} SYS_BUTTON_CONTEXT, *PSYS_BUTTON_CONTEXT;

static VOID
NTAPI
PopGetSysButton(
    IN PDEVICE_OBJECT DeviceObject,
    IN PVOID Context);

PKWIN32_POWEREVENT_CALLOUT PopEventCallout;
extern PCALLBACK_OBJECT SetSystemTimeCallback;

/*
 * The power button. A press queues the worker, unless the worker is handling one already (PopPowerButtonBusy). The
 * worker asks Winlogon to shut down (PopPowerButtonCallout); when nobody can take the request it shuts down directly.
 * When win32k posted the request but Winlogon has not taken it (begun its logoff or shutdown) PO_POWER_BUTTON_WATCHDOG
 * later, and the kernel shutdown has not started, the watchdog shuts down directly: a hung or missing receiver must
 * not leave the button without effect. Once Winlogon took the request the kernel does nothing more: what comes of it
 * (a program that stops the shutdown, or one that never answers) is what comes of Start > Shut down, and a later press
 * asks again. The time leaves several times the end-of-session limits (5 s for a hung application, 20 s to end one,
 * 5 s to stop a service) that the normal shutdown waits through.
 */
#define PO_POWER_BUTTON_WATCHDOG (-120LL * 10000000LL)

static volatile LONG PopPowerButtonBusy;
static BOOLEAN PopPowerButtonWatchdogReady;
static WORK_QUEUE_ITEM PopPowerButtonWorkItem;
static WORK_QUEUE_ITEM PopPowerButtonWatchdogWorkItem;
static KTIMER PopPowerButtonTimer;
static KDPC PopPowerButtonDpc;

/* FUNCTIONS *****************************************************************/

VOID
NTAPI
PoNotifySystemTimeSet(VOID)
{
    KIRQL OldIrql;

    /* Check if Win32k registered a notification callback */
    if (PopEventCallout)
    {
        /* Raise to dispatch */
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);

        /* Notify the callback */
        ExNotifyCallback(SetSystemTimeCallback, NULL, NULL);

        /* Lower IRQL back */
        KeLowerIrql(OldIrql);

        /*
         * Let Win32k broadcast WM_TIMECHANGE to the windows. The callout
         * runs at passive level in the context of the thread that set the time.
         * Win32k can be a session image, which is only mapped in a session that
         * loaded it: a system thread (the time zone work item) or a process
         * without a session must not call into it. The clock then follows
         * within a minute as before. Each session broadcasts to its own windows.
         */
        if ((OldIrql == PASSIVE_LEVEL) &&
            (!MmIsWin32kASessionImage() || MmIsWin32kLoadedInCurrentSession()))
        {
            WIN32_POWEREVENT_PARAMETERS Parameters;

            Parameters.EventNumber = PsW32SystemTime;
            Parameters.Code = 0;
            PopEventCallout(&Parameters);
        }
    }
}

/* The watchdog: the request was posted to Winlogon and the system has not begun to shut down */
static
VOID
NTAPI
PopPowerButtonWatchdogWorker(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    if (PopAction.Shutdown)
        return;

    /* Winlogon took it: what came of it is Winlogon's (a program may have stopped the shutdown) */
    if (NT_SUCCESS(PopPowerButtonCallout(PS_W32_EVENT_CODE_NITRO_POWER_BUTTON_TAKEN)))
    {
        DPRINT1("Power button: Winlogon took the request and did not shut down\n");
        return;
    }

    DPRINT1("Power button: Winlogon did not take the request, shutting down now\n");
    ZwShutdownSystem(ShutdownNoReboot);
}

static
VOID
NTAPI
PopPowerButtonDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    ExQueueWorkItem(&PopPowerButtonWatchdogWorkItem, DelayedWorkQueue);
}

/* The power button was pressed: shut down as Start > Shut down does, or directly when nobody can */
static
VOID
NTAPI
PopPowerButtonWorker(
    _In_ PVOID Context)
{
    LARGE_INTEGER DueTime;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    /* A shutdown is already running */
    if (PopAction.Shutdown)
        return;

    Status = PopPowerButtonCallout(PS_W32_EVENT_CODE_NITRO_POWER_BUTTON);
    if (!NT_SUCCESS(Status))
    {
        /* Nobody in user mode can shut down (setup, text mode, before Winlogon): do it here, once */
        DPRINT1("Power button: no Winlogon to ask, shutting down now\n");
        ZwShutdownSystem(ShutdownNoReboot);
        return;
    }

    if (Status == STATUS_SUCCESS)
    {
        /* A new request: the watchdog counts from now */
        DPRINT1("Power button: Winlogon was asked to shut down\n");
        if (!PopPowerButtonWatchdogReady)
        {
            ExInitializeWorkItem(&PopPowerButtonWatchdogWorkItem, PopPowerButtonWatchdogWorker, NULL);
            KeInitializeDpc(&PopPowerButtonDpc, PopPowerButtonDpcRoutine, NULL);
            KeInitializeTimer(&PopPowerButtonTimer);
            PopPowerButtonWatchdogReady = TRUE;
        }
        DueTime.QuadPart = PO_POWER_BUTTON_WATCHDOG;
        KeSetTimer(&PopPowerButtonTimer, DueTime, &PopPowerButtonDpc);
    }
    else
    {
        DPRINT1("Power button: a shutdown of Winlogon is in hand already\n");
    }

    /* A later press is handled again */
    InterlockedExchange(&PopPowerButtonBusy, 0);
}

static NTSTATUS
NTAPI
PopGetSysButtonCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    PSYS_BUTTON_CONTEXT SysButtonContext = Context;
    ULONG SysButton;

    /* The DeviceObject can be NULL, so use the one we stored */
    DeviceObject = SysButtonContext->DeviceObject;

    /* FIXME: What do do with the sys button event? */
    SysButton = *(PULONG)Irp->AssociatedIrp.SystemBuffer;
    {
        DPRINT1("A device reported the event 0x%x (", SysButton);
        if (SysButton & SYS_BUTTON_POWER) DbgPrint(" POWER");
        if (SysButton & SYS_BUTTON_SLEEP) DbgPrint(" SLEEP");
        if (SysButton & SYS_BUTTON_LID) DbgPrint(" LID");
        if (SysButton == 0) DbgPrint(" WAKE");
        DbgPrint(" )\n");

        /*
         * The power button starts the shutdown of the system (no power policy setting is read: that is its default
         * action). Not from this completion routine: a worker thread asks user mode to do it, one press at a time.
         */
        if ((SysButton & SYS_BUTTON_POWER) &&
            (InterlockedCompareExchange(&PopPowerButtonBusy, 1, 0) == 0))
        {
            ExInitializeWorkItem(&PopPowerButtonWorkItem, PopPowerButtonWorker, NULL);
            ExQueueWorkItem(&PopPowerButtonWorkItem, DelayedWorkQueue);
        }
    }

    /* Allocate a new workitem to send the next IOCTL_GET_SYS_BUTTON_EVENT */
    SysButtonContext->WorkItem = IoAllocateWorkItem(DeviceObject);
    if (!SysButtonContext->WorkItem)
    {
        DPRINT("IoAllocateWorkItem() failed\n");
        ExFreePoolWithTag(SysButtonContext, 'IWOP');
        return STATUS_SUCCESS;
    }
    IoQueueWorkItem(SysButtonContext->WorkItem,
                    PopGetSysButton,
                    DelayedWorkQueue,
                    SysButtonContext);

    return STATUS_SUCCESS /* STATUS_CONTINUE_COMPLETION */;
}

static VOID
NTAPI
PopGetSysButton(
    IN PDEVICE_OBJECT DeviceObject,
    IN PVOID Context)
{
    PSYS_BUTTON_CONTEXT SysButtonContext = Context;
    PIO_WORKITEM CurrentWorkItem = SysButtonContext->WorkItem;
    PIRP Irp;

    /* Get button pressed (IOCTL_GET_SYS_BUTTON_EVENT) */
    KeInitializeEvent(&SysButtonContext->Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_GET_SYS_BUTTON_EVENT,
                                        DeviceObject,
                                        NULL,
                                        0,
                                        &SysButtonContext->SysButton,
                                        sizeof(SysButtonContext->SysButton),
                                        FALSE,
                                        &SysButtonContext->Event,
                                        &SysButtonContext->IoStatusBlock);
    if (Irp)
    {
        IoSetCompletionRoutine(Irp,
                               PopGetSysButtonCompletion,
                               SysButtonContext,
                               TRUE,
                               FALSE,
                               FALSE);
        IoCallDriver(DeviceObject, Irp);
    }
    else
    {
        DPRINT1("IoBuildDeviceIoControlRequest() failed\n");
        ExFreePoolWithTag(SysButtonContext, 'IWOP');
    }

    IoFreeWorkItem(CurrentWorkItem);
}

NTSTATUS
NTAPI
PopAddRemoveSysCapsCallback(IN PVOID NotificationStructure,
                            IN PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Notification;
    PSYS_BUTTON_CONTEXT SysButtonContext;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE FileHandle;
    PDEVICE_OBJECT DeviceObject;
    PFILE_OBJECT FileObject;
    PIRP Irp;
    IO_STATUS_BLOCK IoStatusBlock;
    KEVENT Event;
    BOOLEAN Arrival;
    ULONG Caps;
    NTSTATUS Status;
    POP_POLICY_DEVICE_TYPE DeviceType = (POP_POLICY_DEVICE_TYPE)(ULONG_PTR)Context;

    DPRINT("PopAddRemoveSysCapsCallback(%p %p)\n",
        NotificationStructure, Context);

    Notification = (PDEVICE_INTERFACE_CHANGE_NOTIFICATION)NotificationStructure;
    if (Notification->Version != 1)
        return STATUS_REVISION_MISMATCH;
    if (Notification->Size != sizeof(DEVICE_INTERFACE_CHANGE_NOTIFICATION))
        return STATUS_INVALID_PARAMETER;
    if (RtlCompareMemory(&Notification->Event, &GUID_DEVICE_INTERFACE_ARRIVAL, sizeof(GUID)) == sizeof(GUID))
        Arrival = TRUE;
    else if (RtlCompareMemory(&Notification->Event, &GUID_DEVICE_INTERFACE_REMOVAL, sizeof(GUID)) == sizeof(GUID))
        Arrival = FALSE;
    else
        return STATUS_INVALID_PARAMETER;

    if (Arrival && DeviceType == PolicyDeviceBattery)
    {
        PopCapabilities.SystemBatteriesPresent = TRUE;
        return STATUS_SUCCESS;
    }

    if (Arrival)
    {
        DPRINT("Arrival of %wZ\n", Notification->SymbolicLinkName);

        /* Open the device */
        InitializeObjectAttributes(&ObjectAttributes,
                                   Notification->SymbolicLinkName,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   NULL);
        Status = ZwOpenFile(&FileHandle,
                            FILE_READ_DATA,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            0);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ZwOpenFile() failed with status 0x%08lx\n", Status);
            return Status;
        }
        Status = ObReferenceObjectByHandle(FileHandle,
                                           FILE_READ_DATA,
                                           IoFileObjectType,
                                           KernelMode,
                                           (PVOID*)&FileObject,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ObReferenceObjectByHandle() failed with status 0x%08lx\n", Status);
            ZwClose(FileHandle);
            return Status;
        }
        DeviceObject = IoGetRelatedDeviceObject(FileObject);
        ObDereferenceObject(FileObject);

        /* Get capabilities (IOCTL_GET_SYS_BUTTON_CAPS) */
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildDeviceIoControlRequest(IOCTL_GET_SYS_BUTTON_CAPS,
                                            DeviceObject,
                                            NULL,
                                            0,
                                            &Caps,
                                            sizeof(Caps),
                                            FALSE,
                                            &Event,
                                            &IoStatusBlock);
        if (!Irp)
        {
            DPRINT1("IoBuildDeviceIoControlRequest() failed\n");
            ZwClose(FileHandle);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Status = IoCallDriver(DeviceObject, Irp);
        if (Status == STATUS_PENDING)
        {
            DPRINT("IOCTL_GET_SYS_BUTTON_CAPS pending\n");
            KeWaitForSingleObject(&Event, Suspended, KernelMode, FALSE, NULL);
            Status = IoStatusBlock.Status;
        }
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Sending IOCTL_GET_SYS_BUTTON_CAPS failed with status 0x%08x\n", Status);
            ZwClose(FileHandle);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        DPRINT("Device capabilities: 0x%x\n", Caps);
        if (Caps & SYS_BUTTON_POWER)
        {
            DPRINT("POWER button present\n");
            PopCapabilities.PowerButtonPresent = TRUE;
        }

        if (Caps & SYS_BUTTON_SLEEP)
        {
            DPRINT("SLEEP button present\n");
            PopCapabilities.SleepButtonPresent = TRUE;
        }

        if (Caps & SYS_BUTTON_LID)
        {
            DPRINT("LID present\n");
            PopCapabilities.LidPresent = TRUE;
        }

        SysButtonContext = ExAllocatePoolWithTag(NonPagedPool,
                                                 sizeof(SYS_BUTTON_CONTEXT),
                                                 'IWOP');
        if (!SysButtonContext)
        {
            DPRINT1("ExAllocatePoolWithTag() failed\n");
            ZwClose(FileHandle);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        /* Queue a work item to get sys button event */
        SysButtonContext->WorkItem = IoAllocateWorkItem(DeviceObject);
        SysButtonContext->DeviceObject = DeviceObject;
        if (!SysButtonContext->WorkItem)
        {
            DPRINT1("IoAllocateWorkItem() failed\n");
            ZwClose(FileHandle);
            ExFreePoolWithTag(SysButtonContext, 'IWOP');
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        IoQueueWorkItem(SysButtonContext->WorkItem,
                        PopGetSysButton,
                        DelayedWorkQueue,
                        SysButtonContext);

        ZwClose(FileHandle);
        return STATUS_SUCCESS;
    }
    else
    {
        DPRINT1("Removal of a power capable device not implemented\n");
        return STATUS_NOT_IMPLEMENTED;
    }
}

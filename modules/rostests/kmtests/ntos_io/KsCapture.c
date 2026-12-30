/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Defensive contract tests for the KS user-buffer capture paths
 *              (T54: methods.c / property.c / event.c).
 *
 * These are DEFENSIVE contract tests, not exploits. They verify that the KS
 * property/method/event dispatch helpers reject hostile (unmapped) user
 * buffers cleanly - returning an NTSTATUS error instead of bugchecking - and
 * that well-formed calls still dispatch. Before the T54 fix, the unmapped-
 * buffer method/property cases dereference user memory with no probe/SEH and
 * bugcheck the machine (fail-before); after the fix they return an error
 * (pass-after).
 */

#include <kmt_test.h>
#include <ks.h>
#include <ndk/obfuncs.h>
#include <ndk/obtypes.h>

/* An address inside the NULL-dereference guard region of the caller process:
 * always within user range (so ProbeForRead's range check passes) but never
 * mapped (so the subsequent capture copy faults). */
#define BAD_USER_PTR  ((PVOID)(ULONG_PTR)0x1000)

static const GUID TestSetGuid =
    {0x11223344, 0x5566, 0x7788, {0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00}};

static BOOLEAN TestMethodCalled;

static
NTSTATUS
NTAPI
TestMethodHandler(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Data);
    TestMethodCalled = TRUE;
    return STATUS_SUCCESS;
}

static const KSMETHOD_ITEM TestMethodItems[] =
{
    { 0, { TestMethodHandler }, sizeof(KSMETHOD), 0, NULL, 0 }
};

static const KSMETHOD_SET TestMethodSet[] =
{
    { &TestSetGuid, 1, TestMethodItems, 0, NULL }
};

static const KSEVENT_ITEM TestEventItems[] =
{
    { 0, 0, 0, NULL, NULL, NULL }
};

static KSEVENT_SET TestEventSet[] =
{
    { &TestSetGuid, 1, TestEventItems }
};

/* An event whose data has one more member after KSEVENTDATA */
typedef struct
{
    KSEVENTDATA EventData;
    ULONGLONG Position;
} TEST_EVENT_DATA;

static LIST_ENTRY TestEventList;
static KSPIN_LOCK TestEventLock;
static ULONGLONG TestEventPosition;

static
NTSTATUS
NTAPI
TestAddEventHandler(
    _In_ PIRP Irp,
    _In_ PKSEVENTDATA EventData,
    _In_ PKSEVENT_ENTRY EventEntry)
{
    UNREFERENCED_PARAMETER(Irp);
    TestEventPosition = ((TEST_EVENT_DATA*)EventData)->Position;
    ExInterlockedInsertTailList(&TestEventList, &EventEntry->ListEntry, &TestEventLock);
    return STATUS_SUCCESS;
}

static const KSEVENT_ITEM TestPositionItems[] =
{
    { 0, sizeof(TEST_EVENT_DATA), 0, TestAddEventHandler, NULL, NULL }
};

static KSEVENT_SET TestPositionSet[] =
{
    { &TestSetGuid, 1, TestPositionItems }
};

static
PIRP
BuildKsIrp(
    _In_ ULONG IoControlCode,
    _In_ KPROCESSOR_MODE Mode,
    _In_opt_ PVOID Type3Input,
    _In_ ULONG InputLength,
    _In_opt_ PVOID UserBuffer,
    _In_ ULONG OutputLength)
{
    PIRP Irp;
    PIO_STACK_LOCATION IoStack;

    Irp = IoAllocateIrp(1, FALSE);
    if (Irp == NULL)
        return NULL;

    IoSetNextIrpStackLocation(Irp);
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    IoStack->MinorFunction = 0;
    IoStack->FileObject = NULL;
    IoStack->Parameters.DeviceIoControl.IoControlCode = IoControlCode;
    IoStack->Parameters.DeviceIoControl.InputBufferLength = InputLength;
    IoStack->Parameters.DeviceIoControl.OutputBufferLength = OutputLength;
    IoStack->Parameters.DeviceIoControl.Type3InputBuffer = Type3Input;

    Irp->UserBuffer = UserBuffer;
    Irp->RequestorMode = Mode;
    Irp->AssociatedIrp.SystemBuffer = NULL;
    Irp->Flags = 0;
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    Irp->IoStatus.Information = 0;
    return Irp;
}

/* Sends one enable request of a program for the position event */
static
NTSTATUS
EnablePositionEvent(
    _In_ PFILE_OBJECT FileObject,
    _In_ KSEVENT *UserEvent,
    _In_ TEST_EVENT_DATA *UserData)
{
    NTSTATUS Status;
    PIRP Irp;

    Irp = BuildKsIrp(IOCTL_KS_ENABLE_EVENT, UserMode, UserEvent, sizeof(KSEVENT), UserData, sizeof(*UserData));
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    IoGetCurrentIrpStackLocation(Irp)->FileObject = FileObject;
    Status = KsEnableEvent(Irp, 1, TestPositionSet, NULL, KSEVENTS_NONE, NULL);
    IoFreeIrp(Irp);
    return Status;
}

static
NTSTATUS
DisablePositionEvent(
    _In_ PFILE_OBJECT FileObject,
    _In_ PVOID UserData)
{
    NTSTATUS Status;
    PIRP Irp;

    Irp = BuildKsIrp(IOCTL_KS_DISABLE_EVENT, UserMode, UserData, sizeof(KSEVENTDATA), NULL, 0);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    IoGetCurrentIrpStackLocation(Irp)->FileObject = FileObject;
    Status = KsDisableEvent(Irp, &TestEventList, KSEVENTS_SPINLOCK, &TestEventLock);
    IoFreeIrp(Irp);
    return Status;
}

/* The life of an event which a program has enabled. The file objects are only compared */
static
VOID
TestUserEvents(VOID)
{
    struct
    {
        KSEVENT Event;
        TEST_EVENT_DATA Data[2];
        GUID Sets[1];
    } *User = NULL;
    PFILE_OBJECT First = (PFILE_OBJECT)&TestEventLock, Second = (PFILE_OBJECT)&TestEventList;
    HANDLE EventHandle = NULL, SemaphoreHandle = NULL;
    PKSEVENT_ENTRY Entry;
    PKEVENT Event = NULL;
    PKSEMAPHORE Semaphore;
    SIZE_T Size = PAGE_SIZE;
    LONG References;
    NTSTATUS Status;
    PIRP Irp;

    InitializeListHead(&TestEventList);
    KeInitializeSpinLock(&TestEventLock);

    Status = ZwAllocateVirtualMemory(ZwCurrentProcess(), (PVOID*)&User, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    if (skip(NT_SUCCESS(Status), "No user memory: 0x%08lx\n", Status))
        return;
    Status = ZwCreateEvent(&EventHandle, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = ObReferenceObjectByHandle(EventHandle, EVENT_ALL_ACCESS, *ExEventObjectType, UserMode, (PVOID*)&Event, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No event\n"))
        goto Cleanup;
    References = OBJECT_TO_OBJECT_HEADER(Event)->PointerCount;

    User->Event.Set = TestSetGuid;
    User->Event.Id = 0;
    User->Event.Flags = KSEVENT_TYPE_ENABLE;
    User->Data[0].EventData.NotificationType = KSEVENTF_EVENT_HANDLE;
    User->Data[0].EventData.EventHandle.Event = EventHandle;
    User->Data[0].Position = 0x123456789ULL;
    User->Data[1] = User->Data[0];
    User->Data[1].Position = 0x987654321ULL;

    /* the handler gets the data after KSEVENTDATA */
    Status = EnablePositionEvent(First, &User->Event, &User->Data[0]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(TestEventPosition == 0x123456789ULL, "Position 0x%I64x\n", TestEventPosition);
    Status = EnablePositionEvent(First, &User->Event, &User->Data[1]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(TestEventPosition == 0x987654321ULL, "Position 0x%I64x\n", TestEventPosition);
    Status = EnablePositionEvent(Second, &User->Event, &User->Data[0]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_long(OBJECT_TO_OBJECT_HEADER(Event)->PointerCount, References + 3);

    if (!skip(!IsListEmpty(&TestEventList), "No event in the list\n"))
    {
        /* the event is signaled */
        Entry = CONTAINING_RECORD(TestEventList.Flink, KSEVENT_ENTRY, ListEntry);
        ok_eq_long(KeReadStateEvent(Event), 0);
        Status = KsGenerateEvent(Entry);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_long(KeReadStateEvent(Event), 1);
    }

    /* disable finds the event by the address of its data, once */
    Status = DisablePositionEvent(First, &User->Data[1]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_long(OBJECT_TO_OBJECT_HEADER(Event)->PointerCount, References + 2);
    Status = DisablePositionEvent(First, &User->Data[1]);
    ok_eq_hex(Status, STATUS_UNSUCCESSFUL);

    /* the events of one file object are freed, the other one keeps its event */
    KsFreeEventList(First, &TestEventList, KSEVENTS_SPINLOCK, &TestEventLock);
    ok_eq_long(OBJECT_TO_OBJECT_HEADER(Event)->PointerCount, References + 1);
    ok(!IsListEmpty(&TestEventList), "The event of the second file object is gone\n");
    KsFreeEventList(Second, &TestEventList, KSEVENTS_SPINLOCK, &TestEventLock);
    ok_eq_long(OBJECT_TO_OBJECT_HEADER(Event)->PointerCount, References);
    ok(IsListEmpty(&TestEventList), "The list is not empty\n");

    /* a semaphore is released by a positive count, and not above its limit */
    Status = ObCreateObject(KernelMode, *ExSemaphoreObjectType, NULL, KernelMode, NULL, sizeof(KSEMAPHORE), 0, 0, (PVOID*)&Semaphore);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No semaphore\n"))
        goto Cleanup;
    KeInitializeSemaphore(Semaphore, 1, 1);
    Status = ObInsertObject(Semaphore, NULL, SEMAPHORE_ALL_ACCESS, 0, NULL, &SemaphoreHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    User->Data[0].EventData.NotificationType = KSEVENTF_SEMAPHORE_HANDLE;
    User->Data[0].EventData.SemaphoreHandle.Semaphore = SemaphoreHandle;
    User->Data[0].EventData.SemaphoreHandle.Adjustment = 0;
    Status = EnablePositionEvent(First, &User->Event, &User->Data[0]);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
    User->Data[0].EventData.SemaphoreHandle.Adjustment = -1;
    Status = EnablePositionEvent(First, &User->Event, &User->Data[0]);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
    ok(IsListEmpty(&TestEventList), "The list is not empty\n");
    User->Data[0].EventData.SemaphoreHandle.Adjustment = 1;
    Status = EnablePositionEvent(First, &User->Event, &User->Data[0]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!skip(!IsListEmpty(&TestEventList), "No event in the list\n"))
    {
        Entry = CONTAINING_RECORD(TestEventList.Flink, KSEVENT_ENTRY, ListEntry);
        Status = KsGenerateEvent(Entry);
        ok_eq_hex(Status, STATUS_SEMAPHORE_LIMIT_EXCEEDED);
        KsFreeEventList(First, &TestEventList, KSEVENTS_SPINLOCK, &TestEventLock);
    }

    /* the list of the event sets */
    RtlZeroMemory(&User->Event, sizeof(User->Event));
    User->Event.Flags = KSEVENT_TYPE_SETSUPPORT;
    Irp = BuildKsIrp(IOCTL_KS_ENABLE_EVENT, UserMode, &User->Event, sizeof(KSEVENT), User->Sets, sizeof(User->Sets));
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsEnableEvent(Irp, 1, TestPositionSet, NULL, KSEVENTS_NONE, NULL);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok_eq_ulongptr(Irp->IoStatus.Information, sizeof(GUID));
        ok(RtlCompareMemory(&User->Sets[0], &TestSetGuid, sizeof(GUID)) == sizeof(GUID), "Wrong event set\n");

        Irp->UserBuffer = BAD_USER_PTR;
        Status = KsEnableEvent(Irp, 1, TestPositionSet, NULL, KSEVENTS_NONE, NULL);
        ok_eq_hex(Status, STATUS_ACCESS_VIOLATION);
        IoFreeIrp(Irp);
    }

Cleanup:
    if (Event)
        ObDereferenceObject(Event);
    if (SemaphoreHandle)
        ZwClose(SemaphoreHandle);
    if (EventHandle)
        ZwClose(EventHandle);
    Size = 0;
    ZwFreeVirtualMemory(ZwCurrentProcess(), (PVOID*)&User, &Size, MEM_RELEASE);
}

START_TEST(KsCapture)
{
    PIRP Irp;
    NTSTATUS Status;
    KSMETHOD Method;
    KSEVENT Event;
    KSEVENTDATA EventData;
    LIST_ENTRY EventList;
    KSPIN_LOCK EventLock;

    ok_irql(PASSIVE_LEVEL);

    /* -----------------------------------------------------------------
     * T1: KsMethodHandler, user mode, UNMAPPED Type3 input buffer.
     * Pre-fix: no probe/capture -> dereferences user memory -> bugcheck.
     * Post-fix: probe + SEH capture -> clean error return.
     * --------------------------------------------------------------- */
    Irp = BuildKsIrp(IOCTL_KS_METHOD, UserMode, BAD_USER_PTR, sizeof(KSMETHOD), NULL, 0);
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsMethodHandler(Irp, 1, TestMethodSet);
        trace("T1 method/unmapped: Status=0x%08lx\n", Status);
        ok(!NT_SUCCESS(Status), "T1: expected failure for unmapped method buffer, got 0x%08lx\n", Status);
        ok(Status == STATUS_ACCESS_VIOLATION, "T1: expected STATUS_ACCESS_VIOLATION, got 0x%08lx\n", Status);
        IoFreeIrp(Irp);
    }

    /* -----------------------------------------------------------------
     * T2: KsPropertyHandler, user mode, UNMAPPED Type3 input buffer.
     * Pre-fix: ProbeForRead/RtlCopyMemory not under SEH -> bugcheck.
     * Post-fix: probe + SEH capture -> clean error return.
     * --------------------------------------------------------------- */
    Irp = BuildKsIrp(IOCTL_KS_PROPERTY, UserMode, BAD_USER_PTR, sizeof(KSPROPERTY), NULL, 0);
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsPropertyHandler(Irp, 1, NULL);
        trace("T2 property/unmapped: Status=0x%08lx\n", Status);
        ok(!NT_SUCCESS(Status), "T2: expected failure for unmapped property buffer, got 0x%08lx\n", Status);
        ok(Status == STATUS_ACCESS_VIOLATION, "T2: expected STATUS_ACCESS_VIOLATION, got 0x%08lx\n", Status);
        IoFreeIrp(Irp);
    }

    /* -----------------------------------------------------------------
     * T3: KsMethodHandler, kernel mode, VALID matching method.
     * Functional positive: dispatch still works, handler is invoked.
     * --------------------------------------------------------------- */
    RtlZeroMemory(&Method, sizeof(Method));
    Method.Set = TestSetGuid;
    Method.Id = 0;
    Method.Flags = 0;
    TestMethodCalled = FALSE;
    Irp = BuildKsIrp(IOCTL_KS_METHOD, KernelMode, &Method, sizeof(KSMETHOD), NULL, 0);
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsMethodHandler(Irp, 1, TestMethodSet);
        trace("T3 method/valid: Status=0x%08lx Called=%d\n", Status, TestMethodCalled);
        ok(Status == STATUS_SUCCESS, "T3: expected STATUS_SUCCESS, got 0x%08lx\n", Status);
        ok(TestMethodCalled == TRUE, "T3: method handler was not invoked\n");
        IoFreeIrp(Irp);
    }

    /* -----------------------------------------------------------------
     * T4: KsPropertyHandler, undersized input buffer.
     * Functional positive: too-small input rejected cleanly before any
     * probe/allocation.
     * --------------------------------------------------------------- */
    Irp = BuildKsIrp(IOCTL_KS_PROPERTY, KernelMode, &Method, sizeof(KSPROPERTY) - 1, NULL, 0);
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsPropertyHandler(Irp, 1, NULL);
        trace("T4 property/undersized: Status=0x%08lx\n", Status);
        ok(Status == STATUS_INVALID_BUFFER_SIZE, "T4: expected STATUS_INVALID_BUFFER_SIZE, got 0x%08lx\n", Status);
        IoFreeIrp(Irp);
    }

    /* -----------------------------------------------------------------
     * T5: KsEnableEvent, kernel mode, VALID matching event set, invalid
     * NotificationType. Exercises the type-validation decision taken from
     * the (captured) event data; must reject cleanly with no list change.
     * --------------------------------------------------------------- */
    InitializeListHead(&EventList);
    KeInitializeSpinLock(&EventLock);
    RtlZeroMemory(&Event, sizeof(Event));
    Event.Set = TestSetGuid;
    Event.Id = 0;
    Event.Flags = KSEVENT_TYPE_ENABLE;
    RtlZeroMemory(&EventData, sizeof(EventData));
    EventData.NotificationType = 0xDEADBEEF;
    Irp = BuildKsIrp(IOCTL_KS_ENABLE_EVENT, KernelMode, &Event, sizeof(KSEVENT), &EventData, sizeof(KSEVENTDATA));
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsEnableEvent(Irp, 1, TestEventSet, &EventList, KSEVENTS_SPINLOCK, &EventLock);
        trace("T5 event/badtype: Status=0x%08lx\n", Status);
        ok(Status == STATUS_INVALID_PARAMETER, "T5: expected STATUS_INVALID_PARAMETER, got 0x%08lx\n", Status);
        ok(IsListEmpty(&EventList), "T5: event list must remain empty after rejection\n");
        IoFreeIrp(Irp);
    }

    /* -----------------------------------------------------------------
     * T6: KsEnableEvent, user mode, UNMAPPED Type3 (KSEVENT) buffer.
     * Defensive sanity: a hostile user buffer is rejected without a
     * bugcheck. (Note: the KsEnableEvent prologue already probed the
     * KSEVENT under SEH before T54, so this is not a before/after
     * differentiator - the exploitable event.c bug is a NotificationType
     * double-fetch race, which is deliberately NOT weaponized here.)
     * --------------------------------------------------------------- */
    Irp = BuildKsIrp(IOCTL_KS_ENABLE_EVENT, UserMode, BAD_USER_PTR, sizeof(KSEVENT), BAD_USER_PTR, sizeof(KSEVENTDATA));
    if (!skip(Irp != NULL, "IoAllocateIrp failed\n"))
    {
        Status = KsEnableEvent(Irp, 1, TestEventSet, &EventList, KSEVENTS_SPINLOCK, &EventLock);
        trace("T6 event/unmapped: Status=0x%08lx\n", Status);
        ok(!NT_SUCCESS(Status), "T6: expected failure for unmapped event buffer, got 0x%08lx\n", Status);
        ok(IsListEmpty(&EventList), "T6: event list must remain empty after rejection\n");
        IoFreeIrp(Irp);
    }

    TestUserEvents();
}

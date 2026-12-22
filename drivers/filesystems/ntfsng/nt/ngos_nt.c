/*
 * PROJECT:     ReactOS NTFS-NG file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NT implementation of the ngos bridge used by the Linux-API shim
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ntfsng.h"
#include "../shim/include/ngos.h"

C_ASSERT(sizeof(KEVENT) <= sizeof(struct ngos_ev));
C_ASSERT(sizeof(KSPIN_LOCK) == sizeof(uintptr_t));
C_ASSERT(NGP_STAGES == NG_PROFILE_STAGES);

NG_PROFILE NgProfile;

unsigned long long ngos_ticks(void)
{
#if DBG
    return __rdtsc();
#else
    return 0;
#endif
}

void ngos_prof(int id, unsigned long long since, unsigned long long bytes)
{
#if DBG
    NG_PROF_STAT *S = &NgProfile.Stage[id];
    /* the device and IRP stages are reported from threads that hold no lock (unlocked paging transfers): an
       update must not be lost, nor read in halves on a 32-bit system */
    InterlockedIncrement64((volatile LONG64 *)&S->Count);
    InterlockedExchangeAdd64((volatile LONG64 *)&S->Ticks, (LONG64)(__rdtsc() - since));
    InterlockedExchangeAdd64((volatile LONG64 *)&S->Bytes, (LONG64)bytes);
    /* every one of these stages runs under CoreLock (the device stages do not: unlocked paging transfers) */
    switch (id)
    {
        case NGP_COMMIT: NgHoldTicks[NG_HT_COMMIT] += __rdtsc() - since; break;
        case NGP_SET_SIZE: NgHoldTicks[NG_HT_SET_SIZE] += __rdtsc() - since; break;
        case NGP_WRITE: NgHoldTicks[NG_HT_WRITE] += __rdtsc() - since; break;
        case NGP_WRITEBACK: NgHoldTicks[NG_HT_WRITEBACK] += __rdtsc() - since; break;
        case NGP_JNL_COMMIT: NgHoldTicks[NG_HT_JNL] += __rdtsc() - since; break;
    }
#else
    (void)since; (void)bytes;
    if (id == NGP_RESV_RETRY)
        NgProfile.Stage[id].Count++;     /* a rare event under CoreLock: no atomic needed */
#endif
}

/* Interrupt time until which a failed allocation counts as low memory (ngos_low_memory) */
static volatile LONGLONG NgPoolShortUntil;

void *ngos_alloc(size_t n)
{
    void *p = ExAllocatePoolWithTag(NonPagedPool, n, TAG_NTFSNG_CORE);
    /*
     * The core's caches are nonpaged pool, which can run out (a 32-bit system has at most 128 MB of it) while the
     * memory manager's low-memory condition, which their trim waits for, never comes: the cached inodes are then given
     * back for the next 10 s as under low memory.
     */
    if (!p)
        InterlockedExchange64(&NgPoolShortUntil, (LONGLONG)KeQueryInterruptTime() + 10LL * 10000000);
    return p;
}

/* A large block the caller can do without (the compact stat cache): failing it says nothing about the pool as a whole. */
void *ngos_alloc_opt(size_t n)
{
    return ExAllocatePoolWithTag(NonPagedPool, n, TAG_NTFSNG_CORE);
}

void ngos_free(void *p)
{
    if (p)
        ExFreePoolWithTag(p, TAG_NTFSNG_CORE);
}

void ngos_print(const char *s)
{
    DbgPrint("%s", s);
}

/* Message in sdk/include/reactos/mc/ntiologc.mc (iologmsg.dll); the event source is this driver, "Ntfs". */
#define NG_ERR_VOLUME_WRITE_BLOCKED ((NTSTATUS)0xC0047002L)

/*
 * The volume stopped accepting writes after a failed device write: a system event log entry (a Release build has no
 * other record).  The device status of the failure is not at hand here: the final status is the one the writers get.
 */
void ngos_volume_failed(void *dev, int err)
{
    PIO_ERROR_LOG_PACKET Packet;
    PDEVICE_OBJECT Source = NgGlobal.ControlDevice;

    UNREFERENCED_PARAMETER(dev);
    if (!Source)
        return;
    Packet = IoAllocateErrorLogEntry(Source, sizeof(IO_ERROR_LOG_PACKET));
    if (!Packet)
        return;
    RtlZeroMemory(Packet, sizeof(*Packet));
    Packet->ErrorCode = NG_ERR_VOLUME_WRITE_BLOCKED;
    Packet->FinalStatus = NgErrnoToStatus(err);
    Packet->UniqueErrorValue = (ULONG)-err;
    IoWriteErrorLogEntry(Packet);
}

/* Message 0x7004 of the same table: a volume mounted for writing whose $LogFile cannot hold the journal (ngc_mount_pass). */
#define NG_ERR_VOLUME_NO_JOURNAL ((NTSTATUS)0xC0047004L)

void ngos_volume_no_journal(void *dev, unsigned long long lf_size)
{
    PIO_ERROR_LOG_PACKET Packet;
    PDEVICE_OBJECT Source = NgGlobal.ControlDevice;

    UNREFERENCED_PARAMETER(dev);
    if (!Source)
        return;
    Packet = IoAllocateErrorLogEntry(Source, sizeof(IO_ERROR_LOG_PACKET));
    if (!Packet)
        return;
    RtlZeroMemory(Packet, sizeof(*Packet));
    Packet->ErrorCode = NG_ERR_VOLUME_NO_JOURNAL;
    Packet->UniqueErrorValue = lf_size > MAXULONG ? MAXULONG : (ULONG)lf_size;
    IoWriteErrorLogEntry(Packet);
}

void ngos_bugcheck(const char *what, const char *file, int line)
{
    DbgPrint("ntfsng: fatal: %s (%s:%d)\n", what, file, line);
    KeBugCheckEx(FILE_SYSTEM, (ULONG_PTR)what, (ULONG_PTR)file, (ULONG_PTR)line, 0x4e544e47);
}

void ngos_ev_init(struct ngos_ev *ev, int synchronization, int signaled)
{
    KeInitializeEvent((PKEVENT)ev, synchronization ? SynchronizationEvent : NotificationEvent,
                      signaled ? TRUE : FALSE);
}

void ngos_ev_set(struct ngos_ev *ev)
{
    KeSetEvent((PKEVENT)ev, IO_NO_INCREMENT, FALSE);
}

void ngos_ev_clear(struct ngos_ev *ev)
{
    KeClearEvent((PKEVENT)ev);
}

void ngos_ev_wait(struct ngos_ev *ev)
{
    KeWaitForSingleObject(ev, Executive, KernelMode, FALSE, NULL);
}

int ngos_ev_trywait(struct ngos_ev *ev)
{
    LARGE_INTEGER Zero;
    Zero.QuadPart = 0;
    return KeWaitForSingleObject(ev, Executive, KernelMode, FALSE, &Zero) == STATUS_SUCCESS;
}

int ngos_ev_state(struct ngos_ev *ev)
{
    return KeReadStateEvent((PKEVENT)ev) != 0;
}

unsigned char ngos_spin_lock(uintptr_t *lock)
{
    KIRQL Old;
    KeAcquireSpinLock((PKSPIN_LOCK)lock, &Old);
    return Old;
}

void ngos_spin_unlock(uintptr_t *lock, unsigned char irql)
{
    KeReleaseSpinLock((PKSPIN_LOCK)lock, irql);
}

void *ngos_current_thread(void)
{
    return KeGetCurrentThread();
}

void ngos_yield(void)
{
    LARGE_INTEGER Delay;
    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
        return;
    Delay.QuadPart = -10000; /* 1 ms */
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

void ngos_sleep_ms(unsigned int ms)
{
    LARGE_INTEGER Delay;
    Delay.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Info, ULONG Length, PULONG ReturnLength);

/* SystemBasicInformation (class 0) as documented in winternl.h. */
typedef struct
{
    ULONG Reserved, TimerResolution, PageSize, NumberOfPhysicalPages, LowestPhysicalPageNumber,
          HighestPhysicalPageNumber, AllocationGranularity;
    ULONG_PTR MinimumUserModeAddress, MaximumUserModeAddress, ActiveProcessorsAffinityMask;
    CCHAR NumberOfProcessors;
} NG_SYSTEM_BASIC_INFORMATION;

/*
 * The Mm low-memory condition (\\KernelObjects\\LowMemoryCondition): set while the free pages are below the
 * system's low-memory threshold (24-64 MB by RAM size), cleared above it.  Opened once by ngos_low_memory_init and
 * never released (the driver does not unload).  Reading its state takes no lock.
 */
static PKEVENT NgLowMemoryEvent;

VOID ngos_low_memory_init(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\KernelObjects\\LowMemoryCondition");
    OBJECT_ATTRIBUTES Attr;
    HANDLE Handle;
    PKEVENT Event;

    InitializeObjectAttributes(&Attr, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenEvent(&Handle, SYNCHRONIZE | EVENT_QUERY_STATE, &Attr)))
        return;
    if (NT_SUCCESS(ObReferenceObjectByHandle(Handle, EVENT_QUERY_STATE, *ExEventObjectType, KernelMode,
                                             (PVOID *)&Event, NULL)))
        NgLowMemoryEvent = Event;
    ZwClose(Handle);
}

int ngos_low_memory(void)
{
    if ((LONGLONG)KeQueryInterruptTime() < NgPoolShortUntil)
        return 1;
    return NgLowMemoryEvent && KeReadStateEvent(NgLowMemoryEvent) != 0;
}

unsigned long ngos_physical_pages(void)
{
    static ULONG Pages;
    NG_SYSTEM_BASIC_INFORMATION Info;
    /* Asked once: a failed query is not retried later, perhaps under a spin lock. */
    if (!Pages)
        Pages = NT_SUCCESS(ZwQuerySystemInformation(0, &Info, sizeof(Info), NULL)) && Info.NumberOfPhysicalPages ?
                Info.NumberOfPhysicalPages : 65536;
    return Pages;
}

unsigned long ngos_jiffies(void)
{
    LARGE_INTEGER Ticks;
    KeQueryTickCount(&Ticks);
    return (unsigned long)Ticks.QuadPart;
}

void ngos_time(long long *sec, long *nsec)
{
    LARGE_INTEGER Now;
    ULONGLONG Unix100ns;
    KeQuerySystemTime(&Now);
    Unix100ns = (ULONGLONG)Now.QuadPart - 116444736000000000ULL;
    *sec = (long long)(Unix100ns / 10000000ULL);
    *nsec = (long)((Unix100ns % 10000000ULL) * 100);
}

/*
 * Devices whose stack refuses flushes but whose disk reports no volatile write cache (NgFlushUsable at
 * mount): only there does a refused flush count as done.
 */
static PDEVICE_OBJECT NgFlushOptional[32];
static KSPIN_LOCK NgFlushOptionalLock;

VOID NgSetFlushOptional(PDEVICE_OBJECT Device)
{
    KIRQL Irql;
    ULONG i;
    KeAcquireSpinLock(&NgFlushOptionalLock, &Irql);
    for (i = 0; i < RTL_NUMBER_OF(NgFlushOptional); i++)
        if (!NgFlushOptional[i] || NgFlushOptional[i] == Device)
        {
            NgFlushOptional[i] = Device;
            break;
        }
    KeReleaseSpinLock(&NgFlushOptionalLock, Irql);
}

static BOOLEAN NgIsFlushOptional(PDEVICE_OBJECT Device)
{
    KIRQL Irql;
    ULONG i;
    BOOLEAN Found = FALSE;
    KeAcquireSpinLock(&NgFlushOptionalLock, &Irql);
    for (i = 0; i < RTL_NUMBER_OF(NgFlushOptional) && !Found; i++)
        Found = NgFlushOptional[i] == Device;
    KeReleaseSpinLock(&NgFlushOptionalLock, Irql);
    return Found;
}

/*
 * The waiter gets the boost a disk completion gives the thread of a synchronous request on Windows
 * (IO_DISK_INCREMENT): stopping completion here also stops the I/O manager from applying it, and
 * without it the waiter queued behind every busy thread of its priority after each transfer.
 */
static IO_COMPLETION_ROUTINE NgReadCompletion;
static NTSTATUS NTAPI NgReadCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, IO_DISK_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Frees what NgDevIo's IRP carries once it completed (shared with the batched writes). */
static VOID NgDevIoFree(PIRP Irp, UCHAR Major, void *buf, unsigned int len, BOOLEAN UnlockPages)
{
    if (Irp->Flags & IRP_BUFFERED_IO)
    {
        /* Completion stopped before the I/O manager's copy-back: do it here. */
        if (NT_SUCCESS(Irp->IoStatus.Status) && Major == IRP_MJ_READ)
            RtlCopyMemory(buf, Irp->AssociatedIrp.SystemBuffer, len);
        if (Irp->Flags & IRP_DEALLOCATE_BUFFER)
            ExFreePool(Irp->AssociatedIrp.SystemBuffer);
        Irp->AssociatedIrp.SystemBuffer = NULL;
    }
    if (Irp->MdlAddress)
    {
        /* A partial MDL of another MDL's locked pages (NgDevWritePagesV) holds no lock of its own; IoFreeMdl
           undoes a mapping that a driver below made of it.  An MDL of nonpaged pool (NgDevBuildIrp) is not
           locked either, and must never be unlocked */
        if (UnlockPages)
            MmUnlockPages(Irp->MdlAddress);
        IoFreeMdl(Irp->MdlAddress);
        Irp->MdlAddress = NULL;
    }
    IoFreeIrp(Irp);
}

/*
 * A read or write of a direct-I/O device with @Mdl as its buffer, set up as IoBuildAsynchronousFsdRequest sets up one (the
 * function, length and offset, the status block, the thread).  The MDL goes with the request (NgDevIoFree).
 */
static PIRP NgDevIrpForMdl(UCHAR Major, PDEVICE_OBJECT Dev, PMDL Mdl, ULONG Len, PLARGE_INTEGER Offset, PIO_STATUS_BLOCK Iosb)
{
    PIRP Irp = IoAllocateIrp(Dev->StackSize, FALSE);
    PIO_STACK_LOCATION Stack;

    if (!Irp)
        return NULL;
    Irp->MdlAddress = Mdl;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = Major;
    if (Major == IRP_MJ_READ)
    {
        Stack->Parameters.Read.Length = Len;
        Stack->Parameters.Read.ByteOffset = *Offset;
    }
    else
    {
        Stack->Parameters.Write.Length = Len;
        Stack->Parameters.Write.ByteOffset = *Offset;
    }
    Irp->UserIosb = Iosb;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    return Irp;
}

/*
 * The request of a read or write of @buf.  @Pool: @buf is a journal buffer (ngos.h, ngos_dev_read_pool), nonpaged pool for the
 * whole request.  On a direct-I/O device its MDL is then built with MmBuildMdlForNonPagedPool: a driver below that needs a
 * system address gets the buffer's own (MmGetSystemAddressForMdlSafe), and a partial MDL of it shares that address
 * (IoBuildPartialMdl), so no system PTE is needed.  Such an MDL is not locked and is never unlocked (*Unlock FALSE). Other
 * devices (buffered I/O, neither, or both flags set, which IoBuildAsynchronousFsdRequest treats as buffered), and every other
 * buffer, get the request IoBuildAsynchronousFsdRequest builds (*Unlock TRUE: its pages are locked).
 */
static PIRP NgDevBuildIrp(UCHAR Major, PDEVICE_OBJECT Dev, void *buf, unsigned int len, PLARGE_INTEGER Offset,
                          PIO_STATUS_BLOCK Iosb, BOOLEAN Pool, PBOOLEAN Unlock)
{
    PMDL Mdl;
    PIRP Irp;

    *Unlock = TRUE;
    if (!Pool || (Dev->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO)) != DO_DIRECT_IO)
        return IoBuildAsynchronousFsdRequest(Major, Dev, buf, len, Offset, Iosb);
#if DBG
    {
        ULONG_PTR Low, High;

        /*
         * Not a stack buffer (MmBuildMdlForNonPagedPool may not describe one), and system space.  These checks catch only
         * gross mistakes: resident paged pool or a mapped view passes all three.  What makes this safe is the rule at the
         * callers (ngos.h): @buf is ngos_alloc memory that stays allocated until the request has completed.
         */
        IoGetStackLimits(&Low, &High);
        ASSERT((ULONG_PTR)buf + len <= Low || (ULONG_PTR)buf >= High);
        ASSERT((ULONG_PTR)buf >= (ULONG_PTR)MmSystemRangeStart);
        ASSERT(MmIsAddressValid(buf) && MmIsAddressValid((PUCHAR)buf + len - 1));
    }
#endif
    *Unlock = FALSE;
    Mdl = IoAllocateMdl(buf, len, FALSE, FALSE, NULL);
    if (!Mdl)
        return NULL;
    MmBuildMdlForNonPagedPool(Mdl);
    Irp = NgDevIrpForMdl(Major, Dev, Mdl, len, Offset, Iosb);
    if (!Irp)
        IoFreeMdl(Mdl);
    return Irp;
}

/*
 * What this driver knows about the write cache of a volume's device (nobufw2).  Fua: the device has a volatile write cache and
 * the stack honours FUA, so a write sent with SL_WRITE_THROUGH is on the medium when it completes.  Dirty counts the plain
 * (not FUA) writes that completed; Flushed is Dirty as it was when the newest successful flush started: every plain write
 * that completed before that flush started is durable.  Dirty == Flushed: nothing plain is waiting for a flush.  A write
 * still in flight is neither: it is not covered by a flush that started before it completed, and one that completes later
 * makes Dirty move.  Entries are never removed (a mount sets its entry again); a full table means no FUA and never clean.
 */
#define NG_PEND_MAX 16
struct _NG_PEND;

typedef struct _NG_DEVST
{
    PDEVICE_OBJECT Dev;
    volatile LONG Fua;
    volatile LONG Dirty;
    volatile LONG Flushed;
    volatile LONG NPend;        /* writes started and not yet drained (all threads) */
    volatile LONG DeferFailed;  /* a file-data write that completed later failed: the volume takes no more writes until the next mount */
    volatile LONG64 Size;       /* the device's length in bytes as the mount (or an extend) found it; 0: not known */
    struct _NG_PEND *Pend[NG_PEND_MAX];
} NG_DEVST;

static NG_DEVST NgDevSt[32];
static KSPIN_LOCK NgDevStLock;

static NG_DEVST *NgDevStFind(PDEVICE_OBJECT Device, BOOLEAN Create)
{
    KIRQL Irql;
    ULONG i;
    NG_DEVST *St = NULL;

    for (i = 0; i < RTL_NUMBER_OF(NgDevSt); i++)
        if (NgDevSt[i].Dev == Device)
            return &NgDevSt[i];
    if (!Create)
        return NULL;
    KeAcquireSpinLock(&NgDevStLock, &Irql);
    for (i = 0; i < RTL_NUMBER_OF(NgDevSt) && !St; i++)
        if (NgDevSt[i].Dev == Device)
            St = &NgDevSt[i];
    for (i = 0; i < RTL_NUMBER_OF(NgDevSt) && !St; i++)
        if (!NgDevSt[i].Dev)
        {
            NgDevSt[i].Dev = Device;
            St = &NgDevSt[i];
        }
    KeReleaseSpinLock(&NgDevStLock, Irql);
    return St;
}

/* At mount: the device's FUA capability; the next barrier flushes (whatever was written before this mount is not known to be durable). */
VOID NgDevSetFua(PDEVICE_OBJECT Device, BOOLEAN Fua)
{
    NG_DEVST *St = NgDevStFind(Device, TRUE);

    if (!St)
        return;
    InterlockedExchange(&St->Flushed, 0);
    InterlockedExchange(&St->Dirty, 1);
    InterlockedExchange(&St->Fua, Fua ? 1 : 0);
    InterlockedExchange(&St->DeferFailed, 0);
}

/* At mount, and after an extend: the device's length, which every transfer of this driver stays inside. */
VOID NgDevSetSize(PDEVICE_OBJECT Device, ULONGLONG Size)
{
    NG_DEVST *St = NgDevStFind(Device, TRUE);

    if (St)
        InterlockedExchange64(&St->Size, (LONG64)Size);
}

/*
 * A transfer of @len bytes at @off lies inside the device.  The layer below may not bound it (a partition's length is
 * only what the partition manager says it is), and a volume whose boot sector or runs point past its device must not
 * reach what follows the device on the same disk.  A device whose length is not known (the table of NG_DEVST is full)
 * is not bounded here.
 */
BOOLEAN NgDevInside(PDEVICE_OBJECT Device, ULONGLONG off, ULONGLONG len)
{
    NG_DEVST *St = NgDevStFind(Device, FALSE);
    ULONGLONG Size = St ? (ULONGLONG)InterlockedCompareExchange64(&St->Size, 0, 0) : 0;

    if (!Size || (off <= Size && len <= Size - off))
        return TRUE;
    DPRINT1("ntfsng: transfer at %I64u len %I64u past the end of the device (%I64u bytes) refused\n", off, len, Size);
    return FALSE;
}

int ngos_dev_fua(void *dev)
{
    NG_DEVST *St = NgDevStFind(dev, FALSE);

    return St && St->Fua;
}

int ngos_dev_clean(void *dev)
{
    NG_DEVST *St = NgDevStFind(dev, FALSE);

    return St && St->Dirty == St->Flushed;
}

/* A write completed (successfully): plain ones are what a flush has to cover. */
static VOID NgDevNoteWrite(NG_DEVST *St, BOOLEAN Fua)
{
    if (St && !Fua)
        InterlockedIncrement(&St->Dirty);
}

/* A flush that started when Dirty was Start finished successfully. */
static VOID NgDevNoteFlush(NG_DEVST *St, LONG Start)
{
    LONG Old;

    if (!St)
        return;
    do
    {
        Old = St->Flushed;
        if ((LONG)(Start - Old) <= 0)
            return;
    } while (InterlockedCompareExchange(&St->Flushed, Start, Old) != Old);
}

/* A write started with ngos_dev_write_start, until its owner drains it. */
typedef struct _NG_PEND
{
    PIRP Irp;
    KEVENT Event;
    PVOID Buf;
    ULONG Len;
    ULONGLONG Off;
    IO_STATUS_BLOCK Iosb;
    PKTHREAD Owner;
    BOOLEAN Fua;
    BOOLEAN Data;
    BOOLEAN Unlock;     /* NgDevBuildIrp */
} NG_PEND;

static int NgDevDrainOwn(NG_DEVST *St)
{
    PKTHREAD Me = KeGetCurrentThread();
    int Err = 0;

    if (!St)
        return 0;
    while (St->NPend)
    {
        NG_PEND *P = NULL;
        KIRQL Irql;
        ULONG i;
        NTSTATUS Status;

        KeAcquireSpinLock(&NgDevStLock, &Irql);
        for (i = 0; i < NG_PEND_MAX && !P; i++)
            if (St->Pend[i] && St->Pend[i]->Owner == Me)
            {
                P = St->Pend[i];
                St->Pend[i] = NULL;
            }
        KeReleaseSpinLock(&NgDevStLock, Irql);
        if (!P)
            break;
        KeWaitForSingleObject(&P->Event, Executive, KernelMode, FALSE, NULL);
        Status = P->Irp->IoStatus.Status;
        NgDevIoFree(P->Irp, IRP_MJ_WRITE, P->Buf, P->Len, P->Unlock);
        if (NT_SUCCESS(Status))
        {
            NgDevNoteWrite(St, P->Fua);
        }
        else
        {
            DPRINT1("ntfsng: device write at %I64u len %lu failed 0x%lx\n", P->Off, P->Len, Status);
            Err = -1;
            if (P->Data)
                InterlockedExchange(&St->DeferFailed, 1);
        }
        InterlockedDecrement(&St->NPend);
        ExFreePoolWithTag(P, TAG_NTFSNG);
    }
    return Err;
}

int ngos_dev_drain(void *dev)
{
    return NgDevDrainOwn(NgDevStFind(dev, FALSE));
}

int ngos_dev_defer_failed(void *dev)
{
    NG_DEVST *St = NgDevStFind(dev, FALSE);

    return St && St->DeferFailed;
}

int ngos_dev_write_start(void *dev, unsigned long long off, void *buf, unsigned int len, int fua, int flags)
{
    PDEVICE_OBJECT Device = dev;
    NG_DEVST *St = NgDevStFind(Device, FALSE);
    NG_PEND *P;
    LARGE_INTEGER Offset;
    KIRQL Irql;
    ULONG i;
    BOOLEAN Fua = fua && St && St->Fua;

    if (!St)
        return 1;
    if (!NgDevInside(Device, off, len))
        return -1;
    P = ExAllocatePoolWithTag(NonPagedPool, sizeof(*P), TAG_NTFSNG);
    if (!P)
        return 1;
    KeInitializeEvent(&P->Event, NotificationEvent, FALSE);
    P->Buf = buf;
    P->Len = len;
    P->Off = off;
    P->Owner = KeGetCurrentThread();
    P->Fua = Fua;
    P->Data = (flags & NGOS_START_DATA) != 0;
    Offset.QuadPart = (LONGLONG)off;
    P->Irp = NgDevBuildIrp(IRP_MJ_WRITE, Device, buf, len, &Offset, &P->Iosb, (flags & NGOS_START_POOL) != 0, &P->Unlock);
    if (!P->Irp)
    {
        ExFreePoolWithTag(P, TAG_NTFSNG);
        return 1;
    }
    IoGetNextIrpStackLocation(P->Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME | (Fua ? SL_WRITE_THROUGH : 0);
    IoSetCompletionRoutine(P->Irp, NgReadCompletion, &P->Event, TRUE, TRUE, TRUE);
    KeAcquireSpinLock(&NgDevStLock, &Irql);
    for (i = 0; i < NG_PEND_MAX && St->Pend[i]; i++)
        ;
    if (i < NG_PEND_MAX)
    {
        St->Pend[i] = P;
        InterlockedIncrement(&St->NPend);
    }
    KeReleaseSpinLock(&NgDevStLock, Irql);
    if (i == NG_PEND_MAX)
    {
        NgDevIoFree(P->Irp, IRP_MJ_WRITE, buf, len, P->Unlock);
        ExFreePoolWithTag(P, TAG_NTFSNG);
        return 1;
    }
    IoCallDriver(Device, P->Irp);
    return 0;
}

/*
 * Transfers to or from the volume's storage device.  The IRP is freed here rather than
 * by the I/O manager, so completion needs no APC: core I/O can happen on a paging-I/O
 * path entered at APC_LEVEL, where IoBuildSynchronousFsdRequest's APC-based completion
 * would never run.
 */
#define NG_IO_WRITE_THROUGH 1   /* SL_WRITE_THROUGH on the write */
#define NG_IO_REFUSAL_OK    2   /* a flush the stack does not implement counts as done */
#define NG_IO_FUA           4   /* SL_WRITE_THROUGH when the device honours FUA (then the write is durable when it completes) */
#define NG_IO_SKIP_CLEAN    8   /* a flush with nothing to make durable (no plain write completed since the last flush) is not sent */
#define NG_IO_POOL          16  /* the buffer is a journal buffer (NgDevBuildIrp) */
static int NgDevIo(UCHAR Major, PDEVICE_OBJECT Device, unsigned long long off, void *buf, unsigned int len, ULONG Flags)
{
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK Iosb;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;
    NG_DEVST *St = Major == IRP_MJ_READ ? NULL : NgDevStFind(Device, FALSE);
    LONG FlushStart;
    BOOLEAN Fua = (Flags & NG_IO_FUA) && St && St->Fua, Unlock = TRUE;
#if DBG
    ULONGLONG T0 = __rdtsc();
#endif

    /* Writes this thread started and did not wait for come first: a flush or a journal header must not overtake them. */
    if (St && St->NPend && NgDevDrainOwn(St))
        return -1;
    FlushStart = St ? St->Dirty : 0;

    /*
     * Nothing plain was written since the last successful flush (Dirty == Flushed, after this thread's own started writes were
     * drained above; FUA writes are durable when they complete and are not counted): the flush would make nothing durable that
     * is not durable already, e.g. the second of two flushes with no write between them, or the flush of a file that is not
     * dirty.  The count is the one kept for the slots' FUA decision; a mount starts with Dirty != Flushed, so the first flush
     * after a mount is always sent.  Not for NgDevFlushDurable: it follows writes that other paths made.
     */
    if ((Flags & NG_IO_SKIP_CLEAN) && Major == IRP_MJ_FLUSH_BUFFERS && St && St->Dirty == St->Flushed)
        return 0;
    if (Major != IRP_MJ_FLUSH_BUFFERS && !NgDevInside(Device, off, len))
        return -1;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Offset.QuadPart = (LONGLONG)off;
    if (Major == IRP_MJ_FLUSH_BUFFERS)
        Irp = IoBuildAsynchronousFsdRequest(Major, Device, NULL, 0, NULL, &Iosb);
    else
        Irp = NgDevBuildIrp(Major, Device, buf, len, &Offset, &Iosb, (Flags & NG_IO_POOL) != 0, &Unlock);
    if (!Irp)
        return Major == IRP_MJ_READ ? NGOS_DEV_NOMEM : NG_DEV_NOT_SENT;
    /* No SL_WRITE_THROUGH: durability comes from the flushes at each commit (and FUA is not honoured everywhere). */
    IoGetNextIrpStackLocation(Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
    if ((Flags & NG_IO_WRITE_THROUGH) || Fua)
        IoGetNextIrpStackLocation(Irp)->Flags |= SL_WRITE_THROUGH;
    IoSetCompletionRoutine(Irp, NgReadCompletion, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    Status = Irp->IoStatus.Status;
    NgDevIoFree(Irp, Major, buf, len, Unlock);
#if DBG
    ngos_prof(Major == IRP_MJ_READ ? NGP_DEV_READ : Major == IRP_MJ_WRITE ? NGP_DEV_WRITE : NGP_DEV_FLUSH, T0,
              Major == IRP_MJ_FLUSH_BUFFERS ? 0 : len);
    NgStackSample();
#endif
    if (NT_SUCCESS(Status))
    {
        if (Major == IRP_MJ_WRITE)
            NgDevNoteWrite(St, Fua);
        else if (Major == IRP_MJ_FLUSH_BUFFERS)
            NgDevNoteFlush(St, FlushStart);
    }
    else
    {
        /*
         * A disk without a write cache may not implement flush.  On any other disk a refused flush is
         * a failed one: it voids every durability step of the journal.
         */
        if (Major == IRP_MJ_FLUSH_BUFFERS && (Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NOT_SUPPORTED ||
                                             Status == STATUS_NOT_IMPLEMENTED) && ((Flags & NG_IO_REFUSAL_OK) || NgIsFlushOptional(Device)))
            return 0;
        DPRINT1("ntfsng: device %s at %I64u len %u failed 0x%lx\n",
                Major == IRP_MJ_READ ? "read" : Major == IRP_MJ_WRITE ? "write" : "flush", off, len, Status);
        /* A read that the stack could not build for want of memory is not a failed medium: the caller can fail its
           request with ENOMEM and the volume stays as it is */
        if (Major == IRP_MJ_READ && (Status == STATUS_INSUFFICIENT_RESOURCES || Status == STATUS_NO_MEMORY))
            return NGOS_DEV_NOMEM;
        return -1;
    }
    return 0;
}

int ngos_dev_read(void *dev, unsigned long long off, void *buf, unsigned int len)
{
    return NgDevIo(IRP_MJ_READ, dev, off, buf, len, 0);
}

int ngos_dev_write(void *dev, unsigned long long off, void *buf, unsigned int len)
{
    return NgDevIo(IRP_MJ_WRITE, dev, off, buf, len, 0);
}

int ngos_dev_write_fua(void *dev, unsigned long long off, void *buf, unsigned int len)
{
    return NgDevIo(IRP_MJ_WRITE, dev, off, buf, len, NG_IO_FUA);
}

int ngos_dev_read_pool(void *dev, unsigned long long off, void *buf, unsigned int len)
{
    return NgDevIo(IRP_MJ_READ, dev, off, buf, len, NG_IO_POOL);
}

int ngos_dev_write_pool(void *dev, unsigned long long off, void *buf, unsigned int len, int fua)
{
    return NgDevIo(IRP_MJ_WRITE, dev, off, buf, len, NG_IO_POOL | (fua ? NG_IO_FUA : 0));
}

/*
 * Writes of one transfer with all their requests in flight together: the storage stack and the disk see a queue
 * deeper than one (NCQ), and the transfer takes the time of the slowest request, not the sum.  Waves of
 * NG_IOV_WAVE requests: every request of a wave is sent before the first is waited for, and all are waited for,
 * whatever fails, before the buffers are given back.  A request comes from a buffer (Src NULL) or, for a paging write
 * of the file system, from the locked pages of the MDL the paging write came with (Src): the request gets a partial
 * MDL of Src (IoBuildPartialMdl), so the pages are neither copied nor probed again.  It must be a partial MDL: a
 * driver below may map the request's pages (MmGetSystemAddressForMdlSafe for a PIO transfer, or a miniport asking
 * for the system address), and only a partial MDL has that mapping undone when it is freed (IoFreeMdl ->
 * MmPrepareMdlForReuse).  An MDL made of copied PFNs was freed still mapped: its system PTEs were never given back.
 * A buffer request is built by NgDevBuildIrp (Pool: a journal buffer).
 */
#define NG_IOV_WAVE 8
typedef struct _NG_WR
{
    ULONGLONG Off;
    PVOID Buf;
    PMDL Src;
    ULONG SrcOff;
    ULONG Len;
    BOOLEAN Pool;
} NG_WR;

static int NgDevWriteWave(PDEVICE_OBJECT Dev, const NG_WR *W, ULONG N, BOOLEAN WantFua)
{
    struct
    {
        PIRP Irp;
        KEVENT Event;
        IO_STATUS_BLOCK Iosb;
        BOOLEAN Unlock;
    } Req[NG_IOV_WAVE];
    ULONG Base, Count, i;
    int Err = 0;
    NG_DEVST *St = NgDevStFind(Dev, FALSE);
    BOOLEAN Fua = WantFua && St && St->Fua;
#if DBG
    ULONGLONG T0 = __rdtsc();
#endif

    if (St && St->NPend && NgDevDrainOwn(St))
        return -1;
    /* Nothing of a transfer that leaves the device is sent. */
    for (i = 0; i < N; i++)
        if (!NgDevInside(Dev, W[i].Off, W[i].Len))
            return -1;
    for (Base = 0; Base < N && !Err; Base += Count)
    {
        Count = min(N - Base, (ULONG)NG_IOV_WAVE);
        for (i = 0; i < Count; i++)
        {
            const NG_WR *R = &W[Base + i];
            LARGE_INTEGER Offset;

            Offset.QuadPart = (LONGLONG)R->Off;
            KeInitializeEvent(&Req[i].Event, NotificationEvent, FALSE);
            if (!R->Src)
            {
                Req[i].Irp = NgDevBuildIrp(IRP_MJ_WRITE, Dev, R->Buf, R->Len, &Offset, &Req[i].Iosb, R->Pool, &Req[i].Unlock);
            }
            else
            {
                PMDL Mdl;
                PCHAR Va = (PCHAR)MmGetMdlVirtualAddress(R->Src) + R->SrcOff;

                Req[i].Unlock = FALSE;
                Mdl = IoAllocateMdl(Va, R->Len, FALSE, FALSE, NULL);
                if (Mdl)
                    IoBuildPartialMdl(R->Src, Mdl, Va, R->Len);
                Req[i].Irp = Mdl ? NgDevIrpForMdl(IRP_MJ_WRITE, Dev, Mdl, R->Len, &Offset, &Req[i].Iosb) : NULL;
                if (Mdl && !Req[i].Irp)
                    IoFreeMdl(Mdl);
            }
            if (!Req[i].Irp)
            {
                Err = NG_DEV_NOT_SENT;
                break;
            }
            IoGetNextIrpStackLocation(Req[i].Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME | (Fua ? SL_WRITE_THROUGH : 0);
            IoSetCompletionRoutine(Req[i].Irp, NgReadCompletion, &Req[i].Event, TRUE, TRUE, TRUE);
        }
        Count = i;
        for (i = 0; i < Count; i++)
            IoCallDriver(Dev, Req[i].Irp);
        for (i = 0; i < Count; i++)
            KeWaitForSingleObject(&Req[i].Event, Executive, KernelMode, FALSE, NULL);
        for (i = 0; i < Count; i++)
        {
            const NG_WR *R = &W[Base + i];
            NTSTATUS Status = Req[i].Irp->IoStatus.Status;

            NgDevIoFree(Req[i].Irp, IRP_MJ_WRITE, R->Buf, R->Len, Req[i].Unlock);
#if DBG
            ngos_prof(NGP_DEV_WRITE, T0, R->Len);
#endif
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("ntfsng: device write at %I64u len %lu failed 0x%lx\n", R->Off, R->Len, Status);
                Err = -1;
            }
            else
            {
                NgDevNoteWrite(St, Fua);
            }
        }
    }
    return Err ? -1 : 0;
}

static int NgDevWriteV(void *dev, const struct ngos_iov *iov, unsigned int n, BOOLEAN Fua, BOOLEAN Pool)
{
    NG_WR W[NG_IOV_WAVE];
    unsigned int Base, Count, i;

    for (Base = 0; Base < n; Base += Count)
    {
        Count = min(n - Base, (unsigned int)NG_IOV_WAVE);
        for (i = 0; i < Count; i++)
        {
            W[i].Off = iov[Base + i].off;
            W[i].Buf = iov[Base + i].buf;
            W[i].Src = NULL;
            W[i].SrcOff = 0;
            W[i].Len = iov[Base + i].len;
            W[i].Pool = Pool;
        }
        if (NgDevWriteWave(dev, W, Count, Fua))
            return -1;
    }
    return 0;
}

int ngos_dev_write_v(void *dev, const struct ngos_iov *iov, unsigned int n)
{
    return NgDevWriteV(dev, iov, n, FALSE, FALSE);
}

int ngos_dev_write_v_fua(void *dev, const struct ngos_iov *iov, unsigned int n)
{
    return NgDevWriteV(dev, iov, n, TRUE, FALSE);
}

int ngos_dev_write_v_pool(void *dev, const struct ngos_iov *iov, unsigned int n, int fua)
{
    return NgDevWriteV(dev, iov, n, fua != 0, TRUE);
}

/*
 * The paging write's own pages, to the device (see NgDevWriteWave).  Needs a direct-I/O device and the MDL's pages locked,
 * and every piece starting on a page: NG_DEV_UNSUPPORTED, with nothing sent, when not.
 */
int NgDevWritePagesV(PDEVICE_OBJECT Dev, PMDL Src, const NG_PAGE_WRITE *Pw, ULONG N)
{
    NG_WR W[NG_IOV_WAVE];
    ULONG Base, Count, i;

    if (!(Dev->Flags & DO_DIRECT_IO) || !(Src->MdlFlags & MDL_PAGES_LOCKED))
        return NG_DEV_UNSUPPORTED;
    for (i = 0; i < N; i++)
        if (((Src->ByteOffset + Pw[i].SrcOff) & (PAGE_SIZE - 1)) || !Pw[i].Len ||
            ((Pw[i].SrcOff + Pw[i].Len + PAGE_SIZE - 1) >> PAGE_SHIFT) > ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(Src), MmGetMdlByteCount(Src)))
            return NG_DEV_UNSUPPORTED;
    for (Base = 0; Base < N; Base += Count)
    {
        Count = min(N - Base, (ULONG)NG_IOV_WAVE);
        for (i = 0; i < Count; i++)
        {
            W[i].Off = Pw[Base + i].Off;
            W[i].Buf = NULL;
            W[i].Src = Src;
            W[i].SrcOff = Pw[Base + i].SrcOff;
            W[i].Len = Pw[Base + i].Len;
            W[i].Pool = FALSE;
        }
        if (NgDevWriteWave(Dev, W, Count, FALSE))
            return -1;
    }
    return 0;
}

int ngos_dev_flush(void *dev)
{
    return NgDevIo(IRP_MJ_FLUSH_BUFFERS, dev, 0, NULL, 0, NG_IO_SKIP_CLEAN);
}

/*
 * Writes through a volume handle (formatters, the lock holder, a dismounted volume) bypass the journal
 * and its flushes: each one is durable when it completes.  The write asks for write-through and is
 * followed by a cache flush, for stacks that drop FUA; a stack that does not implement flush keeps
 * what write-through gave.
 */
int NgDevWriteDurable(PDEVICE_OBJECT Device, unsigned long long off, void *buf, unsigned int len)
{
    return NgDevIo(IRP_MJ_WRITE, Device, off, buf, len, NG_IO_WRITE_THROUGH);
}

int NgDevFlushDurable(PDEVICE_OBJECT Device)
{
    return NgDevIo(IRP_MJ_FLUSH_BUFFERS, Device, 0, NULL, 0, NG_IO_REFUSAL_OK);
}

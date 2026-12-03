/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel-Mode Test Suite for IoReadPartitionTable and IoSetPartitionInformation
 *              on a memory-backed disk
 */

#include <kmt_test.h>
#include <ntdddisk.h>

#define SECTOR_SIZE         512
#define DISK_SECTORS        0x200000ULL     /* 1 GiB */
#define MAX_TABLES          256
#define LOGICAL_SPAN        2048            /* sectors per logical drive, EBR included */
#define EXTENDED_START      4096
#define PRIMARY_START       63
#define PRIMARY_LENGTH      1000

/* The walk of a table chain is bounded by 128 tables; the disk gives up after this many reads */
#define MAX_READS           1024
#define MAX_TABLES_READ     128
#define READS_WITH_SLACK    (MAX_TABLES_READ + 4)

typedef struct _FAKE_TABLE
{
    ULONGLONG Lba;
    UCHAR Type[4];
    ULONG Start[4];
    ULONG Length[4];
} FAKE_TABLE;

static FAKE_TABLE Tables[MAX_TABLES];
static ULONG TableCount;
static ULONG ReadCount;
static PDEVICE_OBJECT FakeDisk;
static PDRIVER_DISPATCH SavedRead, SavedWrite, SavedControl;

static
FAKE_TABLE *
FindTable(
    _In_ ULONGLONG Lba)
{
    ULONG i;

    for (i = 0; i < TableCount; i++)
    {
        if (Tables[i].Lba == Lba)
            return &Tables[i];
    }
    return NULL;
}

static
FAKE_TABLE *
NewTable(
    _In_ ULONGLONG Lba)
{
    FAKE_TABLE *Table;

    ASSERT(TableCount < MAX_TABLES);
    Table = &Tables[TableCount++];
    RtlZeroMemory(Table, sizeof(*Table));
    Table->Lba = Lba;
    return Table;
}

static
VOID
SetEntry(
    _Inout_ FAKE_TABLE *Table,
    _In_ ULONG Index,
    _In_ UCHAR Type,
    _In_ ULONG Start,
    _In_ ULONG Length)
{
    Table->Type[Index] = Type;
    Table->Start[Index] = Start;
    Table->Length[Index] = Length;
}

/* MBR: one primary partition and an extended partition of Logical drives; EBRs one after the other */
static
VOID
BuildChain(
    _In_ ULONG Logical)
{
    FAKE_TABLE *Table;
    ULONG k;

    TableCount = 0;
    ReadCount = 0;

    Table = NewTable(0);
    SetEntry(Table, 0, 0x83, PRIMARY_START, PRIMARY_LENGTH);
    SetEntry(Table, 1, 0x05, EXTENDED_START, Logical * LOGICAL_SPAN);

    for (k = 0; k < Logical; k++)
    {
        Table = NewTable(EXTENDED_START + (ULONGLONG)k * LOGICAL_SPAN);
        SetEntry(Table, 0, 0x83, 1, LOGICAL_SPAN - 1);
        if (k + 1 < Logical)
            SetEntry(Table, 1, 0x05, (k + 1) * LOGICAL_SPAN, LOGICAL_SPAN);
    }
}

static
VOID
FillSector(
    _In_ ULONGLONG Lba,
    _Out_writes_bytes_(SECTOR_SIZE) PUCHAR Buffer)
{
    FAKE_TABLE *Table = FindTable(Lba);
    ULONG i;

    RtlZeroMemory(Buffer, SECTOR_SIZE);
    if (!Table)
        return;

    for (i = 0; i < 4; i++)
    {
        PUCHAR Entry = Buffer + 0x1BE + 16 * i;

        Entry[4] = Table->Type[i];
        RtlCopyMemory(Entry + 8, &Table->Start[i], sizeof(ULONG));
        RtlCopyMemory(Entry + 12, &Table->Length[i], sizeof(ULONG));
    }
    if (Lba == 0)
        *(PULONG)(Buffer + 0x1B8) = 0x1234abcd;
    *(PUSHORT)(Buffer + 510) = 0xAA55;
}

static
NTSTATUS
NTAPI
FakeDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR Information = 0;

    if (DeviceObject != FakeDisk)
    {
        PDRIVER_DISPATCH Saved = NULL;

        if (Stack->MajorFunction == IRP_MJ_READ)
            Saved = SavedRead;
        else if (Stack->MajorFunction == IRP_MJ_WRITE)
            Saved = SavedWrite;
        else if (Stack->MajorFunction == IRP_MJ_DEVICE_CONTROL)
            Saved = SavedControl;
        if (Saved)
            return Saved(DeviceObject, Irp);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (Stack->MajorFunction)
    {
        case IRP_MJ_READ:
        {
            ULONGLONG Offset = Stack->Parameters.Read.ByteOffset.QuadPart;
            ULONG Length = Stack->Parameters.Read.Length;

            ReadCount++;
            if (ReadCount > MAX_READS)
                Status = STATUS_UNEXPECTED_IO_ERROR;
            else if ((Offset % SECTOR_SIZE) || (Length != SECTOR_SIZE) ||
                     (Offset >= DISK_SECTORS * SECTOR_SIZE))
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                FillSector(Offset / SECTOR_SIZE, Irp->UserBuffer);
                Information = Length;
                Status = STATUS_SUCCESS;
            }
            break;
        }

        case IRP_MJ_WRITE:
        {
            ULONGLONG Offset = Stack->Parameters.Write.ByteOffset.QuadPart;
            FAKE_TABLE *Table;

            Table = FindTable(Offset / SECTOR_SIZE);
            if (Table && !(Offset % SECTOR_SIZE) && (Stack->Parameters.Write.Length == SECTOR_SIZE))
            {
                PUCHAR Buffer = Irp->UserBuffer;
                ULONG i;

                for (i = 0; i < 4; i++)
                    Table->Type[i] = Buffer[0x1BE + 16 * i + 4];
                Information = SECTOR_SIZE;
                Status = STATUS_SUCCESS;
            }
            else
                Status = STATUS_INVALID_PARAMETER;
            break;
        }

        case IRP_MJ_DEVICE_CONTROL:
            if (Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_GET_DRIVE_GEOMETRY_EX &&
                Stack->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(DISK_GEOMETRY_EX))
            {
                PDISK_GEOMETRY_EX Geometry = Irp->AssociatedIrp.SystemBuffer;

                RtlZeroMemory(Geometry, sizeof(*Geometry));
                Geometry->Geometry.BytesPerSector = SECTOR_SIZE;
                Geometry->Geometry.TracksPerCylinder = 255;
                Geometry->Geometry.SectorsPerTrack = 63;
                Geometry->Geometry.MediaType = FixedMedia;
                Geometry->Geometry.Cylinders.QuadPart = DISK_SECTORS / (255 * 63);
                Geometry->DiskSize.QuadPart = DISK_SECTORS * SECTOR_SIZE;
                Information = sizeof(*Geometry);
                Status = STATUS_SUCCESS;
            }
            break;

        default:
            break;
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/*
 * Reads the table with the given mode and checks the recognized logical partitions
 * (type 0x83 behind the primary one): ExpectedLogical of them, in order.
 */
static
VOID
CheckRead(
    _In_ PCSTR Name,
    _In_ BOOLEAN Recognized,
    _In_ ULONG ExpectedLogical,
    _In_ ULONG MaxReads)
{
    PDRIVE_LAYOUT_INFORMATION Layout = NULL;
    NTSTATUS Status;
    ULONG i, Logical = 0, Primary = 0;
    BOOLEAN InOrder = TRUE;

    ReadCount = 0;
    Status = IoReadPartitionTable(FakeDisk, SECTOR_SIZE, Recognized, &Layout);
    trace("%s: status 0x%lx, %lu reads, %lu entries\n",
          Name, Status, ReadCount, Layout ? Layout->PartitionCount : 0);
    ok(ReadCount <= MaxReads, "%s: %lu reads of the disk, at most %lu expected\n",
       Name, ReadCount, MaxReads);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Layout)
    {
        ok(Layout == NULL, "%s: layout returned with a failure status\n", Name);
        return;
    }

    ok(Layout->PartitionCount <= 4 * MAX_TABLES_READ,
       "%s: %lu entries returned\n", Name, Layout->PartitionCount);
    ok_eq_hex(Layout->Signature, 0x1234abcd);

    for (i = 0; i < Layout->PartitionCount && i < 4 * MAX_TABLES_READ; i++)
    {
        PPARTITION_INFORMATION Info = &Layout->PartitionEntry[i];

        if (Info->PartitionType != 0x83 || !Info->RecognizedPartition)
            continue;
        if (Info->StartingOffset.QuadPart == (ULONGLONG)PRIMARY_START * SECTOR_SIZE)
        {
            Primary++;
            ok_eq_longlong(Info->PartitionLength.QuadPart, (LONGLONG)PRIMARY_LENGTH * SECTOR_SIZE);
            continue;
        }

        /* Logical drive Logical: its EBR is at EXTENDED_START + Logical * LOGICAL_SPAN */
        if (Info->StartingOffset.QuadPart !=
            ((LONGLONG)EXTENDED_START + (LONGLONG)Logical * LOGICAL_SPAN + 1) * SECTOR_SIZE ||
            Info->PartitionLength.QuadPart != (LONGLONG)(LOGICAL_SPAN - 1) * SECTOR_SIZE)
        {
            InOrder = FALSE;
        }
        Logical++;
    }
    ok_eq_ulong(Primary, 1UL);
    ok_eq_ulong(Logical, ExpectedLogical);
    ok(InOrder, "%s: a logical drive has the wrong offset or length\n", Name);

    ExFreePool(Layout);
}

/* Counts the logical drives returned (type 0x83, not the primary partition), whatever their offsets */
static
VOID
CheckCount(
    _In_ PCSTR Name,
    _In_ ULONG ExpectedLogical,
    _In_ ULONG MaxReads)
{
    PDRIVE_LAYOUT_INFORMATION Layout = NULL;
    NTSTATUS Status;
    ULONG i, Logical = 0;

    ReadCount = 0;
    Status = IoReadPartitionTable(FakeDisk, SECTOR_SIZE, FALSE, &Layout);
    ok(ReadCount <= MaxReads, "%s: %lu reads of the disk, at most %lu expected\n", Name, ReadCount, MaxReads);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Layout)
        return;
    for (i = 0; i < Layout->PartitionCount && i < 4 * MAX_TABLES_READ; i++)
    {
        PPARTITION_INFORMATION Info = &Layout->PartitionEntry[i];
        if (Info->PartitionType == 0x83 &&
            Info->StartingOffset.QuadPart != (LONGLONG)PRIMARY_START * SECTOR_SIZE)
        {
            Logical++;
        }
    }
    ok(Logical == ExpectedLogical, "%s: %lu logical drives, expected %lu\n", Name, Logical, ExpectedLogical);
    ExFreePool(Layout);
}

static
VOID
CheckControl(
    _In_ ULONG Logical)
{
    BuildChain(Logical);
    CheckRead("control all entries", FALSE, Logical, Logical + 8);
    CheckRead("control recognized", TRUE, Logical, Logical + 8);
}

static
VOID
CheckSetType(VOID)
{
    NTSTATUS Status;

    /* Partition 1 is the primary one, partition 3 the second logical drive */
    BuildChain(4);
    Status = IoSetPartitionInformation(FakeDisk, SECTOR_SIZE, 3, 0x07);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_int(FindTable(EXTENDED_START + LOGICAL_SPAN)->Type[0], 0x07);
    ok_eq_int(FindTable(EXTENDED_START)->Type[0], 0x83);
    ok_eq_int(FindTable(EXTENDED_START + 2 * LOGICAL_SPAN)->Type[0], 0x83);
    ok(ReadCount <= 8, "%lu reads for a partition in the third table\n", ReadCount);

    /* A partition number that does not exist ends with an error after the last table */
    BuildChain(4);
    Status = IoSetPartitionInformation(FakeDisk, SECTOR_SIZE, 9, 0x07);
    ok_eq_hex(Status, STATUS_BAD_MASTER_BOOT_RECORD);
    ok(ReadCount <= 8, "%lu reads for a missing partition\n", ReadCount);
}

START_TEST(IoPartitionTable)
{
    NTSTATUS Status;
    FAKE_TABLE *Table;

    Status = IoCreateDevice(KmtDriverObject, 0, NULL, FILE_DEVICE_DISK, 0, FALSE, &FakeDisk);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    FakeDisk->Flags &= ~DO_DEVICE_INITIALIZING;

    SavedRead = KmtDriverObject->MajorFunction[IRP_MJ_READ];
    SavedWrite = KmtDriverObject->MajorFunction[IRP_MJ_WRITE];
    SavedControl = KmtDriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    KmtDriverObject->MajorFunction[IRP_MJ_READ] = FakeDispatch;
    KmtDriverObject->MajorFunction[IRP_MJ_WRITE] = FakeDispatch;
    KmtDriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = FakeDispatch;

    /* Normal disks: every logical drive is returned, with its offset and length */
    CheckControl(1);
    CheckControl(4);
    CheckControl(20);

    /* The container entry of the first extended boot record points at that record itself */
    BuildChain(1);
    FindTable(EXTENDED_START)->Type[1] = 0x05;
    FindTable(EXTENDED_START)->Start[1] = 0;
    FindTable(EXTENDED_START)->Length[1] = LOGICAL_SPAN;
    CheckRead("container points at its own table", FALSE, 1, READS_WITH_SLACK);

    /* The container entry of the second record points back at the first */
    BuildChain(2);
    Table = FindTable(EXTENDED_START + LOGICAL_SPAN);
    SetEntry(Table, 1, 0x05, 0, 2 * LOGICAL_SPAN);
    CheckRead("container points at the previous table", FALSE, 2, READS_WITH_SLACK);
    CheckRead("container points at the previous table, recognized", TRUE, 2, READS_WITH_SLACK);

    /* A logical drive that ends past the extended partition (tables rounded to cylinders by older
       partitioners): it and the drives after it are still returned, as before the bound */
    BuildChain(3);
    FindTable(EXTENDED_START)->Length[0] = LOGICAL_SPAN - 1 + 63;
    FindTable(EXTENDED_START + 2 * LOGICAL_SPAN)->Length[0] = LOGICAL_SPAN - 1 + 63;
    CheckCount("logical drives past their span and past the extended partition", 3, READS_WITH_SLACK);

    /* A partition entry far outside the extended partition does not end the walk either */
    BuildChain(3);
    FindTable(EXTENDED_START + LOGICAL_SPAN)->Length[0] = 0xFFFFF000;
    CheckCount("entry outside the extended partition", 3, READS_WITH_SLACK);

    /* A chain whose records are not in disk order: second record last on the disk, third first */
    BuildChain(3);
    Table = FindTable(EXTENDED_START);
    SetEntry(Table, 1, 0x05, 2 * LOGICAL_SPAN, LOGICAL_SPAN);
    Table = FindTable(EXTENDED_START + 2 * LOGICAL_SPAN);
    SetEntry(Table, 1, 0x05, LOGICAL_SPAN, LOGICAL_SPAN);
    Table = FindTable(EXTENDED_START + LOGICAL_SPAN);
    SetEntry(Table, 1, 0, 0, 0);
    CheckCount("records not in disk order", 3, READS_WITH_SLACK);

    /* A container entry that points past the end of the disk ends the walk there */
    BuildChain(3);
    FindTable(EXTENDED_START + LOGICAL_SPAN)->Start[1] = 0xFFFFFF00;
    CheckCount("container past the end of the disk", 2, READS_WITH_SLACK);

    /* Three records in a loop: each table is read once */
    BuildChain(3);
    SetEntry(FindTable(EXTENDED_START + 2 * LOGICAL_SPAN), 1, 0x05, 0, LOGICAL_SPAN);
    CheckCount("three records in a loop", 3, 8);

    /* A logical drive whose relative start wraps 32 bits (it would start before the extended partition):
       the start is added in 64 bits and the drive is returned, past the 2 TB mark, the walk goes on */
    BuildChain(3);
    FindTable(EXTENDED_START + LOGICAL_SPAN)->Start[0] = 0xFFFFF000;
    FindTable(EXTENDED_START + LOGICAL_SPAN)->Length[0] = 1000;
    CheckCount("logical drive with a wrapping start", 3, READS_WITH_SLACK);

    /* More tables than the limit: the chain is cut after MAX_TABLES_READ tables, MBR included */
    BuildChain(200);
    CheckRead("200 tables", FALSE, MAX_TABLES_READ - 1, READS_WITH_SLACK);
    BuildChain(MAX_TABLES_READ - 1);
    CheckRead("the most tables", FALSE, MAX_TABLES_READ - 1, READS_WITH_SLACK);

    /* The same walk when a partition type is set */
    CheckSetType();
    BuildChain(1);
    FindTable(EXTENDED_START)->Type[1] = 0x05;
    FindTable(EXTENDED_START)->Start[1] = 0;
    FindTable(EXTENDED_START)->Length[1] = LOGICAL_SPAN;
    Status = IoSetPartitionInformation(FakeDisk, SECTOR_SIZE, 9, 0x07);
    ok_eq_hex(Status, STATUS_BAD_MASTER_BOOT_RECORD);
    ok(ReadCount <= READS_WITH_SLACK, "%lu reads to set a type with a looping chain\n", ReadCount);

    /* The same with a table that holds no partition at all: no entry is ever counted */
    BuildChain(1);
    FindTable(EXTENDED_START)->Type[0] = 0;
    FindTable(EXTENDED_START)->Type[1] = 0x05;
    FindTable(EXTENDED_START)->Start[1] = 0;
    FindTable(EXTENDED_START)->Length[1] = LOGICAL_SPAN;
    Status = IoSetPartitionInformation(FakeDisk, SECTOR_SIZE, 9, 0x07);
    ok_eq_hex(Status, STATUS_BAD_MASTER_BOOT_RECORD);
    ok(ReadCount <= READS_WITH_SLACK, "%lu reads to set a type with a looping chain without partitions\n", ReadCount);

    KmtDriverObject->MajorFunction[IRP_MJ_READ] = SavedRead;
    KmtDriverObject->MajorFunction[IRP_MJ_WRITE] = SavedWrite;
    KmtDriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SavedControl;
    IoDeleteDevice(FakeDisk);
    FakeDisk = NULL;
}

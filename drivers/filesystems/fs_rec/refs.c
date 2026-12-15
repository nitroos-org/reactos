/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "fs_rec.h"

#define REFS_SERVICE L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\ReFS"

NTSTATUS NTAPI FsRecRefsFsControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_OBJECT Target;
    LARGE_INTEGER Offset = {0};
    ULONG Sector;
    PUCHAR Boot = NULL;
    NTSTATUS Status = STATUS_UNRECOGNIZED_VOLUME;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(REFS_SERVICE);
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;

    PAGED_CODE();
    if (Stack->MinorFunction == IRP_MN_LOAD_FILE_SYSTEM)
        return FsRecLoadFileSystem(DeviceObject, REFS_SERVICE);
    if (Stack->MinorFunction != IRP_MN_MOUNT_VOLUME)
        return STATUS_INVALID_DEVICE_REQUEST;
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes)))
        return Status;
    ZwClose(Key);
    if (FsRecIsServiceDisabled(REFS_SERVICE))
        return Status;
    Target = Stack->Parameters.MountVolume.DeviceObject;
    if (FsRecGetDeviceSectorSize(Target, &Sector) && (Sector == 512 || Sector == 4096) &&
        FsRecReadBlock(Target, &Offset, 512, Sector, (PVOID *)&Boot, NULL) &&
        RtlCompareMemory(Boot + 3, "ReFS\0\0\0\0", 8) == 8 &&
        RtlCompareMemory(Boot + 16, "FSRS", 4) == 4)
        Status = STATUS_FS_DRIVER_REQUIRED;
    if (Boot)
        ExFreePool(Boot);
    return Status;
}

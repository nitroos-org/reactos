/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     BootCode support functions.
 * COPYRIGHT:   Copyright 2020 Hermes Belusca-Maito
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

#include "bootcode.h"

#define NDEBUG
#include <debug.h>


/* FUNCTIONS ****************************************************************/

/*
 * The sector size of a disk, partition or volume handle, which takes only
 * whole sectors (4 KiB on a disk with 4 KiB sectors); 0 for a file handle,
 * which takes any length.
 */
ULONG
GetHandleSectorSize(
    IN HANDLE Handle)
{
    IO_STATUS_BLOCK IoStatusBlock;
    DISK_GEOMETRY Geometry;
    NTSTATUS Status;

    Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &IoStatusBlock,
                                   IOCTL_DISK_GET_DRIVE_GEOMETRY,
                                   NULL, 0, &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status))
        return 0;
    if (Geometry.BytesPerSector < SECTORSIZE || (Geometry.BytesPerSector & (Geometry.BytesPerSector - 1)))
        return SECTORSIZE;
    return Geometry.BytesPerSector;
}

/*
 * Reads (Write FALSE) or writes Length bytes at Offset through Handle. On a
 * disk, partition or volume handle the transfer is made of whole sectors:
 * the sectors around a part of one are read first, and a write puts back
 * what it does not change.
 */
static
NTSTATUS
TransferBytes(
    IN HANDLE Handle,
    IN ULONGLONG Offset,
    IN OUT PVOID Buffer,
    IN ULONG Length,
    IN BOOLEAN Write)
{
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    ULONG SectorSize = GetHandleSectorSize(Handle);
    ULONGLONG Start, End;
    ULONG Span;
    PUCHAR Whole;
    NTSTATUS Status;

    if (SectorSize == 0 || ((Offset | Length) & (SectorSize - 1)) == 0)
    {
        FileOffset.QuadPart = Offset;
        if (Write)
            return NtWriteFile(Handle, NULL, NULL, NULL, &IoStatusBlock, Buffer, Length, &FileOffset, NULL);
        return NtReadFile(Handle, NULL, NULL, NULL, &IoStatusBlock, Buffer, Length, &FileOffset, NULL);
    }

    Start = Offset & ~(ULONGLONG)(SectorSize - 1);
    End = (Offset + Length + SectorSize - 1) & ~(ULONGLONG)(SectorSize - 1);
    if (End - Start > MAXULONG)
        return STATUS_INVALID_PARAMETER;
    Span = (ULONG)(End - Start);

    Whole = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, Span);
    if (!Whole)
        return STATUS_INSUFFICIENT_RESOURCES;

    FileOffset.QuadPart = Start;
    Status = NtReadFile(Handle, NULL, NULL, NULL, &IoStatusBlock, Whole, Span, &FileOffset, NULL);
    if (NT_SUCCESS(Status))
    {
        if (Write)
        {
            RtlCopyMemory(Whole + (ULONG)(Offset - Start), Buffer, Length);
            FileOffset.QuadPart = Start;
            Status = NtWriteFile(Handle, NULL, NULL, NULL, &IoStatusBlock, Whole, Span, &FileOffset, NULL);
        }
        else
        {
            RtlCopyMemory(Buffer, Whole + (ULONG)(Offset - Start), Length);
        }
    }

    RtlFreeHeap(ProcessHeap, 0, Whole);
    return Status;
}

NTSTATUS
ReadHandleBytes(
    IN HANDLE Handle,
    IN ULONGLONG Offset,
    OUT PVOID Buffer,
    IN ULONG Length)
{
    return TransferBytes(Handle, Offset, Buffer, Length, FALSE);
}

NTSTATUS
WriteHandleBytes(
    IN HANDLE Handle,
    IN ULONGLONG Offset,
    IN PVOID Buffer,
    IN ULONG Length)
{
    return TransferBytes(Handle, Offset, Buffer, Length, TRUE);
}

NTSTATUS
ReadBootCodeByHandle(
    IN OUT PBOOTCODE BootCodeInfo,
    IN HANDLE FileHandle,
    IN ULONG Length OPTIONAL)
{
    NTSTATUS Status;
    PVOID BootCode;

    ASSERT(BootCodeInfo);

    /* Normalize the bootcode length */
    if (Length == 0 || Length == (ULONG)-1)
        Length = SECTORSIZE;

    /* Allocate a buffer for the bootcode */
    BootCode = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, Length);
    if (BootCode == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Read the bootcode from the file (or the whole sectors of a disk) into the buffer */
    Status = ReadHandleBytes(FileHandle, 0ULL, BootCode, Length);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(ProcessHeap, 0, BootCode);
        return Status;
    }

    /* Update the bootcode information */
    if (BootCodeInfo->BootCode)
        RtlFreeHeap(ProcessHeap, 0, BootCodeInfo->BootCode);
    BootCodeInfo->BootCode = BootCode;
    /**/ BootCodeInfo->Length = Length; /**/

    return STATUS_SUCCESS;
}

NTSTATUS
ReadBootCodeFromFile(
    IN OUT PBOOTCODE BootCodeInfo,
    IN PUNICODE_STRING FilePath,
    IN ULONG Length OPTIONAL)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE FileHandle;

    ASSERT(BootCodeInfo);

    /* Open the file */
    InitializeObjectAttributes(&ObjectAttributes,
                               FilePath,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&FileHandle,
                        GENERIC_READ | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, // Is FILE_SHARE_WRITE necessary?
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ReadBootCodeByHandle(BootCodeInfo, FileHandle, Length);

    /* Close the file and return */
    NtClose(FileHandle);
    return Status;
}

VOID
FreeBootCode(
    IN OUT PBOOTCODE BootCodeInfo)
{
    ASSERT(BootCodeInfo);

    /* Update the bootcode information */
    if (BootCodeInfo->BootCode)
        RtlFreeHeap(ProcessHeap, 0, BootCodeInfo->BootCode);
    BootCodeInfo->BootCode = NULL;
    /**/ BootCodeInfo->Length = 0; /**/
}

/* EOF */

/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"

ULONGLONG RefsFileNumber(const struct refs_file_id *Id)
{
    return (Id->dir * 0x9e3779b97f4a7c15ULL) ^ Id->number ^ ((ULONGLONG)Id->moved << 63);
}

static VOID Basic(REFS_FILE *File, PFILE_BASIC_INFORMATION Info)
{
    struct refs_record *Record = &File->Entry.rec;
    Info->CreationTime.QuadPart = Record->t.creation;
    Info->LastAccessTime.QuadPart = Record->t.access;
    Info->LastWriteTime.QuadPart = Record->t.write;
    Info->ChangeTime.QuadPart = Record->t.change;
    Info->FileAttributes = Record->attributes;
}

static VOID Standard(REFS_FILE *File, PFILE_STANDARD_INFORMATION Info)
{
    Info->AllocationSize.QuadPart = File->Entry.rec.alloc_size;
    Info->EndOfFile = File->Header.FileSize;
    Info->NumberOfLinks = File->Entry.rec.link_count;
    Info->Directory = File->Entry.is_dir;
}

typedef struct
{
    PUCHAR Buffer;
    ULONG Length, Used, Last;
    NTSTATUS Status;
} STREAM_LIST;

static int Stream(void *Context, const struct refs_stream_ent *Entry)
{
    STREAM_LIST *List = Context;
    ULONG Start = ALIGN_UP_BY(List->Used, 8), Name = Entry->name_len * 2;
    ULONG Bytes = FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) + Name + 14;
    PFILE_STREAM_INFORMATION Row;
    if (Entry->snapshot)
        return 0;
    if (Start < List->Used || Start > List->Length || Bytes > List->Length - Start)
    {
        List->Status = STATUS_BUFFER_OVERFLOW;
        return REFS_ITER_STOP;
    }
    if (Start)
        *(PULONG)(List->Buffer + List->Last) = Start - List->Last;
    Row = (PFILE_STREAM_INFORMATION)(List->Buffer + Start);
    Row->StreamNameLength = Name + 14;
    Row->StreamSize.QuadPart = Entry->size;
    Row->StreamAllocationSize.QuadPart = Entry->size;
    Row->StreamName[0] = L':';
    if (Name)
        RtlCopyMemory(Row->StreamName + 1, Entry->name, Name);
    RtlCopyMemory(Row->StreamName + Entry->name_len + 1, L":$DATA", 12);
    List->Last = Start;
    List->Used = Start + Bytes;
    return 0;
}

static NTSTATUS Streams(REFS_FILE *File, PIRP Irp, ULONG Length)
{
    STREAM_LIST List = {Irp->AssociatedIrp.SystemBuffer, Length, 0, 0, STATUS_SUCCESS};
    struct refs_stream_ent Data = {0};
    int Error;
    if (!File->Entry.is_dir)
    {
        Data.size = File->Entry.rec.size;
        if (Stream(&List, &Data))
            return List.Status;
        ((PFILE_STREAM_INFORMATION)List.Buffer)->StreamAllocationSize.QuadPart = File->Entry.rec.alloc_size;
    }
    ExAcquireResourceExclusiveLite(&File->Volume->Gate, TRUE);
    Error = refs_stream_list(File->Volume->Namespace, &File->Entry, Stream, &List);
    ExReleaseResourceLite(&File->Volume->Gate);
    if (Error && NT_SUCCESS(List.Status))
        return RefsStatus(Error);
    Irp->IoStatus.Information = List.Used;
    return List.Status;
}

static NTSTATUS CopyTail(PIRP Irp, ULONG Length, ULONG Fixed, const void *Data, ULONG Bytes)
{
    ULONG Copy = min(Length - Fixed, Bytes);
    RtlCopyMemory((PUCHAR)Irp->AssociatedIrp.SystemBuffer + Fixed, Data, Copy);
    Irp->IoStatus.Information = Fixed + Copy;
    return Copy == Bytes ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

#define FIXED(Type) do { if (Length < sizeof(Type)) return STATUS_BUFFER_TOO_SMALL; \
                         Irp->IoStatus.Information = sizeof(Type); } while (0)

NTSTATUS RefsQuery(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    ULONG Length = Stack->Parameters.QueryFile.Length;
    ULONG Class = Stack->Parameters.QueryFile.FileInformationClass;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    PFILE_OBJECT Object = Stack->FileObject;
    REFS_HANDLE *Handle = Object->FsContext2;
    ULONG Offset;
    if (!Buffer || File->Raw)
        return STATUS_INVALID_PARAMETER;
    if (Class == FileAllInformation)
    {
        PFILE_ALL_INFORMATION All = Buffer;
        Offset = FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation.FileName);
        if (Length < Offset)
            return STATUS_BUFFER_TOO_SMALL;
        /*
         * Every field is set: the I/O manager fills access, mode and alignment before it sends the request
         * (NtQueryInformationFile, as fastfat expects: it leaves them out too), this fills the rest and zeroes Ea.
         */
        RtlZeroMemory(All, FIELD_OFFSET(FILE_ALL_INFORMATION, AccessInformation));
        Basic(File, &All->BasicInformation);
        Standard(File, &All->StandardInformation);
        All->InternalInformation.IndexNumber.QuadPart = RefsFileNumber(&File->Id);
        All->PositionInformation.CurrentByteOffset = Object->CurrentByteOffset;
        All->NameInformation.FileNameLength = Handle->Path.Length;
        return CopyTail(Irp, Length, Offset, Handle->Path.Buffer, Handle->Path.Length);
    }
    RtlZeroMemory(Buffer, Length);
    switch (Class)
    {
        case FileBasicInformation:
            FIXED(FILE_BASIC_INFORMATION);
            Basic(File, Buffer);
            break;
        case FileStandardInformation:
            FIXED(FILE_STANDARD_INFORMATION);
            Standard(File, Buffer);
            break;
        case FileInternalInformation:
            FIXED(FILE_INTERNAL_INFORMATION);
            ((PFILE_INTERNAL_INFORMATION)Buffer)->IndexNumber.QuadPart = RefsFileNumber(&File->Id);
            break;
        case FileEaInformation:
            FIXED(FILE_EA_INFORMATION);
            break;
        case FileNameInformation:
        case 48:
            Offset = FIELD_OFFSET(FILE_NAME_INFORMATION, FileName);
            if (Length < Offset)
                return STATUS_BUFFER_TOO_SMALL;
            ((PFILE_NAME_INFORMATION)Buffer)->FileNameLength = Handle->Path.Length;
            return CopyTail(Irp, Length, Offset, Handle->Path.Buffer, Handle->Path.Length);
        case FilePositionInformation:
            FIXED(FILE_POSITION_INFORMATION);
            ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset = Object->CurrentByteOffset;
            break;
        case FileAttributeTagInformation:
            FIXED(FILE_ATTRIBUTE_TAG_INFORMATION);
            ((PFILE_ATTRIBUTE_TAG_INFORMATION)Buffer)->FileAttributes = File->Entry.rec.attributes;
            ((PFILE_ATTRIBUTE_TAG_INFORMATION)Buffer)->ReparseTag = refs_entry_tag(&File->Entry);
            break;
        case FileNetworkOpenInformation:
        {
            PFILE_NETWORK_OPEN_INFORMATION Net = Buffer;
            struct refs_record *Record = &File->Entry.rec;
            FIXED(FILE_NETWORK_OPEN_INFORMATION);
            Net->CreationTime.QuadPart = Record->t.creation;
            Net->LastWriteTime.QuadPart = Record->t.write;
            Net->LastAccessTime.QuadPart = Record->t.access;
            Net->ChangeTime.QuadPart = Record->t.change;
            Net->AllocationSize.QuadPart = Record->alloc_size;
            Net->EndOfFile = File->Header.FileSize;
            Net->FileAttributes = Record->attributes;
            break;
        }
        case FileStreamInformation:
            return Streams(File, Irp, Length);
        default:
            return STATUS_INVALID_INFO_CLASS;
    }
    return STATUS_SUCCESS;
}

NTSTATUS RefsQueryVolume(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.QueryVolume.Length, Fixed;
    struct refs_vbr *Geometry = &Volume->Core->vbr;
    ULONG Sectors = Geometry->cluster_size / Geometry->sector_size;
    if (!Buffer)
        return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Buffer, Length);
    switch (Stack->Parameters.QueryVolume.FsInformationClass)
    {
        case FileFsVolumeInformation:
        {
            PFILE_FS_VOLUME_INFORMATION Info = Buffer;
            Fixed = FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel);
            if (Length < Fixed)
                return STATUS_BUFFER_TOO_SMALL;
            Info->VolumeSerialNumber = Volume->Vpb->SerialNumber;
            Info->VolumeLabelLength = Volume->Vpb->VolumeLabelLength;
            return CopyTail(Irp, Length, Fixed, Volume->Vpb->VolumeLabel, Info->VolumeLabelLength);
        }
        /* The total from the boot sector; available 0 (left zeroed): nothing can be written to this mount */
        case FileFsSizeInformation:
        {
            PFILE_FS_SIZE_INFORMATION Info = Buffer;
            FIXED(FILE_FS_SIZE_INFORMATION);
            Info->TotalAllocationUnits.QuadPart = Geometry->clusters;
            Info->SectorsPerAllocationUnit = Sectors;
            Info->BytesPerSector = Geometry->sector_size;
            break;
        }
        case FileFsFullSizeInformation:
        {
            PFILE_FS_FULL_SIZE_INFORMATION Info = Buffer;
            FIXED(FILE_FS_FULL_SIZE_INFORMATION);
            Info->TotalAllocationUnits.QuadPart = Geometry->clusters;
            Info->SectorsPerAllocationUnit = Sectors;
            Info->BytesPerSector = Geometry->sector_size;
            break;
        }
        case FileFsDeviceInformation:
        {
            PFILE_FS_DEVICE_INFORMATION Info = Buffer;
            FIXED(FILE_FS_DEVICE_INFORMATION);
            Info->DeviceType = FILE_DEVICE_DISK;
            Info->Characteristics = ((PDEVICE_OBJECT)Volume->Disk.Target)->Characteristics | FILE_READ_ONLY_DEVICE;
            break;
        }
        case FileFsAttributeInformation:
        {
            PFILE_FS_ATTRIBUTE_INFORMATION Info = Buffer;
            Fixed = FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName);
            if (Length < Fixed)
                return STATUS_BUFFER_TOO_SMALL;
            /* No FILE_SUPPORTS_HARD_LINKS: ReFS 3.4 volumes refuse a second link */
            Info->FileSystemAttributes = FILE_READ_ONLY_VOLUME | FILE_CASE_PRESERVED_NAMES |
                FILE_UNICODE_ON_DISK | FILE_PERSISTENT_ACLS | FILE_SUPPORTS_REPARSE_POINTS |
                FILE_SUPPORTS_SPARSE_FILES;
            Info->MaximumComponentNameLength = REFS_NS_NAME_MAX;
            Info->FileSystemNameLength = 8;
            return CopyTail(Irp, Length, Fixed, L"ReFS", 8);
        }
        default:
            return STATUS_INVALID_INFO_CLASS;
    }
    return STATUS_SUCCESS;
}

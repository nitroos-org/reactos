/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"

NTSTATUS RefsReparse(REFS_VOLUME *Volume, const struct refs_entry *Entry, PIRP Irp,
                     ULONG Length, BOOLEAN Follow)
{
    struct refs_reparse Data;
    PREPARSE_DATA_BUFFER Copy;
    NTSTATUS Status = STATUS_SUCCESS;
    int Error;
    if (!refs_entry_tag(Entry))
        return STATUS_NOT_A_REPARSE_POINT;
    Error = refs_reparse_read(Volume->Namespace, Entry, &Data);
    if (Error)
        return RefsStatus(Error);
    if (Data.buf_len > MAXIMUM_REPARSE_DATA_BUFFER_SIZE || Data.tag != refs_entry_tag(Entry))
        Status = STATUS_IO_REPARSE_DATA_INVALID;
    else if (Follow)
    {
        Copy = ExAllocatePoolWithTag(PagedPool, Data.buf_len, REFS_TAG);
        if (!Copy)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else
        {
            RtlCopyMemory(Copy, Data.buf, Data.buf_len);
            Copy->Reserved = (USHORT)Length;
            Irp->Tail.Overlay.AuxiliaryBuffer = (PCHAR)Copy;
            Irp->IoStatus.Information = Data.tag;
            Status = STATUS_REPARSE;
        }
    }
    else if (Length < Data.buf_len)
        Status = STATUS_BUFFER_TOO_SMALL;
    else
    {
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Data.buf, Data.buf_len);
        Irp->IoStatus.Information = Data.buf_len;
    }
    refs_reparse_free(&Data);
    return Status;
}

static NTSTATUS Resolve(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack,
                        REFS_HANDLE *Handle, struct refs_entry *Entry, WCHAR *Name)
{
    PFILE_OBJECT Object = Stack->FileObject, Related = Object->RelatedFileObject;
    UNICODE_STRING Path = Object->FileName;
    ULONG Position = 0, Units = Path.Length / sizeof(WCHAR), Prefix = 0;
    ULONG Options = Stack->Parameters.Create.Options;
    REFS_HANDLE *Parent = NULL;
    NTSTATUS Status;
    int Error;
    if (Path.Length & 1)
        return STATUS_OBJECT_NAME_INVALID;
    if (Related)
    {
        REFS_FILE *Base = Related->FsContext;
        Parent = Related->FsContext2;
        if (!Base || !Parent || Base->Volume != Volume || !Base->Entry.is_dir ||
            (Units && Path.Buffer[0] == L'\\'))
            return STATUS_OBJECT_PATH_NOT_FOUND;
        *Entry = Base->Entry;
        Prefix = Parent->Path.Length;
    }
    else if (Units)
    {
        if (Path.Buffer[0] != L'\\')
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        Position++;
        Entry->dir_id = REFS_NS_ROOT;
        Entry->is_dir = true;
        Error = refs_ns_stat_dir(Volume->Namespace, Entry->dir_id, &Entry->rec);
        if (Error)
            return RefsStatus(Error);
    }
    if (Prefix + Path.Length > MAXUSHORT - 4)
        return STATUS_NAME_TOO_LONG;
    Handle->Path.MaximumLength = Prefix + Path.Length + 4;
    Handle->Path.Buffer = refs_zalloc(Handle->Path.MaximumLength);
    if (!Handle->Path.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Parent)
        RtlCopyUnicodeString(&Handle->Path, &Parent->Path);
    else if (Units)
        RtlAppendUnicodeToString(&Handle->Path, L"\\");
    while (Position < Units)
    {
        ULONG Start = Position;
        PSECURITY_DESCRIPTOR Security;
        u64 Directory = Entry->dir_id;
        if (!Entry->is_dir)
            return STATUS_OBJECT_PATH_NOT_FOUND;
        while (Position < Units && Path.Buffer[Position] != L'\\')
        {
            if (!Path.Buffer[Position] || Path.Buffer[Position] == L'/' || Path.Buffer[Position] == L':')
                return STATUS_OBJECT_NAME_INVALID;
            Position++;
        }
        if (Position == Start || Position - Start > REFS_NS_NAME_MAX)
            return STATUS_OBJECT_NAME_INVALID;
        Status = RefsGetSecurity(Volume, &Entry->rec, &Security);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = RefsAccess(Irp, Stack, Security, TRUE);
        refs_free(Security);
        if (!NT_SUCCESS(Status))
            return Status;
        Error = refs_ns_lookup(Volume->Namespace, Directory, (u8 *)(Path.Buffer + Start),
                               Position - Start, Entry, (u8 *)Name);
        if (Error == -ENOENT && Position < Units)
            return STATUS_OBJECT_PATH_NOT_FOUND;
        if (Error || Entry->rec_err)
            return RefsStatus(Error ? Error : Entry->rec_err);
        if (Entry->name_len != Position - Start || !Entry->name)
            return STATUS_FILE_CORRUPT_ERROR;
        if (Handle->Path.Length > sizeof(WCHAR))
            RtlAppendUnicodeToString(&Handle->Path, L"\\");
        RtlCopyMemory((PUCHAR)Handle->Path.Buffer + Handle->Path.Length, Name, Entry->name_len * 2);
        Handle->Path.Length += Entry->name_len * 2;
        if (refs_entry_ftype(Entry) == REFS_FT_LINK &&
            (Position < Units || !(Options & FILE_OPEN_REPARSE_POINT)))
        {
            Status = RefsGetSecurity(Volume, &Entry->rec, &Security);
            if (!NT_SUCCESS(Status))
                return Status;
            Status = RefsAccess(Irp, Stack, Security, Position < Units);
            refs_free(Security);
            if (!NT_SUCCESS(Status))
                return Status;
            return RefsReparse(Volume, Entry, Irp, (Units - Position) * 2, TRUE);
        }
        if (Position < Units && !Entry->is_dir)
            return STATUS_NOT_A_DIRECTORY;
        Position++;
    }
    if (Entry->is_dir && (Options & FILE_NON_DIRECTORY_FILE))
        return STATUS_FILE_IS_A_DIRECTORY;
    if (!Entry->is_dir && (Options & FILE_DIRECTORY_FILE))
        return STATUS_NOT_A_DIRECTORY;
    return STATUS_SUCCESS;
}

static REFS_FILE *FindFile(REFS_VOLUME *Volume, const struct refs_file_id *Id, BOOLEAN Raw)
{
    PLIST_ENTRY Link;
    for (Link = Volume->Files.Flink; Link != &Volume->Files; Link = Link->Flink)
    {
        REFS_FILE *File = CONTAINING_RECORD(Link, REFS_FILE, Link);
        if (File->Raw == Raw && File->Id.dir == Id->dir && File->Id.number == Id->number &&
            File->Id.moved == Id->moved)
            return File;
    }
    return NULL;
}

static VOID FreeFile(REFS_FILE *File)
{
    RemoveEntryList(&File->Link);
    FsRtlUninitializeFileLock(&File->Locks);
    ExDeleteResourceLite(&File->Paging);
    ExDeleteResourceLite(&File->Resource);
    if (File->Stream)
    {
        RemoveEntryList(&File->StreamLink);
        File->Volume->OpenStreams--;
        refs_stream_close(File->Stream);
    }
    refs_free(File->Security);
    refs_free(File);
}

static NTSTATUS OpenFile(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack, REFS_HANDLE *Handle)
{
    struct refs_entry Entry = {0};
    struct refs_file_id Id;
    WCHAR Name[REFS_NS_NAME_MAX];
    PFILE_OBJECT Object = Stack->FileObject;
    ACCESS_MASK Desired = Stack->Parameters.Create.SecurityContext->DesiredAccess;
    REFS_FILE *File;
    NTSTATUS Status;
    BOOLEAN Raw = !Object->RelatedFileObject && !Object->FileName.Length;
    if (Volume->Gone || Volume->Removing)
        return STATUS_VOLUME_DISMOUNTED;
    if (Volume->LockOwner)
        return STATUS_ACCESS_DENIED;
    Status = Resolve(Volume, Irp, Stack, Handle, &Entry, Name);
    if (Status != STATUS_SUCCESS)
        return Status;
    refs_entry_id(&Entry, &Id);
    File = FindFile(Volume, &Id, Raw);
    if (!File)
    {
        ULONGLONG Size = Raw ? Volume->Disk.Device.size : Entry.rec.size;
        if (Size > MAXLONGLONG - PAGE_SIZE)
            return STATUS_FILE_TOO_LARGE;
        File = RefsAllocNonPaged(sizeof(*File));
        if (!File)
            return STATUS_INSUFFICIENT_RESOURCES;
        File->Header.NodeTypeCode = 0x5246;
        File->Header.NodeByteSize = sizeof(*File);
        File->Header.Resource = &File->Resource;
        File->Header.PagingIoResource = &File->Paging;
        File->Header.IsFastIoPossible = FastIoIsQuestionable;
        File->Header.FileSize.QuadPart = File->Header.ValidDataLength.QuadPart = Size;
        File->Header.AllocationSize.QuadPart = (Size + PAGE_SIZE - 1) & ~((ULONGLONG)PAGE_SIZE - 1);
        ExInitializeResourceLite(&File->Resource);
        ExInitializeResourceLite(&File->Paging);
        FsRtlInitializeFileLock(&File->Locks, NULL, NULL);
        File->Entry = Entry;
        if (Entry.name_len)
            RtlCopyMemory(File->Name, Entry.name, Entry.name_len * sizeof(WCHAR));
        File->Entry.name = (u8 *)File->Name;
        File->Id = Id;
        File->Raw = Raw;
        File->Volume = Volume;
        InsertTailList(&Volume->Files, &File->Link);
        Status = Raw ? RefsDeviceSecurity(Volume, &File->Security) : RefsGetSecurity(Volume, &Entry.rec, &File->Security);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }
    Status = RefsAccess(Irp, Stack, File->Security, FALSE);
    if (!NT_SUCCESS(Status))
        goto Failed;
    if (Desired & MAXIMUM_ALLOWED)
        Desired = (Desired & ~MAXIMUM_ALLOWED) | Stack->Parameters.Create.SecurityContext->AccessState->PreviouslyGrantedAccess;
    Status = IoCheckShareAccess(Desired, Stack->Parameters.Create.ShareAccess, Object, &File->Sharing, TRUE);
    if (!NT_SUCCESS(Status))
        goto Failed;
    if (Raw)
        Handle->ManageVolume = RefsManageVolume(Volume, Irp, Stack);
    File->References++;
    Volume->Handles++;
    InterlockedIncrement(&Volume->Pins);
    Object->FsContext = File;
    Object->FsContext2 = Handle;
    Object->SectionObjectPointer = &File->Sections;
    Object->Vpb = Volume->Vpb;
    if (!Raw && !Entry.is_dir && !(Object->Flags & FO_NO_INTERMEDIATE_BUFFERING))
        Object->Flags |= FO_CACHE_SUPPORTED;
    Irp->IoStatus.Information = FILE_OPENED;
    return STATUS_SUCCESS;
Failed:
    if (!File->References)
        FreeFile(File);
    return Status;
}

static VOID FreeHandle(REFS_HANDLE *Handle)
{
    refs_free(Handle->Pattern.Buffer);
    refs_free(Handle->Path.Buffer);
    refs_free(Handle);
}

NTSTATUS RefsCreate(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    ULONG Options = Stack->Parameters.Create.Options;
    PFILE_OBJECT Object = Stack->FileObject;
    ACCESS_MASK Refused = REFS_WRITE_MASK;
    REFS_HANDLE *Handle;
    NTSTATUS Status;
    if (!Object->RelatedFileObject && !Object->FileName.Length)
        Refused &= ~REFS_RAW_WRITE_OK;
    if ((Options >> 24) != FILE_OPEN || (Options & FILE_DELETE_ON_CLOSE) ||
        (Stack->Parameters.Create.SecurityContext->DesiredAccess & Refused) ||
        (Stack->Flags & SL_OPEN_TARGET_DIRECTORY))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if ((Options & FILE_OPEN_BY_FILE_ID) || (Stack->Flags & SL_OPEN_PAGING_FILE))
        return STATUS_NOT_SUPPORTED;
    Handle = refs_zalloc(sizeof(*Handle));
    if (!Handle)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    Status = OpenFile(Volume, Irp, Stack, Handle);
    ExReleaseResourceLite(&Volume->Gate);
    if (Status != STATUS_SUCCESS)
        FreeHandle(Handle);
    return Status;
}

/*
 * The cache and the data section of a file of a dismounted volume, so that they let go of the file object they hold and the
 * volume can be torn down (Reap): called without the volume gate, from a request that pins the volume.  A section still mapped
 * stays (MmForceSectionClosed refuses it) until its last view goes and the next cleanup or dismount purges it.
 */
VOID RefsPurgeFile(REFS_FILE *File)
{
    CcPurgeCacheSection(&File->Sections, NULL, 0, FALSE);
    MmForceSectionClosed(&File->Sections, TRUE);
}

VOID RefsPurgeFiles(REFS_VOLUME *Volume)
{
    REFS_FILE **List = NULL;
    PLIST_ENTRY Link;
    ULONG Count = 0, Index;

    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    for (Link = Volume->Files.Flink; Link != &Volume->Files; Link = Link->Flink)
        Count++;
    if (Count)
        List = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*List), REFS_TAG);
    Count = 0;
    if (List)
        for (Link = Volume->Files.Flink; Link != &Volume->Files; Link = Link->Flink)
        {
            List[Count] = CONTAINING_RECORD(Link, REFS_FILE, Link);
            List[Count++]->References++;    /* kept while the purge may close file objects (RefsClose) */
        }
    ExReleaseResourceLite(&Volume->Gate);
    for (Index = 0; Index < Count; Index++)
        if (!List[Index]->Raw && !List[Index]->Entry.is_dir)
            RefsPurgeFile(List[Index]);
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    for (Index = 0; Index < Count; Index++)
        if (!--List[Index]->References)
            FreeFile(List[Index]);
    ExReleaseResourceLite(&Volume->Gate);
    if (List)
        ExFreePoolWithTag(List, REFS_TAG);
}

VOID RefsCleanup(REFS_VOLUME *Volume, PIRP Irp, PFILE_OBJECT Object)
{
    REFS_FILE *File = Object->FsContext;
    REFS_HANDLE *Handle = Object->FsContext2;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    if (!Handle->Cleaned)
    {
        Handle->Cleaned = TRUE;
        Volume->Handles--;
        if (Volume->LockOwner == Object)
            Volume->LockOwner = NULL;
        IoRemoveShareAccess(Object, &File->Sharing);
    }
    ExReleaseResourceLite(&Volume->Gate);
    if (File->Entry.is_dir)
        FsRtlNotifyCleanup(Volume->NotifySync, &Volume->Notifications, Handle);
    else
        FsRtlFastUnlockAll(&File->Locks, Object, IoGetRequestorProcess(Irp), NULL);
    if (Object->PrivateCacheMap)
        CcUninitializeCacheMap(Object, NULL, NULL);
    /* the volume is gone (dismounted, removed): its cache and section go with the handle (RefsPurgeFile) */
    if (Volume->Gone && !File->Raw && !File->Entry.is_dir)
        RefsPurgeFile(File);
    Object->Flags |= FO_CLEANUP_COMPLETE;
}

VOID RefsClose(REFS_VOLUME *Volume, PFILE_OBJECT Object)
{
    REFS_FILE *File = Object->FsContext;
    FreeHandle(Object->FsContext2);
    Object->FsContext2 = Object->FsContext = NULL;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    if (!--File->References)
        FreeFile(File);
    ExReleaseResourceLite(&Volume->Gate);
    RefsUnpin(Volume);
}

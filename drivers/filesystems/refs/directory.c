/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"

typedef struct
{
    REFS_HANDLE *Handle;
    REFS_VOLUME *Volume;
    FILE_INFORMATION_CLASS Class;
    PUCHAR Buffer;
    ULONG Length, Used, Last, Header, Index;
    BOOLEAN Single;
    NTSTATUS Status;
} ENUMERATION;

static ULONG HeaderSize(FILE_INFORMATION_CLASS Class)
{
    switch (Class)
    {
        case FileNamesInformation: return FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName);
        case FileDirectoryInformation: return FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName);
        case FileFullDirectoryInformation: return FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName);
        case FileBothDirectoryInformation: return FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName);
        case FileIdFullDirectoryInformation: return FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName);
        case FileIdBothDirectoryInformation: return FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName);
        default: return 0;
    }
}

static int Emit(void *Context, const struct refs_entry *Entry)
{
    ENUMERATION *Enum = Context;
    ULONG Start = ALIGN_UP_BY(Enum->Used, 8), Bytes = Entry->name_len * sizeof(WCHAR), Copied;
    UNICODE_STRING Name = {Bytes, Bytes, (PWSTR)Entry->name};
    PFILE_DIRECTORY_INFORMATION Row;
    struct refs_file_id Id;
    BOOLEAN Match = FALSE;
    ULONG Index = Enum->Index++;
    if (Index < Enum->Handle->Index)
        return 0;
    if (Entry->rec_err)
        return Entry->rec_err;
    if (!Bytes || Entry->name_len > REFS_NS_NAME_MAX)
        return -EINVAL;
    for (ULONG Unit = 0; Unit < Entry->name_len; Unit++)
        if (!Name.Buffer[Unit] || Name.Buffer[Unit] == L'\\' || Name.Buffer[Unit] == L'/' || Name.Buffer[Unit] == L':')
            return -EINVAL;
    _SEH2_TRY
    {
        Match = FsRtlIsNameInExpression(&Enum->Handle->Pattern, &Name, TRUE, Enum->Volume->Namespace->upcase);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Enum->Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Enum->Status))
        return REFS_ITER_STOP;
    if (!Match)
    {
        Enum->Handle->Index = Enum->Index;
        return 0;
    }
    if (Start < Enum->Used || Start > Enum->Length || Enum->Length - Start < Enum->Header ||
        (Start && Bytes > Enum->Length - Start - Enum->Header))
        return REFS_ITER_STOP;
    Copied = min(Bytes, Enum->Length - Start - Enum->Header);
    Row = (PFILE_DIRECTORY_INFORMATION)(Enum->Buffer + Start);
    RtlZeroMemory(Enum->Buffer + Enum->Used, Start - Enum->Used + Enum->Header);
    if (Start)
        *(PULONG)(Enum->Buffer + Enum->Last) = Start - Enum->Last;
    Row->FileIndex = Index;
    if (Enum->Class == FileNamesInformation)
        ((PFILE_NAMES_INFORMATION)Row)->FileNameLength = Bytes;
    else
    {
        Row->FileNameLength = Bytes;
        Row->CreationTime.QuadPart = Entry->rec.t.creation;
        Row->LastAccessTime.QuadPart = Entry->rec.t.access;
        Row->LastWriteTime.QuadPart = Entry->rec.t.write;
        Row->ChangeTime.QuadPart = Entry->rec.t.change;
        Row->EndOfFile.QuadPart = Entry->rec.size;
        Row->AllocationSize.QuadPart = Entry->rec.alloc_size;
        Row->FileAttributes = Entry->rec.attributes;
        if (Enum->Class != FileDirectoryInformation)
            ((PFILE_FULL_DIR_INFORMATION)Row)->EaSize = refs_entry_tag(Entry);
        refs_entry_id(Entry, &Id);
        if (Enum->Class == FileIdFullDirectoryInformation)
            ((PFILE_ID_FULL_DIR_INFORMATION)Row)->FileId.QuadPart = RefsFileNumber(&Id);
        if (Enum->Class == FileIdBothDirectoryInformation)
            ((PFILE_ID_BOTH_DIR_INFORMATION)Row)->FileId.QuadPart = RefsFileNumber(&Id);
    }
    RtlCopyMemory(Enum->Buffer + Start + Enum->Header, Entry->name, Copied);
    Enum->Used = Start + Enum->Header + Copied;
    Enum->Last = Start;
    if (Copied < Bytes)
    {
        Enum->Status = STATUS_BUFFER_OVERFLOW;
        return REFS_ITER_STOP;
    }
    Enum->Handle->Index = Enum->Index;
    return Enum->Single ? REFS_ITER_STOP : 0;
}

static NTSTATUS Enumerate(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack, ENUMERATION *Enum)
{
    REFS_HANDLE *Handle = Enum->Handle;
    PUNICODE_STRING Pattern = Stack->Parameters.QueryDirectory.FileName;
    UNICODE_STRING All = RTL_CONSTANT_STRING(L"*");
    BOOLEAN First = !Handle->Started;
    int Error;
    if (!Handle->Pattern.Buffer)
    {
        if (!Pattern || !Pattern->Length)
            Pattern = &All;
        if ((Pattern->Length & 1) || Pattern->Length > 2 * REFS_NS_NAME_MAX)
            return STATUS_OBJECT_NAME_INVALID;
        Handle->Pattern.Buffer = refs_alloc(Pattern->Length);
        if (!Handle->Pattern.Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        Handle->Pattern.Length = Handle->Pattern.MaximumLength = Pattern->Length;
        for (ULONG Index = 0; Index < Pattern->Length / 2; Index++)
            Handle->Pattern.Buffer[Index] = Enum->Volume->Namespace->upcase[Pattern->Buffer[Index]];
    }
    if (Stack->Flags & SL_RESTART_SCAN)
        Handle->Index = 0;
    if (Stack->Flags & SL_INDEX_SPECIFIED)
        Handle->Index = Stack->Parameters.QueryDirectory.FileIndex;
    Error = refs_ns_list(Enum->Volume->Namespace, File->Entry.dir_id, REFS_NS_INFO, Emit, Enum);
    /*
     * An error of the core (a damaged directory page, a record that does not parse) fails the query.  Rows already placed
     * in the buffer by this call are returned first: the handle's index is past them, so the next query starts at the
     * entry that failed, meets the same error with no row before it and fails with it.
     */
    if (Error && !Enum->Used)
        return RefsStatus(Error);
    Handle->Started = TRUE;
    Irp->IoStatus.Information = Enum->Used;
    if (!NT_SUCCESS(Enum->Status))
        return Enum->Status;
    if (!Enum->Used)
        return First ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
    return STATUS_SUCCESS;
}

NTSTATUS RefsDirectory(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    REFS_VOLUME *Volume = File->Volume;
    REFS_HANDLE *Handle = Stack->FileObject->FsContext2;
    ENUMERATION Enum = {0};
    NTSTATUS Status;
    if (!File->Entry.is_dir || !Handle)
        return STATUS_NOT_A_DIRECTORY;
    if (Stack->MinorFunction == IRP_MN_NOTIFY_CHANGE_DIRECTORY)
    {
        Status = STATUS_PENDING;
        _SEH2_TRY
        {
            FsRtlNotifyFullChangeDirectory(Volume->NotifySync, &Volume->Notifications, Handle,
                                           (PSTRING)&Handle->Path, BooleanFlagOn(Stack->Flags, SL_WATCH_TREE),
                                           FALSE, Stack->Parameters.NotifyDirectory.CompletionFilter,
                                           Irp, NULL, NULL);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        return Status;
    }
    if (Stack->MinorFunction != IRP_MN_QUERY_DIRECTORY)
        return STATUS_INVALID_DEVICE_REQUEST;
    Enum.Volume = Volume;
    Enum.Handle = Handle;
    Enum.Class = Stack->Parameters.QueryDirectory.FileInformationClass;
    Enum.Length = Stack->Parameters.QueryDirectory.Length;
    Enum.Header = HeaderSize(Enum.Class);
    Enum.Single = BooleanFlagOn(Stack->Flags, SL_RETURN_SINGLE_ENTRY);
    if (!Enum.Header)
        return STATUS_INVALID_INFO_CLASS;
    if (Enum.Length < Enum.Header)
        return STATUS_INFO_LENGTH_MISMATCH;
    Status = RefsMapBuffer(Irp, Enum.Length, (PVOID *)&Enum.Buffer);
    if (!NT_SUCCESS(Status))
        return Status;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    Status = Volume->Gone ? STATUS_VOLUME_DISMOUNTED : Enumerate(File, Irp, Stack, &Enum);
    ExReleaseResourceLite(&Volume->Gate);
    return Status;
}

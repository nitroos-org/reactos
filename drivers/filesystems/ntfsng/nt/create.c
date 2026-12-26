/*
 * PROJECT:     ReactOS NTFS-NG file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IRP_MJ_CREATE, IRP_MJ_CLEANUP (delete on last close), IRP_MJ_CLOSE
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ntfsng.h"

/* MFT records below this are the NTFS metadata files ($MFT, $LogFile, ...). */
#define NG_FIRST_USER_FILE 16

/* LongPath: the stored spelling of Path, or NULL when it is Path. */
static PNG_CCB NgAllocateCcb(PCUNICODE_STRING Path, PCUNICODE_STRING LongPath)
{
    PNG_CCB Ccb = ExAllocatePoolWithTag(PagedPool, sizeof(NG_CCB), TAG_NTFSNG);
    if (!Ccb)
        return NULL;
    RtlZeroMemory(Ccb, sizeof(*Ccb));
    InitializeListHead(&Ccb->FcbLinks);
    Ccb->Path.Buffer = ExAllocatePoolWithTag(PagedPool, Path->Length + sizeof(WCHAR), TAG_NTFSNG);
    if (!Ccb->Path.Buffer)
    {
        ExFreePoolWithTag(Ccb, TAG_NTFSNG);
        return NULL;
    }
    RtlCopyMemory(Ccb->Path.Buffer, Path->Buffer, Path->Length);
    Ccb->Path.Length = Path->Length;
    Ccb->Path.MaximumLength = Path->Length + sizeof(WCHAR);
    Ccb->LongPath = Ccb->Path;
    if (LongPath && (LongPath->Length != Path->Length || !RtlEqualMemory(LongPath->Buffer, Path->Buffer, Path->Length)))
    {
        Ccb->LongPath.Buffer = ExAllocatePoolWithTag(PagedPool, LongPath->Length + sizeof(WCHAR), TAG_NTFSNG);
        if (!Ccb->LongPath.Buffer)
        {
            ExFreePoolWithTag(Ccb->Path.Buffer, TAG_NTFSNG);
            ExFreePoolWithTag(Ccb, TAG_NTFSNG);
            return NULL;
        }
        RtlCopyMemory(Ccb->LongPath.Buffer, LongPath->Buffer, LongPath->Length);
        Ccb->LongPath.Length = LongPath->Length;
        Ccb->LongPath.MaximumLength = LongPath->Length + sizeof(WCHAR);
    }
    return Ccb;
}

/*
 * Puts New, the stored spelling of a name, in place of the OldChars characters at Pos of *Long.  *Long starts as
 * an alias of the buffer Typed and gets its own at the first difference.  A result too long for a UNICODE_STRING
 * keeps the typed spelling of that name.
 */
static NTSTATUS NgSpliceName(PUNICODE_STRING Long, PCWSTR Typed, ULONG Pos, ULONG OldChars, PCWSTR New, ULONG NewChars)
{
    ULONG Bytes, Tail;
    PWCHAR Buffer;

    if (!NewChars || (NewChars == OldChars && RtlEqualMemory(Long->Buffer + Pos, New, NewChars * sizeof(WCHAR))))
        return STATUS_SUCCESS;
    Bytes = Long->Length + NewChars * sizeof(WCHAR) - OldChars * sizeof(WCHAR);
    if (Bytes > MAXUSHORT - sizeof(WCHAR))
        return STATUS_SUCCESS;
    Buffer = ExAllocatePoolWithTag(PagedPool, Bytes + sizeof(WCHAR), TAG_NTFSNG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Tail = Long->Length / sizeof(WCHAR) - Pos - OldChars;
    RtlCopyMemory(Buffer, Long->Buffer, Pos * sizeof(WCHAR));
    RtlCopyMemory(Buffer + Pos, New, NewChars * sizeof(WCHAR));
    RtlCopyMemory(Buffer + Pos + NewChars, Long->Buffer + Pos + OldChars, Tail * sizeof(WCHAR));
    if (Long->Buffer != Typed)
        ExFreePoolWithTag(Long->Buffer, TAG_NTFSNG);
    Long->Buffer = Buffer;
    Long->Length = Long->MaximumLength = (USHORT)Bytes;
    return STATUS_SUCCESS;
}

static VOID NgFreeCcb(PNG_CCB Ccb)
{
    NgFreeDirSnapshot(Ccb);
    while (Ccb->RetiredPaths)
    {
        PVOID *Node = Ccb->RetiredPaths;
        Ccb->RetiredPaths = Node[0];
        ExFreePoolWithTag(Node[1], TAG_NTFSNG);
        if (Node[2])
            ExFreePoolWithTag(Node[2], TAG_NTFSNG);
        ExFreePoolWithTag(Node, TAG_NTFSNG);
    }
    if (Ccb->Pattern.Buffer)
        ExFreePoolWithTag(Ccb->Pattern.Buffer, TAG_NTFSNG);
    if (Ccb->LongPath.Buffer != Ccb->Path.Buffer)
        ExFreePoolWithTag(Ccb->LongPath.Buffer, TAG_NTFSNG);
    if (Ccb->Path.Buffer)
        ExFreePoolWithTag(Ccb->Path.Buffer, TAG_NTFSNG);
    /* NotifyPath shares a buffer of LongPath (current or retired): freed above */
    ExFreePoolWithTag(Ccb, TAG_NTFSNG);
}

/* The chain of Vcb->FcbHash that holds the FCBs of MFT record MftNo. */
static __inline PLIST_ENTRY NgFcbBucket(PNG_VCB Vcb, ULONGLONG MftNo)
{
    return &Vcb->FcbHash[(ULONG)((MftNo * 0x9E3779B97F4A7C15ULL) >> 54) & (NG_FCB_HASH - 1)];
}

/* Takes Fcb off FcbList and its hash chain when it is on them (caller holds FcbListLock). */
VOID NgFcbRemoveLocked(PNG_FCB Fcb)
{
    if (Fcb->IdleLinks.Flink)
    {
        RemoveEntryList(&Fcb->IdleLinks);
        Fcb->IdleLinks.Flink = Fcb->IdleLinks.Blink = NULL;
        Fcb->Vcb->IdleCount--;
    }
    if (Fcb->VcbLinks.Flink)
    {
        RemoveEntryList(&Fcb->VcbLinks);
        RemoveEntryList(&Fcb->HashLinks);
        Fcb->VcbLinks.Flink = Fcb->VcbLinks.Blink = NULL;
        Fcb->HashLinks.Flink = Fcb->HashLinks.Blink = NULL;
    }
}

/*
 * TRUE when Fcb, listed under the record number of file reference Ref, is the FCB of an older file of that record:
 * the record was freed and given to a new file (its sequence number changed) while Mm or Cc kept the old FCB.  A
 * sequence number of 0 (a record another implementation wrote) compares as unknown.
 */
static __inline BOOLEAN NgFcbStale(PNG_FCB Fcb, ULONGLONG Ref)
{
    USHORT Seq = (USHORT)(Ref >> 48), Old = (USHORT)(Fcb->Stat.mft_ref >> 48);
    return Seq && Old && Seq != Old;
}

/*
 * A stale FCB (NgFcbStale) found by a create (FcbListLock held): its file is gone, so it is deleted and leaves the lookup
 * list (its own users keep it until they let go), and the create goes on as if it had not been there.  It has no node
 * (a node it held would have kept the old record in use); one that has is left alone and only skipped.
 */
static VOID NgRetireStaleFcbLocked(PNG_FCB Fcb)
{
    DPRINT1("ntfsng: FCB %p of record %I64x outlived its file (sequence %u)\n", Fcb, Fcb->MftNo,
            (ULONG)(Fcb->Stat.mft_ref >> 48));
    if (Fcb->Node)
        return;
    Fcb->Deleted = TRUE;
    NgFcbRemoveLocked(Fcb);
}

/*
 * Finds the FCB for (MFT record, stream) or inserts Candidate; returns the FCB to use, counted in
 * Opening until the create counts its handle or fails, so a delete of the file's last name sees it.
 * The caller holds CoreLock, the hold in which its walk read the state Candidate was made from: every
 * FCB is listed in such a hold, so a record has one listed FCB per stream, and no size change or
 * unlink (both under CoreLock) can come between the state an FCB was made from and its listing.
 */
static PNG_FCB NgInsertOrFindFcb(PNG_VCB Vcb, PNG_FCB Candidate)
{
    PLIST_ENTRY Entry, Next, Head = NgFcbBucket(Vcb, Candidate->MftNo);
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Head->Flink; Entry != Head; Entry = Next)
    {
        PNG_FCB Fcb = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        Next = Entry->Flink;
        if (Fcb->MftNo == Candidate->MftNo && NgFcbStale(Fcb, Candidate->Stat.mft_ref))
        {
            NgRetireStaleFcbLocked(Fcb);
            continue;
        }
        if (Fcb->MftNo == Candidate->MftNo &&
            RtlEqualUnicodeString(&Fcb->Stream, &Candidate->Stream, TRUE))
        {
            if (Fcb->Deleted)
                DPRINT1("ntfsng: BUG: deleted FCB %p for %I64x still listed\n", Fcb, Fcb->MftNo);
            InterlockedIncrement(&Fcb->RefCount);
            Fcb->Opening++;
            /* In use again: not a candidate for the trim until its next last cleanup. */
            if (Fcb->IdleLinks.Flink)
            {
                RemoveEntryList(&Fcb->IdleLinks);
                Fcb->IdleLinks.Flink = Fcb->IdleLinks.Blink = NULL;
                Vcb->IdleCount--;
            }
            KeReleaseGuardedMutex(&Vcb->FcbListLock);
            return Fcb;
        }
    }
    InsertTailList(&Vcb->FcbList, &Candidate->VcbLinks);
    InsertTailList(Head, &Candidate->HashLinks);
    Candidate->Opening++;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Candidate;
}

/*
 * The FCB of (MFT record, stream) of file reference Ref for an open, counted as NgInsertOrFindFcb counts a found one
 * (RefCount and Opening), or NULL.  The caller holds CoreLock: FcbListLock is taken inside it, the order a last cleanup
 * uses (NgCleanupGated); no path takes CoreLock with FcbListLock held.
 */
static PNG_FCB NgFindFcbForOpen(PNG_VCB Vcb, ULONGLONG Ref, PCUNICODE_STRING Stream)
{
    ULONGLONG MftNo = Ref & 0xffffffffffffULL;
    PLIST_ENTRY Entry, Next, Head = NgFcbBucket(Vcb, MftNo);
    PNG_FCB Found = NULL;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Head->Flink; Entry != Head; Entry = Next)
    {
        PNG_FCB Fcb = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        Next = Entry->Flink;
        if (Fcb->MftNo == MftNo && NgFcbStale(Fcb, Ref))
        {
            NgRetireStaleFcbLocked(Fcb);
            continue;
        }
        if (Fcb->MftNo == MftNo && RtlEqualUnicodeString(&Fcb->Stream, Stream, TRUE))
        {
            InterlockedIncrement(&Fcb->RefCount);
            Fcb->Opening++;
            /* In use again: not a candidate for the trim until its next last cleanup. */
            if (Fcb->IdleLinks.Flink)
            {
                RemoveEntryList(&Fcb->IdleLinks);
                Fcb->IdleLinks.Flink = Fcb->IdleLinks.Blink = NULL;
                Vcb->IdleCount--;
            }
            Found = Fcb;
            break;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Found;
}

/* TRUE when the FCB of (MftNo, unnamed stream) says an open of the file fails or waits (delete pending, the paging file); CoreLock held. */
static BOOLEAN NgFcbBlocksQuery(PNG_VCB Vcb, ULONGLONG MftNo)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    BOOLEAN Blocks = FALSE;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB Fcb = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (Fcb->MftNo == MftNo && Fcb->Stream.Length == 0)
        {
            Blocks = Fcb->Deleted || Fcb->DeletePending || Fcb->IsPagingFile || Fcb->Orphan;
            break;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Blocks;
}

/* SeManageVolumePrivilege, enabled, in the security context of a user-mode open. */
static BOOLEAN NgHasManageVolumePrivilege(PACCESS_STATE As)
{
    PRIVILEGE_SET Privileges;

    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Luid = SeExports->SeManageVolumePrivilege;
    Privileges.Privilege[0].Attributes = 0;
    return SePrivilegeCheck(&Privileges, &As->SubjectSecurityContext, UserMode);
}

/*
 * Whether the opener may manage the volume (read its bitmap, lock, unlock and dismount it) without the
 * privilege: as NTFS on Windows, when the volume device's ACL grants the opener's token both read and
 * write data access, whatever the handle itself was opened for.  An administrator's read-only or even
 * traverse-only volume handle may manage the volume; a non-administrator's handle that the default
 * device ACL lets open (traverse, read attributes, read control) may not, nor may one whose ACL entry
 * gives read or write access alone.  The descriptor is checked on the copy ObGetObjectSecurity makes,
 * not through DeviceObject->SecurityDescriptor, which a change of the device's security replaces.
 */
static BOOLEAN NgVolumeAclGrantsManage(PNG_VCB Vcb, PACCESS_STATE As)
{
    PSECURITY_DESCRIPTOR Sd;
    BOOLEAN Allocated, Granted;
    ACCESS_MASK GrantedAccess;
    NTSTATUS Status;

    if (!NT_SUCCESS(ObGetObjectSecurity(Vcb->Vpb->RealDevice, &Sd, &Allocated)))
        return FALSE;
    if (!Sd)
        return FALSE;
    SeLockSubjectContext(&As->SubjectSecurityContext);
    Granted = SeAccessCheck(Sd, &As->SubjectSecurityContext, TRUE, FILE_READ_DATA | FILE_WRITE_DATA, 0, NULL,
                            IoGetFileObjectGenericMapping(), UserMode, &GrantedAccess, &Status);
    SeUnlockSubjectContext(&As->SubjectSecurityContext);
    ObReleaseObjectSecurity(Sd, Allocated);
    return Granted;
}

/* Check: the create is checked for access (NgCreateChecksAccess); a kernel-mode open may manage the volume. */
static NTSTATUS NgOpenVolume(PNG_VCB Vcb, PFILE_OBJECT FileObject, PIO_STACK_LOCATION Stack, BOOLEAN Check)
{
    UNICODE_STRING Empty = RTL_CONSTANT_STRING(L"");
    PNG_FCB Fcb;
    PNG_CCB Ccb = NgAllocateCcb(&Empty, NULL);
    NTSTATUS Status;

    if (!Ccb)
        return STATUS_INSUFFICIENT_RESOURCES;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    Fcb = Vcb->VolumeFcb;
    if (Fcb)
        InterlockedIncrement(&Fcb->RefCount);
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (!Fcb)
    {
        Fcb = NgAllocateFcb(Vcb);
        if (!Fcb)
        {
            NgFreeCcb(Ccb);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Fcb->IsVolume = TRUE;
        RtlInitEmptyUnicodeString(&Fcb->Stream, Fcb->StreamBuffer, sizeof(Fcb->StreamBuffer));
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (Vcb->VolumeFcb)
        {
            InterlockedIncrement(&Vcb->VolumeFcb->RefCount);
            KeReleaseGuardedMutex(&Vcb->FcbListLock);
            ExDeleteResourceLite(&Fcb->MainResource);
            ExDeleteResourceLite(&Fcb->PagingIoResource);
            ExDeleteResourceLite(&Fcb->PagingWriteLock);
            ExFreePoolWithTag(Fcb, TAG_NTFSNG);
            NgUnpinVcb(Vcb);
            KeAcquireGuardedMutex(&Vcb->FcbListLock);
            Fcb = Vcb->VolumeFcb;
        }
        else
        {
            Vcb->VolumeFcb = Fcb;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
    }
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    if (Fcb->OpenHandles)
    {
        Status = IoCheckShareAccess(Stack->Parameters.Create.SecurityContext->DesiredAccess,
                                    Stack->Parameters.Create.ShareAccess, FileObject, &Fcb->ShareAccess, TRUE);
    }
    else
    {
        IoSetShareAccess(Stack->Parameters.Create.SecurityContext->DesiredAccess,
                         Stack->Parameters.Create.ShareAccess, FileObject, &Fcb->ShareAccess);
        Status = STATUS_SUCCESS;
    }
    if (NT_SUCCESS(Status))
        Fcb->OpenHandles++;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (!NT_SUCCESS(Status))
    {
        NgFreeCcb(Ccb);
        NgDereferenceFcb(Fcb);
        return Status;
    }
    {
        PACCESS_STATE As = Stack->Parameters.Create.SecurityContext->AccessState;
        BOOLEAN Privileged = !Check || NgHasManageVolumePrivilege(As);
        Ccb->ManageVolume = Privileged || NgVolumeAclGrantsManage(Vcb, As);
        /* Volume resize (shrink/extend) mutates the volume: require actual write access (not mere read/execute), or the privilege. */
        Ccb->ManageVolumeMutate = Privileged || (As->PreviouslyGrantedAccess & FILE_WRITE_DATA);
    }
    FileObject->FsContext = Fcb;
    FileObject->FsContext2 = Ccb;
    FileObject->SectionObjectPointer = &Fcb->SectionObjectPointers;
    FileObject->Vpb = Vcb->Vpb;
    return STATUS_SUCCESS;
}

/*
 * Splits "name[:stream[:$DATA]]"; returns FALSE for an attribute type other than $DATA.  The one other type
 * accepted is "$R:$INDEX_ALLOCATION" (the name of the reparse point index, "$Extend\$Reparse:$R:$INDEX_ALLOCATION",
 * which the mount manager opens): *IndexOpen is set and the stream is left empty; the caller checks that the
 * file is $Extend\$Reparse.
 */
static BOOLEAN NgSplitStream(PUNICODE_STRING Last, PUNICODE_STRING Stream, PBOOLEAN IndexOpen)
{
    UNICODE_STRING Type, Data = RTL_CONSTANT_STRING(L"$DATA");
    UNICODE_STRING IndexType = RTL_CONSTANT_STRING(L"$INDEX_ALLOCATION"), IndexName = RTL_CONSTANT_STRING(L"$R");
    USHORT i, n = Last->Length / sizeof(WCHAR);

    *IndexOpen = FALSE;
    RtlInitEmptyUnicodeString(Stream, NULL, 0);
    for (i = 0; i < n && Last->Buffer[i] != L':'; i++)
        ;
    if (i == n)
        return TRUE;
    Stream->Buffer = Last->Buffer + i + 1;
    Stream->Length = Stream->MaximumLength = (n - i - 1) * sizeof(WCHAR);
    Last->Length = i * sizeof(WCHAR);
    if (Stream->Length == 0)
        return FALSE;   /* "name:" names no stream */
    for (i = 0; i < Stream->Length / sizeof(WCHAR) && Stream->Buffer[i] != L':'; i++)
        ;
    if (i < Stream->Length / sizeof(WCHAR))
    {
        Type.Buffer = Stream->Buffer + i + 1;
        Type.Length = Type.MaximumLength = Stream->Length - (i + 1) * sizeof(WCHAR);
        if (RtlEqualUnicodeString(&Type, &IndexType, TRUE))
        {
            Stream->Length = i * sizeof(WCHAR);
            if (!RtlEqualUnicodeString(Stream, &IndexName, TRUE))
                return FALSE;
            *IndexOpen = TRUE;
            RtlInitEmptyUnicodeString(Stream, NULL, 0);
            return TRUE;
        }
        if (!RtlEqualUnicodeString(&Type, &Data, TRUE))
            return FALSE;
        Stream->Length = i * sizeof(WCHAR);
    }
    return TRUE;
}

/* The FCB of an MFT record's unnamed stream, referenced, or NULL. */
PNG_FCB NgFindFcb(PNG_VCB Vcb, ULONGLONG MftNo)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    PNG_FCB Found = NULL;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB Fcb = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (Fcb->MftNo == MftNo && Fcb->Stream.Length == 0)
        {
            InterlockedIncrement(&Fcb->RefCount);
            Found = Fcb;
            break;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Found;
}

/*
 * TRUE when a named-stream FCB of record MftNo other than Self has an open handle that does not share delete (caller holds
 * FcbListLock).  Deleting the file deletes its streams: Windows refuses an open of the file that asks DELETE (for a delete on
 * close or a disposition) with a sharing violation while a handle of one of its named streams was opened without
 * FILE_SHARE_DELETE, and accepts it when every such handle shares delete (measured on the reference).
 */
static BOOLEAN NgStreamsDenyDeleteLocked(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F != Self && F->MftNo == MftNo && F->Stream.Length && F->OpenHandles &&
            F->ShareAccess.SharedDelete < F->ShareAccess.OpenCount)
            return TRUE;
    }
    return FALSE;
}

/*
 * As NgStreamsDenyDeleteLocked, for an open through one name of the file (parent ParentMftNo, Name): only a stream handle
 * opened through that same name and without FILE_SHARE_DELETE refuses it.  Windows refuses DeleteFile, a rename and an open
 * for DELETE of the name the stream was opened by, and allows them for another hard link of the file (measured).
 */
static BOOLEAN NgStreamsDenyDeleteByNameLocked(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, ULONGLONG ParentMftNo,
                                              const WCHAR *Name, USHORT NameLength)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo), C;
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F == Self || F->MftNo != MftNo || !F->Stream.Length || !F->OpenHandles)
            continue;
        for (C = F->CcbList.Flink; C != &F->CcbList; C = C->Flink)
        {
            PNG_CCB Ccb = CONTAINING_RECORD(C, NG_CCB, FcbLinks);
            if (!Ccb->ShareDelete && Ccb->ParentMftNo == ParentMftNo && Ccb->NameLength == NameLength &&
                RtlEqualMemory(Ccb->Name, Name, NameLength * sizeof(WCHAR)))
                return TRUE;
        }
    }
    return FALSE;
}

/* TRUE when a named-stream FCB of record MftNo other than Self has an open handle (caller holds FcbListLock). */
static BOOLEAN NgStreamsOpenLocked(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F != Self && F->MftNo == MftNo && F->Stream.Length && F->OpenHandles)
            return TRUE;
    }
    return FALSE;
}

/*
 * The last handle of a named stream of record MftNo (Self) was counted out: the file's FCB whose delete waits for that
 * (DeferredDelete) when no other named stream of the record has a handle any more, its flag taken (the caller now owns the
 * FCB's reference and deletes it); NULL otherwise.  Caller holds FcbListLock, the hold in which it counted the handle out.
 */
static PNG_FCB NgTakeDeferredDeleteLocked(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F->MftNo == MftNo && !F->Stream.Length && F->DeferredDelete)
        {
            if (NgStreamsOpenLocked(Vcb, MftNo, Self))
                return NULL;
            F->DeferredDelete = FALSE;
            return F;
        }
    }
    return NULL;
}

/* TRUE when a named-stream FCB of record MftNo other than Self has a handle or a create in progress. */
static BOOLEAN NgStreamsInUseLocked(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F != Self && F->MftNo == MftNo && F->Stream.Length && (F->OpenHandles || F->Opening))
            return TRUE;
    }
    return FALSE;
}

/*
 * The named-stream FCBs of record MftNo other than Self, before the record's last name goes: FALSE
 * when one has a handle or a create in progress (Opening).  Without Retire that is all.  With
 * Retire (caller holds CoreLock) the others give their core inode back, so the core can free the
 * record, and the check is made again after that: a create that found one of them meanwhile makes
 * it FALSE, and one that holds a stream inode it has not published yet makes the core refuse the
 * unlink.  Nothing is marked deleted here: a parked FCB gets its node again if the unlink fails or
 * does not happen, and NgDeleteStreams follows an unlink that freed the record.
 * ForDelete: the file's delete is pending (NgRetireStreamsForDelete), so only handles count, not creates in progress.
 */
static BOOLEAN NgRetireStreamsEx(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, BOOLEAN Retire, BOOLEAN ForDelete)
{
    PNG_FCB Found[32];
    ULONG Count, i;
    BOOLEAN Busy, More;
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);

    do
    {
        /* A parked FCB has no node and is not collected again, so the batches end. */
        Count = 0;
        More = FALSE;
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        Busy = ForDelete ? NgStreamsOpenLocked(Vcb, MftNo, Self) : NgStreamsInUseLocked(Vcb, MftNo, Self);
        for (Entry = Head->Flink; Retire && !Busy && Entry != Head; Entry = Entry->Flink)
        {
            PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
            if (F == Self || F->MftNo != MftNo || !F->Stream.Length || !F->Node)
                continue;
            if (Count == RTL_NUMBER_OF(Found))
            {
                More = TRUE;
                break;
            }
            InterlockedIncrement(&F->RefCount);
            Found[Count++] = F;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        for (i = 0; i < Count; i++)
        {
            NgParkNode(Found[i]);
            NgDereferenceFcb(Found[i]);
        }
    } while (More);
    if (Busy || !Retire)
        return !Busy;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    Busy = ForDelete ? NgStreamsOpenLocked(Vcb, MftNo, Self) : NgStreamsInUseLocked(Vcb, MftNo, Self);
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return !Busy;
}

BOOLEAN NgRetireStreams(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, BOOLEAN Retire)
{
    return NgRetireStreamsEx(Vcb, MftNo, Self, Retire, FALSE);
}

/*
 * NgRetireStreams for the delete of the file of record MftNo (Self, its delete pending): a named stream with a handle keeps it
 * (the delete waits for that handle); a create of a stream in progress does not.  Its last check, under FcbListLock, finds the
 * delete pending, or after the unlink its stream FCB deleted (NgDeleteStreams), and it fails with STATUS_DELETE_PENDING (on
 * Windows an open of a stream of a delete-pending file fails the same way, error 5).  So it is neither waited for nor a reason
 * to give the delete up: a stream of creates that each fail at once would otherwise keep the delete from ever being done.  A
 * stream inode such a create holds in an FCB it listed is given back like any other (Retire), under CoreLock.
 */
static BOOLEAN NgRetireStreamsForDelete(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, BOOLEAN Retire)
{
    return NgRetireStreamsEx(Vcb, MftNo, Self, Retire, TRUE);
}

/*
 * Sets Fcb's delete pending unless CheckStreams and a named stream of its record has a handle that does not
 * share delete: one FcbListLock hold, the one a stream create counts its handle under.  A stream create in
 * progress meets the pending delete at its last check (STATUS_DELETE_PENDING).
 */
BOOLEAN NgMarkDeletePending(PNG_VCB Vcb, PNG_FCB Fcb, BOOLEAN CheckStreams)
{
    BOOLEAN Ok;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    /*
     * Open named streams of a file or a directory that share delete do not refuse it: the delete waits for their last handle
     * (NgCleanupGated), as on Windows for both.
     */
    Ok = !CheckStreams || !NgStreamsDenyDeleteLocked(Vcb, Fcb->MftNo, Fcb);
    if (Ok)
        Fcb->DeletePending = TRUE;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Ok;
}

/* TRUE when the unnamed-stream FCB of record MftNo has a delete pending (caller holds FcbListLock). */
static BOOLEAN NgBaseDeletePendingLocked(PNG_VCB Vcb, ULONGLONG MftNo)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F->MftNo == MftNo && !F->Stream.Length && F->DeletePending)
            return TRUE;
    }
    return FALSE;
}

static BOOLEAN NgBaseDeletePending(PNG_VCB Vcb, ULONGLONG MftNo)
{
    BOOLEAN Pending;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    Pending = NgBaseDeletePendingLocked(Vcb, MftNo);
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Pending;
}

/* TRUE if Node is a file or directory whose delete is pending (by its base FCB). */
static BOOLEAN NgNodeDeletePending(PNG_VCB Vcb, ngc_node *Node)
{
    struct ngc_stat S;
    ngc_stat(Node, &S);
    return NgBaseDeletePending(Vcb, S.mft_ref & 0xffffffffffffULL);
}

/* After an unlink freed record MftNo: its named-stream FCBs (except Self) are deleted and leave the lookup list. */
VOID NgDeleteStreams(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self)
{
    PNG_FCB Found[32];
    ULONG Count, i;
    PLIST_ENTRY Entry, Next, Head = NgFcbBucket(Vcb, MftNo);

    do
    {
        /* Marked and unlisted under the lock a create checks Deleted under. */
        Count = 0;
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        for (Entry = Head->Flink; Entry != Head && Count < RTL_NUMBER_OF(Found); Entry = Next)
        {
            PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
            Next = Entry->Flink;
            if (F == Self || F->MftNo != MftNo || !F->Stream.Length)
                continue;
            F->Deleted = TRUE;
            NgFcbRemoveLocked(F);
            InterlockedIncrement(&F->RefCount);
            Found[Count++] = F;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        for (i = 0; i < Count; i++)
        {
            NgParkNode(Found[i]);
            NgDereferenceFcb(Found[i]);
        }
    } while (Count == RTL_NUMBER_OF(Found));
}

/* The FCB of the named stream Stream of record MftNo other than Self, referenced, or NULL (caller holds nothing). */
static PNG_FCB NgFindStreamFcb(PNG_VCB Vcb, ULONGLONG MftNo, PCUNICODE_STRING Stream, PNG_FCB Self, PBOOLEAN Busy)
{
    PNG_FCB Found = NULL;
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);

    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    *Busy = NgStreamsInUseLocked(Vcb, MftNo, Self);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F != Self && F->MftNo == MftNo && F->Stream.Length && !F->Deleted &&
            RtlEqualUnicodeString(&F->Stream, Stream, TRUE))
        {
            InterlockedIncrement(&F->RefCount);
            Found = F;
            break;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    return Found;
}

/*
 * Before a rename replaces the named stream Stream of record MftNo: the data its FCB caches goes, or the pages would show
 * (and be written back) as the content of the stream that takes the name.  FALSE, and nothing dropped, when the replace
 * cannot happen (a stream of the record besides Self has a handle or a create in progress, see NgRetireStreams).
 * No locks held.
 */
BOOLEAN NgPurgeStreamForReplace(PNG_VCB Vcb, ULONGLONG MftNo, PCUNICODE_STRING Stream, PNG_FCB Self)
{
    BOOLEAN Busy;
    PNG_FCB Found = NgFindStreamFcb(Vcb, MftNo, Stream, Self, &Busy);

    if (!Found)
        return TRUE;
    if (!Busy && (Found->SectionObjectPointers.SharedCacheMap || Found->SectionObjectPointers.DataSectionObject))
        NgPurgeFrom(Found, 0);
    NgDereferenceFcb(Found);
    return !Busy;
}

/*
 * After the stream Stream of record MftNo was replaced (CoreLock held): its old FCB is deleted and leaves the lookup list,
 * as the FCBs of the streams of a removed file do (NgDeleteStreams), so an open makes a new one for the new stream.
 */
VOID NgDropStreamFcb(PNG_VCB Vcb, ULONGLONG MftNo, PCUNICODE_STRING Stream, PNG_FCB Self)
{
    BOOLEAN Busy;
    PNG_FCB Found = NgFindStreamFcb(Vcb, MftNo, Stream, Self, &Busy);

    if (!Found)
        return;
    NgUnlistFcb(Found);
    NgParkNode(Found);
    NgDereferenceFcb(Found);
}

/*
 * Marks an FCB deleted and takes it out of the lookup list: its MFT record number may be reused.  Both happen in one
 * FcbListLock hold, as in NgDeleteStreams: a create that finds the FCB listed (NgInsertOrFindFcb) must not see it deleted.
 */
VOID NgUnlistFcb(PNG_FCB Fcb)
{
    KeAcquireGuardedMutex(&Fcb->Vcb->FcbListLock);
    Fcb->Deleted = TRUE;
    NgFcbRemoveLocked(Fcb);
    KeReleaseGuardedMutex(&Fcb->Vcb->FcbListLock);
}

BOOLEAN NgValidName(PCUNICODE_STRING Name)
{
    USHORT i, n = Name->Length / sizeof(WCHAR);
    if (n == 0 || n > 255)
        return FALSE;
    if ((n == 1 && Name->Buffer[0] == L'.') || (n == 2 && Name->Buffer[0] == L'.' && Name->Buffer[1] == L'.'))
        return FALSE;
    for (i = 0; i < n; i++)
    {
        WCHAR c = Name->Buffer[i];
        if (c < 0x20 || c == L'"' || c == L'*' || c == L'/' || c == L':' || c == L'<' || c == L'>' ||
            c == L'?' || c == L'\\' || c == L'|')
            return FALSE;
    }
    return TRUE;
}

/* Characters no path component may hold (after the stream suffix is split off), and the name "..": the
 * parent is reached by dropping a component, never by a name, so an NT name that still carries one is invalid. */
static BOOLEAN NgBadComponent(PCUNICODE_STRING Comp)
{
    USHORT i;
    if (Comp->Length == 2 * sizeof(WCHAR) && Comp->Buffer[0] == L'.' && Comp->Buffer[1] == L'.')
        return TRUE;
    for (i = 0; i < Comp->Length / sizeof(WCHAR); i++)
    {
        WCHAR c = Comp->Buffer[i];
        if (c < 0x20 || c == L'"' || c == L'*' || c == L'/' || c == L':' || c == L'<' || c == L'>' ||
            c == L'?' || c == L'|')
            return TRUE;
    }
    return FALSE;
}

/* Recursive: FsRtl may complete a watcher's IRP, and a completion routine below us can come back here. */
VOID NgLockNotifyPath(PNG_VCB Vcb)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Vcb->NotifyPathLock, TRUE);
}

VOID NgUnlockNotifyPath(PNG_VCB Vcb)
{
    ExReleaseResourceLite(&Vcb->NotifyPathLock);
    KeLeaveCriticalRegion();
}

/* Reports a change of the object at Path ("\\dir\\name") to directory change notification. */
VOID NgNotify(PNG_VCB Vcb, PCUNICODE_STRING Path, ULONG Filter, ULONG Action)
{
    NgNotifyFcb(Vcb, Path, NULL, Filter, Action, NULL, 0);
}

/*
 * The name a change is reported under, as on Windows: every component spelled as the directory entry the caller
 * named it by.  Where Typed matches Long but for case that entry is Long's; elsewhere it was the 8.3 one, which is
 * stored in upper case.  A stream suffix is Long's.  Returns FALSE when the name is Long itself (or too long, or
 * without memory); otherwise the caller frees Spelled->Buffer.
 */
static BOOLEAN NgSpellReport(PCUNICODE_STRING Long, PCUNICODE_STRING Typed, PUNICODE_STRING Spelled)
{
    ULONG LongChars = Long->Length / sizeof(WCHAR), TypedChars, L = 0, T = 0, Out = 0, i;
    BOOLEAN Differs = FALSE;
    PWCHAR Buffer;

    if (!Typed || !Typed->Length ||
        (Typed->Length == Long->Length && RtlEqualMemory(Typed->Buffer, Long->Buffer, Long->Length)) ||
        (ULONG)Long->Length + Typed->Length > MAXUSHORT)
        return FALSE;
    TypedChars = Typed->Length / sizeof(WCHAR);
    Buffer = ExAllocatePoolWithTag(PagedPool, Long->Length + Typed->Length, TAG_NTFSNG);
    if (!Buffer)
        return FALSE;
    for (;;)
    {
        ULONG LongEnd = L, LongName = L, TypedEnd = T, TypedName = T;
        UNICODE_STRING A, B;

        while (LongEnd < LongChars && Long->Buffer[LongEnd] != L'\\')
            LongEnd++;
        while (TypedEnd < TypedChars && Typed->Buffer[TypedEnd] != L'\\')
            TypedEnd++;
        while (LongName < LongEnd && Long->Buffer[LongName] != L':')
            LongName++;
        while (TypedName < TypedEnd && Typed->Buffer[TypedName] != L':')
            TypedName++;
        A.Buffer = Long->Buffer + L;
        A.Length = A.MaximumLength = (USHORT)((LongName - L) * sizeof(WCHAR));
        B.Buffer = Typed->Buffer + T;
        B.Length = B.MaximumLength = (USHORT)((TypedName - T) * sizeof(WCHAR));
        if (RtlEqualUnicodeString(&A, &B, TRUE))
        {
            for (i = L; i < LongName; i++)
                Buffer[Out++] = Long->Buffer[i];
        }
        else
        {
            for (i = T; i < TypedName; i++)
                Buffer[Out++] = RtlUpcaseUnicodeChar(Typed->Buffer[i]);
            Differs = TRUE;
        }
        for (i = LongName; i < LongEnd; i++)
            Buffer[Out++] = Long->Buffer[i];
        if (LongEnd == LongChars || TypedEnd == TypedChars)
        {
            /* The two name the same file, so they have as many components */
            if (LongEnd != LongChars || TypedEnd != TypedChars)
                Differs = FALSE;
            break;
        }
        Buffer[Out++] = L'\\';
        L = LongEnd + 1;
        T = TypedEnd + 1;
    }
    if (!Differs)
    {
        ExFreePoolWithTag(Buffer, TAG_NTFSNG);
        return FALSE;
    }
    Spelled->Buffer = Buffer;
    Spelled->Length = Spelled->MaximumLength = (USHORT)(Out * sizeof(WCHAR));
    return TRUE;
}

VOID NgNotifyFcb(PNG_VCB Vcb, PCUNICODE_STRING Path, PCUNICODE_STRING Typed, ULONG Filter, ULONG Action,
                 PNG_FCB Fcb, ULONGLONG ParentMftNo)
{
    UNICODE_STRING Spelled, Parent;
    PCUNICODE_STRING Name = Path;
    PUNICODE_STRING Normalized = NULL;
    USHORT i;
    FILE_NOTIFY_EXTENDED_INFORMATION Info;

    if (!Vcb->NotifySync || !Path->Length)
        return;
    if (NgSpellReport(Path, Typed, &Spelled))
    {
        /* Watchers are matched by the long names; the record has the spelled ones */
        for (i = Path->Length / sizeof(WCHAR); i > 0 && Path->Buffer[i - 1] != L'\\'; i--)
            ;
        Parent.Buffer = Path->Buffer;
        Parent.Length = Parent.MaximumLength = (USHORT)((i > 1 ? i - 1 : i) * sizeof(WCHAR));
        Normalized = &Parent;
        Name = &Spelled;
    }
    i = Name->Length / sizeof(WCHAR);
    while (i > 0 && Name->Buffer[i - 1] != L'\\')
        i--;
    /* FsRtl compares Path with each watcher's NotifyPath, reading the latter's length again and again */
    NgLockNotifyPath(Vcb);
    NgFillNotifyExtended(Fcb, ParentMftNo, &Info);
    FsRtlNotifyFullReportChangeExtended(Vcb->NotifySync, &Vcb->DirNotifyList, (PSTRING)Name,
                                        (USHORT)(i * sizeof(WCHAR)), NULL, (PSTRING)Normalized, Filter, Action, NULL,
                                        &Info);
    NgUnlockNotifyPath(Vcb);
    if (Name != Path)
        ExFreePoolWithTag(Spelled.Buffer, TAG_NTFSNG);
}

VOID NgSetDelPath(PNG_FCB Fcb, PWCHAR Buffer, PCUNICODE_STRING Path, PCUNICODE_STRING Typed)
{
    RtlCopyMemory(Buffer, Path->Buffer, Path->Length);
    RtlCopyMemory(Buffer + Path->Length / sizeof(WCHAR), Typed->Buffer, Typed->Length);
    Fcb->DelPath.Buffer = Buffer;
    Fcb->DelPath.Length = Fcb->DelPath.MaximumLength = Path->Length;
    Fcb->DelTyped.Buffer = Buffer + Path->Length / sizeof(WCHAR);
    Fcb->DelTyped.Length = Fcb->DelTyped.MaximumLength = Typed->Length;
}

/* NgNotify with the name of Ccb's handle, taken under FcbListLock (a rename through another handle may change it). */
VOID NgNotifyCcb(PNG_VCB Vcb, PNG_CCB Ccb, PNG_FCB Fcb, ULONG Filter, ULONG Action)
{
    UNICODE_STRING Copy, Typed;
    if (!Vcb->NotifySync)
        return;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    Copy.Length = Copy.MaximumLength = Ccb->LongPath.Length;
    Typed.Length = Typed.MaximumLength = Ccb->Path.Length;
    Copy.Buffer = Copy.Length ? ExAllocatePoolWithTag(PagedPool, Copy.Length + Typed.Length, TAG_NTFSNG) : NULL;
    Typed.Buffer = NULL;
    if (Copy.Buffer)
    {
        Typed.Buffer = Copy.Buffer + Copy.Length / sizeof(WCHAR);
        RtlCopyMemory(Copy.Buffer, Ccb->LongPath.Buffer, Copy.Length);
        RtlCopyMemory(Typed.Buffer, Ccb->Path.Buffer, Typed.Length);
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (!Copy.Buffer)
        return;
    NgNotifyFcb(Vcb, &Copy, &Typed, Filter, Action, Fcb, Ccb->ParentMftNo);
    ExFreePoolWithTag(Copy.Buffer, TAG_NTFSNG);
}

#define NG_SETTABLE_ATTRS (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | \
                           FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_OFFLINE | \
                           FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)

/*
 * Tunnel cache: a name that goes away (delete, rename) leaves its creation time for a few
 * seconds, and a file created under that name in the same directory takes it over, as on
 * Windows (programs that save by writing a new file and renaming keep the creation time).
 */
VOID NgTunnelAdd(PNG_VCB Vcb, ULONGLONG DirMftNo, PCWSTR Name, USHORT NameChars, LONGLONG CreationTime)
{
    UNICODE_STRING Long, Short;
    Long.Buffer = (PWSTR)Name;
    Long.Length = Long.MaximumLength = NameChars * sizeof(WCHAR);
    RtlInitEmptyUnicodeString(&Short, NULL, 0);
    FsRtlAddToTunnelCache(&Vcb->Tunnel, DirMftNo & 0xffffffffffffULL, &Short, &Long, FALSE,
                          sizeof(CreationTime), &CreationTime);
}

/* Caller holds CoreLock; Node was just created (or renamed) as Name in Parent. */
VOID NgTunnelApply(PNG_VCB Vcb, ngc_node *Parent, ngc_node *Node, PUNICODE_STRING Name)
{
    struct ngc_stat Dir;
    WCHAR ShortBuf[12], LongBuf[64];
    UNICODE_STRING Short, Long;
    LONGLONG Times[4] = { 0, 0, 0, 0 };
    ULONG Length = sizeof(Times[0]);

    ngc_stat(Parent, &Dir);
    RtlInitEmptyUnicodeString(&Short, ShortBuf, sizeof(ShortBuf));
    RtlInitEmptyUnicodeString(&Long, LongBuf, sizeof(LongBuf));
    if (FsRtlFindInTunnelCache(&Vcb->Tunnel, Dir.mft_ref & 0xffffffffffffULL, Name, &Short, &Long, &Length, &Times[0]) &&
        Length == sizeof(Times[0]))
        ngc_set_info(Vcb->Core, Node, Times, 0, 0);
    if (Long.Buffer && Long.Buffer != LongBuf)
        ExFreePool(Long.Buffer);
}

/*
 * A new long name that is not a valid 8.3 name gets a generated DOS name (LONGNA~1.EXT), unique in
 * its directory, as NTFS on Windows creates one unless NtfsDisable8dot3NameCreation is 1.  Caller
 * holds CoreLock.  A failure only leaves the file without a short name.
 */
VOID NgMakeShortName(PNG_VCB Vcb, ngc_node *Parent, ngc_node *Node, PCWSTR Name, USHORT NameChars)
{
    GENERATE_NAME_CONTEXT Ctx;
    UNICODE_STRING Long, Short;
    WCHAR ShortBuf[12];
    BOOLEAN Spaces = FALSE;
    ULONG i;
    int Err;

    if (NgGlobal.Disable8dot3 || !NameChars)
        return;
    Long.Buffer = (PWSTR)Name;
    Long.Length = Long.MaximumLength = NameChars * sizeof(WCHAR);
    if (RtlIsNameLegalDOS8Dot3(&Long, NULL, &Spaces) && !Spaces)
        return;
    RtlZeroMemory(&Ctx, sizeof(Ctx));
    RtlInitEmptyUnicodeString(&Short, ShortBuf, sizeof(ShortBuf));
    for (i = 0; i < 64; i++)
    {
        ngc_node *Other = NULL;
        RtlGenerate8dot3Name(&Long, FALSE, &Ctx, &Short);
        Err = ngc_lookup(Vcb->Core, Parent, Short.Buffer, Short.Length / sizeof(WCHAR), &Other, NULL, NULL);
        if (Err == -NGC_ENOENT)
            break;
        if (Other)
            ngc_put(Other);
        if (Err)
            return;
    }
    if (i == 64)
        return;
    Err = ngc_add_short_name(Vcb->Core, Parent, Node, Name, NameChars, Short.Buffer, Short.Length / sizeof(WCHAR));
    if (Err)
        DPRINT1("ntfsng: short name %wZ for %wZ failed %d\n", &Short, &Long, Err);
}

/*
 * The path from the volume root of the file a FILE_OPEN_BY_FILE_ID names (an 8-byte file
 * reference; a nonzero sequence number must match), following $FILE_NAME parents up to the root.
 */
static NTSTATUS NgPathFromId(PNG_VCB Vcb, PCUNICODE_STRING Id, PUNICODE_STRING Path)
{
    ULONGLONG Ref, MftNo, Parent;
    USHORT Seq;
    ngc_node *Node = NULL, *Up;
    struct ngc_stat St;
    PWCHAR Name;
    PWCHAR Buf;
    ULONG Used = 0, Cap = 0x8000, Depth;
    unsigned int Len;
    int Err;

    if (Id->Length != sizeof(ULONGLONG))
        return Id->Length == 16 ? STATUS_NOT_IMPLEMENTED : STATUS_INVALID_PARAMETER;  /* object IDs */
    RtlCopyMemory(&Ref, Id->Buffer, sizeof(Ref));
    MftNo = Ref & 0xffffffffffffULL;
    Seq = (USHORT)(Ref >> 48);
    if (MftNo < NG_FIRST_USER_FILE && MftNo != 5)
        return STATUS_INVALID_PARAMETER;   /* the metadata files are not opened by ID */
    Buf = ExAllocatePoolWithTag(PagedPool, Cap * sizeof(WCHAR), TAG_NTFSNG);
    Name = ExAllocatePoolWithTag(PagedPool, 256 * sizeof(WCHAR), TAG_NTFSNG);
    if (!Buf || !Name)
    {
        if (Buf) ExFreePoolWithTag(Buf, TAG_NTFSNG);
        if (Name) ExFreePoolWithTag(Name, TAG_NTFSNG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    NgAcquireCore(Vcb);
    Err = ngc_iget_by_id(Vcb->Core, MftNo, &Node);
    if (!Err)
    {
        ngc_stat(Node, &St);
        if (Seq && (USHORT)(St.mft_ref >> 48) != Seq)
            Err = -NGC_ENOENT;
    }
    /* Built backwards from the end of Buf. */
    for (Depth = 0; !Err && MftNo != 5 && Depth < 128; Depth++)
    {
        Err = ngc_parent_name(Node, &Parent, Name, &Len);
        if (!Err && (Used + Len + 1 > Cap || (Used + Len + 1) * sizeof(WCHAR) > MAXUSHORT - sizeof(WCHAR)))
            Err = -NGC_ENAMETOOLONG;
        if (!Err)
        {
            Used += Len + 1;
            RtlCopyMemory(Buf + Cap - Used + 1, Name, Len * sizeof(WCHAR));
            Buf[Cap - Used] = L'\\';
            Err = ngc_iget(Vcb->Core, Parent, &Up);
        }
        if (!Err)
        {
            ngc_put(Node);
            Node = Up;
            MftNo = Parent;
        }
    }
    if (Node)
        ngc_put(Node);
    NgReleaseCore(Vcb);
    ExFreePoolWithTag(Name, TAG_NTFSNG);
    if (!Err && MftNo != 5)
        Err = -NGC_ENOENT;
    if (Err)
    {
        ExFreePoolWithTag(Buf, TAG_NTFSNG);
        return Err == -NGC_ENOENT ? STATUS_INVALID_PARAMETER : NgErrnoToStatus(Err);
    }
    if (!Used)
    {
        Buf[Cap - 1] = L'\\';
        Used = 1;
    }
    RtlMoveMemory(Buf, Buf + Cap - Used, Used * sizeof(WCHAR));
    Path->Buffer = Buf;
    Path->Length = Path->MaximumLength = (USHORT)(Used * sizeof(WCHAR));
    return STATUS_SUCCESS;
}

/*
 * A junction (mount point) or symbolic link on the path: the open goes back to the I/O manager with
 * STATUS_REPARSE and the reparse data, whose Reserved field counts the bytes at the end of the
 * file name that follow the link.  An app execution alias is refused as the last component.  Other reparse tags open the file itself.  Caller holds CoreLock.
 * As is given when the junction is the last component, which is opened through it: the junction's
 * own descriptor has to grant the access asked for first, as on Windows (a junction that denies
 * FILE_LIST_DIRECTORY cannot be listed, but a path below it still resolves on FILE_TRAVERSE).
 */
static NTSTATUS NgMountPointReparse(PNG_VCB Vcb, ngc_node *Node, PIRP Irp, PFILE_OBJECT FileObject, ULONG Tail,
                                    PACCESS_STATE As)
{
    PREPARSE_DATA_BUFFER Rp, Copy;
    void *Data;
    unsigned int Len;
    ULONG Path, Hdr, Sub, SubOff, PrintLen, PrintOff;
    int Err;

    if (!ngc_is_reparse(Node) || Tail > FileObject->FileName.Length)
        return STATUS_SUCCESS;
    /*
     * Out of memory fails the open: going on would open the link itself, or create below the junction's own directory,
     * instead of following it.  A link whose data is missing or damaged opens itself, as before.
     */
    Err = ngc_get_reparse(Node, &Data, &Len);
    if (Err == -NGC_ENOMEM)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Err)
        return STATUS_SUCCESS;
    Rp = Data;
    if (Rp->ReparseTag == 0x8000001B /* IO_REPARSE_TAG_APPEXECLINK, an app execution alias */ && !Tail)
    {
        /* Nobody handles this tag but the process creation, which opens the file for its reparse data (FILE_OPEN_REPARSE_POINT):
         * any other open of the file itself is refused as on Windows 10 (ERROR_CANT_ACCESS_FILE, measured R69 H16) */
        ngc_free(Data);
        return STATUS_IO_REPARSE_TAG_NOT_HANDLED;
    }
    if (Rp->ReparseTag != IO_REPARSE_TAG_MOUNT_POINT && Rp->ReparseTag != IO_REPARSE_TAG_SYMLINK)
    {
        ngc_free(Data);
        return STATUS_SUCCESS;
    }
    if (Rp->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT)
    {
        Hdr = FIELD_OFFSET(REPARSE_DATA_BUFFER, MountPointReparseBuffer.PathBuffer);
        Sub = Rp->MountPointReparseBuffer.SubstituteNameLength;
        SubOff = Rp->MountPointReparseBuffer.SubstituteNameOffset;
        PrintLen = Rp->MountPointReparseBuffer.PrintNameLength;
        PrintOff = Rp->MountPointReparseBuffer.PrintNameOffset;
    }
    else
    {
        Hdr = FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer);
        Sub = Rp->SymbolicLinkReparseBuffer.SubstituteNameLength;
        SubOff = Rp->SymbolicLinkReparseBuffer.SubstituteNameOffset;
        PrintLen = Rp->SymbolicLinkReparseBuffer.PrintNameLength;
        PrintOff = Rp->SymbolicLinkReparseBuffer.PrintNameOffset;
    }
    if (Len < Hdr || (ULONG)Rp->ReparseDataLength + REPARSE_DATA_BUFFER_HEADER_SIZE != Len)
    {
        ngc_free(Data);
        return STATUS_IO_REPARSE_DATA_INVALID;
    }
    Path = Len - Hdr;
    if (SubOff + Sub > Path || PrintOff + PrintLen > Path || !Sub)
    {
        ngc_free(Data);
        return STATUS_IO_REPARSE_DATA_INVALID;
    }
    if (As)
    {
        ACCESS_MASK Desired = As->RemainingDesiredAccess;
        PSECURITY_DESCRIPTOR Sd;
        NTSTATUS Status;

        RtlMapGenericMask(&Desired, IoGetFileObjectGenericMapping());
        Desired &= ~(As->PreviouslyGrantedAccess | MAXIMUM_ALLOWED | ACCESS_SYSTEM_SECURITY);
        if (Desired)
        {
            Status = NgReadSecurity(Vcb, Node, &Sd);
            if (NT_SUCCESS(Status))
            {
                Status = NgCheckAccessRight(As, Sd, Desired);
                ExFreePoolWithTag(Sd, TAG_NTFSNG);
            }
            if (!NT_SUCCESS(Status))
            {
                ngc_free(Data);
                return Status;
            }
        }
    }
    Copy = ExAllocatePoolWithTag(PagedPool, Len, TAG_NTFSNG);
    if (!Copy)
    {
        ngc_free(Data);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Copy, Data, Len);
    ngc_free(Data);
    Copy->Reserved = (USHORT)Tail;
    Irp->Tail.Overlay.AuxiliaryBuffer = (PCHAR)Copy;
    Irp->IoStatus.Information = Copy->ReparseTag;
    return STATUS_REPARSE;
}

/*
 * The descriptor of a directory by its record number, under the volume lock (for the rare open that needs the
 * descriptor of the directory it found its file in; the open does not keep that directory referenced).
 */
static NTSTATUS NgReadSecurityByNo(PNG_VCB Vcb, ULONGLONG MftNo, PSECURITY_DESCRIPTOR *Out)
{
    NG_SHARED_HOLD Hold;
    ngc_node *Dir;
    NTSTATUS Status;
    int Err;

    *Out = NULL;
    NgAcquireCoreShared(Vcb, &Hold);
    Err = ngc_iget(Vcb->Core, MftNo, &Dir);
    if (Err)
    {
        NgReleaseCoreShared(Vcb, &Hold);
        return NgErrnoToStatus(Err);
    }
    Status = NgReadSecurity(Vcb, Dir, Out);
    ngc_put(Dir);
    NgReleaseCoreShared(Vcb, &Hold);
    return Status;
}

/*
 * Access check of an open of an existing Node.  Sd / SdStatus: the descriptor of Node and the status of reading it,
 * read by the caller under the lock of its walk; ParentNo: the record of the directory it was found in, or 0;
 * Implied: rights the disposition needs beyond the desired access.  The directory's descriptor is read only when it
 * can grant something (MAXIMUM_ALLOWED, or a refused DELETE or FILE_READ_ATTRIBUTES), and then by taking the lock again.
 */
static NTSTATUS NgCheckOpen(PNG_VCB Vcb, PACCESS_STATE As, PSECURITY_DESCRIPTOR Sd, NTSTATUS SdStatus,
                            ULONGLONG ParentNo, ACCESS_MASK Implied)
{
    PSECURITY_DESCRIPTOR ParentSd = NULL;
    ACCESS_MASK Desired = As->RemainingDesiredAccess;
    NTSTATUS Status = SdStatus;

    if (NT_SUCCESS(Status) && ParentNo && ((Desired & MAXIMUM_ALLOWED) || (Implied & DELETE)))
        Status = NgReadSecurityByNo(Vcb, ParentNo, &ParentSd);
    if (NT_SUCCESS(Status))
        Status = NgCheckExistingAccess(As, Sd, ParentSd, Implied);
    if (Status == STATUS_ACCESS_DENIED && ParentNo && !ParentSd && (Desired & (DELETE | FILE_READ_ATTRIBUTES)))
    {
        Status = NgReadSecurityByNo(Vcb, ParentNo, &ParentSd);
        if (NT_SUCCESS(Status))
            Status = NgCheckExistingAccess(As, Sd, ParentSd, Implied);
    }
    if (ParentSd)
        ExFreePoolWithTag(ParentSd, TAG_NTFSNG);
    return Status;
}

/* FILE_TRAVERSE on directory Dir, for a caller without the traverse privilege; caller holds CoreLock. */
static NTSTATUS NgCheckTraverse(PNG_VCB Vcb, PACCESS_STATE As, ngc_node *Dir)
{
    PSECURITY_DESCRIPTOR Sd;
    NTSTATUS Status = NgReadSecurity(Vcb, Dir, &Sd);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NgCheckAccessRight(As, Sd, FILE_TRAVERSE);
    ExFreePoolWithTag(Sd, TAG_NTFSNG);
    return Status;
}

/*
 * A relative open walks from the related handle's own file, found by its MFT record, as NTFS does
 * from the related SCB: never by the related handle's name, which a rename through another handle
 * may have moved away and a junction then taken over.  Caller holds CoreLock.
 */
static NTSTATUS NgRelatedNode(PNG_VCB Vcb, PNG_FCB Fcb, ngc_node **Out)
{
    struct ngc_stat St;
    *Out = NULL;
    if (Fcb->IsRoot)
    {
        *Out = ngc_root(Vcb->Core);
        return STATUS_SUCCESS;
    }
    if (Fcb->Orphan)
        return STATUS_DELETE_PENDING;   /* a directory a POSIX delete removed: nothing new inside (Windows 10) */
    if (Fcb->Deleted || !Fcb->HasNode || ngc_iget(Vcb->Core, Fcb->MftNo, Out))
        return STATUS_FILE_DELETED;
    ngc_stat(*Out, &St);
    if ((St.mft_ref >> 48) != (Fcb->Stat.mft_ref >> 48))
    {
        ngc_put(*Out);
        *Out = NULL;
        return STATUS_FILE_DELETED;
    }
    return STATUS_SUCCESS;
}

/*
 * Query is NULL for a create.  Otherwise this is FastIoQueryOpen (NgFastQueryOpen): the attributes of an existing file are
 * read, with the checks an open for FILE_READ_ATTRIBUTES makes, into *Query, and no FCB, CCB or file object is made.
 * Anything that is not a plain open of an existing file (a stream, a reparse point in the path, a failed check, a file
 * with a delete pending) fails here and the I/O manager makes the ordinary open; a name that is not there is answered.
 */
static NTSTATUS NgCreateLocked(PDEVICE_OBJECT DeviceObject, PIRP Irp, PFILE_NETWORK_OPEN_INFORMATION Query)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFILE_OBJECT Related = FileObject->RelatedFileObject;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    ULONG Disposition = (Stack->Parameters.Create.Options >> 24) & 0xff;
    ULONG Options = Stack->Parameters.Create.Options & FILE_VALID_OPTION_FLAGS;
    ULONG FileAttributes = Stack->Parameters.Create.FileAttributes;
    ACCESS_MASK Access = Stack->Parameters.Create.SecurityContext->DesiredAccess;
    BOOLEAN OpenTarget = (Stack->Flags & SL_OPEN_TARGET_DIRECTORY) != 0;
    UNICODE_STRING Full, Rest, Comp, Stream;
    PNG_FCB RelatedFcb = NULL, Fcb = NULL, Found;
    PNG_CCB RelatedCcb = NULL, Ccb = NULL;
    ngc_node *Node = NULL, *Parent = NULL, *Next;
    BOOLEAN Trailing = FALSE, IsDir, Missing = FALSE, TargetExists = FALSE, Created = FALSE, Shared = FALSE, Opening = FALSE;
    BOOLEAN CreatedNode = FALSE, StreamChecked = FALSE, SetPaging = FALSE, IndexOpen = FALSE;
    ACCESS_MASK Effective;
    BOOLEAN Exclusive = (Disposition == FILE_CREATE || Disposition == FILE_SUPERSEDE);
    NG_SHARED_HOLD Hold;
    ULONG_PTR Information = FILE_OPENED;
    struct ngc_stat St, PSt;
    PWCHAR Real = NULL;
    unsigned int RealLen = 0;
    UNICODE_STRING Long = { 0, 0, NULL };           /* Full with the stored spelling of each name */
    UNICODE_STRING RelatedLong = { 0, 0, NULL };    /* the related handle's LongPath, when it differs from its Path */
    ULONG RelatedPathChars = 0;
    UNICODE_STRING ById = { 0, 0, NULL };
    ULONGLONG ByIdRef = 0;
    PCUNICODE_STRING Name = &FileObject->FileName;
    PACCESS_STATE As = Stack->Parameters.Create.SecurityContext->AccessState;
    BOOLEAN Check = NgCreateChecksAccess(Irp, Stack), Traverse;
    PSECURITY_DESCRIPTOR ParentSd = NULL;
    PSECURITY_DESCRIPTOR OpenSd = NULL;     /* descriptor of the file of an open of an existing file, read by the walk */
    NTSTATUS OpenSdStatus = STATUS_SUCCESS;
    ULONGLONG ParentNo = 0;                 /* record of the directory the file was found in (not kept referenced) */
    ULONG RelatedChars = 0;
    ULONGLONG RelatedParent = 0;
    USHORT RelatedNameLength = 0;
    NTSTATUS Status;
    USHORT i, FullLength;
    int Err;

    if (Related)
    {
        RelatedFcb = Related->FsContext;
        RelatedCcb = Related->FsContext2;
    }
    if (Vcb->LockedBy)
        return STATUS_ACCESS_DENIED;
    if (Query && (Related || (Options & FILE_OPEN_BY_FILE_ID) || Disposition != FILE_OPEN || OpenTarget ||
                  (Stack->Flags & SL_OPEN_PAGING_FILE) || Stack->Parameters.Create.EaLength || !Name->Length))
        return STATUS_NOT_SUPPORTED;
    Status = NgCheckMedium(Vcb);
    if (Status == STATUS_WRONG_VOLUME && !Related)
    {
        /* Another medium: the I/O manager mounted it, so parse the name again (there). */
        Irp->IoStatus.Information = IO_REMOUNT;
        return STATUS_REPARSE;
    }
    if (!NT_SUCCESS(Status))
        return Status;
    if (Options & FILE_OPEN_BY_FILE_ID)
    {
        /* Opened as the path of the file the ID names; such an open never creates anything. */
        if (Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF && Disposition != FILE_OVERWRITE)
            return STATUS_INVALID_PARAMETER;
        if (FileObject->FileName.Length == sizeof(ULONGLONG))
            ByIdRef = *(ULONGLONG UNALIGNED *)FileObject->FileName.Buffer;
        Status = NgPathFromId(Vcb, &FileObject->FileName, &ById);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Disposition == FILE_OPEN_IF)
            Disposition = FILE_OPEN;
        Name = &ById;
        RelatedFcb = NULL;
        RelatedCcb = NULL;
    }
    if (Disposition > FILE_MAXIMUM_DISPOSITION)
        return STATUS_INVALID_PARAMETER;
    if (Name->Length == 0 && (!RelatedFcb || RelatedFcb->IsVolume))
    {
        if (Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF)
            return Vcb->ReadOnly ? STATUS_MEDIA_WRITE_PROTECTED : STATUS_ACCESS_DENIED;
        if ((Access & NG_WRITE_ACCESS) && !(NG_PERMISSIVE_OPEN || Vcb->Damaged) && Vcb->ReadOnly)
            return STATUS_MEDIA_WRITE_PROTECTED;
        return NgOpenVolume(Vcb, FileObject, Stack, Check);
    }

    Real = ExAllocatePoolWithTag(PagedPool, 256 * sizeof(WCHAR), TAG_NTFSNG);
    if (!Real)
    {
        if (ById.Buffer)
            ExFreePoolWithTag(ById.Buffer, TAG_NTFSNG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* A name below a stream handle: there is no such directory (the name used to be walked through
     * "file:stream" as a component). */
    if (RelatedCcb && !RelatedFcb->IsVolume && Name->Length && (Name->Buffer[0] == L'\\' || RelatedFcb->Stream.Length))
    {
        ExFreePoolWithTag(Real, TAG_NTFSNG);
        return STATUS_OBJECT_NAME_INVALID;
    }
    /* The path from the volume root, built from the related open's current name if any: the new
     * handle's name.  The related name is copied under FcbListLock (a rename may change it). */
    if (RelatedCcb)
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
    {
        ULONG FullMax = (ULONG)Name->Length + sizeof(WCHAR) * 2 + (RelatedCcb ? RelatedCcb->Path.Length : 0);
        Full.Buffer = NULL;
        Status = STATUS_OBJECT_NAME_INVALID;
        if (FullMax <= MAXUSHORT)
        {
            Full.MaximumLength = (USHORT)FullMax;
            Full.Buffer = ExAllocatePoolWithTag(PagedPool, Full.MaximumLength, TAG_NTFSNG);
            Status = Full.Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    if (NT_SUCCESS(Status))
    {
        Full.Length = 0;
        if (RelatedCcb && !RelatedFcb->IsVolume)
        {
            RtlCopyUnicodeString(&Full, &RelatedCcb->Path);
            if (Name->Length &&
                (Full.Length == 0 || Full.Buffer[Full.Length / sizeof(WCHAR) - 1] != L'\\'))
                RtlAppendUnicodeToString(&Full, L"\\");
            RelatedChars = Full.Length / sizeof(WCHAR);
            /* An empty name opens the related file itself, by the name its handle has. */
            RelatedParent = RelatedCcb->ParentMftNo;
            RelatedNameLength = RelatedCcb->NameLength;
            RtlCopyMemory(Real, RelatedCcb->Name, RelatedNameLength * sizeof(WCHAR));
            if (RelatedCcb->LongPath.Buffer != RelatedCcb->Path.Buffer)
            {
                RelatedPathChars = RelatedCcb->Path.Length / sizeof(WCHAR);
                RelatedLong.Length = RelatedLong.MaximumLength = RelatedCcb->LongPath.Length;
                RelatedLong.Buffer = ExAllocatePoolWithTag(PagedPool, RelatedLong.Length, TAG_NTFSNG);
                if (RelatedLong.Buffer)
                    RtlCopyMemory(RelatedLong.Buffer, RelatedCcb->LongPath.Buffer, RelatedLong.Length);
                else
                    Status = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }
    if (RelatedCcb)
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (!NT_SUCCESS(Status))
    {
        if (Full.Buffer)
            ExFreePoolWithTag(Full.Buffer, TAG_NTFSNG);
        ExFreePoolWithTag(Real, TAG_NTFSNG);
        if (ById.Buffer)
            ExFreePoolWithTag(ById.Buffer, TAG_NTFSNG);
        return Status;
    }
    if (!NT_SUCCESS(RtlAppendUnicodeStringToString(&Full, Name)))
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto out;
    }
    if (Full.Length == 0 || Full.Buffer[0] != L'\\')
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto out;
    }
    FullLength = Full.Length;
    /* One trailing backslash asks for a directory; an empty component, also the last one ("\\dir\\\\"), is not
     * a name (FAT refuses it, and so does NTFS on Windows). */
    if (Full.Length > 2 * sizeof(WCHAR) && Full.Buffer[Full.Length / sizeof(WCHAR) - 1] == L'\\' &&
        Full.Buffer[Full.Length / sizeof(WCHAR) - 2] == L'\\')
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto out;
    }
    while (Full.Length > sizeof(WCHAR) && Full.Buffer[Full.Length / sizeof(WCHAR) - 1] == L'\\')
    {
        Full.Length -= sizeof(WCHAR);
        Trailing = TRUE;
    }
    if (OpenTarget && Full.Length == sizeof(WCHAR))
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto out;
    }
    /* Directories on the path need FILE_TRAVERSE unless the caller holds SeChangeNotifyPrivilege;
     * an open by file ID has no path, a relative open starts below its directory. */
    Traverse = Check && !(As->Flags & TOKEN_HAS_TRAVERSE_PRIVILEGE) && Name == &FileObject->FileName;

    /*
     * Walk the path.  Parent keeps the directory of the last component.  The walk takes CoreLock
     * shared; when it finds that the open creates something, it starts again exclusive.
     */
walk:
    if (Exclusive)
        NgAcquireCore(Vcb);
    else
        NgAcquireCoreShared(Vcb, &Hold);
    RtlInitEmptyUnicodeString(&Stream, NULL, 0);
    RtlInitEmptyUnicodeString(&Comp, NULL, 0);
    Status = STATUS_SUCCESS;
    /* The stored spellings go into Long as the walk finds them. */
    if (Long.Buffer && Long.Buffer != Full.Buffer)
        ExFreePoolWithTag(Long.Buffer, TAG_NTFSNG);
    Long.Buffer = Full.Buffer;
    Long.Length = Long.MaximumLength = Full.Length;
    if (RelatedChars)
    {
        /* Only the components of the name are looked up (and junctions among them followed). */
        Status = NgRelatedNode(Vcb, RelatedFcb, &Node);
        Rest.Buffer = Full.Buffer + RelatedChars;
        Rest.Length = Rest.MaximumLength =
            Full.Length > RelatedChars * sizeof(WCHAR) ? (USHORT)(Full.Length - RelatedChars * sizeof(WCHAR)) : 0;
        if (NT_SUCCESS(Status) && !Rest.Length && !RelatedFcb->IsRoot)
        {
            /* The related file itself (or its stream), by its handle's name in its directory. */
            if (OpenTarget)
                Status = STATUS_OBJECT_NAME_INVALID;
            else if (RelatedNameLength && ngc_iget(Vcb->Core, RelatedParent, &Parent))
                Status = STATUS_OBJECT_PATH_NOT_FOUND;
            else
            {
                Stream = RelatedFcb->Stream;
                Comp.Buffer = Real;
                Comp.Length = Comp.MaximumLength = RelatedNameLength * sizeof(WCHAR);
                RealLen = RelatedNameLength;
                if (!(Options & FILE_OPEN_REPARSE_POINT) && Disposition != FILE_CREATE)
                    Status = NgMountPointReparse(Vcb, Node, Irp, FileObject, 0, Check ? As : NULL);
            }
        }
    }
    else
    {
        Node = ngc_root(Vcb->Core);
        Rest.Buffer = Full.Buffer + 1;
        Rest.Length = Rest.MaximumLength = Full.Length - sizeof(WCHAR);
    }
    if (Status == STATUS_SUCCESS && RelatedLong.Buffer)
        Status = NgSpliceName(&Long, Full.Buffer, 0, RelatedPathChars, RelatedLong.Buffer, RelatedLong.Length / sizeof(WCHAR));
    while (NT_SUCCESS(Status) && Status != STATUS_REPARSE && Rest.Length)
    {
        BOOLEAN LastComp;
        for (i = 0; i < Rest.Length / sizeof(WCHAR) && Rest.Buffer[i] != L'\\'; i++)
            ;
        Comp.Buffer = Rest.Buffer;
        Comp.Length = Comp.MaximumLength = i * sizeof(WCHAR);
        LastComp = (i == Rest.Length / sizeof(WCHAR));
        if (LastComp)
        {
            Rest.Length = 0;
            if (!NgSplitStream(&Comp, &Stream, &IndexOpen))
            {
                Status = STATUS_OBJECT_NAME_INVALID;
                break;
            }
        }
        else
        {
            Rest.Buffer += i + 1;
            Rest.Length -= (i + 1) * sizeof(WCHAR);
        }
        if (Comp.Length == 0 || Comp.Length > 255 * sizeof(WCHAR) || NgBadComponent(&Comp))
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            break;
        }
        if (Traverse && (ULONG)(Comp.Buffer - Full.Buffer) >= RelatedChars)
        {
            Status = NgCheckTraverse(Vcb, As, Node);
            if (!NT_SUCCESS(Status))
                break;
        }
        if (LastComp && OpenTarget)
        {
            /* Rename/link target: open the parent, report whether the final name exists. */
            if (!ngc_lookup(Vcb->Core, Node, Comp.Buffer, Comp.Length / sizeof(WCHAR), &Next, NULL, NULL))
            {
                TargetExists = TRUE;
                ngc_put(Next);
            }
            break;
        }
        Err = ngc_lookup(Vcb->Core, Node, Comp.Buffer, Comp.Length / sizeof(WCHAR), &Next, Real, &RealLen);
        if (Err)
        {
            if (Err == -NGC_ENOENT && NgNodeDeletePending(Vcb, Node))
            {
                /*
                 * A directory whose delete is pending is empty (the disposition is set only on an empty one) and stays so:
                 * any name below it, to open or to create, is STATUS_DELETE_PENDING, as on Windows.  CoreLock (shared here)
                 * keeps a disposition from being set meanwhile; a create walks again exclusive and meets this again.
                 */
                Status = STATUS_DELETE_PENDING;
                break;
            }
            if (LastComp && Err == -NGC_ENOENT)
            {
                Missing = TRUE;
                Parent = Node;
                Node = NULL;
                RtlCopyMemory(Real, Comp.Buffer, Comp.Length);
                RealLen = Comp.Length / sizeof(WCHAR);
                break;
            }
            Status = NgErrnoToStatus(Err);
            if (Err == -NGC_ENOENT)
                Status = LastComp ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_PATH_NOT_FOUND;
            else if (Err == -NGC_ENOTDIR)
                Status = STATUS_OBJECT_PATH_NOT_FOUND;   /* a file used as a directory */
            break;
        }
        if (Query)
        {
            /* A junction or link that is followed needs the I/O manager (a new name, a new device): the ordinary open. */
            if (ngc_is_reparse(Next) && (!LastComp || !(Options & FILE_OPEN_REPARSE_POINT)))
            {
                ngc_put(Next);
                Status = STATUS_REPARSE_POINT_ENCOUNTERED;
                break;
            }
        }
        if (!Query)
        {
            /* The name as stored (the long one for a lookup by 8.3 name); the earlier splices moved this one's place. */
            LONG Pos = (LONG)(Comp.Buffer - Full.Buffer) + ((LONG)Long.Length - (LONG)Full.Length) / (LONG)sizeof(WCHAR);
            NTSTATUS SpliceStatus = NgSpliceName(&Long, Full.Buffer, Pos, Comp.Length / sizeof(WCHAR), Real, RealLen);
            if (!NT_SUCCESS(SpliceStatus))
            {
                ngc_put(Next);
                Status = SpliceStatus;
                break;
            }
        }
        if (!Query && Name == &FileObject->FileName && (!LastComp || (!(Options & FILE_OPEN_REPARSE_POINT) &&
                                                                      Disposition != FILE_CREATE)))
        {
            Status = NgMountPointReparse(Vcb, Next, Irp, FileObject,
                                         FullLength - (ULONG)(Comp.Buffer + Comp.Length / sizeof(WCHAR) - Full.Buffer) * sizeof(WCHAR),
                                         LastComp && Check ? As : NULL);
            if (Status != STATUS_SUCCESS)
            {
                ngc_put(Next);
                break;
            }
        }
        if (LastComp)
            Parent = Node;
        else
            ngc_put(Node);
        Node = Next;
    }
    if (Status == STATUS_REPARSE)
    {
        if (Exclusive)
            NgReleaseCore(Vcb);
        else
            NgReleaseCoreShared(Vcb, &Hold);
        goto out;
    }
    if (!Exclusive && NT_SUCCESS(Status) && !OpenTarget &&
        ((Missing && Disposition != FILE_OPEN && Disposition != FILE_OVERWRITE) || (!Missing && Stream.Length)))
    {
        /* Something may be created (a file, a directory or a named stream): again, exclusive. */
        if (Node)
            ngc_put(Node);
        if (Parent)
            ngc_put(Parent);
        Node = Parent = NULL;
        Missing = FALSE;
        NgReleaseCoreShared(Vcb, &Hold);
        Exclusive = TRUE;
        goto walk;
    }
    if (NT_SUCCESS(Status) && OpenTarget)
    {
        /* Node is the target's directory; the CCB path is the directory's. */
        while (Full.Length > sizeof(WCHAR) && Full.Buffer[Full.Length / sizeof(WCHAR) - 1] != L'\\')
            Full.Length -= sizeof(WCHAR);
        if (Full.Length > sizeof(WCHAR))
            Full.Length -= sizeof(WCHAR);
        while (Long.Length > sizeof(WCHAR) && Long.Buffer[Long.Length / sizeof(WCHAR) - 1] != L'\\')
            Long.Length -= sizeof(WCHAR);
        if (Long.Length > sizeof(WCHAR))
            Long.Length -= sizeof(WCHAR);
        Information = TargetExists ? FILE_EXISTS : FILE_DOES_NOT_EXIST;
        Stream.Length = 0;
        Disposition = FILE_OPEN;
        Options |= FILE_DIRECTORY_FILE;
    }
    if (NT_SUCCESS(Status) && !Missing && Stream.Length)
    {
        /* A stream of a file whose delete is pending is neither opened nor created. */
        struct ngc_stat Base;
        ngc_stat(Node, &Base);
        if (NgBaseDeletePending(Vcb, Base.mft_ref & 0xffffffffffffULL))
            Status = STATUS_DELETE_PENDING;
    }
    if (NT_SUCCESS(Status) && !Missing && Stream.Length)
    {
        Err = ngc_open_stream(Vcb->Core, Node, Stream.Buffer, Stream.Length / sizeof(WCHAR), &Next);
        if (Err == -NGC_ENOENT && Disposition != FILE_OPEN && Disposition != FILE_OVERWRITE)
        {
            /* A named stream of an existing file or directory is created on demand; it shares the
             * file's descriptor, so the whole requested access (including WRITE_DAC and DELETE,
             * which would otherwise rewrite or remove the base) is checked against it first. */
            PSECURITY_DESCRIPTOR FileSd = NULL;
            struct ngc_stat BSt, DirSt;
            ngc_stat(Node, &BSt);
            DirSt.mft_ref = 0;
            if (Parent)
                ngc_stat(Parent, &DirSt);
            if (Vcb->ReadOnly)
                Err = -NGC_EROFS;
            else if ((BSt.mft_ref & 0xffffffffffffULL) < NG_FIRST_USER_FILE || (DirSt.mft_ref & 0xffffffffffffULL) == 11)
            {
                Status = STATUS_ACCESS_DENIED;   /* no streams on the metadata files and the $Extend children */
                Err = 0;
            }
            else if ((BSt.flags & NGC_ATTR_ENCRYPTED) || (BSt.file_attributes & FILE_ATTRIBUTE_ENCRYPTED))
            {
                /* A stream made inside an encrypted file or directory would be an unencrypted one that we cannot
                 * encrypt (and the open that creates it asks for data access, which is refused for it below):
                 * refused before anything is written, so that a refused open leaves the volume as it was. */
                Status = STATUS_ACCESS_DENIED;
                Err = 0;
            }
            else if (Check && (!NT_SUCCESS(Status = NgReadSecurity(Vcb, Node, &FileSd)) ||
                               !NT_SUCCESS(Status = NgCheckExistingAccess(As, FileSd, NULL, FILE_WRITE_DATA))))
                Err = 0;
            else if (!(Err = ngc_create_stream(Vcb->Core, Node, Stream.Buffer, Stream.Length / sizeof(WCHAR), &Next)))
            {
                Created = TRUE;
                StreamChecked = Check;   /* access already authorised against the base descriptor */
                Information = FILE_CREATED;
            }
            if (FileSd)
                ExFreePoolWithTag(FileSd, TAG_NTFSNG);
            if (!NT_SUCCESS(Status))
                goto walked;
        }
        if (Err)
        {
            Status = Err == -NGC_ENOENT ? STATUS_OBJECT_NAME_NOT_FOUND : NgErrnoToStatus(Err);
        }
        else
        {
            ngc_put(Node);
            Node = Next;
        }
    }
    if (IndexOpen && NT_SUCCESS(Status))
    {
        /* "$Reparse:$R:$INDEX_ALLOCATION": only the reparse point index of this volume, never created, never a query open. */
        UNICODE_STRING RpName = RTL_CONSTANT_STRING(L"$Reparse");
        struct ngc_stat Ps;
        Ps.mft_ref = 0;
        if (Parent)
            ngc_stat(Parent, &Ps);
        if (Missing)
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        else if (Query)
            Status = STATUS_NOT_SUPPORTED;
        else if ((Ps.mft_ref & 0xffffffffffffULL) != 11 || !RtlEqualUnicodeString(&Comp, &RpName, TRUE))
            Status = STATUS_OBJECT_NAME_INVALID;
    }
walked:
    if (NT_SUCCESS(Status) && Missing && Parent)
        ngc_stat(Parent, &PSt);
    if (NT_SUCCESS(Status) && Missing)
    {
        /* Create the missing last component. */
        BOOLEAN WantDir = (Options & FILE_DIRECTORY_FILE) != 0;
        if (Disposition == FILE_OPEN || Disposition == FILE_OVERWRITE)
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        else if (Vcb->ReadOnly)
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        else if (Stack->Parameters.Create.EaLength)
            Status = STATUS_EAS_NOT_SUPPORTED;      /* extended attributes are not stored */
        else if (!NgValidName(&Comp))
            Status = STATUS_OBJECT_NAME_INVALID;
        else if (Trailing && !WantDir)
            Status = STATUS_OBJECT_NAME_INVALID;
        else if (WantDir && (FileAttributes & FILE_ATTRIBUTE_TEMPORARY))
            Status = STATUS_INVALID_PARAMETER;
        else if (((PSt.mft_ref & 0xffffffffffffULL) < NG_FIRST_USER_FILE &&
                  (PSt.mft_ref & 0xffffffffffffULL) != 5) ||
                 (Vcb->DeletedMftNo && (PSt.mft_ref & 0xffffffffffffULL) == Vcb->DeletedMftNo))
            Status = STATUS_ACCESS_DENIED;   /* no new entries inside the metadata directories and $Extend\$Deleted */
        else if (!NT_SUCCESS(Status = NgReadSecurity(Vcb, Parent, &ParentSd)))
            ;
        else if (Check && !NT_SUCCESS(Status = NgCheckCreateAccess(As, ParentSd, WantDir)))
            ;
        else
        {
            NTSTATUS SecStatus = STATUS_SUCCESS;
            Err = ngc_create(Vcb->Core, Parent, Comp.Buffer, Comp.Length / sizeof(WCHAR), WantDir, &Node);
            if (!Err)
            {
                NgMakeShortName(Vcb, Parent, Node, Comp.Buffer, Comp.Length / sizeof(WCHAR));
                if (!WantDir)
                    NgTunnelApply(Vcb, Parent, Node, &Comp);
            }
            if (!Err)
            {
                unsigned int Attrs = (FileAttributes & NG_SETTABLE_ATTRS) | (WantDir ? 0 : FILE_ATTRIBUTE_ARCHIVE);
                Created = TRUE;
                CreatedNode = TRUE;
                Information = FILE_CREATED;
                Err = ngc_set_info(Vcb->Core, Node, NULL, Attrs, NG_SETTABLE_ATTRS);
                /* Never the core's own default (Everyone full access): what the directory passes on. */
                if (!Err)
                    Err = NgAssignNewSecurity(Vcb, Node, ParentSd, As, WantDir, &SecStatus);
                if (Err)
                    ngc_unlink(Vcb->Core, Parent, Comp.Buffer, Comp.Length / sizeof(WCHAR), Node);
            }
            if (!Err && Stream.Length)
            {
                /* "file:stream" for a new file: the file, then the stream (or neither). */
                ngc_node *S = NULL;
                Err = ngc_create_stream(Vcb->Core, Node, Stream.Buffer, Stream.Length / sizeof(WCHAR), &S);
                if (!Err)
                {
                    ngc_put(Node);
                    Node = S;
                }
                else
                {
                    ngc_unlink(Vcb->Core, Parent, Comp.Buffer, Comp.Length / sizeof(WCHAR), Node);
                }
            }
            if (Err)
                Status = NT_SUCCESS(SecStatus) ? NgErrnoToStatus(Err) : SecStatus;
            else
                NgAfterChange(Vcb);
        }
    }
    if (NT_SUCCESS(Status))
        ngc_stat(Node, &St);
    if (NT_SUCCESS(Status) && ByIdRef)
    {
        /* The path was re-walked without the lock: a concurrent rename could have put another
         * file where the ID's path now leads.  Refuse unless it is still the record the ID named. */
        ULONGLONG Want = ByIdRef & 0xffffffffffffULL;
        USHORT WantSeq = (USHORT)(ByIdRef >> 48);
        if ((St.mft_ref & 0xffffffffffffULL) != Want || (WantSeq && (USHORT)(St.mft_ref >> 48) != WantSeq))
            Status = STATUS_INVALID_PARAMETER;
    }
    if (Parent)
        ngc_stat(Parent, &PSt);
    else
        PSt.mft_ref = 5;    /* the root is its own parent */
    /*
     * An open of an existing file reads the file's descriptor here, while this walk holds the lock, and lets go of the
     * directory the file was found in (its record number is kept for the rare open that has to read the directory's
     * descriptor as well).  The open took the lock three times more for that: to read the descriptor, to refresh the
     * state it had just read, and to put the directory.
     */
    if (NT_SUCCESS(Status) && Check && !CreatedNode && !StreamChecked)
        OpenSdStatus = NgReadSecurity(Vcb, Node, &OpenSd);
    if (Parent)
    {
        ParentNo = PSt.mft_ref & 0xffffffffffffULL;
        ngc_put(Parent);
        Parent = NULL;
    }
    if (Query && NT_SUCCESS(Status) && Node)
    {
        /* No FCB for a query: the node goes now, and a file whose FCB says it cannot be opened (or a stream) is left to the open. */
        if (Stream.Length || Missing || NgFcbBlocksQuery(Vcb, St.mft_ref & 0xffffffffffffULL))
            Status = STATUS_NOT_SUPPORTED;
        ngc_put(Node);
        Node = NULL;
    }
    /*
     * The FCB of what the walk found is found or listed in this hold, so it is made from the state just read: an open
     * of a file that has an FCB already (one a handle keeps, or one Mm and Cc keep alive after the last handle) takes
     * that FCB and lets go of the node; otherwise a new FCB takes the node and the state and is listed before the lock
     * goes.  Listed only after the lock was let go, it could carry a size another FCB of the file had changed meanwhile
     * (and then been freed), or the node of a file a delete had unlinked meanwhile, next to the FCB a later open lists
     * for that record.  The FCB is counted in Opening from here; every exit below goes through out:, which gives it back.
     */
    else if (NT_SUCCESS(Status) && Node)
    {
        Fcb = NgFindFcbForOpen(Vcb, St.mft_ref, &Stream);
        if (Fcb)
        {
            ngc_put(Node);
            Node = NULL;
        }
        else if (Stream.Length > sizeof(((PNG_FCB)NULL)->StreamBuffer) || !(Fcb = NgAllocateFcb(Vcb)))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else
        {
            Fcb->Node = Node;
            Fcb->HasNode = TRUE;
            Node = NULL;
            Fcb->IsDirectory = St.is_dir ? TRUE : FALSE;
            Fcb->IsRoot = (Full.Length == sizeof(WCHAR));
            RtlInitEmptyUnicodeString(&Fcb->Stream, Fcb->StreamBuffer, sizeof(Fcb->StreamBuffer));
            RtlCopyUnicodeString(&Fcb->Stream, &Stream);
            NgSetStat(Fcb, &St);
            Fcb->LogicalVdl = Fcb->Header.FileSize.QuadPart;
            /* A new segment holds pages read from the stream, none past its end (a read past it is zero filled) */
            Fcb->TailZeroFrom = Fcb->Header.FileSize.QuadPart;
            /* Its record was made by this create: the first flush need not read the disk (not shared yet: no lock needed). */
            Fcb->HomeFresh = CreatedNode && !Stream.Length;
            Found = NgInsertOrFindFcb(Vcb, Fcb);
            if (Found != Fcb)
            {
                /* Not expected (every FCB is listed under CoreLock): the listed one is used. */
                NgDereferenceFcb(Fcb);
                Fcb = Found;
            }
        }
        if (Fcb)
            Opening = TRUE;
    }
    if (Exclusive)
        NgReleaseCore(Vcb);
    else
        NgReleaseCoreShared(Vcb, &Hold);

    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND && Missing == FALSE && Disposition != FILE_OPEN &&
            Disposition != FILE_OVERWRITE && Vcb->ReadOnly)
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        goto out;
    }
    IsDir = St.is_dir ? TRUE : FALSE;
    if (!Created && !Stream.Length && !(Stack->Flags & SL_OPEN_PAGING_FILE) && !Query)
    {
        /* The active paging file refuses every other open with a sharing violation, before the
         * attribute checks of an overwrite could answer access denied (as Windows does).  The
         * authoritative check is repeated under the FCB list lock below. */
        PNG_FCB Pf = NgFindFcb(Vcb, St.mft_ref & 0xffffffffffffULL);
        BOOLEAN Paging = Pf && Pf->IsPagingFile;
        if (Pf)
            NgDereferenceFcb(Pf);
        if (Paging)
        {
            Status = STATUS_SHARING_VIOLATION;
            goto out;
        }
    }
    if (!Created)
    {
        /* The type checks come first: CreateFile on a directory fails with access denied for any
         * disposition, and a directory request on a file reports that before anything else. */
        if ((Options & FILE_NON_DIRECTORY_FILE) && IsDir)
        {
            Status = STATUS_FILE_IS_A_DIRECTORY;
            goto out;
        }
        if ((Options & FILE_DIRECTORY_FILE) && !IsDir)
        {
            Status = STATUS_NOT_A_DIRECTORY;
            goto out;
        }
        if (Disposition == FILE_CREATE)
        {
            Status = STATUS_OBJECT_NAME_COLLISION;
            goto out;
        }
        if (Vcb->ReadOnly && ((Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF) ||
                              (Options & FILE_DELETE_ON_CLOSE) || ((Access & NG_WRITE_ACCESS) && !(NG_PERMISSIVE_OPEN || Vcb->Damaged))))
        {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            goto out;
        }
        if (!IsDir && (St.file_attributes & FILE_ATTRIBUTE_READONLY))
        {
            /* Supersede replaces the file and is allowed; overwrite keeps it and is not. */
            if ((Access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL)) ||
                Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF)
            {
                Status = STATUS_ACCESS_DENIED;
                goto out;
            }
            if (Options & FILE_DELETE_ON_CLOSE)
            {
                Status = STATUS_CANNOT_DELETE;
                goto out;
            }
        }
        if ((Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE))
        {
            if (IsDir)
            {
                Status = STATUS_OBJECT_NAME_COLLISION;
                goto out;
            }
            /* Win32 CREATE_ALWAYS on a hidden or system file must carry those attributes. */
            if (((St.file_attributes & FILE_ATTRIBUTE_HIDDEN) && !(FileAttributes & FILE_ATTRIBUTE_HIDDEN)) ||
                ((St.file_attributes & FILE_ATTRIBUTE_SYSTEM) && !(FileAttributes & FILE_ATTRIBUTE_SYSTEM)))
            {
                Status = STATUS_ACCESS_DENIED;
                goto out;
            }
        }
    }
    if ((Options & FILE_DIRECTORY_FILE) && !IsDir)
    {
        Status = STATUS_NOT_A_DIRECTORY;
        goto out;
    }
    if ((Options & FILE_NON_DIRECTORY_FILE) && IsDir)
    {
        Status = STATUS_FILE_IS_A_DIRECTORY;
        goto out;
    }
    if (Trailing && !IsDir)
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto out;
    }
    if (Check && CreatedNode)
    {
        /* The creator of a new file or directory gets what it asked for. */
        NgGrantNewFile(As);
    }
    else if (Check && !StreamChecked)
    {
        ACCESS_MASK Implied = 0;
        if (Disposition == FILE_SUPERSEDE)
            Implied = DELETE;
        else if (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF)
            Implied = FILE_WRITE_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES;
        Status = NgCheckOpen(Vcb, As, OpenSd, OpenSdStatus, Name == &FileObject->FileName ? ParentNo : 0, Implied);
        if (!NT_SUCCESS(Status))
            goto out;
    }

    if (Query)
    {
        /* What NgQueryInformation answers for FileNetworkOpenInformation, from the state the walk read.  Zeroed first: the
         * structure has padding, and the buffer is the I/O manager's stack, which it copies to the caller whole. */
        RtlZeroMemory(Query, sizeof(*Query));
        Query->CreationTime.QuadPart = St.crtime;
        Query->LastAccessTime.QuadPart = St.atime;
        Query->LastWriteTime.QuadPart = St.mtime;
        Query->ChangeTime.QuadPart = St.ctime;
        Query->AllocationSize.QuadPart = IsDir ? 0 : St.alloc;
        Query->EndOfFile.QuadPart = IsDir ? 0 : St.size;
        Query->FileAttributes = NgFileAttributes(NULL, &St);
        Status = STATUS_SUCCESS;
        goto out;
    }

    /* The access the handle actually holds, after the check: MAXIMUM_ALLOWED and backup/restore are
     * resolved here, so the sharing, read-only, image and metadata gates below see the real grant. */
    Effective = Access;
    RtlMapGenericMask(&Effective, IoGetFileObjectGenericMapping());
    if (Check)
        Effective = As->PreviouslyGrantedAccess;
    else
    {
        /* A trusted kernel open carries backup/restore-granted bits in PreviouslyGrantedAccess. */
        Effective |= As ? As->PreviouslyGrantedAccess : 0;
        if (Effective & MAXIMUM_ALLOWED)
            Effective = (Effective & ~MAXIMUM_ALLOWED) | FILE_ALL_ACCESS;
    }
    /* A read-only file, or a metadata file, resolves MAXIMUM_ALLOWED and generic rights to write
     * bits the caller did not explicitly request; drop them so the open reads rather than fails. */
    if (!CreatedNode && !IsDir &&
        !((Access | (As ? As->OriginalDesiredAccess : 0)) &
          (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                    WRITE_DAC | WRITE_OWNER | DELETE | FILE_DELETE_CHILD | GENERIC_WRITE | GENERIC_ALL)) &&
        Disposition != FILE_OVERWRITE && Disposition != FILE_OVERWRITE_IF && Disposition != FILE_SUPERSEDE &&
        !(Options & FILE_DELETE_ON_CLOSE) && !Stream.Length &&
        (((St.mft_ref & 0xffffffffffffULL) < NG_FIRST_USER_FILE) ||
         (St.file_attributes & FILE_ATTRIBUTE_READONLY)))
    {
        ACCESS_MASK W = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                        WRITE_DAC | WRITE_OWNER | DELETE | FILE_DELETE_CHILD;
        Effective &= ~W;
        if (Check)
            As->PreviouslyGrantedAccess &= ~W;
    }

    Ccb = NgAllocateCcb(&Full, &Long);
    if (!Ccb || !Fcb)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    if (!OpenTarget && Full.Length > sizeof(WCHAR))
    {
        Ccb->ParentMftNo = PSt.mft_ref & 0xffffffffffffULL;
        Ccb->NameLength = (USHORT)RealLen;
        RtlCopyMemory(Ccb->Name, Real, RealLen * sizeof(WCHAR));
    }
    Ccb->DeleteOnClose = Ccb->OpenedDeleteOnClose = (Options & FILE_DELETE_ON_CLOSE) != 0;
    Ccb->AppendOnly = (Effective & FILE_APPEND_DATA) && !(Effective & FILE_WRITE_DATA);
    Ccb->ShareDelete = (Stack->Parameters.Create.ShareAccess & FILE_SHARE_DELETE) != 0;
    Ccb->Granted = Effective;
    Ccb->ReparseIndex = IndexOpen;
    if (Fcb->DeletePending)
    {
        Status = STATUS_DELETE_PENDING;
        goto out;
    }
    if (!IsDir && ((St.flags & NGC_ATTR_ENCRYPTED) || (St.file_attributes & FILE_ATTRIBUTE_ENCRYPTED)))
    {
        /* A file that Windows encrypted: its data is encrypted with a key we do not have and cannot read, so an open that
         * asks for data access is refused, as Windows 10 refuses it for a user without the key (measured: CreateFile
         * for reading gives ERROR_ACCESS_DENIED; listing and attribute queries work).  It is tested on the granted
         * access, so generic rights and a backup grant count, and a backup-intent open gets no data either.  An open
         * that asks for MAXIMUM_ALLOWED and no data right gets what is left without them. */
        const ACCESS_MASK D = FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_EXECUTE;
        ACCESS_MASK Original = As ? As->OriginalDesiredAccess : Access, Asked = Original & ~MAXIMUM_ALLOWED;
        RtlMapGenericMask(&Asked, IoGetFileObjectGenericMapping());
        if (!(Asked & D) && (Original & MAXIMUM_ALLOWED))
        {
            Effective &= ~D;
            if (As)
            {
                As->PreviouslyGrantedAccess = (Check ? As->PreviouslyGrantedAccess : As->PreviouslyGrantedAccess | Effective) & ~D;
                As->RemainingDesiredAccess &= ~(MAXIMUM_ALLOWED | D);
            }
            Ccb->Granted = Effective;
        }
        if (((Effective | (As ? As->RemainingDesiredAccess : 0)) & D) ||
            (!Created && (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE)))
        {
            DPRINT1("ntfsng: data open of the encrypted file %I64x refused\n", Fcb->MftNo);
            Status = STATUS_ACCESS_DENIED;
            goto out;
        }
    }
    if (!IsDir && (Fcb->Stat.flags & NGC_ATTR_NOWRITE))
    {
        /* Writes to compressed, encrypted, WOF and sparse streams with holes are not implemented: refuse them here,
         * before Cc or a mapped view could accept data that a paging write would later drop. */
        const ACCESS_MASK W = FILE_WRITE_DATA | FILE_APPEND_DATA;
        ACCESS_MASK Original = As ? As->OriginalDesiredAccess : Access, Asked = Original & ~MAXIMUM_ALLOWED;
        RtlMapGenericMask(&Asked, IoGetFileObjectGenericMapping());
        if (!(Asked & W) && (Original & MAXIMUM_ALLOWED))
        {
            /* A maximum-allowed open gets everything but data writes (the object manager would turn an
             * unresolved MAXIMUM_ALLOWED into GENERIC_ALL), also when a backup privilege granted them. */
            Effective &= ~W;
            if (As)
            {
                As->PreviouslyGrantedAccess = (Check ? As->PreviouslyGrantedAccess : As->PreviouslyGrantedAccess | Effective) & ~W;
                As->RemainingDesiredAccess &= ~(MAXIMUM_ALLOWED | W);
            }
            Ccb->Granted = Effective;
        }
        if (((Effective | (As ? As->RemainingDesiredAccess : 0)) & W) ||
            (!Created && (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE)))
        {
            DPRINT1("ntfsng: write open of a compressed/encrypted/sparse stream %I64x refused\n", Fcb->MftNo);
            Status = STATUS_ACCESS_DENIED;
            goto out;
        }
    }
    if (((St.mft_ref & 0xffffffffffffULL) < NG_FIRST_USER_FILE || Ccb->ParentMftNo == 11) && !Fcb->IsRoot)
    {
        /* The NTFS metadata files ($MFT, $LogFile, $Bitmap, ...) and the $Extend children are never
         * opened for writing,
         * truncated, deleted, retitled or given a stream; as on Windows, only reads are allowed.
         * The granted access is tested, so MAXIMUM_ALLOWED and backup intent cannot slip a write in. */
        if ((Effective & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                          WRITE_DAC | WRITE_OWNER | DELETE | FILE_DELETE_CHILD)) ||
            Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE ||
            (Options & FILE_DELETE_ON_CLOSE) || Stream.Length)
        {
            Status = STATUS_ACCESS_DENIED;
            goto out;
        }
    }
    if (!IsDir && Fcb->SectionObjectPointers.ImageSectionObject &&
        (Effective & FILE_WRITE_DATA) && !MmFlushImageSection(&Fcb->SectionObjectPointers, MmFlushForWrite))
    {
        /* A file mapped as an image (a running program) cannot be opened for writing. */
        Status = STATUS_SHARING_VIOLATION;
        goto out;
    }
    if (!IsDir && (Options & FILE_DELETE_ON_CLOSE) && Fcb->SectionObjectPointers.ImageSectionObject &&
        !MmFlushImageSection(&Fcb->SectionObjectPointers, MmFlushForDelete))
    {
        /* Nor can it be opened to delete it when closed (Windows Server 2022: error 5 at the open, the file is kept). */
        Status = STATUS_CANNOT_DELETE;
        goto out;
    }

    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    if (Vcb->LockedBy)
    {
        /* The volume was locked after this open passed its first check. */
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        Status = STATUS_ACCESS_DENIED;
        goto out;
    }
    if (Fcb->Deleted || Fcb->DeletePending || (Fcb->Stream.Length && NgBaseDeletePendingLocked(Vcb, Fcb->MftNo)))
    {
        /* Its record went with the file's last name while this create ran, or that delete is pending now. */
        Status = STATUS_DELETE_PENDING;
    }
    else
    {
        /* Overwrite and supersede modify the file, so they are checked for sharing against the
         * access they imply (write, or DELETE for supersede) as FastFAT does, even when the caller
         * did not ask for it; the handle itself takes only the access it requested. */
        ACCESS_MASK Added = 0;
        if (!Created)
        {
            if (Disposition == FILE_SUPERSEDE)
                Added = DELETE & ~Effective;
            else if (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF)
                Added = (FILE_WRITE_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES) & ~Effective;
        }
        BOOLEAN Paging = (Stack->Flags & SL_OPEN_PAGING_FILE) != 0;
        Status = STATUS_SUCCESS;
        /* The active paging file is open to Mm only; both the guard and the promotion happen here,
         * under the lock, so an ordinary open cannot slip in while Mm promotes the FCB. */
        if (Fcb->IsPagingFile && !Paging)
            Status = STATUS_SHARING_VIOLATION;
        else if (Paging && Fcb->OpenHandles && !Fcb->IsPagingFile)
            Status = STATUS_SHARING_VIOLATION;
        if (NT_SUCCESS(Status) && Fcb->OpenHandles && Added)
            Status = IoCheckShareAccess(Effective | Added, Stack->Parameters.Create.ShareAccess, FileObject,
                                        &Fcb->ShareAccess, FALSE);
        /*
         * An open of the file for DELETE: every open handle of its named streams opened through the same name must share delete
         * (NgStreamsDenyDeleteByNameLocked); an open without a name of its own (by id) checks all of them.
         */
        if (NT_SUCCESS(Status) && !Fcb->Stream.Length && ((Effective | Added) & DELETE) &&
            (Ccb->NameLength ? NgStreamsDenyDeleteByNameLocked(Vcb, Fcb->MftNo, Fcb, Ccb->ParentMftNo, Ccb->Name, Ccb->NameLength)
                             : NgStreamsDenyDeleteLocked(Vcb, Fcb->MftNo, Fcb)))
            Status = STATUS_SHARING_VIOLATION;
        if (NT_SUCCESS(Status))
        {
            if (Fcb->OpenHandles)
                Status = IoCheckShareAccess(Effective, Stack->Parameters.Create.ShareAccess, FileObject,
                                            &Fcb->ShareAccess, TRUE);
            else
                IoSetShareAccess(Effective, Stack->Parameters.Create.ShareAccess, FileObject, &Fcb->ShareAccess);
        }
        if (NT_SUCCESS(Status) && Paging && !Fcb->IsPagingFile)
        {
            Fcb->IsPagingFile = TRUE;
            Vcb->PagingFiles++;
            SetPaging = TRUE;   /* roll back if the paging open fails below */
        }
    }
    if (NT_SUCCESS(Status))
    {
        Fcb->OpenHandles++;
        Shared = TRUE;
        /* From here a rename through another handle of the file updates this one's name too. */
        InsertTailList(&Fcb->CcbList, &Ccb->FcbLinks);
    }
    Fcb->Opening--;
    Opening = FALSE;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (!NT_SUCCESS(Status))
        goto out;

    FileObject->FsContext = Fcb;
    FileObject->FsContext2 = Ccb;
    FileObject->SectionObjectPointer = &Fcb->SectionObjectPointers;
    FileObject->Vpb = Vcb->Vpb;
    if (Stack->Flags & SL_OPEN_PAGING_FILE)
    {
        /* A paging file is a plain unnamed stream; its page I/O bypasses the core (pagefile.c).
         * IsPagingFile was published under the lock above; undo it here if this open is rejected. */
        if (IsDir || Stream.Length || Vcb->ReadOnly)
        {
            FileObject->FsContext = NULL;
            FileObject->FsContext2 = NULL;
            Status = STATUS_ACCESS_DENIED;
            goto out;
        }
    }

    if (!Created && (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE))
    {
        unsigned int Attrs = (FileAttributes & NG_SETTABLE_ATTRS) | FILE_ATTRIBUTE_ARCHIVE;
        ExAcquireResourceExclusiveLite(Fcb->Header.Resource, TRUE);
        Status = NgSetFileSize(Fcb, FileObject, 0);
        if (NT_SUCCESS(Status) && (Fcb->SectionObjectPointers.SharedCacheMap || Fcb->SectionObjectPointers.DataSectionObject))
            NgPurgeFrom(Fcb, 0);
        if (NT_SUCCESS(Status))
        {
            NgAcquireCore(Vcb);
            Err = NgEnsureNode(Fcb);
            if (!Err)
                Err = ngc_set_info(Vcb->Core, Fcb->Node, NULL, Attrs, Stream.Length ? 0 : NG_SETTABLE_ATTRS);
            if (!Err)
                ngc_stat(Fcb->Node, &Fcb->Stat);
            NgAfterChange(Vcb);
            NgReleaseCore(Vcb);
            if (Err)
                Status = NgErrnoToStatus(Err);
        }
        ExReleaseResourceLite(Fcb->Header.Resource);
        if (!NT_SUCCESS(Status))
        {
            FileObject->FsContext = NULL;
            FileObject->FsContext2 = NULL;
            goto out;
        }
        Information = Disposition == FILE_SUPERSEDE ? FILE_SUPERSEDED : FILE_OVERWRITTEN;
        NgNotifyFcb(Vcb, &Ccb->LongPath, &Ccb->Path,
                    FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES,
                    FILE_ACTION_MODIFIED, Fcb, Ccb->ParentMftNo);
    }
    if (Created && Stream.Length)
        NgNotifyFcb(Vcb, &Ccb->LongPath, &Ccb->Path, FILE_NOTIFY_CHANGE_STREAM_NAME, FILE_ACTION_ADDED_STREAM, Fcb,
                    Ccb->ParentMftNo);
    else if (Created)
        NgNotifyFcb(Vcb, &Ccb->LongPath, &Ccb->Path,
                    IsDir ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME, FILE_ACTION_ADDED,
                    Fcb, Ccb->ParentMftNo);

    Irp->IoStatus.Information = Information;
    Shared = FALSE;
    Fcb = NULL;
    Ccb = NULL;
    InterlockedIncrement(&NgGlobal.Opens);

out:
    if (Opening)
    {
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        Fcb->Opening--;
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
    }
    if (Shared)
    {
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        IoRemoveShareAccess(FileObject, &Fcb->ShareAccess);
        Fcb->OpenHandles--;
        RemoveEntryList(&Ccb->FcbLinks);
        if (SetPaging && Fcb->OpenHandles == 0)
        {
            Fcb->IsPagingFile = FALSE;   /* this open promoted it, then failed, and holds the only ref */
            Vcb->PagingFiles--;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
    }
    if (Node || Parent)
    {
        NgAcquireCore(Vcb);
        if (Node)
            ngc_put(Node);
        if (Parent)
            ngc_put(Parent);
        NgReleaseCore(Vcb);
    }
    if (Fcb)
        NgDereferenceFcb(Fcb);
    if (Ccb)
        NgFreeCcb(Ccb);
    if (ParentSd)
        ExFreePoolWithTag(ParentSd, TAG_NTFSNG);
    if (OpenSd)
        ExFreePoolWithTag(OpenSd, TAG_NTFSNG);
    ExFreePoolWithTag(Real, TAG_NTFSNG);
    if (Long.Buffer && Long.Buffer != Full.Buffer)
        ExFreePoolWithTag(Long.Buffer, TAG_NTFSNG);
    if (RelatedLong.Buffer)
        ExFreePoolWithTag(RelatedLong.Buffer, TAG_NTFSNG);
    ExFreePoolWithTag(Full.Buffer, TAG_NTFSNG);
    if (ById.Buffer)
        ExFreePoolWithTag(ById.Buffer, TAG_NTFSNG);
    return Status;
}

static NTSTATUS NgCleanupGated(PDEVICE_OBJECT DeviceObject, PIRP Irp);

/*
 * IRP_MJ_CLEANUP.  A volume handle is marked cleaned up and gives up the volume lock first (a holder
 * that wrote the disk directly dismounts the volume then, NgEndLock); the rest runs with the create
 * gate shared, so the metadata changes of a last cleanup (a delete, timestamps) never land after a
 * volume lock's flush or during a dismount.
 */
/*
 * Mm keeps a file's data section as long as one of its pages is resident: every page holds a reference on the segment,
 * the segment one on the file object, and the file object (whose close frees the FCB) one on the FCB.  Without a
 * handle a file whose data was read or written is therefore never closed, and every such file touched since boot
 * keeps its FCB, file object, CCB and segment.  The FCBs that went idle this way are listed, oldest first;
 * past NgGlobal.FcbCacheMax of them the oldest are flushed and purged, which lets Mm drop the segment, the file
 * object get closed and the FCB freed.  The newest stay: a file opened again soon finds its cached pages.
 * An FCB leaves the list when it is opened again (NgInsertOrFindFcb) or freed (NgFcbRemoveLocked).
 */
static VOID NgFcbTrimIdle(PNG_VCB Vcb);

VOID NgFcbIdle(PNG_FCB Fcb)
{
    PNG_VCB Vcb = Fcb->Vcb;

    if (Fcb->OpenHandles || !Fcb->HasNode || Fcb->IsDirectory || Fcb->IsVolume ||
        !Fcb->SectionObjectPointers.DataSectionObject)
        return;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    if (Fcb->VcbLinks.Flink && !Fcb->OpenHandles && !Fcb->Opening && !Fcb->Deleted && !Fcb->DeletePending &&
        !Fcb->IsPagingFile)
    {
        /* Again at the tail when it was listed already: the list is in order of last use. */
        if (Fcb->IdleLinks.Flink)
        {
            RemoveEntryList(&Fcb->IdleLinks);
            Vcb->IdleCount--;
        }
        InsertTailList(&Vcb->IdleList, &Fcb->IdleLinks);
        Vcb->IdleCount++;
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    NgFcbTrimIdle(Vcb);
}

/*
 * Caller holds a counted reference, drops it here.  Nothing else is held: closing the file object runs NgClose.
 * An idle FCB that still has a shared cache map is not flushed here: Cc keeps the map of a closed file until its
 * lazy writer wrote the dirty data, then deletes it.  Flushing it now would bring back the synchronous write at
 * every close (the FCB evicted is only some 1000 closes old); it goes back to the tail and is evicted once the map
 * is gone.
 */
static VOID NgEvictFcb(PNG_FCB Fcb)
{
    PNG_VCB Vcb = Fcb->Vcb;
    BOOLEAN Requeue = FALSE;

    /* Only an idle FCB nobody is working on; a writer that comes in meanwhile waits for the main resource. */
    if (ExAcquireResourceExclusiveLite(&Fcb->MainResource, FALSE))
    {
        BOOLEAN Idle;
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        Idle = !Fcb->OpenHandles && !Fcb->Opening && !Fcb->Deleted && !Fcb->DeletePending && !Fcb->IsPagingFile &&
               !Vcb->Dismounted && !Vcb->WrongMedia && !Vcb->LockedBy;
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (Idle && Fcb->SectionObjectPointers.SharedCacheMap)
        {
            Requeue = TRUE;
        }
        else if (Idle && Fcb->SectionObjectPointers.DataSectionObject)
        {
            IO_STATUS_BLOCK Iosb;
            NgFlushStream(Fcb, &Iosb);
            if (NT_SUCCESS(Iosb.Status))
                NgPurgeFrom(Fcb, 0);
        }
        ExReleaseResourceLite(&Fcb->MainResource);
    }
    if (Requeue)
    {
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (Fcb->VcbLinks.Flink && !Fcb->IdleLinks.Flink && !Fcb->OpenHandles && !Fcb->Opening && !Fcb->Deleted &&
            !Fcb->DeletePending)
        {
            InsertTailList(&Vcb->IdleList, &Fcb->IdleLinks);
            Vcb->IdleCount++;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
    }
    NgDereferenceFcb(Fcb);
}

static VOID NgFcbTrimIdle(PNG_VCB Vcb)
{
    ULONG Round;

    /* A few per call keep a cleanup's latency bounded; one in, one out keeps up in a steady state. */
    for (Round = 0; Round < 8; Round++)
    {
        PNG_FCB Fcb;
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if ((ULONG)Vcb->IdleCount <= NgGlobal.FcbCacheMax || IsListEmpty(&Vcb->IdleList))
        {
            KeReleaseGuardedMutex(&Vcb->FcbListLock);
            return;
        }
        Fcb = CONTAINING_RECORD(RemoveHeadList(&Vcb->IdleList), NG_FCB, IdleLinks);
        Fcb->IdleLinks.Flink = Fcb->IdleLinks.Blink = NULL;
        Vcb->IdleCount--;
        InterlockedIncrement(&Fcb->RefCount);   /* under the lock: a close cannot free it meanwhile */
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        NgEvictFcb(Fcb);
    }
}

NTSTATUS NgCleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (!Fcb)
        return STATUS_SUCCESS;
    if (Fcb->IsVolume)
    {
        NgEndLock(Vcb, FileObject, TRUE);
        /* A shrink this handle prepared and did not commit is forgotten (FSCTL_SHRINK_VOLUME). */
        NgAcquireCore(Vcb);
        if (Vcb->ShrinkOwner == FileObject)
        {
            Vcb->ShrinkOwner = NULL;
            Vcb->ShrinkSectors = 0;
        }
        NgReleaseCore(Vcb);
    }
    ExAcquireResourceSharedLite(&Vcb->CreateGate, TRUE);
    /* A dismount that ran while this cleanup waited for the gate left no core behind; a volume cut off
     * from its device (a replaced medium, a removal) may write nothing: only the handle's state goes. */
    Status = (Vcb->Dismounted || Vcb->WrongMedia) ? NgCleanupDismounted(Vcb, Irp) : NgCleanupGated(DeviceObject, Irp);
    ExReleaseResourceLite(&Vcb->CreateGate);
    /* The file object still holds the FCB (its close follows this cleanup). */
    if (NT_SUCCESS(Status))
        NgFcbIdle(Fcb);
    return Status;
}

/* ngc_streams callback: counts the named streams of a file. */
static int NgCountNamedStream(void *Ctx, const unsigned short *Name, unsigned int Len, unsigned long long Size,
                              unsigned long long Alloc)
{
    (void)Name; (void)Size; (void)Alloc;
    if (Len)
        (*(PULONG)Ctx)++;
    return 0;
}

/*
 * IRP_MJ_CREATE.  A create holds CreateGate shared from before its volume checks to its end, and
 * FSCTL_LOCK_VOLUME takes it exclusive to decide the lock, so a lock (and the dismount it allows)
 * never comes while a create runs; one that starts later sees the lock, or the dismount.  A rename
 * takes it exclusive too: no create builds a handle's name from a name that is being renamed.
 */
NTSTATUS NgCreate(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    NTSTATUS Status;
    ExAcquireResourceSharedLite(&Vcb->CreateGate, TRUE);
    if (Vcb->Dismounted)
        Status = STATUS_VOLUME_DISMOUNTED;
    else if (Vcb->RemovePending)
        Status = STATUS_ACCESS_DENIED;
    else
        Status = NgCreateLocked(DeviceObject, Irp, NULL);
    ExReleaseResourceLite(&Vcb->CreateGate);
    return Status;
}

/*
 * FastIoQueryOpen: NtQueryAttributesFile / NtQueryFullAttributesFile (GetFileAttributes, every stat of a program that
 * scans a tree) without a file object, and so without the cleanup and close that follow an open, or the FCB.  The I/O
 * manager passes the create IRP it would send; TRUE means the answer is in *Query, FALSE that the ordinary open runs.
 * Only for a fixed volume that is mounted (a removable medium is verified by the ordinary path).
 * The locks are those of NgDispatch and NgCreate: the create gate shared, then NgCreateLocked takes CoreLock for the walk.
 */
BOOLEAN NTAPI NgFastQueryOpen(PIRP Irp, PFILE_NETWORK_OPEN_INFORMATION Query, PDEVICE_OBJECT DeviceObject)
{
    PNG_VCB Vcb;
    NTSTATUS Status;
    BOOLEAN TopLevel = FALSE;

    if (DeviceObject == NgGlobal.ControlDevice)
        return FALSE;
    Vcb = DeviceObject->DeviceExtension;
    if (Vcb->Dismounted || Vcb->WrongMedia || Vcb->Removable || Vcb->RemovePending)
        return FALSE;
    FsRtlEnterFileSystem();
    if (!IoGetTopLevelIrp())
    {
        IoSetTopLevelIrp(Irp);
        TopLevel = TRUE;
    }
    ExAcquireResourceSharedLite(&Vcb->CreateGate, TRUE);
    if (Vcb->Dismounted || Vcb->RemovePending)
        Status = STATUS_VOLUME_DISMOUNTED;
    else
        Status = NgCreateLocked(DeviceObject, Irp, Query);
    ExReleaseResourceLite(&Vcb->CreateGate);
    if (TopLevel)
        IoSetTopLevelIrp(NULL);
    FsRtlExitFileSystem();
    if (NT_SUCCESS(Status))
    {
        InterlockedIncrement(&NgGlobal.FastQueryHits);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        return TRUE;
    }
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
    {
        /* The walk's own answer for a name that is not there (every create of a new name looks first): the ordinary
         * open would walk again to say the same. */
        InterlockedIncrement(&NgGlobal.FastQueryHits);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        return TRUE;
    }
    InterlockedIncrement(&NgGlobal.FastQueryMisses);
    /* Nothing of this attempt stays: the ordinary open fills the IRP's fields again. */
    return FALSE;
}

/*
 * How long the last cleanup of a delete-pending file waits for the unlocked paging transfers of its named streams to end
 * before it gives the delete up (a transfer ends by itself: a device transfer and CoreLock), and for a reference on a stream
 * inode that no transfer explains.  Each limit is on the time that passed (KeQueryInterruptTime), not on a count of delays: a
 * 1 ms delay lasts a clock tick (about 15.6 ms).  A wait can pass its limit by one tick, so the longest wait of one last cleanup
 * is 100 ms (the closing wait before the stream check in NgCleanupGated) + 5000 + 200 + 100 ms (NgUnlinkLastName) plus four
 * ticks, about 5.46 s, plus the time to get CoreLock back after each wait.  Held meanwhile:
 * CreateGate shared and the file's main resource exclusive (a rename, volume lock, dismount or query-remove that asks for the
 * gate exclusive waits as long); not CoreLock, and FcbListLock only for a look at the stream FCBs.
 */
#define NG_DELETE_TRANSFER_WAIT_MS 5000
#define NG_DELETE_REFERENCE_WAIT_MS 200
/* ... and for the close of a stream handle that is in its cleanup (NgWaitStreamsClosing). */
#define NG_DELETE_CLOSING_WAIT_MS 100

/*
 * A named stream of record MftNo other than Self whose data is being written by an unlocked paging transfer (NgPagingWrite)
 * holds a reference on its attribute inode from ngc_dio_begin to ngc_dio_end, while its handle may be gone long since (the close of
 * the handle itself writes the stream's dirty data when the cache manager does not leave it to the lazy writer, and a lazy write
 * of a closed stream does it as well): the core cannot free the record meanwhile (ngc_unlink_busy).  Waits until Deadline
 * (interrupt time, 100 ns) at the latest for those transfers to end (DioInflight is 0 once its reference is back); TRUE when
 * there was one.  The caller holds no CoreLock: the transfer needs it to end (ngc_dio_end).
 */
static BOOLEAN NgWaitStreamTransfers(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, ULONGLONG Deadline)
{
    PNG_FCB Found[8];
    ULONG Count = 0, i;
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    LARGE_INTEGER Slice;

    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Head->Flink; Entry != Head && Count < RTL_NUMBER_OF(Found); Entry = Entry->Flink)
    {
        PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
        if (F != Self && F->MftNo == MftNo && F->Stream.Length && F->DioInflight)
        {
            InterlockedIncrement(&F->RefCount);
            Found[Count++] = F;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    for (i = 0; i < Count; i++)
    {
        PNG_FCB F = Found[i];
        for (;;)
        {
            KIRQL Irql;
            BOOLEAN Idle;
            ULONGLONG Now;
            KeAcquireSpinLock(&F->DioLock, &Irql);
            Idle = F->DioInflight == 0;
            if (!Idle)
                KeResetEvent(&F->DioEvent);     /* as NgDioChainOrIdle: reset under DioLock by a waiter that finds its condition false */
            KeReleaseSpinLock(&F->DioLock, Irql);
            if (Idle)
                break;
            /* One deadline for all the streams: the time left, not a slice per stream */
            Now = KeQueryInterruptTime();
            if (Now >= Deadline)
                break;
            Slice.QuadPart = -(LONGLONG)(Deadline - Now);
            if (KeWaitForSingleObject(&F->DioEvent, Executive, KernelMode, FALSE, &Slice) == STATUS_TIMEOUT)
                break;
        }
        NgDereferenceFcb(F);
    }
    return Count != 0;
}

/*
 * A named stream of record MftNo other than Self whose last handle is being closed counts as open until its cleanup has counted
 * the handle out, which comes after the cleanup got the stream's resource and before the data of the cache map was written
 * (NgCleanupGated): a delete of the file that comes in meanwhile finds the stream open, and a delete-on-close handle of the file
 * would defer its delete to that handle.  Waits, up to MaxMs, while every open handle of the streams that have one is in its
 * cleanup; a handle that is not closing (an open stream: the delete is deferred to it) ends the wait at once.  A create of a
 * stream that is in progress (Opening) is not waited for: the file's delete is pending, and the create's last check, under
 * FcbListLock, finds that (or the stream FCB deleted, NgDeleteStreams) and fails with STATUS_DELETE_PENDING, so it never adds a
 * handle the delete would wait for (NgRetireStreamsForDelete).  TRUE when it waited.  The caller holds no CoreLock: the
 * cleanups need it.
 */
static BOOLEAN NgWaitStreamsClosing(PNG_VCB Vcb, ULONGLONG MftNo, PNG_FCB Self, ULONG MaxMs)
{
    PLIST_ENTRY Entry, Head = NgFcbBucket(Vcb, MftNo);
    LARGE_INTEGER OneMs;
    BOOLEAN Waited = FALSE;
    /* Bounded by the time that passed, not by counting delays: a 1 ms delay lasts a clock tick (about 15.6 ms) */
    ULONGLONG Deadline = KeQueryInterruptTime() + (ULONGLONG)MaxMs * 10000;

    OneMs.QuadPart = -10000;
    for (;;)
    {
        BOOLEAN Closing = FALSE, Open = FALSE;

        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
        {
            PNG_FCB F = CONTAINING_RECORD(Entry, NG_FCB, HashLinks);
            if (F == Self || F->MftNo != MftNo || !F->Stream.Length || !F->OpenHandles)
                continue;
            /* every handle in its cleanup */
            if (F->CleaningUp >= F->OpenHandles)
                Closing = TRUE;
            else
                Open = TRUE;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (!Closing || Open || KeQueryInterruptTime() >= Deadline)
            break;
        KeDelayExecutionThread(KernelMode, FALSE, &OneMs);
        Waited = TRUE;
    }
    return Waited;
}

/*
 * The last name of a file whose handles are all gone, its delete accepted: the core refuses the unlink (-EBUSY) while one of
 * the record's attribute inodes is referenced, and the references that remain after the last handle of a stream are transient
 * (NgWaitStreamTransfers), so the delete waits for them and is done, as on Windows, where DeleteFile racing a stream close
 * succeeds and removes the file (3,000 rounds, no call failed, no file left).  CoreLock is dropped for the wait (CoreDepth is 1:
 * nothing else of this thread holds it) and nothing else is held but what the cleanup holds anyway (CreateGate shared, the
 * file's main resource): a transfer ends with CoreLock alone, and a paging write of a stream never takes either of those.  The
 * nodes held across the wait are the directory's (a reference) and the FCB's (an FCB without a handle is not renamed or opened
 * meanwhile: delete pending, CreateGate shared).  Err is the last unlink's result, still -EBUSY when the wait was not enough.
 */
static int NgUnlinkLastName(PNG_VCB Vcb, PNG_FCB Fcb, ngc_node *Dir)
{
    /* Time spent in each kind of wait, interrupt time (100 ns): each is bounded by what passed, not by counting delays */
    ULONGLONG TransferSpent = 0, ReferenceSpent = 0, ClosingSpent = 0;
    const ULONGLONG TransferMax = NG_DELETE_TRANSFER_WAIT_MS * 10000ULL, ReferenceMax = NG_DELETE_REFERENCE_WAIT_MS * 10000ULL,
                    ClosingMax = NG_DELETE_CLOSING_WAIT_MS * 10000ULL;
    int Err;

    for (;;)
    {
        struct ngc_stat Now;
        BOOLEAN StreamsOpen = FALSE, Waited;
        ULONGLONG Start;

        ngc_stat(Fcb->Node, &Now);
        /* The last name of a file whose named stream has a handle stays (a create of one in progress fails). */
        if (Now.nlink <= 1 && !NgRetireStreamsForDelete(Vcb, Fcb->MftNo, Fcb, TRUE))
        {
            StreamsOpen = TRUE;
            Err = -NGC_EBUSY;
        }
        else
            Err = ngc_unlink(Vcb->Core, Dir, Fcb->DelName, Fcb->DelNameLength, Fcb->Node);
        if (Err != -NGC_EBUSY || Vcb->CoreDepth != 1 || TransferSpent >= TransferMax ||
            ReferenceSpent >= ReferenceMax || ClosingSpent >= ClosingMax)
            break;
        NgReleaseCore(Vcb);
        Start = KeQueryInterruptTime();
        if (StreamsOpen)
        {
            /* A stream handle that is being closed: its cleanup counts it out in a moment.  An open one stays (Waited FALSE). */
            Waited = NgWaitStreamsClosing(Vcb, Fcb->MftNo, Fcb, (ULONG)((ClosingMax - ClosingSpent + 9999) / 10000));
            ClosingSpent += KeQueryInterruptTime() - Start;
        }
        else if (NgWaitStreamTransfers(Vcb, Fcb->MftNo, Fcb, Start + min(50 * 10000ULL, TransferMax - TransferSpent)))
        {
            TransferSpent += KeQueryInterruptTime() - Start;
            Waited = TRUE;
        }
        else
        {
            /* No transfer to wait for: a reference that is gone in a moment (a read of the stream, a lookup) or never. */
            LARGE_INTEGER OneMs;
            OneMs.QuadPart = -10000;
            KeDelayExecutionThread(KernelMode, FALSE, &OneMs);
            ReferenceSpent += KeQueryInterruptTime() - Start;
            Waited = TRUE;
        }
        NgAcquireCore(Vcb);
        if (Waited)
            InterlockedIncrement(&Vcb->DeleteWaits);
        if (NgEnsureNode(Fcb))
        {
            Err = -NGC_ENOENT;
            break;
        }
        if (!Waited)
            break;      /* a stream that is open: the delete cannot be done (Err is still -EBUSY) */
    }
    return Err;
}

/*
 * Unlinks a delete-pending file or directory (caller holds MainResource exclusive and CreateGate, shared
 * at least) at its last cleanup: the name the delete was asked for, or, after a POSIX delete moved the
 * file to $Extend\$Deleted while other handles stayed open (NgPosixUnlink), that name.
 * KeepOpen: handles of the FCB are still open, so it stays listed (volume lock and dismount count its
 * handles) with its node held (the record cannot be reused); its last cleanup unlists it and parks the node.
 * On failure the delete is dropped (DeletePending cleared, except for a file in $Deleted, which the next
 * mount removes) and the status says why: a debug message "delete of <record> at last close failed <error>"
 * and the count Vcb->DeleteDropped, printed when the volume is dismounted.  A reference on a stream inode of the
 * record is waited for first (NgUnlinkLastName), so what is dropped is an I/O error, a read-only volume, an open
 * named stream or a reference that did not go in the time allowed.
 */
NTSTATUS NgDeleteNow(PNG_FCB Fcb, BOOLEAN KeepOpen)
{
    PNG_VCB Vcb = Fcb->Vcb;
    ngc_node *Dir;
    int Err;

    NgAcquireCore(Vcb);
    Err = NgEnsureNode(Fcb);
    if (!Err)
        Err = ngc_iget(Vcb->Core, Fcb->DelParentMftNo, &Dir);
    if (!Err)
    {
        /* More than one name for a file: removing this one leaves the others, and the data the
         * cache holds belongs to them, so it is kept and the FCB stays listed and alive. */
        BOOLEAN Gone = TRUE;
        if (Fcb->Stream.Length)
            Err = ngc_delete_stream(Vcb->Core, Fcb->Node);
        else if (Fcb->IsDirectory && ngc_dir_empty(Vcb->Core, Fcb->Node) != 1)
            Err = -NGC_ENOTEMPTY;
        else
        {
            Err = NgUnlinkLastName(Vcb, Fcb, Dir);
            if (!Err)
            {
                Gone = NgNodeGone(Fcb->Node);
                if (Gone)
                    NgDeleteStreams(Vcb, Fcb->MftNo, Fcb);
            }
        }
        ngc_put(Dir);
        if (!Err)
        {
            if (!Fcb->Stream.Length && !Fcb->IsDirectory && !Fcb->Orphan)
                NgTunnelAdd(Vcb, Fcb->DelParentMftNo, Fcb->DelName, Fcb->DelNameLength, Fcb->Stat.crtime);
            if (Gone)
            {
                if (KeepOpen)
                    Fcb->Deleted = TRUE;
                else
                    NgUnlistFcb(Fcb);
            }
            else
            {
                /* The file lives on under another name: this FCB is not deleted, so opens of the
                 * surviving link through it must not see STATUS_DELETE_PENDING.  DelPath is kept for
                 * the removal notification below and freed with the FCB. */
                ngc_stat(Fcb->Node, &Fcb->Stat);   /* the link count dropped */
                Fcb->DeletePending = FALSE;
                Fcb->Orphan = FALSE;
            }
            if (!KeepOpen)
                NgParkNode(Fcb);
            NgAfterChange(Vcb);
        }
    }
    NgReleaseCore(Vcb);
    if (Err == -NGC_ENOENT)
    {
        /* The name (or the record) is gone already: a delete of the other name of a hard link, or a rename that replaced
         * this name, removed it meanwhile. Nothing the delete asked for stays, so it is not counted as given up. */
        DPRINT("ntfsng: delete of %I64x at last close: its name is gone already\n", Fcb->MftNo);
        if (!Fcb->Orphan)
            Fcb->DeletePending = FALSE;
    }
    else if (Err)
    {
        DPRINT1("ntfsng: delete of %I64x at last close failed %d\n", Fcb->MftNo, Err);
        InterlockedIncrement(&Vcb->DeleteDropped);
        /* A file a POSIX delete moved to $Extend\$Deleted stays there, for the next mount to remove. */
        if (!Fcb->Orphan)
            Fcb->DeletePending = FALSE;
    }
    else if (Fcb->DelPath.Buffer)
    {
        if (Fcb->Stream.Length)
            NgNotifyFcb(Vcb, &Fcb->DelPath, &Fcb->DelTyped, FILE_NOTIFY_CHANGE_STREAM_NAME, FILE_ACTION_REMOVED_STREAM,
                        Fcb, Fcb->DelParentMftNo);
        else
            NgNotifyFcb(Vcb, &Fcb->DelPath, &Fcb->DelTyped,
                        Fcb->IsDirectory ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME,
                        FILE_ACTION_REMOVED, Fcb, Fcb->DelParentMftNo);
    }
    return Err ? NgErrnoToStatus(Err) : STATUS_SUCCESS;
}

/* Records the name a delete will remove: the one this handle was opened by. */
VOID NgSetDeletePending(PNG_FCB Fcb, PNG_CCB Ccb)
{
    Fcb->DeletePending = TRUE;
    /* The pending notifications of a directory that is going away end now (STATUS_DELETE_PENDING), as a
     * watcher of a removed directory is signalled on FAT: FsRtl matches them by the FCB (the stream id).
     * Nothing is left to complete the second time. */
    if (Fcb->IsDirectory && Fcb->Vcb->NotifySync)
        FsRtlNotifyFullChangeDirectory(Fcb->Vcb->NotifySync, &Fcb->Vcb->DirNotifyList, Fcb, NULL, FALSE, FALSE, 0,
                                       NULL, NULL, NULL);
    Fcb->DelParentMftNo = Ccb->ParentMftNo;
    Fcb->DelNameLength = Ccb->NameLength;
    RtlCopyMemory(Fcb->DelName, Ccb->Name, Ccb->NameLength * sizeof(WCHAR));
    if (Fcb->DelPath.Buffer)
        ExFreePoolWithTag(Fcb->DelPath.Buffer, TAG_NTFSNG);
    RtlZeroMemory(&Fcb->DelPath, sizeof(Fcb->DelPath));
    RtlZeroMemory(&Fcb->DelTyped, sizeof(Fcb->DelTyped));
    {
        PWCHAR Buffer = ExAllocatePoolWithTag(PagedPool,
                                              (ULONG)Ccb->LongPath.Length + Ccb->Path.Length + sizeof(WCHAR),
                                              TAG_NTFSNG);
        if (Buffer)
            NgSetDelPath(Fcb, Buffer, &Ccb->LongPath, &Ccb->Path);
    }
}

/*
 * The delete of a file that waited for the last handle of its named streams (DeferredDelete), done by the cleanup of that
 * handle once it has let go of its own stream's resource (the caller holds CreateGate shared, nothing else).  Base is the
 * file's FCB with the reference the defer took, given back here.  A delete that cannot be done leaves the trace of
 * NgDeleteNow (a "delete of ... failed" line and DeleteDropped).
 */
static VOID NgFinishDeferredDelete(PNG_VCB Vcb, PNG_FCB Base)
{
    BOOLEAN Again = FALSE;

    ExAcquireResourceExclusiveLite(Base->Header.Resource, TRUE);
    if (Base->DeletePending && !Base->Deleted)
    {
        /*
         * No stream handle is added meanwhile (the file's delete is pending: a create of a stream fails, see
         * NgRetireStreamsForDelete), and none was left when this delete was taken (NgTakeDeferredDeleteLocked).  Should one
         * be there all the same, the delete waits for that handle again instead of being given up: checked in the FcbListLock
         * hold a stream's cleanup counts its handle out in, so that cleanup finds the delete waiting.
         */
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (NgStreamsOpenLocked(Vcb, Base->MftNo, Base))
        {
            Base->DeferredDelete = TRUE;
            Again = TRUE;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (!Again && NT_SUCCESS(NgDeleteNow(Base, FALSE)) &&
            (Base->SectionObjectPointers.SharedCacheMap || Base->SectionObjectPointers.DataSectionObject))
        {
            NgPurgeFrom(Base, 0);
        }
    }
    ExReleaseResourceLite(Base->Header.Resource);
    if (Again)
        return;     /* the reference and the count stay with the delete that waits */
    InterlockedDecrement(&Vcb->DeferredDeletes);
    NgDereferenceFcb(Base);
}

static NTSTATUS NgCleanupGated(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_CCB Ccb = FileObject->FsContext2;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    BOOLEAN Last, Delete, Posix = FALSE, DeferPurge = FALSE;
    PNG_FCB DeferredBase = NULL;

    if (Fcb->IsDirectory && Vcb->NotifySync && Ccb)
        FsRtlNotifyCleanup(Vcb->NotifySync, &Vcb->DirNotifyList, Ccb);
    if (!Fcb->IsDirectory && !Fcb->IsVolume)
        FsRtlFastUnlockAll(&Fcb->FileLock, FileObject, IoGetRequestorProcess(Irp), NULL);
    InterlockedIncrement(&Fcb->CleaningUp);     /* until the handle is counted out below: a delete of the file waits for it (NgWaitStreamsClosing) */
    ExAcquireResourceExclusiveLite(Fcb->Header.Resource, TRUE);
    /*
     * FILE_DELETE_ON_CLOSE is a classic delete, or a POSIX one after FILE_DISPOSITION_ON_CLOSE | POSIX; without it, a
     * POSIX disposition set through this handle applies (Windows 10: on a handle opened with FILE_DELETE_ON_CLOSE, a
     * POSIX disposition without FILE_DISPOSITION_ON_CLOSE still leaves a classic delete at its cleanup).
     */
    if (Ccb && Ccb->DeleteOnClose && !Fcb->IsRoot && !Fcb->IsVolume && Ccb->NameLength && !Ccb->Orphaned && !Fcb->Orphan)
    {
        NgSetDeletePending(Fcb, Ccb);
        Posix = Ccb->PosixOnClose;
    }
    else if (Ccb && Ccb->PosixDelete && !Ccb->DeleteOnClose)
    {
        Posix = TRUE;
    }
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    IoRemoveShareAccess(FileObject, &Fcb->ShareAccess);
    if (Ccb)
        Ccb->ShareDelete = TRUE;    /* the handle is closed: its share mode no longer refuses a delete (it stays listed until its close) */
    Last = (--Fcb->OpenHandles == 0);
    InterlockedDecrement(&Fcb->CleaningUp);
    /* The last stream handle of a file whose delete waits for it: this cleanup does the delete at its end */
    if (Last && Fcb->Stream.Length)
        DeferredBase = NgTakeDeferredDeleteLocked(Vcb, Fcb->MftNo, Fcb);
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    Delete = Last && Fcb->DeletePending && !Fcb->Deleted;
    /* Other handles stay open: the POSIX delete removes the name now (info.c); the last cleanup frees the file. */
    if (!Last && Posix && Fcb->DeletePending && !Fcb->Deleted && !Fcb->Orphan)
        NgPosixUnlink(Fcb);
    if (Delete && !Fcb->IsDirectory && Fcb->SectionObjectPointers.ImageSectionObject &&
        !MmFlushImageSection(&Fcb->SectionObjectPointers, MmFlushForDelete))
    {
        /* A running program's file is not deleted (FILE_DELETE_ON_CLOSE skipped this check). */
        Fcb->DeletePending = FALSE;
        Delete = FALSE;
    }
    if (!Fcb->IsDirectory && !Fcb->IsVolume)
    {
        BOOLEAN LastLink = FALSE;
        ULONG NamedStreams = 0;
        if (Delete && !Fcb->Stream.Length)
        {
            /* Discard the cache only when this is the file's last name; another hard link's data
             * (and its paging writes through this FCB) must survive the delete of one name. */
            NgAcquireCore(Vcb);
            if (!NgEnsureNode(Fcb))
            {
                LastLink = ngc_links(Fcb->Node) <= 1;
                /* A failed enumeration counts as having named streams (the safe side). */
                if (LastLink && ngc_streams(Fcb->Node, NgCountNamedStream, &NamedStreams))
                    NamedStreams = 1;
            }
            NgReleaseCore(Vcb);
            if (LastLink)
            {
                BOOLEAN Deferred = FALSE;
                NgWaitStreamsClosing(Vcb, Fcb->MftNo, Fcb, NG_DELETE_CLOSING_WAIT_MS);
                /*
                 * A named stream has a handle: the delete waits for the last one of them (DeferredDelete, as on Windows: the
                 * file is delete-pending until the last handle of the file or of one of its streams closes).  The FCB stays
                 * listed and referenced; opens of the file and of its streams fail with STATUS_DELETE_PENDING meanwhile.
                 * Checked in the FcbListLock hold a stream's cleanup counts its handle out in (NgTakeDeferredDeleteLocked), and
                 * a create of a stream counts its handle in only if the delete is not pending: so the delete is either done
                 * now or by the last of the handles seen here.  A create in progress is no reason to wait (it fails).
                 */
                KeAcquireGuardedMutex(&Vcb->FcbListLock);
                if (NgStreamsOpenLocked(Vcb, Fcb->MftNo, Fcb))
                {
                    Fcb->DeferredDelete = TRUE;
                    InterlockedIncrement(&Fcb->RefCount);
                    InterlockedIncrement(&Vcb->DeferredDeletes);
                    Deferred = TRUE;
                }
                KeReleaseGuardedMutex(&Vcb->FcbListLock);
                if (Deferred)
                {
                    Delete = FALSE;
                    LastLink = FALSE;
                    /*
                     * A POSIX delete (DeleteFileW asks for one) removes the name now, as on Windows, where the name is gone at
                     * once while a handle of a named stream stays open: the record moves to $Extend\$Deleted (NgPosixUnlink)
                     * and the deferred delete frees it there at the last stream handle's close (or the next mount does, after
                     * a crash).
                     */
                    if (Posix && !Fcb->Orphan)
                        NgPosixUnlink(Fcb);
                }
            }
        }
        if (Delete && (Fcb->Stream.Length || LastLink))
        {
            LARGE_INTEGER Zero;
            IO_STATUS_BLOCK Iosb;
            Zero.QuadPart = 0;
            Iosb.Status = STATUS_SUCCESS;
            /* A stream being opened now can still make the delete fail: the data goes to disk first. */
            if (NamedStreams)
                NgFlushStream(Fcb, &Iosb);
            if (!NT_SUCCESS(Iosb.Status))
            {
                /* Not on disk: the delete is dropped and the cache kept. */
                DPRINT1("ntfsng: delete of %I64x at last close dropped, flush failed 0x%08lx\n", Fcb->MftNo, Iosb.Status);
                Fcb->DeletePending = FALSE;
                Delete = FALSE;
                CcUninitializeCacheMap(FileObject, NULL, NULL);
            }
            else
            {
                CcUninitializeCacheMap(FileObject, &Zero, NULL);
                if (Fcb->SectionObjectPointers.SharedCacheMap || Fcb->SectionObjectPointers.DataSectionObject)
                {
                    /* The data of a deleted file is dropped by the flusher thread, once the file is gone (below):
                     * tearing the segment down is a third of the delete. */
                    if (NgCanQueueDeletedPurge(Vcb))
                        DeferPurge = TRUE;
                    else
                        NgPurgeFrom(Fcb, 0);
                }
            }
        }
        else
        {
            /*
             * The last handle of a stream whose data is resident in its file record hands the data it wrote through the
             * cache to the file system now: a change of the record in memory, no device write, no commit.  A cached write
             * put the new size into the record at once, and the volume's next commit (the metadata flusher, any flush on
             * the volume) carries it; left to the lazy writer behind the deferred close, the data could miss that commit,
             * and a power cut then left the file at its size with zero bytes.  Now size and data go out together.  After
             * the handle was counted out: a delete of the file that races this close is not refused for it; what the
             * flush holds (the stream's core inode, during the record change) a delete at the last cleanup waits for
             * (NgUnlinkLastName).  Non-resident streams keep the deferred close (their data is written by the lazy writer,
             * at the latest once it is 5 s old): closing them does not wait for a device write.
             */
            if (Last && Fcb->SectionObjectPointers.SharedCacheMap && (Fcb->Stat.flags & NGC_ATTR_RESIDENT))
            {
                IO_STATUS_BLOCK Iosb;
                NgFlushStream(Fcb, &Iosb);
            }
            CcUninitializeCacheMap(FileObject, NULL, NULL);
        }
    }
    /*
     * A directory whose named stream has a handle: its delete waits for the last one, as a file's does above (on Windows
     * both are deferred).  A POSIX delete (RemoveDirectoryW asks for one) removes the name now.
     */
    if (Delete && Fcb->IsDirectory)
    {
        BOOLEAN Deferred = FALSE;
        NgWaitStreamsClosing(Vcb, Fcb->MftNo, Fcb, NG_DELETE_CLOSING_WAIT_MS);
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (NgStreamsOpenLocked(Vcb, Fcb->MftNo, Fcb))
        {
            Fcb->DeferredDelete = TRUE;
            InterlockedIncrement(&Fcb->RefCount);
            InterlockedIncrement(&Vcb->DeferredDeletes);
            Deferred = TRUE;
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (Deferred)
        {
            Delete = FALSE;
            if (Posix && !Fcb->Orphan)
                NgPosixUnlink(Fcb);
        }
    }
    /* A file in $Extend\$Deleted stays delete pending, whatever kept it there (the next mount removes it). */
    if (Fcb->Orphan)
        Fcb->DeletePending = TRUE;
    if (Delete)
    {
        NgDeleteNow(Fcb, FALSE);
        if (DeferPurge && !NgQueueDeletedPurge(Fcb))
            NgPurgeFrom(Fcb, 0);
    }
    else if (Fcb->Modified && Fcb->HasNode)
    {
        /* NTFS updates the last write time when a modified handle is cleaned up. */
        NgApplyModified(Fcb);
        if (Ccb && !Ccb->Orphaned)
            NgNotifyFcb(Vcb, &Ccb->LongPath, &Ccb->Path, FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
                        FILE_ACTION_MODIFIED, Fcb, Ccb->ParentMftNo);
    }
    /* Extending write-through writes to the file whose commit a batch still holds (write.c NgGroupWritten) are committed when a handle goes. */
    if (!Delete)
        NgGroupCleanup(Vcb, Fcb);
    /*
     * Mm may keep this FCB alive long after the last handle: park the core inode (see NgEnsureNode).  An FCB that holds
     * no node and has no allocation to give back (a parked one that was only queried: NgFillStat reads through a node of
     * its own) has nothing to park, and its last cleanup does not take CoreLock.  A node that is attached to it later
     * belongs to a user of the FCB without a handle (a paging transfer), which parks it itself.
     */
    if (Last && Fcb->HasNode)
    {
        BOOLEAN Core = Fcb->Node || Fcb->Grown;
        if (Core)
            NgAcquireCore(Vcb);
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        Last = (Fcb->OpenHandles == 0);
        if (Last && Fcb->Deleted)
            NgFcbRemoveLocked(Fcb);     /* removed with POSIX semantics while handles were open (NgDeleteNow KeepOpen) */
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (Last && Core)
        {
            /* The allocation ahead of the size (ngc_set_size) is given back once nobody has the stream open. */
            if (Fcb->Grown && !Fcb->Deleted && !NgEnsureNode(Fcb))
            {
                Fcb->Grown = FALSE;
                if (ngc_trim_alloc(Vcb->Core, Fcb->Node))
                    DPRINT1("ntfsng: trim of the allocation of %I64x failed\n", Fcb->MftNo);
            }
            NgParkNode(Fcb);
        }
        if (Core)
            NgReleaseCore(Vcb);
    }
    ExReleaseResourceLite(Fcb->Header.Resource);
    FileObject->Flags |= FO_CLEANUP_COMPLETE;
    if (DeferredBase)
        NgFinishDeferredDelete(Vcb, DeferredBase);
    return STATUS_SUCCESS;
}

NTSTATUS NgClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_CCB Ccb = FileObject->FsContext2;
    UNREFERENCED_PARAMETER(DeviceObject);

    if (Ccb)
    {
        /* A volume open's CCB is in no list. */
        if (Fcb && !IsListEmpty(&Ccb->FcbLinks))
        {
            KeAcquireGuardedMutex(&Fcb->Vcb->FcbListLock);
            RemoveEntryList(&Ccb->FcbLinks);
            KeReleaseGuardedMutex(&Fcb->Vcb->FcbListLock);
        }
        NgFreeCcb(Ccb);
    }
    if (Fcb)
        NgDereferenceFcb(Fcb);
    FileObject->FsContext = NULL;
    FileObject->FsContext2 = NULL;
    return STATUS_SUCCESS;
}

NTSTATUS NgLockControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject ? FileObject->FsContext : NULL;
    UNREFERENCED_PARAMETER(DeviceObject);
    if (!Fcb || Fcb->IsDirectory || Fcb->IsVolume)
    {
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }
    /* FsRtlProcessFileLock completes the IRP. */
    return FsRtlProcessFileLock(&Fcb->FileLock, Irp, NULL);
}

/*
 * PROJECT:     ReactOS NTFS-NG file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IRP_MJ_DIRECTORY_CONTROL: query directory, change notification
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ntfsng.h"

/*
 * The snapshot of a directory of 10,000 entries is 2 MB in 64 KB chunks, allocated for each listing and freed with its
 * handle: a pool allocation of fresh pages and their faults, then the release of the pages.  A few standard chunks are
 * kept for the next listing instead (the cache holds only the pointers; the chunks stay in paged pool).
 */
#define NG_ARENA_CHUNK (64 * 1024 - (ULONG)FIELD_OFFSET(NG_ARENA, Data))
#define NG_ARENA_CACHE_MAX 32
static KSPIN_LOCK NgArenaCacheLock;
static PNG_ARENA NgArenaCache[NG_ARENA_CACHE_MAX];
static ULONG NgArenaCached;

static PNG_ARENA NgArenaTake(VOID)
{
    PNG_ARENA A = NULL;
    KIRQL Irql;

    KeAcquireSpinLock(&NgArenaCacheLock, &Irql);
    if (NgArenaCached)
        A = NgArenaCache[--NgArenaCached];
    KeReleaseSpinLock(&NgArenaCacheLock, Irql);
    return A;
}

static VOID NgArenaGive(PNG_ARENA A)
{
    BOOLEAN Kept = FALSE;
    KIRQL Irql;

    if (A->Size == NG_ARENA_CHUNK)
    {
        KeAcquireSpinLock(&NgArenaCacheLock, &Irql);
        if (NgArenaCached < NG_ARENA_CACHE_MAX)
        {
            NgArenaCache[NgArenaCached++] = A;
            Kept = TRUE;
        }
        KeReleaseSpinLock(&NgArenaCacheLock, Irql);
    }
    if (!Kept)
        ExFreePoolWithTag(A, TAG_NTFSNG);
}

VOID NgFreeDirSnapshot(PNG_CCB Ccb)
{
    while (Ccb->Arena)
    {
        PNG_ARENA Next = Ccb->Arena->Next;
        NgArenaGive(Ccb->Arena);
        Ccb->Arena = Next;
    }
    if (Ccb->Entries)
        ExFreePoolWithTag(Ccb->Entries, TAG_NTFSNG);
    Ccb->Entries = NULL;
    Ccb->EntryCount = Ccb->EntryCapacity = 0;
    Ccb->Enumerated = FALSE;
}

static PVOID NgArenaAlloc(PNG_CCB Ccb, ULONG Size)
{
    PNG_ARENA A = Ccb->Arena;
    PVOID P;
    Size = ALIGN_UP_BY(Size, sizeof(ULONGLONG));
    if (!A || A->Used + Size > A->Size)
    {
        ULONG Chunk = max(Size, NG_ARENA_CHUNK);
        A = Chunk == NG_ARENA_CHUNK ? NgArenaTake() : NULL;
        if (!A)
            A = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(NG_ARENA, Data) + Chunk, TAG_NTFSNG);
        if (!A)
            return NULL;
        A->Next = Ccb->Arena;
        A->Used = 0;
        A->Size = Chunk;
        Ccb->Arena = A;
    }
    P = (PUCHAR)A->Data + A->Used;
    A->Used += Size;
    return P;
}

#define NG_SNAP_TRIM_EVERY 256

typedef struct _NG_SNAP
{
    PNG_VCB Vcb;
    PNG_CCB Ccb;
    ULONG Yields;                   /* gaps in which CoreLock was let go */
    BOOLEAN IsRoot;
    BOOLEAN Failed;
    BOOLEAN Dismounted;
} NG_SNAP;

static int NgSnapFill(void *Context, const struct ngc_dirent *D)
{
    NG_SNAP *Snap = Context;
    PNG_CCB Ccb = Snap->Ccb;
    PNG_VCB Vcb = Snap->Vcb;
    BOOLEAN IsDot;
    unsigned int Len;
    PNG_DIRENT Entry;

    /*
     * The snapshot of a big directory takes seconds (60,000 long names: the walk of the index alone 3 to 4 s, its blocks
     * read from the device); with CoreLock held for all of it the cache's paging writes, the flusher and every commit of
     * the volume waited as long, so under a listing loop the data of closed files stayed unwritten for a minute.  The
     * core asks between pieces of the walk and of the stats whether to let the lock go (NGC_DIRENT_ASK): yes when
     * another request waits for it, at the outermost hold only; a listing nobody waits for keeps it.  In the gap
     * (NGC_DIRENT_GAP) the resource is handed to that waiter and this thread queues behind the ones there are.  The
     * directory stays referenced by its FCB (this handle is open); a dismount that ran meanwhile (a removal: a listing
     * is not under the create gate) ends the listing.
     */
    if (D == NGC_DIRENT_ASK)
        return Vcb->CoreDepth == 1 && ExGetExclusiveWaiterCount(&Vcb->CoreLock) != 0;
    if (D == NGC_DIRENT_GAP)
    {
        NgReleaseCore(Vcb);     /* with the inode cache trim of the end of a query */
        NgAcquireCore(Vcb);
        Snap->Yields++;
        if (Vcb->Dismounted || !Vcb->Core)
        {
            Snap->Dismounted = TRUE;
            return 1;
        }
        return 0;
    }
    IsDot = D->is_dot != 0;
    Len = D->len;
    /* The root of an NT volume has no "." and ".." entries. */
    if (IsDot && Snap->IsRoot)
        return 0;
    /*
     * After a gap an entry may name a file that was deleted meanwhile; if its record holds another file by then, the stat
     * is that file's: the name is left out (it was not there for the whole listing).  Before any gap nothing changes.
     */
    if (Snap->Yields && !IsDot && (D->index_ref >> 48) && D->st.mft_ref != D->index_ref)
        return 0;
    /*
     * The core reads the inode of every entry whose state it does not have, and an inode it has read stays in the
     * inode cache (nonpaged pool, 2.6 KB or more each) until the cache is trimmed, which happens when CoreLock is
     * released at the end of the query: a listing of 50,000 names held 130 MB of it and, on a 32-bit system whose
     * nonpaged pool is 190 MB, ran it out.  Trim every 256 entries instead, so the listing holds the cache's own
     * limit and a few hundred inodes at most.  Only at the outermost hold (the trim is the one the release would do).
     */
    if (Ccb->EntryCount && !(Ccb->EntryCount % NG_SNAP_TRIM_EVERY) && Snap->Vcb->CoreDepth == 1)
        ngc_icache_trim(Snap->Vcb->Core);
    if (Ccb->EntryCount == Ccb->EntryCapacity)
    {
        ULONG Cap = Ccb->EntryCapacity ? Ccb->EntryCapacity * 2 : 64;
        PNG_DIRENT *New = ExAllocatePoolWithTag(PagedPool, Cap * sizeof(PNG_DIRENT), TAG_NTFSNG);
        if (!New)
        {
            Snap->Failed = TRUE;
            return 1;
        }
        if (Ccb->Entries)
        {
            RtlCopyMemory(New, Ccb->Entries, Ccb->EntryCount * sizeof(PNG_DIRENT));
            ExFreePoolWithTag(Ccb->Entries, TAG_NTFSNG);
        }
        Ccb->Entries = New;
        Ccb->EntryCapacity = Cap;
    }
    Entry = NgArenaAlloc(Ccb, FIELD_OFFSET(NG_DIRENT, Name) + Len * sizeof(WCHAR));
    if (!Entry)
    {
        Snap->Failed = TRUE;
        return 1;
    }
    Entry->Stat = D->st;
    Entry->Tag = D->reparse_tag;
    Entry->NameLength = (USHORT)(Len * sizeof(WCHAR));
    Entry->ShortChars = (USHORT)D->short_len;
    Entry->IsDot = IsDot;
    RtlCopyMemory(Entry->Short, D->short_name, sizeof(Entry->Short));
    RtlCopyMemory(Entry->Name, D->name, Len * sizeof(WCHAR));
    Ccb->Entries[Ccb->EntryCount++] = Entry;
    return 0;
}

/* Does the (upcased) search expression name one entry: no wildcard, not "." or "..", a length a name can have? */
static BOOLEAN NgPatternIsExact(PCUNICODE_STRING Pattern)
{
    USHORT i, N = Pattern->Length / sizeof(WCHAR);

    if (!N || N > 255)
        return FALSE;
    for (i = 0; i < N; i++)
    {
        WCHAR c = Pattern->Buffer[i];
        if (c == L'*' || c == L'?' || c == L'<' || c == L'>' || c == L'"')
            return FALSE;
    }
    return !(N == 1 && Pattern->Buffer[0] == L'.') && !(N == 2 && Pattern->Buffer[0] == L'.' && Pattern->Buffer[1] == L'.');
}

/*
 * The snapshot of a search for one name without wildcards (FindFirstFile of a path: `if exist`, `del name`, a stat of
 * a program): the entry comes from a lookup in the index instead of a listing of the whole directory, whose cost grows
 * with the directory (a directory of 100,000 names: 2.4 s per search, the whole index and the record of every file
 * read again).  The lookup matches the name or the 8.3 name of a file without regard to case, as the matcher of the
 * listing does with this expression; the entry is the file's long name in this directory (the one equal to the
 * expression when it has several), its 8.3 name there and its state, as the listing gives them, so the matcher below
 * keeps or drops it as it would have in the full listing.  Caller holds CoreLock (shared) and has the directory's node.
 * NG_SNAP_LIST: the lookup cannot give the listing's answer, the caller lists the directory instead: a lookup error
 * (a junction's own handle lists as empty; an unreadable record is listed with what its index entry says), or a file
 * with several long names and an 8.3 name here (the listing pairs the 8.3 name only with the long name of the Win32
 * namespace, which the lookup does not tell).  The listing never shows the volume's metafiles (records 0 to 15).
 */
#define NG_SNAP_LIST 1
static int NgSnapExact(PNG_VCB Vcb, PNG_FCB Fcb, PCUNICODE_STRING Pattern, NG_SNAP *Snap)
{
    struct ngc_dirent D;
    ngc_node *Node;
    unsigned short Real[256], Long[256];
    unsigned int RealLen = 0, LongLen = 0;
    unsigned long long Dir = Fcb->Stat.mft_ref;
    int Err;

    Err = ngc_lookup(Vcb->Core, Fcb->Node, Pattern->Buffer, Pattern->Length / sizeof(WCHAR), &Node, Real, &RealLen);
    if (Err == -NGC_ENOENT)
        return 0;
    if (Err)
        return NG_SNAP_LIST;
    RtlZeroMemory(&D, sizeof(D));
    ngc_stat(Node, &D.st);
    if ((D.st.mft_ref & 0xFFFFFFFFFFFFULL) < 16)
    {
        ngc_put(Node);
        return 0;
    }
    Err = ngc_long_name_in(Node, Dir, Real, RealLen, Long, &LongLen);
    if (Err == -NGC_ENOENT)
    {
        /* No long name of it here: only a DOS name could have led to it, which the listing never shows alone. */
        ngc_put(Node);
        return 0;
    }
    if (!Err)
        Err = ngc_short_name(Node, Dir, D.short_name, &D.short_len);
    if (!Err && (D.st.file_attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        void *Data;
        unsigned int Len;
        if (!ngc_get_reparse(Node, &Data, &Len))
        {
            if (Len >= sizeof(ULONG))
                D.reparse_tag = *(ULONG *)Data;
            ngc_free(Data);
        }
    }
    ngc_put(Node);
    if (Err || (D.short_len && D.st.nlink > 1))
        return NG_SNAP_LIST;
    D.name = Long;
    D.len = LongLen;
    D.index_ref = D.st.mft_ref;
    NgSnapFill(Snap, &D);
    return 0;
}

/*
 * NgMatchExpression: does Name match Expr (Expr already upcased, Name upcased per character)?
 * Semantics as documented for FsRtlIsNameInExpression: '*' any run, '?' one character,
 * DOS_STAR '<' any run that does not go past the last '.' of the name (a run that starts after
 * the last '.' may take the rest), DOS_QM '>' one character, or nothing at a '.' or at the end
 * (then the whole run of '>' is skipped), DOS_DOT '"' a '.' or nothing at the end.  DotEntry: the
 * "." and ".." entries match as the name "." on which DOS_QM may take the '.'.
 * Work: a (E+1) x (N+1) table filled backwards; Tab must hold that many bytes.  Before it, the literal
 * characters at the start and at the end of the expression are compared with the name: they consume exactly
 * their own number of characters, at the start and at the end of the name, whatever the wildcards between
 * them are, so most names that do not match are rejected without the table (a name was worth 60 to 70
 * microseconds of it for a 60 character expression), and the name is upcased once, not once per table cell.
 */
static BOOLEAN NgMatchExpression(const WCHAR *Expr, USHORT E, const WCHAR *Name, USHORT N,
                                 BOOLEAN DotEntry, UCHAR *Tab)
{
    LONG Last = -1;
    USHORT i, Lead = 0, Trail = 0;
    LONG p, j;
    WCHAR Up[256];
#define NG_IS_WILD(c) ((c) == L'*' || (c) == L'?' || (c) == L'<' || (c) == L'>' || (c) == L'"')
    if (N >= RTL_NUMBER_OF(Up))
        return FALSE;   /* longer than any name of the volume */
    for (i = 0; i < N; i++)
        Up[i] = RtlUpcaseUnicodeChar(Name[i]);
    while (Lead < E && !NG_IS_WILD(Expr[Lead]))
        Lead++;
    if (Lead == E)
    {
        /* no wildcard at all: the whole name has to be equal */
        if (N != E)
            return FALSE;
        for (i = 0; i < N; i++)
            if (Up[i] != Expr[i])
                return FALSE;
        return TRUE;
    }
    while (Trail < E - Lead && !NG_IS_WILD(Expr[E - 1 - Trail]))
        Trail++;
    if ((ULONG)Lead + Trail > N)
        return FALSE;
    for (i = 0; i < Lead; i++)
        if (Up[i] != Expr[i])
            return FALSE;
    for (i = 0; i < Trail; i++)
        if (Up[N - 1 - i] != Expr[E - 1 - i])
            return FALSE;
#undef NG_IS_WILD
#define T(p, j) Tab[(p) * (N + 1) + (j)]
    for (i = 0; i < N; i++)
        if (Name[i] == L'.')
            Last = i;
    for (j = 0; j <= N; j++)
        T(E, j) = (j == N);
    for (p = E - 1; p >= 0; p--)
    {
        WCHAR c = Expr[p];
        for (j = N; j >= 0; j--)
        {
            BOOLEAN r = FALSE;
            switch (c)
            {
            case L'*':
                r = T(p + 1, j) || (j < N && T(p, j + 1));
                break;
            case L'<':
                if (Last >= j)
                    r = T(p + 1, j) || (j < Last ? T(p, j + 1) : T(p + 1, Last + 1));
                else
                    r = T(p + 1, j) || (j < N && T(p, j + 1));
                break;
            case L'?':
                r = j < N && T(p + 1, j + 1);
                break;
            case L'>':
                if (j < N && (Name[j] != L'.' || DotEntry) && T(p + 1, j + 1))
                    r = TRUE;
                else if (j == N || Name[j] == L'.')
                {
                    LONG q = p;
                    while (q < E && Expr[q] == L'>')
                        q++;
                    r = T(q, j);
                }
                break;
            case L'"':
                if (j < N && Name[j] == L'.')
                    r = T(p + 1, j + 1);
                else if (j == N)
                    r = T(p + 1, j);
                break;
            default:
                r = j < N && Up[j] == c && T(p + 1, j + 1);
                break;
            }
            T(p, j) = r;
        }
    }
    return T(0, 0);
#undef T
}

/* Writes one entry; returns its unaligned size, or 0 if it does not fit in Room.  Tag: a reparse point's tag, in EaSize. */
static ULONG NgFillEntry(FILE_INFORMATION_CLASS Class, PUCHAR Out, ULONG Room, PNG_DIRENT E,
                         const struct ngc_stat *St, ULONG Index, PCWSTR Short, ULONG ShortChars, ULONG Tag)
{
    ULONG Attributes = NgFileAttributes(NULL, St);
    LONGLONG Eof = St->is_dir ? 0 : St->size, Alloc = St->is_dir ? 0 : St->alloc;
    ULONG Need;

#define NG_COMMON(p) \
    (p)->NextEntryOffset = 0; (p)->FileIndex = Index; \
    (p)->CreationTime.QuadPart = St->crtime; (p)->LastAccessTime.QuadPart = St->atime; \
    (p)->LastWriteTime.QuadPart = St->mtime; (p)->ChangeTime.QuadPart = St->ctime; \
    (p)->EndOfFile.QuadPart = Eof; (p)->AllocationSize.QuadPart = Alloc; \
    (p)->FileAttributes = Attributes; (p)->FileNameLength = E->NameLength; \
    RtlCopyMemory((p)->FileName, E->Name, E->NameLength)

    switch (Class)
    {
        case FileDirectoryInformation:
        {
            PFILE_DIRECTORY_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            NG_COMMON(P);
            return Need;
        }
        case FileFullDirectoryInformation:
        {
            PFILE_FULL_DIR_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            NG_COMMON(P);
            P->EaSize = Tag;
            return Need;
        }
        case FileIdFullDirectoryInformation:
        {
            PFILE_ID_FULL_DIR_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            NG_COMMON(P);
            P->EaSize = Tag;
            P->FileId.QuadPart = St->mft_ref;
            return Need;
        }
        case FileBothDirectoryInformation:
        {
            PFILE_BOTH_DIR_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            NG_COMMON(P);
            P->EaSize = Tag;
            RtlZeroMemory(P->ShortName, sizeof(P->ShortName));
            P->ShortNameLength = (CCHAR)(ShortChars * sizeof(WCHAR));
            RtlCopyMemory(P->ShortName, Short, ShortChars * sizeof(WCHAR));
            return Need;
        }
        case FileIdBothDirectoryInformation:
        {
            PFILE_ID_BOTH_DIR_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            NG_COMMON(P);
            P->EaSize = Tag;
            RtlZeroMemory(P->ShortName, sizeof(P->ShortName));
            P->ShortNameLength = (CCHAR)(ShortChars * sizeof(WCHAR));
            RtlCopyMemory(P->ShortName, Short, ShortChars * sizeof(WCHAR));
            P->FileId.QuadPart = St->mft_ref;
            return Need;
        }
        case FileNamesInformation:
        {
            PFILE_NAMES_INFORMATION P = (PVOID)Out;
            Need = FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName) + E->NameLength;
            if (Need > Room) return 0;
            P->NextEntryOffset = 0;
            P->FileIndex = Index;
            P->FileNameLength = E->NameLength;
            RtlCopyMemory(P->FileName, E->Name, E->NameLength);
            return Need;
        }
        default:
            return 0;
    }
#undef NG_COMMON
}

/*
 * The buffer of a query: the volume device does neither buffered nor direct I/O, so the caller's buffer is locked
 * (attached to the IRP, freed at completion) and a bad or vanishing buffer cannot fault here.
 */
static NTSTATUS NgQueryBuffer(PIRP Irp, ULONG Length, PUCHAR *Buffer)
{
    if (!Irp->MdlAddress && Length)
    {
        NTSTATUS Lock = STATUS_SUCCESS;
        if (!IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, Irp))
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            MmProbeAndLockPages(Irp->MdlAddress, Irp->RequestorMode, IoWriteAccess);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Lock = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Lock))
        {
            IoFreeMdl(Irp->MdlAddress);
            Irp->MdlAddress = NULL;
            return Lock;
        }
    }
    *Buffer = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : Irp->UserBuffer;
    if (!*Buffer && Length)
        return STATUS_INSUFFICIENT_RESOURCES;
    return STATUS_SUCCESS;
}

/*
 * FileReparsePointInformation on the handle of the reparse point index ("$Extend\$Reparse:$R:$INDEX_ALLOCATION"): the
 * (file reference, tag) pairs of the volume in index order, as the mount manager reads them.  A restart, or the first
 * query, starts at the key in the file name (a reparse tag, then optionally the 8 byte file reference; none: the
 * beginning); every other query continues after the entry returned last.  STATUS_NO_MORE_FILES past the last entry.
 */
static NTSTATUS NgQueryReparseIndex(PIRP Irp, PIO_STACK_LOCATION Stack, PNG_VCB Vcb, PNG_CCB Ccb)
{
    ULONG Length = Stack->Parameters.QueryDirectory.Length, Count = 0, Tag = 0;
    PUNICODE_STRING Name = Stack->Parameters.QueryDirectory.FileName;
    BOOLEAN Restart = (Stack->Flags & SL_RESTART_SCAN) != 0, Single = (Stack->Flags & SL_RETURN_SINGLE_ENTRY) != 0;
    BOOLEAN After = Ccb->RpiStarted && !Restart;
    ULONGLONG Ref = 0;
    PFILE_REPARSE_POINT_INFORMATION Out;
    NG_SHARED_HOLD Hold;
    NTSTATUS Status;
    PUCHAR Buffer;
    int Err = 0;

    if (Length < sizeof(FILE_REPARSE_POINT_INFORMATION))
        return STATUS_BUFFER_TOO_SMALL;
    Status = NgQueryBuffer(Irp, Length, &Buffer);
    if (!NT_SUCCESS(Status))
        return Status;
    if (After)
    {
        Tag = Ccb->RpiTag;
        Ref = Ccb->RpiRef;
    }
    else if (Name && Name->Length >= sizeof(ULONG))
    {
        RtlCopyMemory(&Tag, Name->Buffer, sizeof(ULONG));
        if (Name->Length >= sizeof(ULONG) + sizeof(ULONGLONG))
            RtlCopyMemory(&Ref, (PUCHAR)Name->Buffer + sizeof(ULONG), sizeof(ULONGLONG));
    }
    Out = (PFILE_REPARSE_POINT_INFORMATION)Buffer;
    NgAcquireCoreShared(Vcb, &Hold);
    while ((Count + 1) * sizeof(FILE_REPARSE_POINT_INFORMATION) <= Length)
    {
        unsigned int OTag;
        unsigned long long ORef;
        Err = ngc_reparse_next(Vcb->Core, Tag, Ref, After, &OTag, &ORef);
        if (Err)
            break;
        Out[Count].FileReference = (LONGLONG)ORef;
        Out[Count].Tag = OTag;
        Count++;
        Tag = OTag;
        Ref = ORef;
        After = TRUE;
        if (Single)
            break;
    }
    NgReleaseCoreShared(Vcb, &Hold);
    if (Count)
    {
        Ccb->RpiStarted = TRUE;
        Ccb->RpiTag = Tag;
        Ccb->RpiRef = Ref;
        Irp->IoStatus.Information = Count * sizeof(FILE_REPARSE_POINT_INFORMATION);
        return STATUS_SUCCESS;
    }
    return Err == -NGC_ENOENT ? STATUS_NO_MORE_FILES : NgErrnoToStatus(Err);
}

static NTSTATUS NgQueryDirectory(PIRP Irp, PIO_STACK_LOCATION Stack, PNG_VCB Vcb, PNG_FCB Fcb, PNG_CCB Ccb)
{
    FILE_INFORMATION_CLASS Class;
    PUNICODE_STRING Pattern;
    ULONG Length, Used = 0, LastOffset = 0, Written = 0;
    BOOLEAN Restart, Single, NoCursorUpdate;
    ULONG SavedIndex;
    PUCHAR Buffer;
    PUCHAR MatchTab = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    int Err;

    Class = Stack->Parameters.QueryDirectory.FileInformationClass;
    Length = Stack->Parameters.QueryDirectory.Length;
    Pattern = Stack->Parameters.QueryDirectory.FileName;
    Restart = (Stack->Flags & SL_RESTART_SCAN) != 0;
    Single = (Stack->Flags & SL_RETURN_SINGLE_ENTRY) != 0;
    if (Ccb->ReparseIndex)
        return Class == FileReparsePointInformation ? NgQueryReparseIndex(Irp, Stack, Vcb, Ccb) : STATUS_INVALID_INFO_CLASS;
    switch (Class)
    {
        case FileDirectoryInformation: case FileFullDirectoryInformation:
        case FileIdFullDirectoryInformation: case FileBothDirectoryInformation:
        case FileIdBothDirectoryInformation: case FileNamesInformation:
            break;
        default:
            return STATUS_INVALID_INFO_CLASS;
    }

    /* The search expression is fixed by the first query of the handle; later ones (also restarts) keep it. */
    if (Pattern && Pattern->Length && !Ccb->Pattern.Buffer && !Ccb->PatternIsStar)
    {
        Ccb->Pattern.Buffer = ExAllocatePoolWithTag(PagedPool, Pattern->Length, TAG_NTFSNG);
        if (!Ccb->Pattern.Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        Ccb->Pattern.MaximumLength = Pattern->Length;
        RtlUpcaseUnicodeString(&Ccb->Pattern, Pattern, FALSE);
        Ccb->PatternIsStar = (Pattern->Length == sizeof(WCHAR) && Pattern->Buffer[0] == L'*');
    }
    else if (!Ccb->Pattern.Buffer)
    {
        Ccb->PatternIsStar = TRUE;
    }

    /* A directory removed with POSIX semantics while this handle stayed open has no entries to list. */
    if (Fcb->Deleted && (!Ccb->Enumerated || Restart))
        return STATUS_NO_MORE_FILES;
    /* SL_NO_CURSOR_UPDATE_QUERY (NtQueryDirectoryFileEx): the query starts at the first entry and the handle's cursor
       stays where it was (measured on Windows Server 2022) */
    NoCursorUpdate = (Stack->Flags & SL_NO_CURSOR_UPDATE_QUERY) != 0;
    SavedIndex = Ccb->Enumerated ? Ccb->NextIndex : 0;
    if (!Ccb->Enumerated || Restart)
    {
        NG_SNAP Snap;
        NgFreeDirSnapshot(Ccb);
        Snap.Vcb = Vcb;
        Snap.Ccb = Ccb;
        Snap.IsRoot = Fcb->IsRoot;
        Snap.Failed = FALSE;
        Snap.Dismounted = FALSE;
        Snap.Yields = 0;
        NG_SHARED_HOLD Hold;
        NgAcquireCoreShared(Vcb, &Hold);
        Err = NgEnsureNode(Fcb);
        if (!Err && !Ccb->PatternIsStar && NgPatternIsExact(&Ccb->Pattern))
            Err = NgSnapExact(Vcb, Fcb, &Ccb->Pattern, &Snap);
        else if (!Err)
            Err = NG_SNAP_LIST;
        if (Err == NG_SNAP_LIST)
            Err = ngc_readdir_full(Vcb->Core, Fcb->Node, NgSnapFill, &Snap);
        NgReleaseCoreShared(Vcb, &Hold);
        if (Err || Snap.Failed || Snap.Dismounted)
        {
            NgFreeDirSnapshot(Ccb);
            if (Snap.Dismounted)
                return STATUS_VOLUME_DISMOUNTED;
            return Err ? NgErrnoToStatus(Err) : STATUS_INSUFFICIENT_RESOURCES;
        }
        Ccb->Enumerated = TRUE;
        Ccb->NextIndex = 0;
    }
    if (Stack->Flags & SL_INDEX_SPECIFIED)
        Ccb->NextIndex = Stack->Parameters.QueryDirectory.FileIndex;
    if (NoCursorUpdate)
        Ccb->NextIndex = 0;

    Status = NgQueryBuffer(Irp, Length, &Buffer);
    if (!NT_SUCCESS(Status))
    {
        if (NoCursorUpdate)
            Ccb->NextIndex = SavedIndex;
        return Status;
    }
    if (!Ccb->PatternIsStar)
    {
        /* Work table of the matcher: (pattern length + 1) x (longest name + 1). */
        MatchTab = ExAllocatePoolWithTag(PagedPool, (Ccb->Pattern.Length / sizeof(WCHAR) + 1) * 256, TAG_NTFSNG);
        if (!MatchTab)
        {
            if (NoCursorUpdate)
                Ccb->NextIndex = SavedIndex;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    while (Ccb->NextIndex < Ccb->EntryCount)
    {
        PNG_DIRENT E = Ccb->Entries[Ccb->NextIndex];
        UNICODE_STRING Name;
        const struct ngc_stat *St;
        ULONG Offset, Size;
        unsigned int ShortChars;
        BOOLEAN Matched, WantShort, Spaces;

        Name.Buffer = E->Name;
        Name.Length = Name.MaximumLength = E->NameLength;
        Matched = Ccb->PatternIsStar ||
                  NgMatchExpression(Ccb->Pattern.Buffer, Ccb->Pattern.Length / sizeof(WCHAR),
                                    E->IsDot ? L"." : E->Name, E->IsDot ? 1 : E->NameLength / sizeof(WCHAR),
                                    E->IsDot, MatchTab);
        /* A name that is not a valid 8.3 name may have a DOS name: patterns match either. */
        Spaces = FALSE;
        /* Without a short name of its own (a legal 8.3 name has none) the legality of the name changes nothing below. */
        WantShort = !E->IsDot && E->ShortChars != 0 && (Class == FileBothDirectoryInformation || Class == FileIdBothDirectoryInformation ||
                    !Matched) && !(RtlIsNameLegalDOS8Dot3(&Name, NULL, &Spaces) && !Spaces);
        ShortChars = 0;
        if ((!Matched && !WantShort) || (!Matched && E->IsDot))
        {
            Ccb->NextIndex++;
            continue;
        }
        St = E->IsDot ? &Fcb->Stat : &E->Stat;
        if (WantShort)
            ShortChars = E->ShortChars;
        if (!Matched && !(ShortChars &&
            NgMatchExpression(Ccb->Pattern.Buffer, Ccb->Pattern.Length / sizeof(WCHAR), E->Short, ShortChars, FALSE, MatchTab)))
        {
            Ccb->NextIndex++;
            continue;
        }
        Offset = Written ? ALIGN_UP_BY(Used, 8) : 0;
        Size = Offset < Length ? NgFillEntry(Class, Buffer + Offset, Length - Offset, E, St, Ccb->NextIndex,
                                             E->Short, ShortChars, E->Tag) : 0;
        if (!Size)
        {
            if (!Written)
                Status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        if (Written)
            *(PULONG)(Buffer + LastOffset) = Offset - LastOffset;
        LastOffset = Offset;
        Used = Offset + Size;
        Written++;
        Ccb->NextIndex++;
        if (Single)
            break;
    }

    if (MatchTab)
        ExFreePoolWithTag(MatchTab, TAG_NTFSNG);
    if (NoCursorUpdate)
        Ccb->NextIndex = SavedIndex;
    if (!Written)
    {
        if (Status == STATUS_BUFFER_OVERFLOW)
            return Status;
        /* Only the first query of a handle reports that nothing matches at all. */
        Status = Ccb->AnyReturned ? STATUS_NO_MORE_FILES :
                 (Ccb->PatternIsStar ? STATUS_NO_MORE_FILES : STATUS_NO_SUCH_FILE);
        Ccb->AnyReturned = TRUE;
        return Status;
    }
    Ccb->AnyReturned = TRUE;
    Irp->IoStatus.Information = Used;
    return STATUS_SUCCESS;
}

/*
 * One query at a time per handle: the snapshot, pattern and cursor live in the CCB, and the I/O
 * manager serialises requests only on synchronous file objects.
 */
static VOID NgLockQuery(PNG_CCB Ccb)
{
    LARGE_INTEGER Delay;
    Delay.QuadPart = -10000;
    while (InterlockedCompareExchange(&Ccb->QueryBusy, 1, 0))
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

NTSTATUS NgDirectoryControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT FileObject = Stack->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_CCB Ccb = FileObject->FsContext2;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (Stack->MinorFunction == IRP_MN_NOTIFY_CHANGE_DIRECTORY || Stack->MinorFunction == IRP_MN_NOTIFY_CHANGE_DIRECTORY_EX)
    {
        if (!Fcb || !Ccb || !Fcb->IsDirectory)
            return STATUS_INVALID_PARAMETER;
        /* FsRtl reads the record layout from the request; the classes of the extended request are these two */
        if (Stack->MinorFunction == IRP_MN_NOTIFY_CHANGE_DIRECTORY_EX &&
            Stack->Parameters.NotifyDirectoryEx.DirectoryNotifyInformationClass != DirectoryNotifyInformation &&
            Stack->Parameters.NotifyDirectoryEx.DirectoryNotifyInformationClass != DirectoryNotifyExtendedInformation)
            return STATUS_INVALID_PARAMETER;
        /* FsRtl keeps the IRP and completes it when a reported change matches the filter.  It reads the
         * directory's name whenever a change is reported: the handle's own LongPath (no allocation per
         * registration), which a rename replaces under NotifyPathLock (info.c NgRetitleCcb). */
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (!Ccb->NotifyPath.Buffer)
        {
            NgLockNotifyPath(Vcb);
            Ccb->NotifyPath = Ccb->LongPath;
            NgUnlockNotifyPath(Vcb);
        }
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        /* the registration reads the name's length too */
        NgLockNotifyPath(Vcb);
        Status = STATUS_PENDING;
        _SEH2_TRY
        {
            FsRtlNotifyFullChangeDirectory(Vcb->NotifySync, &Vcb->DirNotifyList, Ccb, (PSTRING)&Ccb->NotifyPath,
                                           (Stack->Flags & SL_WATCH_TREE) != 0, FALSE,
                                           Stack->Parameters.NotifyDirectory.CompletionFilter, Irp, NULL, NULL);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* FsRtl raises when it cannot allocate the notification state (paged pool short); it has not taken the
             * IRP then: the request fails and is completed by the dispatch routine */
            Status = _SEH2_GetExceptionCode();
            if (!NT_ERROR(Status))
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        _SEH2_END;
        NgUnlockNotifyPath(Vcb);
        return Status;
    }
    if (Stack->MinorFunction != IRP_MN_QUERY_DIRECTORY)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Fcb || !Ccb || (!Fcb->IsDirectory && !Ccb->ReparseIndex))
        return STATUS_INVALID_PARAMETER;
    NgLockQuery(Ccb);
    Status = NgQueryDirectory(Irp, Stack, Vcb, Fcb, Ccb);
    InterlockedExchange(&Ccb->QueryBusy, 0);
    return Status;
}

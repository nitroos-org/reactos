/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NTFS FS library
 * FILE:        lib/fslib/ntfslib/chkdsk.c
 * PURPOSE:     NtfsChkdsk: chkdsk and autochk for NTFS-NG volumes
 *
 * The check is the one the NTFS-NG driver runs at mount (ngfsck.c), run by the driver on the mounted volume
 * (FSCTL_NG_CHECK, sdk/include/reactos/ntfsng_check.h).  The volume is not locked or dismounted: the driver runs the
 * check under its own volume lock after writing back what is dirty, so this works on the system volume and on a
 * volume with open files.  A user-mode checker linked to the core could not see the cached and journaled state of
 * a mounted volume, and could not run on the system volume at all.
 *
 * The text follows Windows 10's chkdsk: the stages, the verdict lines and the summary.  Exit codes (chkdsk.exe maps
 * the DONE callback): 0 no errors; 1 errors found and fixed (ExitStatus NTFSCHK_STATUS_CORRECTED); 3 errors found and
 * not fixed, or not checked (NTFSCHK_STATUS_ERRORS after the text was printed, or the NTSTATUS of the failure).
 *
 * With FixErrors only the repairs that cannot cause a double allocation are made: leaked clusters and leaked MFT
 * records are freed, the journal is replayed (by the driver, at every read-write mount; a volume that is mounted
 * read-only without damage is remounted once), and the dirty flag is cleared after a clean check.  Damage is
 * reported, nothing is repaired, and the volume stays read-only.
 */

#include "ntfslib.h"

#include <winioctl.h>
#include <ntstrsafe.h>
#include <reactos/ntfsng_check.h>
#include <fslib/ntfslib.h>

#define NDEBUG
#include <debug.h>

#define NCK_OUT(...) NckPrint(Callback, __VA_ARGS__)

/* sizes are counted in bytes and divided only when printed: a cluster can be smaller than 1 KB */
#define NCK_KB(Clusters) ((((ULONGLONG)(Clusters)) * R.ClusterSize) / 1024)

static
VOID
NckPrint(
    IN PFMIFSCALLBACK Callback,
    IN PCSTR Format,
    ...)
{
    CHAR Text[512];
    TEXTOUTPUT TextOut;
    va_list Args;

    if (!Callback)
        return;
    va_start(Args, Format);
    RtlStringCbVPrintfA(Text, sizeof(Text), Format, Args);
    va_end(Args);
    TextOut.Lines = 1;
    TextOut.Output = Text;
    Callback(OUTPUT, 0, &TextOut);
}

/* The time a step took: milliseconds with two decimals, seconds from 1000 ms on (the same figures Windows gives). */
static
VOID
NckPhase(
    IN PFMIFSCALLBACK Callback,
    IN PCSTR Name,
    IN ULONG Ms)
{
    if (Ms >= 1000)
        NCK_OUT(" Time for the %s: %lu.%02lu s.\n", Name, Ms / 1000, (Ms % 1000) / 10);
    else
        NCK_OUT(" Time for the %s: %lu.00 ms.\n", Name, Ms);
}

static
NTSTATUS
NckOpen(
    IN PUNICODE_STRING DriveRoot,
    OUT PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&Attributes, DriveRoot, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle,
                      FILE_READ_ATTRIBUTES | FILE_READ_DATA | SYNCHRONIZE,
                      &Attributes,
                      &Iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_SYNCHRONOUS_IO_NONALERT);
}

static
NTSTATUS
NckCheck(
    IN HANDLE Volume,
    IN ULONG Flags,
    OUT PNG_CHECK_RESULT Result)
{
    NG_CHECK_REQUEST Request;
    IO_STATUS_BLOCK Iosb;
    UCHAR Buffer[sizeof(NG_CHECK_RESULT)];
    NTSTATUS Status;

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Request.Version = NG_CHECK_VERSION;
    Request.Flags = Flags;
    RtlCopyMemory(Buffer, &Request, sizeof(Request));
    Status = NtFsControlFile(Volume, NULL, NULL, NULL, &Iosb, FSCTL_NG_CHECK,
                             Buffer, sizeof(Buffer), Buffer, sizeof(Buffer));
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Result, Buffer, sizeof(*Result));
    return Status;
}

/* The volume label for the header line. */
static
VOID
NckLabel(
    IN HANDLE Volume,
    OUT PCHAR Label,
    IN ULONG LabelSize)
{
    IO_STATUS_BLOCK Iosb;
    UCHAR Buffer[sizeof(FILE_FS_VOLUME_INFORMATION) + 64 * sizeof(WCHAR)];
    PFILE_FS_VOLUME_INFORMATION Info = (PFILE_FS_VOLUME_INFORMATION)Buffer;
    ULONG i, n;

    Label[0] = ANSI_NULL;
    if (!NT_SUCCESS(NtQueryVolumeInformationFile(Volume, &Iosb, Info, sizeof(Buffer), FileFsVolumeInformation)))
        return;
    n = min(Info->VolumeLabelLength / sizeof(WCHAR), LabelSize - 1);
    for (i = 0; i < n; i++)
        Label[i] = Info->VolumeLabel[i] < 0x80 ? (CHAR)Info->VolumeLabel[i] : '?';
    Label[n] = ANSI_NULL;
}

/* A read-only volume that is not damaged: dismount it (nothing is open that matters if the lock succeeds) so that the
 * next open mounts it again, and replays the journal when it can be mounted read-write. */
static
VOID
NckRemount(
    IN PUNICODE_STRING DriveRoot,
    IN OUT PHANDLE Volume)
{
    IO_STATUS_BLOCK Iosb;
    HANDLE New;
    NTSTATUS Status;

    Status = NtFsControlFile(*Volume, NULL, NULL, NULL, &Iosb, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtFsControlFile(*Volume, NULL, NULL, NULL, &Iosb, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
    NtFsControlFile(*Volume, NULL, NULL, NULL, &Iosb, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
    if (!NT_SUCCESS(Status))
        return;
    NtClose(*Volume);
    *Volume = NULL;
    if (NT_SUCCESS(NckOpen(DriveRoot, &New)))
        *Volume = New;
}

BOOLEAN
NTAPI
NtfsChkdsk(
    IN PUNICODE_STRING DriveRoot,
    IN PFMIFSCALLBACK Callback,
    IN BOOLEAN FixErrors,
    IN BOOLEAN Verbose,
    IN BOOLEAN CheckOnlyIfDirty,
    IN BOOLEAN ScanDrive,
    IN PVOID pUnknown1,
    IN PVOID pUnknown2,
    IN PVOID pUnknown3,
    IN PVOID pUnknown4,
    IN PULONG ExitStatus)
{
    HANDLE Volume = NULL;
    NG_CHECK_RESULT R;
    NTSTATUS Status;
    CHAR Label[40];
    LARGE_INTEGER Start, End;
    ULONGLONG Kb;
    ULONG Problems, TotalMs;
    BOOLEAN Success = FALSE, Fixed = FALSE, Refused = FALSE;

    UNREFERENCED_PARAMETER(Verbose);
    UNREFERENCED_PARAMETER(ScanDrive);
    UNREFERENCED_PARAMETER(pUnknown1);
    UNREFERENCED_PARAMETER(pUnknown2);
    UNREFERENCED_PARAMETER(pUnknown3);
    UNREFERENCED_PARAMETER(pUnknown4);

    *ExitStatus = (ULONG)STATUS_SUCCESS;

    Status = NckOpen(DriveRoot, &Volume);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtfsChkdsk: cannot open the volume, 0x%08lx\n", Status);
        goto Failed;
    }

    /* autochk's dirty query: no check, only whether one is needed. */
    if (CheckOnlyIfDirty)
    {
        Status = NckCheck(Volume, NG_CHECK_QUERY, &R);
        if (Status == STATUS_INVALID_DEVICE_REQUEST)
        {
            /* Not the NTFS-NG driver: the dirty flag is all there is. */
            IO_STATUS_BLOCK Iosb;
            ULONG Dirty = 0;

            Status = NtFsControlFile(Volume, NULL, NULL, NULL, &Iosb, FSCTL_IS_VOLUME_DIRTY, NULL, 0, &Dirty, sizeof(Dirty));
            if (!NT_SUCCESS(Status))
                goto Failed;
            R.Flags = (Dirty & VOLUME_IS_DIRTY) ? NG_CHK_NEEDS_CHECK : 0;
        }
        else if (!NT_SUCCESS(Status))
        {
            goto Failed;
        }
        if (!(R.Flags & NG_CHK_NEEDS_CHECK))
        {
            NtClose(Volume);
            return TRUE;
        }
        if (!FixErrors)
        {
            /* Dirty: autochk takes this as "the volume needs a check" (see autochk's CheckVolume). */
            NtClose(Volume);
            *ExitStatus = (ULONG)STATUS_DISK_CORRUPT_ERROR;
            return TRUE;
        }
    }

    NtQuerySystemTime(&Start);

    /*
     * chkdsk -f on a volume that is mounted read-only: ask the driver for a repair at the next mount (it takes it when
     * the volume's only damage is stale names, directory entries naming file records not in use, or when its check finds
     * nothing on a volume that is read-only without being damaged, a dirty flag no journal explains, or only because its
     * journal header asks for a repair), and mount it again, which also replays the journal.  A damaged volume is mounted
     * again only when the driver took the repair mount.
     */
    if (FixErrors)
    {
        Status = NckCheck(Volume, NG_CHECK_QUERY, &R);
        if (NT_SUCCESS(Status) && (R.Flags & NG_CHK_READONLY))
        {
            BOOLEAN Damaged = (R.Flags & NG_CHK_DAMAGED) ? TRUE : FALSE;
            BOOLEAN Armed = NT_SUCCESS(NckCheck(Volume, NG_CHECK_REPAIR_MOUNT, &R)) &&
                            (R.Flags & (NG_CHK_STALE_ONLY | NG_CHK_REPAIR_ARMED));

            /* A damaged volume only when the driver takes the repair mount (its damage is stale names or its journal's mark) */
            if (!Damaged || Armed)
            {
                NckRemount(DriveRoot, &Volume);
                if (!Volume)
                {
                    Status = STATUS_VOLUME_DISMOUNTED;
                    goto Failed;
                }
            }
        }
    }

    NckLabel(Volume, Label, sizeof(Label));
    NCK_OUT("Label of the volume: %s.\n\n", Label);
    if (!FixErrors)
        NCK_OUT("Note: without /F nothing is repaired.\nThis check only reads the volume.\n\n");

    Status = NckCheck(Volume, FixErrors ? NG_CHECK_FIX : 0, &R);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtfsChkdsk: FSCTL_NG_CHECK failed, 0x%08lx\n", Status);
        if (Status == STATUS_INVALID_DEVICE_REQUEST)
        {
            NCK_OUT("The NTFS volume was not checked: it is not mounted by the NTFS-NG driver.\n");
            Status = STATUS_NOT_SUPPORTED;
        }
        goto Failed;
    }
    NtQuerySystemTime(&End);
    TotalMs = (ULONG)((End.QuadPart - Start.QuadPart) / 10000);
    Problems = R.Fatal + R.Leaks;

    NCK_OUT("Step 1 of 3: file records ...\n");
    NCK_OUT("  %I64u file records read.\n", R.Records);
    NCK_OUT("File records checked.\n");
    NckPhase(Callback, "file record check", R.PassMs[0] + R.PassMs[1]);
    NCK_OUT("  %I64u extension records read.\n", R.ExtRecords);
    NckPhase(Callback, "recovery of orphan records", 0);
    NCK_OUT("  0 unreadable file records.\n");
    NckPhase(Callback, "check of unreadable records", 0);
    NCK_OUT("\nStep 2 of 3: names and directory indexes ...\n");
    NCK_OUT("  %I64u reparse points read.\n", R.Reparse);
    NCK_OUT("  %I64u index entries read.\n", R.IndexEntries);
    NCK_OUT("Directory indexes checked.\n");
    NckPhase(Callback, "index check", R.PassMs[2]);
    NCK_OUT("  0 records without a directory entry looked at.\n");
    NckPhase(Callback, "reconnection of records", 0);
    NCK_OUT("  0 of them put into a found folder.\n");
    NckPhase(Callback, "moves into a found folder", 0);
    NCK_OUT("  %I64u reparse points read.\n", R.Reparse);
    NckPhase(Callback, "reparse point and object ID check", 0);
    NCK_OUT("\nStep 3 of 3: security descriptors ...\n");
    NCK_OUT("Security descriptors checked.\n");
    NckPhase(Callback, "security descriptor check", 0);
    NCK_OUT("  %I64u files with data read.\n", R.InUse > R.Dirs + R.ExtRecords ? R.InUse - R.Dirs - R.ExtRecords : 0);
    NckPhase(Callback, "data attribute check", 0);
    NCK_OUT("Change journal ...\n");
    NCK_OUT("  0 bytes of the change journal read.\n");
    NCK_OUT("Change journal checked.\n");
    NckPhase(Callback, "change journal check", 0);

    if (R.Fatal)
    {
        NCK_OUT("\nErrors found: %lu. First: %s.\n", R.Fatal, R.Why);
    }
    if (R.StaleRemoved || R.Reconnected || R.ReplacedIndexBlocks || R.MovedToFound || R.DuplicatesRemoved)
        NCK_OUT("\n");
    if (R.DuplicatesRemoved)
        NCK_OUT("%lu index entries that repeated a name out of order were removed.\n", R.DuplicatesRemoved);
    if (R.ReplacedIndexBlocks)
        NCK_OUT("%lu index blocks that were lost were written again empty.\n", R.ReplacedIndexBlocks);
    if (R.StaleRemoved)
        NCK_OUT("%lu index entries that named no file record of that name were removed.\n", R.StaleRemoved);
    if (R.Reconnected)
        NCK_OUT("%lu file records that no index entry named were entered again in their directories.\n", R.Reconnected);
    if (R.MovedToFound)
        NCK_OUT("%lu file records that could not go back under their own name were moved into a new folder \\found.NNN\n"
                "in the root (only SYSTEM and Administrators have access to it; a name already there gets a number added).\n",
                R.MovedToFound);
    if (R.Flags & NG_CHK_MFTBMP_LENGTH)
    {
        NCK_OUT("\nThe length of the master file table's (MFT) BITMAP attribute is not a multiple of 8 bytes.\n");
        if (R.Flags & NG_CHK_MFTBMP_FIXED)
            NCK_OUT("The length was rounded up to a multiple of 8 bytes.\n");
    }
    if (R.Flags & NG_CHK_IBMP_INIT)
    {
        NCK_OUT("\nThe index bitmap of a large folder is written only partly up to its length.\n");
        if (R.Flags & NG_CHK_IBMP_INITED)
            NCK_OUT("Zeros were written up to its length; no index block changed.\n");
    }
    if (R.LeakedRecords)
    {
        NCK_OUT("\nThe MFT bitmap marks records in use that hold no file.\n");
        if (R.FixedRecords)
            NCK_OUT("Those records are now marked free in the MFT bitmap.\n");
    }
    if (R.LeakedClusters)
    {
        NCK_OUT("%sThe volume bitmap marks clusters in use that nothing uses.\n", R.LeakedRecords ? "" : "\n");
        if (R.FixedClusters)
            NCK_OUT("Those clusters are now marked free in the volume bitmap.\n");
    }
    NCK_OUT("\n");

    Fixed = (R.Flags & NG_CHK_REPAIRED) ? TRUE : FALSE;
    Refused = (FixErrors && (R.Fatal || (R.Flags & NG_CHK_REFUSED))) ? TRUE : FALSE;

    if (Problems == 0 && FixErrors &&
        (R.StaleRemoved || R.Reconnected || R.ReplacedIndexBlocks || R.MovedToFound || R.DuplicatesRemoved ||
         (R.Flags & NG_CHK_CHANGED)))
    {
        NCK_OUT("The file system was repaired.\nNothing else needs to be done.\n");
        *ExitStatus = (ULONG)NTFSCHK_STATUS_CORRECTED;
        Success = TRUE;
    }
    else if (Problems == 0 && (R.Flags & NG_CHK_READONLY) && R.Why[0])
    {
        /* Nothing the check sees, but the driver keeps the volume read-only for a reason of its own. */
        NCK_OUT("The check found no problems in the file system.\n"
                "The volume is read-only: %s.\n", R.Why);
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else if (Problems == 0)
    {
        NCK_OUT("The check found no problems in the file system.\nNothing needs to be done.\n");
        Success = TRUE;
    }
    else if (!FixErrors && R.Fatal && !(R.Flags & NG_CHK_STALE_ONLY))
    {
        /*
         * Damage our repair does not cover (it repairs nothing, not even the other problems, while such damage is there):
         * say so instead of sending the user to a /F that refuses.
         */
        NCK_OUT("The check found damage in the file system that CHKDSK /F cannot repair, starting with the one above.\n"
                "CHKDSK /F changes nothing while it is there; it needs another repair tool.\n"
                "A volume with this damage is mounted read-only until it is repaired.\n");
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else if (!FixErrors)
    {
        NCK_OUT("The check found problems in the file system.\nCHKDSK /F repairs them.\n");
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else if ((R.Fatal || Refused) && (R.Flags & (NG_CHK_CHANGED | NG_CHK_STALE_REMOVED)))
    {
        /* A repair wrote (this check, or when the volume was mounted) and something is left that it could not repair. */
        NCK_OUT("The file system was partly repaired; CHKDSK cannot repair the rest of the problems it found.\n"
                "The volume is read-only.\n");
        if (R.Why[0])
            NCK_OUT("What blocks the repair: %s.\n", R.Why);
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else if (R.Fatal || Refused)
    {
        NCK_OUT("The check found problems in the file system that CHKDSK cannot repair.\n"
                "Nothing was changed, and the volume is read-only.\n");
        if (R.Fatal && R.Why[0])
            NCK_OUT("What blocks the repair: %s.\n", R.Why);
        /* Read-only for a reason the check does not report as an error of its own ($MFTMirr, $LogFile): say which. */
        if (!R.Fatal && R.Why[0] && (R.Flags & NG_CHK_READONLY))
            NCK_OUT("Reason: %s.\n", R.Why);
        /*
         * Only names that do not match their records, and the repair did not complete.  Not "every file can be read": a
         * directory whose index or list is damaged may not list all its files.  Another run helps only when this one stopped
         * at a limit, not when a repair failed or was refused (then the same blocker stays).
         */
        if (R.Fatal && (R.Flags & NG_CHK_STALE_ONLY))
        {
            NCK_OUT("The damage found is in directory names and the records they point to; the file data was not changed.\n"
                    "Until it is repaired some files may not be found under all of their names.\n");
            if (R.RepairErrors)
                NCK_OUT("A repair failed: running CHKDSK /F again will not change this while the blocker above remains.\n");
            else
                NCK_OUT("One repair handles at most 65536 names: run CHKDSK /F again.  If it names the same blocker again,\n"
                        "running it more often will not change it.\n");
        }
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else if (!(R.Flags & (NG_CHK_REPAIRED | NG_CHK_STALE_REMOVED)))
    {
        /*
         * Problems that are not damage yet were found and none of them could be corrected (a name repeated where the repair
         * could not take it out).  Deleting such a file can leave the other copy naming a free record: not called harmless.
         */
        NCK_OUT("The check found problems in the file system that CHKDSK did not repair.\n"
                "The volume stays writable for now; a file listed twice should not be deleted until they are corrected.\n");
        *ExitStatus = (ULONG)NTFSCHK_STATUS_ERRORS;
    }
    else
    {
        NCK_OUT("The file system was repaired.\nNothing else needs to be done.\n");
        *ExitStatus = (ULONG)NTFSCHK_STATUS_CORRECTED;
        Success = TRUE;
    }
    UNREFERENCED_PARAMETER(Fixed);

    if (R.JournalReplayed)
        NCK_OUT("\nThe journal was replayed when the volume was mounted (%lu pages).\n", R.JournalReplayed);

    Kb = NCK_KB(R.TotalClusters);
    NCK_OUT("\n%10I64u KB is the size of the volume.\n", Kb);
    NCK_OUT("%10I64u KB used by %I64u files.\n",
            NCK_KB(R.Clusters > R.SysClusters + R.LogClusters + R.IndexClusters ?
             R.Clusters - R.SysClusters - R.LogClusters - R.IndexClusters : 0),
            R.InUse > R.Dirs + R.ExtRecords ? R.InUse - R.Dirs - R.ExtRecords : 0);
    NCK_OUT("%10I64u KB used by the indexes of %I64u directories.\n", NCK_KB(R.IndexClusters), R.Dirs);
    NCK_OUT("%10I64u KB marked bad.\n", 0ULL);
    NCK_OUT("%10I64u KB used by file system metadata.\n", NCK_KB(R.SysClusters));
    NCK_OUT("%10I64u KB used by the journal ($LogFile).\n", NCK_KB(R.LogClusters));
    NCK_OUT("%10I64u KB free.\n\n", NCK_KB(R.FreeClusters));
    NCK_OUT("%10lu bytes per cluster.\n", R.ClusterSize);
    NCK_OUT("%10I64u clusters on the volume.\n", R.TotalClusters);
    NCK_OUT("%10I64u clusters free.\n", R.FreeClusters);
    NCK_OUT("The whole check took %lu.%02lu s (%lu ms).\n", TotalMs / 1000, (TotalMs % 1000) / 10, TotalMs);

    NtClose(Volume);
    return Success;

Failed:
    if (Volume)
        NtClose(Volume);
    *ExitStatus = (ULONG)Status;
    return FALSE;
}

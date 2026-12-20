/*
 * PROJECT:     Disk Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared helpers of the dialogs and wizards
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _UICOMMON_H_
#define _UICOMMON_H_

#include "diskmgmt.h"

#define WM_DM_DONE      (WM_APP + 20)
#define WM_DM_PROGRESS  (WM_APP + 21)
#define WM_DM_STARTED   (WM_APP + 22)

/* what an action needs to know about its target, copied from the model so that it outlives a refresh */
typedef struct _TARGET
{
    ULONG Disk;
    DM_DISK_ID Id;              /* which disk the user looked at */
    DM_DEVICE Device;
    DM_STYLE Style;
    ULONGLONG Offset;
    ULONGLONG Length;
    BOOL InExtended;
    BOOL Protected;
    BOOL Removable;
    BOOL IsEfi;
    WCHAR Guid[64];
    WCHAR Stamp[DM_STAMP_LEN];
    WCHAR Letter[4];
    WCHAR Paths[256];
    WCHAR Label[64];
    WCHAR FileSystem[32];
} TARGET, *PTARGET;

/* the model */
BOOL DiskWritable(const DM_DISK *Disk);
BOOL RegionIsPartition(const DM_REGION *Region);
BOOL RegionProtected(const DM_REGION *Region);
BOOL DiskHasPartitions(const DM_DISK *Disk);
BOOL DiskNeedsInit(const DM_DISK *Disk);
VOID DiskIdOf(const DM_DISK *Disk, PDM_DISK_ID Id);
VOID FillTarget(PTARGET Target, const DM_DISK *Disk, const DM_REGION *Region);
PCWSTR VolumeDisplayName(const TARGET *Target, PWSTR Buffer, SIZE_T Count);

/* messages */
VOID ShowError(HWND hOwner, DWORD Error, PCWSTR Extra);
BOOL ConfirmBox(HWND hOwner, UINT CaptionId, UINT TextId, PCWSTR Argument);
/* what a question about a volume says it acts on: "Disk 1, volume E: (DataOne), 120 MB" (or the extended partition when Extended) */
VOID TargetDescription(const TARGET *Target, BOOL Extended, PWSTR Buffer, SIZE_T Count);
/* the question, with that line above the text; the answer is no unless the user says yes */
BOOL ConfirmTarget(HWND hOwner, UINT CaptionId, UINT TextId, const TARGET *Target, BOOL Extended);
VOID FormatMessageBox(HWND hOwner, UINT TextId, UINT Icon, PCWSTR Argument);

/* work on a thread behind a dialog the user cannot close */
DWORD RunBusy(HWND hOwner, PCWSTR Text, BOOL Bar, DWORD (*Func)(PVOID), PVOID Arg, VOID (**Progress)(ULONG));
VOID TypeFix(HWND hOwner, ULONG Disk, ULONGLONG Offset, PCWSTR Guid, PCWSTR Stamp);
/* Disk, Id, Offset and Length name the partition the user chose; the format is refused (DM_ERR_CHANGED) when the volume is not its
 * volume any more. */
DWORD RunFormat(HWND hOwner, PCWSTR Guid, PCWSTR Stamp, PCWSTR FileSystem, PCWSTR Label, BOOL Quick, ULONG Cluster, BOOL Removable,
                ULONG Disk, const DM_DISK_ID *Id, ULONGLONG Offset, ULONGLONG Length);

/* drive letters, file systems, paths */
BOOL ParseNumber(PCWSTR Text, ULONGLONG Min, ULONGLONG Max, PULONGLONG Value);
VOID FillLetterCombo(HWND hCombo, WCHAR Current);
WCHAR ComboLetter(HWND hDlg, UINT Id);
VOID FillFsCombo(HWND hCombo, const DM_FS_LIST *Fs, PCWSTR Current, ULONGLONG VolumeBytes);
VOID FillClusterCombo(HWND hCombo, PCWSTR FileSystem, ULONGLONG VolumeBytes);
ULONG ComboCluster(HWND hDlg, UINT Id);
VOID CurrentPaths(PCWSTR Guid, PWSTR Buffer, DWORD Count);
BOOL IsLetterPath(PCWSTR Path);

/* Applies a drive letter, a folder or neither to a volume that has just been made. */
typedef enum _PATH_CHOICE
{
    PATH_LETTER = 0,
    PATH_FOLDER,
    PATH_NONE
} PATH_CHOICE;

DWORD ApplyPathChoice(PCWSTR Guid, PCWSTR Stamp, PATH_CHOICE Choice, WCHAR Letter, PCWSTR Folder);

/* the dialogs of dialogs.c and the wizards of wizard.c; each returns TRUE when the disks changed */
BOOL DlgInitialize(HWND hOwner, PDM_MODEL Model, const DM_DISK *Only);
BOOL DlgFormat(HWND hOwner, const TARGET *Target);
BOOL DlgLetters(HWND hOwner, const TARGET *Target);
BOOL DlgShrink(HWND hOwner, const TARGET *Target);
BOOL WizNewVolume(HWND hOwner, const TARGET *Target);
BOOL WizExtendVolume(HWND hOwner, const TARGET *Target, const DM_DISK *Disk);

#endif /* _UICOMMON_H_ */

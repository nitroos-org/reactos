/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list of the NTFS tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_NtfsAccess(void);
extern void func_NtfsAllInformation(void);
extern void func_NtfsAllocatedRanges(void);
extern void func_NtfsArchiveAttribute(void);
extern void func_NtfsBackup(void);
extern void func_NtfsBareNameAccess(void);
extern void func_NtfsBigDirectory(void);
extern void func_NtfsBigDirectorySearch(void);
extern void func_NtfsBigDirectoryStat(void);
extern void func_NtfsCacheStats(void);
extern void func_NtfsCreate(void);
extern void func_NtfsCreateDeletePool(void);
extern void func_NtfsDelete(void);
extern void func_NtfsDeleteOpenStream(void);
extern void func_NtfsDeletePendingDirectory(void);
extern void func_NtfsDeleteRunning(void);
extern void func_NtfsDeleteStreamCloseRace(void);
extern void func_NtfsDirGrowFullRecord(void);
extern void func_NtfsDirRename(void);
extern void func_NtfsFailedExtendingWrite(void);
extern void func_NtfsFlushHome(void);
extern void func_NtfsFlushHomeKnown(void);
extern void func_NtfsFullVolumeReuse(void);
extern void func_NtfsHardLink(void);
extern void func_NtfsInherit(void);
extern void func_NtfsNormalizedName(void);
extern void func_NtfsNotifyRename(void);
extern void func_NtfsNotifyScale(void);
extern void func_NtfsOpenById(void);
extern void func_NtfsCreateOnlyPool(void);
extern void func_NtfsOpenDeleteLinkRace(void);
extern void func_NtfsOpenDeleteRace(void);
extern void func_NtfsPagingFile(void);
extern void func_NtfsPagingWrite(void);
extern void func_NtfsRecordReuse(void);
extern void func_NtfsRecordReuseThreads(void);
extern void func_NtfsRelativeOpen(void);
extern void func_NtfsRelativeOpenJunctionAcl(void);
extern void func_NtfsRename(void);
extern void func_NtfsRenameInstanceWrap(void);
extern void func_NtfsReparseRouting(void);
extern void func_NtfsSharing(void);
extern void func_NtfsSparse(void);
extern void func_NtfsStreamsAttrList(void);
extern void func_NtfsSystemFiles(void);
extern void func_NtfsTraverse(void);
extern void func_NtfsTwinHandles(void);
extern void func_NtfsUpcaseNames(void);
extern void func_NtfsVolumeAttributes(void);
extern void func_NtfsVolumeData(void);
extern void func_NtfsVolumeDismountCycles(void);
extern void func_NtfsVolumeLabel(void);
extern void func_NtfsVolumeLabelReboot(void);
extern void func_NtfsVolumeLock(void);
extern void func_NtfsVolumeOpen(void);

const struct test winetest_testlist[] =
{
    { "NtfsAccess", func_NtfsAccess },
    { "NtfsAllInformation", func_NtfsAllInformation },
    { "NtfsAllocatedRanges", func_NtfsAllocatedRanges },
    { "NtfsArchiveAttribute", func_NtfsArchiveAttribute },
    { "NtfsBackup", func_NtfsBackup },
    { "NtfsBareNameAccess", func_NtfsBareNameAccess },
    { "NtfsBigDirectory", func_NtfsBigDirectory },
    { "NtfsBigDirectorySearch", func_NtfsBigDirectorySearch },
    { "NtfsBigDirectoryStat", func_NtfsBigDirectoryStat },
    { "NtfsCacheStats", func_NtfsCacheStats },
    { "NtfsCreate", func_NtfsCreate },
    { "NtfsCreateDeletePool", func_NtfsCreateDeletePool },
    { "NtfsDelete", func_NtfsDelete },
    { "NtfsDeleteOpenStream", func_NtfsDeleteOpenStream },
    { "NtfsDeletePendingDirectory", func_NtfsDeletePendingDirectory },
    { "NtfsDeleteRunning", func_NtfsDeleteRunning },
    { "NtfsDeleteStreamCloseRace", func_NtfsDeleteStreamCloseRace },
    { "NtfsDirGrowFullRecord", func_NtfsDirGrowFullRecord },
    { "NtfsDirRename", func_NtfsDirRename },
    { "NtfsFailedExtendingWrite", func_NtfsFailedExtendingWrite },
    { "NtfsFlushHome", func_NtfsFlushHome },
    { "NtfsFlushHomeKnown", func_NtfsFlushHomeKnown },
    { "NtfsFullVolumeReuse", func_NtfsFullVolumeReuse },
    { "NtfsHardLink", func_NtfsHardLink },
    { "NtfsInherit", func_NtfsInherit },
    { "NtfsNormalizedName", func_NtfsNormalizedName },
    { "NtfsNotifyRename", func_NtfsNotifyRename },
    { "NtfsNotifyScale", func_NtfsNotifyScale },
    { "NtfsOpenById", func_NtfsOpenById },
    { "NtfsCreateOnlyPool", func_NtfsCreateOnlyPool },
    { "NtfsOpenDeleteLinkRace", func_NtfsOpenDeleteLinkRace },
    { "NtfsOpenDeleteRace", func_NtfsOpenDeleteRace },
    { "NtfsPagingFile", func_NtfsPagingFile },
    { "NtfsPagingWrite", func_NtfsPagingWrite },
    { "NtfsRecordReuse", func_NtfsRecordReuse },
    { "NtfsRecordReuseThreads", func_NtfsRecordReuseThreads },
    { "NtfsRelativeOpen", func_NtfsRelativeOpen },
    { "NtfsRelativeOpenJunctionAcl", func_NtfsRelativeOpenJunctionAcl },
    { "NtfsRename", func_NtfsRename },
    { "NtfsRenameInstanceWrap", func_NtfsRenameInstanceWrap },
    { "NtfsReparseRouting", func_NtfsReparseRouting },
    { "NtfsSharing", func_NtfsSharing },
    { "NtfsSparse", func_NtfsSparse },
    { "NtfsStreamsAttrList", func_NtfsStreamsAttrList },
    { "NtfsSystemFiles", func_NtfsSystemFiles },
    { "NtfsTraverse", func_NtfsTraverse },
    { "NtfsTwinHandles", func_NtfsTwinHandles },
    { "NtfsUpcaseNames", func_NtfsUpcaseNames },
    { "NtfsVolumeAttributes", func_NtfsVolumeAttributes },
    { "NtfsVolumeData", func_NtfsVolumeData },
    { "NtfsVolumeDismountCycles", func_NtfsVolumeDismountCycles },
    { "NtfsVolumeLabel", func_NtfsVolumeLabel },
    { "NtfsVolumeLabelReboot", func_NtfsVolumeLabelReboot },
    { "NtfsVolumeLock", func_NtfsVolumeLock },
    { "NtfsVolumeOpen", func_NtfsVolumeOpen },
    { 0, 0 }
};

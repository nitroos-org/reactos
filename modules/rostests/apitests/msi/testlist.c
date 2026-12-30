/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_CustomActionDir(void);
extern void func_CustomActionServerCrash(void);
extern void func_CustomActionServerDeferred(void);
extern void func_CustomActionServerExit(void);
extern void func_CustomActionServerMany(void);
extern void func_CustomActionServerPackages(void);
extern void func_CustomActionServerTerminate(void);
extern void func_CustomActionServerThread(void);
extern void func_CustomActionServerThreadEnd(void);
extern void func_FontTitle(void);
extern void func_LastErrorRecord(void);
extern void func_LaunchPipe(void);
extern void func_ManyProperties(void);
extern void func_MediaLastSequence(void);
extern void func_MsiExecVersion(void);
extern void func_MsiPasswordEdit(void);
extern void func_MsiReinstallFailed(void);
extern void func_MsiReinstallGood(void);
extern void func_MsiReinstallSourceChanged(void);
extern void func_MsiReinstallCopyFails(void);
extern void func_MsiReinstallNoRollbackKeys(void);
extern void func_MsiReinstallSharedValue(void);
extern void func_NoImpersonateAction(void);
extern void func_NumberProperties(void);
extern void func_RefusedPackageLog(void);
extern void func_RemoteRefusal(void);
extern void func_RemoveUnknownProduct(void);
extern void func_RollbackBackupProbe(void);
extern void func_RollbackRedirect(void);
extern void func_RollbackUserProbe(void);
extern void func_StringTableCounts(void);
extern void func_StringTableTime(void);
extern void func_SummarySection(void);
extern void func_SxsBeforeDeferred(void);
extern void func_SxsRollbackFresh(void);
extern void func_SxsRollbackUninstall(void);
extern void func_SxsRollbackUpgrade(void);
extern void func_TableRows(void);
extern void func_TemporaryInsertTime(void);
extern void func_Wow64Folders(void);

const struct test winetest_testlist[] =
{
    { "CustomActionDir", func_CustomActionDir },
    { "CustomActionServerCrash", func_CustomActionServerCrash },
    { "CustomActionServerDeferred", func_CustomActionServerDeferred },
    { "CustomActionServerExit", func_CustomActionServerExit },
    { "CustomActionServerMany", func_CustomActionServerMany },
    { "CustomActionServerPackages", func_CustomActionServerPackages },
    { "CustomActionServerTerminate", func_CustomActionServerTerminate },
    { "CustomActionServerThread", func_CustomActionServerThread },
    { "CustomActionServerThreadEnd", func_CustomActionServerThreadEnd },
    { "FontTitle", func_FontTitle },
    { "LastErrorRecord", func_LastErrorRecord },
    { "LaunchPipe", func_LaunchPipe },
    { "ManyProperties", func_ManyProperties },
    { "MediaLastSequence", func_MediaLastSequence },
    { "MsiExecVersion", func_MsiExecVersion },
    { "MsiPasswordEdit", func_MsiPasswordEdit },
    { "MsiReinstallFailed", func_MsiReinstallFailed },
    { "MsiReinstallGood", func_MsiReinstallGood },
    { "MsiReinstallSourceChanged", func_MsiReinstallSourceChanged },
    { "MsiReinstallCopyFails", func_MsiReinstallCopyFails },
    { "MsiReinstallNoRollbackKeys", func_MsiReinstallNoRollbackKeys },
    { "MsiReinstallSharedValue", func_MsiReinstallSharedValue },
    { "NoImpersonateAction", func_NoImpersonateAction },
    { "NumberProperties", func_NumberProperties },
    { "RefusedPackageLog", func_RefusedPackageLog },
    { "RemoteRefusal", func_RemoteRefusal },
    { "RemoveUnknownProduct", func_RemoveUnknownProduct },
    { "RollbackBackupProbe", func_RollbackBackupProbe },
    { "RollbackRedirect", func_RollbackRedirect },
    { "RollbackUserProbe", func_RollbackUserProbe },
    { "StringTableCounts", func_StringTableCounts },
    { "StringTableTime", func_StringTableTime },
    { "SummarySection", func_SummarySection },
    { "SxsBeforeDeferred", func_SxsBeforeDeferred },
    { "SxsRollbackFresh", func_SxsRollbackFresh },
    { "SxsRollbackUninstall", func_SxsRollbackUninstall },
    { "SxsRollbackUpgrade", func_SxsRollbackUpgrade },
    { "TableRows", func_TableRows },
    { "TemporaryInsertTime", func_TemporaryInsertTime },
    { "Wow64Folders", func_Wow64Folders },
    { 0, 0 }
};

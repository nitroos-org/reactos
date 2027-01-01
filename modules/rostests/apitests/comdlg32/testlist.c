/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for comdlg32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_FileDialogHidden(void);
extern void func_FileDialogPlacement(void);
extern void func_FileDialogPlaces(void);
extern void func_FileDialogRefresh(void);
extern void func_ItemDialog(void);
extern void func_ItemDialogNameSelected(void);
extern void func_ItemDialogLinkFilter(void);
extern void func_PageSetupDlg(void);
extern void func_PickFolders(void);
extern void func_PrintDlg(void);
extern void func_SaveDialogDefExt(void);
extern void func_SaveDialogFolder(void);
extern void func_SaveDialogLongName(void);

const struct test winetest_testlist[] =
{
    { "FileDialogHidden", func_FileDialogHidden },
    { "FileDialogPlacement", func_FileDialogPlacement },
    { "FileDialogPlaces", func_FileDialogPlaces },
    { "FileDialogRefresh", func_FileDialogRefresh },
    { "ItemDialog", func_ItemDialog },
    { "ItemDialogNameSelected", func_ItemDialogNameSelected },
    { "ItemDialogLinkFilter", func_ItemDialogLinkFilter },
    { "PageSetupDlg", func_PageSetupDlg },
    { "PickFolders", func_PickFolders },
    { "PrintDlg", func_PrintDlg },
    { "SaveDialogDefExt", func_SaveDialogDefExt },
    { "SaveDialogFolder", func_SaveDialogFolder },
    { "SaveDialogLongName", func_SaveDialogLongName },
    { 0, 0 }
};


#define STANDALONE
#include <wine/test.h>

extern void func_AddCommas(void);
extern void func_AppsFolder(void);
extern void func_AssocCreateElement(void);
extern void func_Control_RunDLLW(void);
extern void func_Control_RunDLLActCtx(void);
extern void func_CDefViewDateColumn(void);
extern void func_CDefViewStatusBar(void);
extern void func_CFSFolder(void);
extern void func_CDefViewBckgrndMenu(void);
extern void func_CFolderItems(void);
extern void func_CFontsFolder(void);
extern void func_CheckEscapes(void);
extern void func_CNewMenu(void);
extern void func_CIDLData(void);
extern void func_CKnownFolderManager(void);
extern void func_CMyComputer(void);
extern void func_CommandLineToArgvW(void);
extern void func_CShellDesktop(void);
extern void func_CShellDispatch(void);
extern void func_CShellItem(void);
extern void func_CShellLink(void);
extern void func_CShellLinkLinkInfo(void);
extern void func_CShellLinkLinkInfoSizes(void);
extern void func_CShellLinkPropertyStore(void);
extern void func_CUserNotification(void);
extern void func_DragDrop(void);
extern void func_DriveTools(void);
extern void func_ExtractIconEx(void);
extern void func_FileDataObject(void);
extern void func_FindExecutable(void);
extern void func_FormerStubs(void);
extern void func_GetDisplayNameOf(void);
extern void func_GUIDFromString(void);
extern void func_ILCreateFromPath(void);
extern void func_ILIsEqual(void);
extern void func_ILLoadFromStream(void);
extern void func_Int64ToString(void);
extern void func_ApplicationActivationManager(void);
extern void func_AssocQueryStringProgId(void);
extern void func_SHParseDisplayNameUrl(void);
extern void func_IApplicationAssociationRegistration(void);
extern void func_UserChoiceHandlers(void);
extern void func_IFileOperation(void);
extern void func_IDestinationList(void);
extern void func_IQueryAssociations(void);
extern void func_IShellFolderViewCB(void);
extern void func_LockServer(void);
extern void func_menu(void);
extern void func_menubarkeys(void);
extern void func_menukeys(void);
extern void func_OpenAs_RunDLL(void);
extern void func_PathIsEqualOrSubFolder(void);
extern void func_PathIsSlow(void);
extern void func_PathIsTemporary(void);
extern void func_PathMakeUniqueName(void);
extern void func_PathProcessCommand(void);
extern void func_PathResolve(void);
extern void func_ProfileListAccess(void);
extern void func_PIDL(void);
extern void func_RealShellExecuteEx(void);
extern void func_RegenerateUserEnvironment(void);
extern void func_SHAppBarMessage(void);
extern void func_SHChangeNotify(void);
extern void func_SHChangeNotifyClient(void);
extern void func_SHChangeNotifyServer(void);
extern void func_SHCreateDataObject(void);
extern void func_SHCreateSessionKey(void);
extern void func_SHCreateFileDataObject(void);
extern void func_SHCreateFileExtractIconW(void);
extern void func_SHDefExtractIcon(void);
extern void func_SHEnumerateUnreadMailAccountsW(void);
extern void func_RecycleBinAcl(void);
extern void func_RecycleBinOtherVolume(void);
extern void func_RecycleBinLazy(void);
extern void func_SHEmptyRecycleBin(void);
extern void func_SHEvaluateSystemCommandTemplate(void);
extern void func_She(void);
extern void func_DriveVerbName(void);
extern void func_DriveAutoRunVerbs(void);
extern void func_ShellEjectDiscImage(void);
extern void func_ShellExec_RunDLL(void);
extern void func_ShellExecCmdLine(void);
extern void func_ShellExecuteEx(void);
extern void func_ShellExecuteExLnk(void);
extern void func_ShellExecuteCommandAddress(void);
extern void func_ShellExecuteDdeClassKey(void);
extern void func_ShellExecuteDdeFirstTry(void);
extern void func_ShellExecuteDdeForeground(void);
extern void func_ShellExecuteIfExec(void);
extern void func_ShellExecuteLongName(void);
extern void func_ShellExecutePowerShellName(void);
extern void func_ShellExecuteRunAs(void);
extern void func_ShellExecuteLinkDir(void);
extern void func_ShellExecCmdLineAppPaths(void);
extern void func_ShellExecuteW(void);
extern void func_ShellFolder(void);
extern void func_ShellAboutVersion(void);
extern void func_ShellHook(void);
extern void func_ShellItemArray(void);
extern void func_ShellState(void);
extern void func_ShortItemID(void);
extern void func_SHGetAttributesFromDataObject(void);
extern void func_SHGetComputerDisplayNameW(void);
extern void func_SHGetPropertyStoreForWindow(void);
extern void func_SHGetFileInfo(void);
extern void func_SHBindToFolderIDListParent(void);
extern void func_SHGetKnownFolderPath(void);
extern void func_SHGetPathFromIDListEx(void);
extern void func_SHGetStockIconInfo(void);
extern void func_SHGetNewLinkInfo(void);
extern void func_SHGetUnreadMailCountW(void);
extern void func_SHGetUserDisplayName(void);
extern void func_SHIsBadInterfacePtr(void);
extern void func_SHLimitInputEdit(void);
extern void func_SHParseDisplayName(void);
extern void func_SHQueryValueExExpand(void);
extern void func_SHShouldShowWizards(void);
extern void func_SHSimpleIDListFromPath(void);
extern void func_SHRestricted(void);
extern void func_SHSetUnreadMailCountW(void);
extern void func_StrRStr(void);
extern void func_TaskbarFullscreen(void);
extern void func_TaskbarModalOwner(void);
extern void func_TaskbarStaleButtons(void);
extern void func_TaskbarThemeSwitch(void);
extern void func_TrayIconRemove(void);

const struct test winetest_testlist[] =
{
    { "AddCommas", func_AddCommas },
    { "AppsFolder", func_AppsFolder },
    { "AssocCreateElement", func_AssocCreateElement },
    { "Control_RunDLLW", func_Control_RunDLLW },
    { "Control_RunDLLActCtx", func_Control_RunDLLActCtx },
    { "CFSFolder", func_CFSFolder },
    { "CDefViewBckgrndMenu", func_CDefViewBckgrndMenu },
    { "CDefViewDateColumn", func_CDefViewDateColumn },
    { "CDefViewStatusBar", func_CDefViewStatusBar },
    { "CFolderItems", func_CFolderItems },
    { "CFontsFolder", func_CFontsFolder },
    { "CheckEscapes", func_CheckEscapes },
    { "CNewMenu", func_CNewMenu },
    { "CIDLData", func_CIDLData },
    { "CKnownFolderManager", func_CKnownFolderManager },
    { "CMyComputer", func_CMyComputer },
    { "CommandLineToArgvW", func_CommandLineToArgvW },
    { "CShellDesktop", func_CShellDesktop },
    { "CShellDispatch", func_CShellDispatch },
    { "CShellItem", func_CShellItem },
    { "CShellLink", func_CShellLink },
    { "CShellLinkLinkInfo", func_CShellLinkLinkInfo },
    { "CShellLinkLinkInfoSizes", func_CShellLinkLinkInfoSizes },
    { "CShellLinkPropertyStore", func_CShellLinkPropertyStore },
    //{ "CUserNotification", func_CUserNotification }, // Test is broken on Win 2003
    { "DragDrop", func_DragDrop },
    { "DriveTools", func_DriveTools },
    { "ExtractIconEx", func_ExtractIconEx },
    { "FileDataObject", func_FileDataObject },
    { "FindExecutable", func_FindExecutable },
    { "FormerStubs", func_FormerStubs },
    { "GetDisplayNameOf", func_GetDisplayNameOf },
    { "GUIDFromString", func_GUIDFromString },
    { "ILCreateFromPath", func_ILCreateFromPath },
    { "ILIsEqual", func_ILIsEqual },
    { "ILLoadFromStream", func_ILLoadFromStream },
    { "Int64ToString", func_Int64ToString },
    { "ApplicationActivationManager", func_ApplicationActivationManager },
    { "AssocQueryStringProgId", func_AssocQueryStringProgId },
    { "SHParseDisplayNameUrl", func_SHParseDisplayNameUrl },
    { "IApplicationAssociationRegistration", func_IApplicationAssociationRegistration },
    { "UserChoiceHandlers", func_UserChoiceHandlers },
    { "IFileOperation", func_IFileOperation },
    { "IDestinationList", func_IDestinationList },
    { "IQueryAssociations", func_IQueryAssociations },
    { "IShellFolderViewCB", func_IShellFolderViewCB },
    { "LockServer", func_LockServer },
    { "menu", func_menu },
    { "menubarkeys", func_menubarkeys },
    { "menukeys", func_menukeys },
    //{ "OpenAs_RunDLL", func_OpenAs_RunDLL }, // Test hangs on Win 2003
    { "PathIsEqualOrSubFolder", func_PathIsEqualOrSubFolder },
    { "PathIsSlow", func_PathIsSlow },
    { "PathIsTemporary", func_PathIsTemporary },
    { "PathMakeUniqueName", func_PathMakeUniqueName },
    { "PathProcessCommand", func_PathProcessCommand },
    { "PathResolve", func_PathResolve },
    { "ProfileListAccess", func_ProfileListAccess },
    { "PIDL", func_PIDL },
    { "RealShellExecuteEx", func_RealShellExecuteEx },
    { "RegenerateUserEnvironment", func_RegenerateUserEnvironment },
    { "SHAppBarMessage", func_SHAppBarMessage },
    { "SHChangeNotify", func_SHChangeNotify },
    { "SHChangeNotifyClient", func_SHChangeNotifyClient },
    { "SHChangeNotifyServer", func_SHChangeNotifyServer },
    { "SHCreateDataObject", func_SHCreateDataObject },
    { "SHCreateSessionKey", func_SHCreateSessionKey },
    { "SHCreateFileDataObject", func_SHCreateFileDataObject },
    { "SHCreateFileExtractIconW", func_SHCreateFileExtractIconW },
    { "SHDefExtractIcon", func_SHDefExtractIcon },
    { "SHEnumerateUnreadMailAccountsW", func_SHEnumerateUnreadMailAccountsW },
    { "RecycleBinAcl", func_RecycleBinAcl },
    { "RecycleBinOtherVolume", func_RecycleBinOtherVolume },
    { "RecycleBinLazy", func_RecycleBinLazy },
    { "SHEmptyRecycleBin", func_SHEmptyRecycleBin },
    { "SHEvaluateSystemCommandTemplate", func_SHEvaluateSystemCommandTemplate },
    { "She", func_She },
    //{ "ShellExec_RunDLL", func_ShellExec_RunDLL }, Broke on Windows
    //{ "ShellExecCmdLine", func_ShellExecCmdLine }, Broke on Windows
    { "DriveVerbName", func_DriveVerbName },
    { "DriveAutoRunVerbs", func_DriveAutoRunVerbs },
    { "ShellEjectDiscImage", func_ShellEjectDiscImage },
    { "ShellExecuteEx", func_ShellExecuteEx }, // Mostly broken on Windows, only simple tests enabled
    { "ShellExecuteExLnk", func_ShellExecuteExLnk },
    { "ShellExecuteCommandAddress", func_ShellExecuteCommandAddress },
    { "ShellExecuteDdeClassKey", func_ShellExecuteDdeClassKey },
    { "ShellExecuteDdeFirstTry", func_ShellExecuteDdeFirstTry },
    { "ShellExecuteDdeForeground", func_ShellExecuteDdeForeground },
    { "ShellExecuteIfExec", func_ShellExecuteIfExec },
    { "ShellExecuteLongName", func_ShellExecuteLongName },
    { "ShellExecutePowerShellName", func_ShellExecutePowerShellName },
    { "ShellExecuteRunAs", func_ShellExecuteRunAs },
    //{ "ShellExecuteW", func_ShellExecuteW }, Broke on Windows
    { "ShellExecuteLinkDir", func_ShellExecuteLinkDir },
    { "ShellExecCmdLineAppPaths", func_ShellExecCmdLineAppPaths },
    { "ShellFolder", func_ShellFolder },
    { "ShellAboutVersion", func_ShellAboutVersion },
    { "ShellHook", func_ShellHook },
    { "ShellItemArray", func_ShellItemArray },
    { "ShellState", func_ShellState },
    { "ShortItemID", func_ShortItemID },
    { "SHGetAttributesFromDataObject", func_SHGetAttributesFromDataObject },
    { "SHGetComputerDisplayNameW", func_SHGetComputerDisplayNameW },
    { "SHGetPropertyStoreForWindow", func_SHGetPropertyStoreForWindow },
    { "SHGetFileInfo", func_SHGetFileInfo },
    { "SHBindToFolderIDListParent", func_SHBindToFolderIDListParent },
    { "SHGetKnownFolderPath", func_SHGetKnownFolderPath },
    { "SHGetPathFromIDListEx", func_SHGetPathFromIDListEx },
    { "SHGetStockIconInfo", func_SHGetStockIconInfo },
    { "SHGetNewLinkInfo", func_SHGetNewLinkInfo },
    { "SHGetUnreadMailCountW", func_SHGetUnreadMailCountW },
    { "SHGetUserDisplayName", func_SHGetUserDisplayName },
    { "SHIsBadInterfacePtr", func_SHIsBadInterfacePtr },
    { "SHLimitInputEdit", func_SHLimitInputEdit },
    { "SHParseDisplayName", func_SHParseDisplayName },
    { "SHQueryValueExExpand", func_SHQueryValueExExpand },
    { "SHShouldShowWizards", func_SHShouldShowWizards },
    { "SHSimpleIDListFromPath", func_SHSimpleIDListFromPath },
    { "SHRestricted", func_SHRestricted },
    { "SHSetUnreadMailCountW", func_SHSetUnreadMailCountW },
    { "StrRStr", func_StrRStr },
    { "TaskbarFullscreen", func_TaskbarFullscreen },
    { "TaskbarModalOwner", func_TaskbarModalOwner },
    { "TaskbarStaleButtons", func_TaskbarStaleButtons },
    { "TaskbarThemeSwitch", func_TaskbarThemeSwitch },
    { "TrayIconRemove", func_TrayIconRemove },

    { 0, 0 }
};

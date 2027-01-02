
spec2def(shell32_apitest.exe shell32_apitest.spec)

list(APPEND SOURCE
    AddCommas.cpp
    AppsFolder.cpp
    AssocCreateElement.cpp
    CDefViewBckgrndMenu.cpp
    CDefViewDateColumn.cpp
    CDefViewStatusBar.cpp
    CFSFolder.cpp
    CFolderItems.cpp
    CFontsFolder.cpp
    CheckEscapes.cpp
    CIDLData.cpp
    CKnownFolderManager.cpp
    CMyComputer.cpp
    CNewMenu.cpp
    CommandLineToArgvW.cpp
    CShellDesktop.cpp
    CShellDispatch.cpp
    CShellItem.cpp
    CShellLink.cpp
    CShellLinkLinkInfo.cpp
    CShellLinkLinkInfoSizes.cpp
    CShellLinkPropertyStore.cpp
    #CUserNotification.cpp # Test is broken on Win 2003
    Control_RunDLLW.cpp
    Control_RunDLLActCtx.cpp
    DragDrop.cpp
    DriveTools.cpp
    ExtractIconEx.cpp
    FileDataObject.cpp
    FindExecutable.cpp
    FormerStubs.cpp
    GetDisplayNameOf.cpp
    GUIDFromString.cpp
    LockServer.cpp
    Int64ToString.cpp
    ApplicationActivationManager.cpp
    AssocQueryStringProgId.cpp
    SHParseDisplayNameUrl.cpp
    IApplicationAssociationRegistration.cpp
    UserChoiceHandlers.cpp
    IDestinationList.cpp
    IFileOperation.cpp
    ILLoadFromStream.cpp
    IQueryAssociations.cpp
    IShellFolderViewCB.cpp
    ItemIDList.cpp
    #OpenAs_RunDLL.cpp # Test hangs on Win 2003
    PathIsEqualOrSubFolder.cpp
    PathIsSlow.cpp
    PathIsTemporary.cpp
    PathMakeUniqueName.cpp
    PathProcessCommand.cpp
    PathResolve.cpp
    ProfileListAccess.cpp
    RealShellExecuteEx.cpp
    RegenerateUserEnvironment.cpp
    SHAppBarMessage.cpp
    SHBindToFolderIDListParent.cpp
    SHChangeNotify.cpp
    SHChangeNotifyClient.cpp
    SHChangeNotifyServer.cpp
    SHCreateDataObject.cpp
    SHCreateSessionKey.cpp
    SHCreateFileDataObject.cpp
    SHCreateFileExtractIconW.cpp
    RecycleBinAcl.cpp
    RecycleBinOtherVolume.cpp
    RecycleBinLazy.cpp
    SHEmptyRecycleBin.cpp
    SHEvaluateSystemCommandTemplate.cpp
    SHGetComputerDisplayNameW.cpp
    SHGetKnownFolderPath.cpp
    SHGetPathFromIDListEx.cpp
    SHGetStockIconInfo.cpp
    SHGetPropertyStoreForWindow.cpp
    SHGetUnreadMailCountW.cpp
    SHIsBadInterfacePtr.cpp
    SHParseDisplayName.cpp
    SHQueryValueExExpand.cpp
    SHRestricted.cpp
    SHShouldShowWizards.cpp
    SHEnumerateUnreadMailAccountsW.cpp
    She.cpp
    #ShellExec_RunDLL.cpp # Broke on Windows
    #ShellExecCmdLine.cpp # Broke on Windows
    DriveVerbName.cpp
    DriveAutoRunVerbs.cpp
    ShellEjectDiscImage.cpp
    ShellExecuteEx.cpp
    ShellExecuteExLnk.cpp
    ShellExecuteLinkDir.cpp
    ShellExecCmdLineAppPaths.cpp
    ShellExecuteCommandAddress.cpp
    ShellExecuteDdeClassKey.cpp
    ShellExecuteDdeFirstTry.cpp
    ShellExecuteDdeForeground.cpp
    ShellExecuteIfExec.cpp
    ShellExecuteLongName.cpp
    ShellExecutePowerShellName.cpp
    ShortItemID.cpp
    ShellExecuteRunAs.cpp
    #ShellExecuteW.cpp # Broke on Windows
    ShellAboutVersion.cpp
    ShellFolder.cpp
    ShellHook.cpp
    ShellInfo.cpp
    ShellItemArray.cpp
    ShellState.cpp
    SHGetAttributesFromDataObject.cpp
    SHGetUserDisplayName.cpp
    SHLimitInputEdit.cpp
    SHSetUnreadMailCountW.cpp
    StrRStr.cpp
    TaskbarFullscreen.cpp
    TaskbarModalOwner.cpp
    TaskbarStaleButtons.cpp
    TaskbarThemeSwitch.cpp
    TrayIconRemove.cpp
    menu.cpp
    menubarkeys.cpp
    menukeys.cpp
    shelltest.cpp)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(shell32_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    resource.rc
    ${CMAKE_CURRENT_BINARY_DIR}/shell32_apitest.def)

set_target_properties(shell32_apitest
    PROPERTIES
    ENABLE_EXPORTS TRUE
    DEFINE_SYMBOL "")

target_link_libraries(shell32_apitest wine uuid ${PSEH_LIB} cpprt atl_classes)
set_module_type(shell32_apitest win32cui)
# amd64 GCC: a try block next to XMM register use (see ros_no_nonvolatile_xmm)
ros_no_nonvolatile_xmm(shell32_apitest)
target_compile_definitions(shell32_apitest PRIVATE UNICODE _UNICODE)
add_importlibs(shell32_apitest user32 gdi32 shell32 shlwapi ole32 oleaut32 advapi32 shlwapi msvcrt kernel32 ntdll userenv)
add_pch(shell32_apitest shelltest.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET shell32_apitest)

# shell32_apitest_sub.exe
add_executable(shell32_apitest_sub shell32_apitest_sub.cpp)
target_link_libraries(shell32_apitest_sub cpprt atl_classes)
set_module_type(shell32_apitest_sub win32gui UNICODE)
add_importlibs(shell32_apitest_sub msvcrt kernel32 user32 shell32 shlwapi ole32 userenv)
add_rostests_file(TARGET shell32_apitest_sub SUBDIR testdata)
add_dependencies(shell32_apitest shell32_apitest_sub)

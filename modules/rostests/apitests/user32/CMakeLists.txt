add_subdirectory(makeimg)
add_subdirectory(mousehook)
add_subdirectory(wevhook)
add_subdirectory(ghook)
add_subdirectory(detwnd)

list(APPEND SOURCE
    ActivateCurrentLayout.c
    AltTabSwitch.c
    AttachThreadInput.c
    AttachPendingInput.c
    AttachedMouseBits.c
    AttachPendingScale.c
    AttachThreadInputGroup.c
    AttachThreadInputQueue.c
    AniEmpty.c
    AniMalformed.c
    AutoRotation.c
    BroadcastHung.c
    ../include/msgtrace.c
    CallbackLifetimes.c
    CallProcAddress.c
    CallProcHandle.c
    CallNextHookCallWnd.c
    DibSectionStaysWithProcess.c
    CallNextHookCbtCreate.c
    CallbackStateMessage.c
    CallbackResult.c
    CallbackNesting.c
    CaretHideCount.c
    CaretOwnDc.c
    CaretShowAtOnce.c
    CaretWinEventContext.c
    LifetimeHeldBlocks.c
    LifetimeStressCrashes.c
    CharFuncs.c
    GetMenuBarInfoObjects.c
    EnableScrollBarArrows.c
    CallbackStateWinEvent.c
    GuiThreadInfoMenu.c
    ClassDCThreadExit.c
    OwnDcClipMove.c
    ClassRegisterContract.c
    ClassSmallIconCopy.c
    ComboDroppedControlRect.c
    EditGetLine.c
    ClientOriginShift.c
    CloseWindow.c
    ComboBoxInfo.c
    ConsoleControl.c
    CopyImage.c
    CallbackStateCallNextUnhooked.c
    CalculatePopupWindowPosition.c
    ChangeDisplaySettings.c
    ChangeDisplaySettingsNoName.c
    ChangeDisplaySettingsPanning.c
    ChangeDisplaySettingsSize.c
    CreateDialog.c
    CreateIconFromResourceEx.c
    CreateWindowEx.c
    CreateWindowAnsiName.c
    CreateWindowAtomNotRegistered.c
    CreateWindowHookEnd.c
    CreateWindowNameLength.c
    DdeDataLifetime.c
    DdeDataWithoutHandle.c
    DdePeekReceiverData.c
    DdePostForeignObject.c
    DdePostLimit.c
    DdePostWindowGone.c
    DeferWindowPos.c
    DestroyCursorIcon.c
    DestroyCurrentCursor.c
    DM_REPOSITION.c
    DpiFunctions.c
    DrawEdge.c
    DrawCaptionNoWindow.c
    DrawFrameControlMarks.c
    DragDetect.c
    DrawIconEx.c
    DrawText.c
    DrawTextClip.c
    DrawTextNoFont.c
    EditChildUserObjects.c
    EditGetLineGuard.c
    EditInk.c
    desktop.c
    DesktopAttachAccess.c
    DesktopHeapNonInteractive.c
    DesktopOtherThreadApis.c
    ClipboardCopyLifetime.c
    ClipboardDibSection.c
    ClipboardFormatListener.c
    ClipboardInteractiveRows.c
    InteractiveDesktopDacl.c
    ClipboardSetData.c
    ClipboardMedBatch.c
    ClipboardMetafileCrossProcess.c
    ClipboardMetafileLifetime.c
    ClipboardMetafileSizeLimit.c
    ClipboardMetafileRefused.c
    ClipboardPoolCharge.c
    ClipboardSynthBitmap.c
    ConsoleClipText.c
    DisplayModeCycle.c
    EmptyClipboard.c
    CbStateShell.c
    NestedShellWindow.c
    EndTask.c
    EnumDisplayDevices.c
    UserMemorySpi.c
    EnumDisplaySettings.c
    EnumDisplaySettingsThreads.c
    ExitWindowsEx.c
    NestedDeferWalk.c
    FlashWindowDestroyRace.c
    FlashWindowShellHook.c
    FrameChangedClient.c
    FrameMetrics.c
    FramelessCaptionDrag.c
    GetClassInfo.c
    GlassMove.c
    GetDCEx.c
    UserMemoryIcon.c
    GetIconInfo.c
    GetKeyState.c
    GetMessageTime.c
    GetPeekMessage.c
    PostMessageLimit.c
    GetSetWindowInt.c
    OwnerDuringDestroy.c
    GetSystemMetrics.c
    UserMemoryMisc.c
    ProbeFollowups.c
    ProbeFollowupsB.c
    GetUpdatedClipboardFormats.c
    GetUpdateRgnDestroy.c
    GetUserObjectInformation.c
    GetWindowPlacement.c
    GuiThreadStart.c
    GW_ENABLEDPOPUP.c
    Handle32.c
    HighStringAddress.c
    HandleQuota.c
    UserHandleTable.c
    HookInputBatch.c
    UserLowsBatch.c
    HookChainUnhookUaf.c
    ForegroundIdleHook.c
    HookFamilies.c
    DebugHookType.c
    HookChainRecords.c
    KernelProcWindowText.c
    GlobalHookModule.c
    HookModuleOtherProcess.c
    HookUnhookByProcedure.c
    GlobalHookCrossChain.c
    GlobalHookCrossProcess.c
    HookDetachDestroy.c
    HiliteMenuItemCommand.c
    HungWindow.c
    WindowDCFrame.c
    WindowMoveSubtree.c
    WindowNestingLimit.c
    WindowPosChanged.c
    WindowRgnCovered.c
    WindowRgnHandles.c
    WindowListOrder.c
    PowerSettingNotification.c
    ScreenSaverSecurePolicy.c
    OwnerZOrderNotice.c
    OwnedWindowThreadExit.c
    NcPaintLayered.c
    SetWindowPosFlags.c
    ClientAreaShift.c
    MinimizeWindowPos.c
    SetParentCrossProcess.c
    SetParentKillOrder.c
    SetParentLoop.c
    DragCursorReference.c
    SetCursorParentDestroys.c
    SetWindowPosLastError.c
    WmCancelModeLastError.c
    KeyStateQueued.c
    KeyWindowGone.c
    LastInputInfo.c
    WmGetDlgCode.c
    WmDdeml.c
    WaitForInputIdleStart.c
    WaitMessageTimer.c
    WmDde.c
    WmMenuDragIme.c
    WmPointerMessages.c
    WmTimeChange.c
    ImeCompositionFont.c
    InitializeLpkHooks.c
    InputDesktopDeleted.c
    InputDesktopRouting.c
    IsDialogMessage.c
    DialogArrowKeys.c
    IsServerSideWindow.c
    IsWindowArranged.c
    JobUIRestrictions.c
    KbdLayout.c
    KbdLayoutReplace.c
    KernelProcNullParam.c
    ForegroundQuantumShare.c
    keybd_event.c
    MouseHookTransport.c
    MoveSizeButtonUp.c
    MouseButtonElsewhere.c
    MouseWheel.c
    WmCharAnsi.c
    KeyboardLLHook.c
    LayoutToggleSingle.c
    WallpaperAccess.c
    WallpaperBitmaps.c
    WallpaperModeChange.c
    LayeredBelow.c
    LayeredColorKey.c
    LayeredCompose.c
    LayeredCovered.c
    KeyMessageLParam.c
    LoadImage.c
    LoadImageGCC.c
    LoadImagePngIcon.c
    LoadImageTwoColors.c
    LookupIconIdFromDirectoryEx.c
    MenuItemCallback.c
    MenuHeld.c
    MenuItemData.c
    MenuPopupCallbackFailure.c
    MenuPopupScroll.c
    ModeChangeDdGlobalFailure.c
    MenuProcessExit.c
    MenuTwoProcesses.c
    MenuTreeDepth.c
    MaximizedMovedHidden.c
    MaximizedRefit.c
    MaximizedRefitBlock.c
    MaximizedRefitNormal.c
    MenuTwoThreads.c
    MenuUI.c
    MessageBoxSize.c
    MessageBufferCopy.c
    MessageLargeBlock.c
    MessageCopyDataQuota.c
    MessageLargeCopyData.c
    MessageLargeHooked.c
    MessageMarshal.c
    MessageMarshalRecords.c
    MessageRecords.c
    MessageRecordsBitness.c
    MessageStateAnalyzer.c
    MinimizedClientArea.c
    MinimizedRestorePlacement.c
    MdiCreateXproc.c
    MessageWakeBoost.c
    MovePendingPaint.c
    MsgWaitForMultipleObjectsEx.c
    NCRButtonDown.c
    NcPaintActive.c
    NcPaintClient.c
    NcPaintMdiChild.c
    NcPaintRgn.c
    NcPaintSized.c
    NextDlgItem.c
    NextForeground.c
    OwnDcDestroy.c
    PaintDesktopSwitch.c
    PaintHiddenShown.c
    ExtractIconAni.c
    IconFileExtract.c
    IconFileSizes.c
    PrivateExtractIcons.c
    ProcessConnectTerminate.c
    ProcessEndState.c
    PngIconRows.c
    RawInput.c
    QueueStatusFlags.c
    RealGetWindowClass.c
    RedirDesktop.c
    RedirMoveResize.c
    RedirIntegrity.c
    RedirLowDraw.c
    RedirResizeKeep.c
    RedirGlassKeep.c
    RedirGlassStrip.c
    RedirHeldDc.c
    RedirPresent.c
    RedirSeeThrough.c
    RedirScroll.c
    RedrawWindow.c
    RedrawWindowRgn.c
    RedrawWindowThreadEnd.c
    RegisterClassEx.c
    RegisterHotKey.c
    RestrictedTokenStart.c
    SaveBits.c
    ScrollBarRedraw.c
    ScrollDesktopWindow.c
    ScrollBarWndExtra.c
    ScrollDC.c
    ScrollDCUnits.c
    ScrollChildrenInRect.c
    ScrollChildWindows.c
    ScrollHugeDistance.c
    ScrollWindowEx.c
    ScrollWindowExThreadEnd.c
    SendMessageCallbackSenderDied.c
    SendMessageCallbackReceiverExit.c
    SendMessageSenderDied.c
    SendMessageTimeout.c
    SendMessageDeadWindow.c
    SendMessageCopyData.c
    SendMessageGetText.c
    SentMessageCopyFailure.c
    SetActiveWindow.c
    SetCoalescableTimer.c
    SetCursorPos.c
    CallbackStateSendInput.c
    SetSystemCursor.c
    SetFocus.c
    SetFocusCallbacks.c
    SetParent.c
    SetProp.c
    SetScrollInfo.c
    SetScrollRange.c
    SetSysColorsWinsta.c
    MaximizedWindowRestore.c
    SetWindowPlacement.c
    SetWindowPosOtherThread.c
    SetWindowPosOwned.c
    SetWindowPosThreadEnd.c
    SetWindowPosDestroyed.c
    SetWindowPosCovered.c
    SetWindowLongNested.c
    BlindDcIsolation.c
    DesktopSwitchStalePicture.c
    GetDCDesktopOverWindow.c
    ScreenDesktopReads.c
    ScreenDesktopSerial.c
    ScreenSurfaceHandle.c
    SetWindowLongVisible.c
    SetWindowRgn.c
    ShellHookDesktops.c
    ShellHookFlood.c
    ShowWindow.c
    SizeNoMaxTrack.c
    ShowWindowFrame.c
    ShownWhileDestroyed.c
    StyleChangingState.c
    SwitchDesktop.c
    SuspendResumeNotification.c
    SwitchToThisWindow.c
    SwitcherNoFocus.c
    TaskButtonEvents.c
    SysCommandHidden.c
    SysTimerDispatch.c
    SystemDpi.c
    SystemMenu.c
    WindowSystemMenu.c
    SystemParametersDesktop.c
    SystemParametersInfo.c
    TaskButtonNotify.c
    TimerLifetime.c
    TimerPublishRace.c
    TimerRate.c
    TrackMouseEvent.c
    CallbackStateWindow.c
    TrackPopupMenuEx.c
    UnicodeToAnsiMessage.c
    UpdateLayeredWindow.c
    UserHandleGrantAccess.c
    UserSrvRegistration.c
    VirtualKey.c
    Win8User.c
    WindowRectValues.c
    Wow64WinArguments.c
    WinEventHook.c
    MouseCrossProcess.c
    MouseHitTestChains.c
    WindowWalkValid.c
    XprocMessages.c
    WinEventInContext.c
    WinEventQueueLimit.c
    WinEventUnhookOtherProcess.c
    WinEventWow64.c
    WindowStationAtomFailure.c
    WindowStationDefaultDacl.c
    WindowStationLeak.c
    WmPrint.c
    WindowOwner.c
    WndProc.c
    WndProcCallbackFailure.c
    PhysicalCoords.c
    DialogDpiBehavior.c
    GetIconInfoEx.c
    CreateAcceleratorTable.c
    DialogProcException.c
    CallbackFault.c
    CreateDesktopEx.c
    DesktopHeapLeak.c
    LayeredPropLeak.c
    UpdateLayeredChild.c
    DesktopChildStart.c
    StartupDesktopAccess.c
    DesktopLabels.c
    IndicatorHookLoad.c
    DesktopViewNoAddressSpace.c
    DesktopHandleNoProcessInfo.c
    DesktopOpenCreateRace.c
    DesktopCloseUserObjects.c
    DesktopWindowSiblings.c
    ShutdownBlockReason.c
    PointerDeviceFunctions.c
    wsprintf.c
    wsprintfShort.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(user32_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    user32_apitest.rc
    user32_apitest_1bpp.rc)

target_link_libraries(user32_apitest wine ${PSEH_LIB})
set_module_type(user32_apitest win32cui)
add_importlibs(user32_apitest advapi32 imm32 gdi32 user32 msvcrt kernel32 ntdll)
add_pch(user32_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_dependencies(user32_apitest user32_wevhook1 user32_wevhook2 user32_wevhooklog user32_wevcaret user32_ghook user32_ghook2 user32_detwnd)
add_rostests_file(TARGET user32_apitest)
add_dependencies(user32_apitest user32_mousehook)

add_executable(user32_apitest_menuui user32_apitest_menuui.c)
set_module_type(user32_apitest_menuui win32gui UNICODE)
add_importlibs(user32_apitest_menuui user32 msvcrt kernel32)
add_rostests_file(TARGET user32_apitest_menuui)
add_dependencies(user32_apitest user32_apitest_menuui)

add_executable(user32_wfii_child user32_wfii_child.c)
set_module_type(user32_wfii_child win32gui UNICODE)
add_importlibs(user32_wfii_child msvcrt kernel32)
add_rostests_file(TARGET user32_wfii_child)
add_dependencies(user32_apitest user32_wfii_child)

add_executable(user32_apitest_connect user32_apitest_connect.c)
set_module_type(user32_apitest_connect win32cui UNICODE)
add_importlibs(user32_apitest_connect msvcrt kernel32)
add_rostests_file(TARGET user32_apitest_connect)
add_dependencies(user32_apitest user32_apitest_connect)

add_executable(user32_apitest_rtku user32_apitest_rtk.c)
target_compile_definitions(user32_apitest_rtku PRIVATE RTK_USER32)
set_module_type(user32_apitest_rtku win32gui UNICODE)
add_importlibs(user32_apitest_rtku user32 msvcrt kernel32)
add_rostests_file(TARGET user32_apitest_rtku)
add_dependencies(user32_apitest user32_apitest_rtku)

add_executable(user32_apitest_rtkk user32_apitest_rtk.c)
set_module_type(user32_apitest_rtkk win32gui UNICODE)
add_importlibs(user32_apitest_rtkk msvcrt kernel32)
add_rostests_file(TARGET user32_apitest_rtkk)
add_dependencies(user32_apitest user32_apitest_rtkk)

add_executable(user32_apitest_dpi user32_apitest_dpi.c)
set_module_type(user32_apitest_dpi win32cui)
add_importlibs(user32_apitest_dpi gdi32 user32 msvcrt kernel32)
add_rostests_file(TARGET user32_apitest_dpi)
add_dependencies(user32_apitest user32_apitest_dpi)

add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/verclasstest1.manifest")
add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/verclasstest2.manifest")

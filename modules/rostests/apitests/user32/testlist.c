
#define STANDALONE
#include <apitest.h>

extern void func_ActivateCurrentLayout(void);
extern void func_AltTabSwitch(void);
extern void func_AttachThreadInput(void);
extern void func_AttachPendingInput(void);
extern void func_AttachedMouseBits(void);
extern void func_AttachPendingScale(void);
extern void func_AttachThreadInputGroup(void);
extern void func_AttachThreadInputQueue(void);
extern void func_AniEmpty(void);
extern void func_AniMalformed(void);
extern void func_AutoRotation(void);
extern void func_BroadcastHung(void);
extern void func_LifetimeActivePrevFreed(void);
extern void func_LifetimeAttachSharedQueue(void);
extern void func_LifetimeBeingActivatedExit(void);
extern void func_LifetimeBroadcastDesktops(void);
extern void func_LifetimeBroadcastListExitLeak(void);
extern void func_LifetimeCallbackExitLeak(void);
extern void func_LifetimeCaptureWinEvent(void);
extern void func_LifetimeCbtActivateRecursion(void);
extern void func_LifetimeEventProcExitThread(void);
extern void func_LifetimeForegroundWinEvent(void);
extern void func_LifetimeCreateNameExitLeak(void);
extern void func_LifetimeDebugHookCopyExitLeak(void);
extern void func_LifetimeDesktopHeldDelete(void);
extern void func_GetMenuBarInfoObjects(void);
extern void func_EnableScrollBarArrows(void);
extern void func_CallbackStateWinEventUnhook(void);
extern void func_GuiThreadInfoMenu(void);
extern void func_LifetimeDesktopKeptByMenus(void);
extern void func_LifetimeDesktopSenderHeld(void);
extern void func_LifetimeFreeExitClass(void);
extern void func_LifetimeHookExitLeak(void);
extern void func_LifetimeHookNamesExitLeak(void);
extern void func_LifetimeImcOtherThreadEnds(void);
extern void func_LifetimeImeWindowGoneInNotify(void);
extern void func_LifetimeInfoCallbacks(void);
extern void func_LifetimeKeyboardLayoutWalk(void);
extern void func_LifetimeLayoutSenderEnds(void);
extern void func_LifetimeMetricsListExitLeak(void);
extern void func_LifetimeOtherDesktopOwner(void);
extern void func_LifetimeOwnerDestroyRace(void);
extern void func_LifetimeOwnerReparentedFreed(void);
extern void func_LifetimeSendSenderEnds(void);
extern void func_LifetimeSenderCopyTerminated(void);
extern void func_LifetimeSentCopyExitLeak(void);
extern void func_LifetimeSetActiveHookAttach(void);
extern void func_LifetimeSetFocusTopDestroy(void);
extern void func_LifetimeWinEventUnhook(void);
extern void func_LifetimeWindowListExitLeak(void);
extern void func_CallProcAddress(void);
extern void func_CallProcHandle(void);
extern void func_CallNextHookCallWnd(void);
extern void func_DibSectionStaysWithProcess(void);
extern void func_CallNextHookCbtCreate(void);
extern void func_CallbackStateDispatchPaint(void);
extern void func_CallbackStateCallWndProcDestroy(void);
extern void func_CallbackResult(void);
extern void func_CallbackNesting(void);
extern void func_CaretHideCount(void);
extern void func_CaretOwnDc(void);
extern void func_CaretShowAtOnce(void);
extern void func_CaretWinEventContext(void);
extern void func_CharFuncs(void);
extern void func_ClassDCThreadExit(void);
extern void func_OwnDcClipMove(void);
extern void func_ClassRegisterContract(void);
extern void func_ClassSmallIconCopy(void);
extern void func_ComboDroppedControlRect(void);
extern void func_EditGetLine(void);
extern void func_ClientOriginShift(void);
extern void func_CloseWindow(void);
extern void func_ComboBoxInfo(void);
extern void func_ConsoleControl(void);
extern void func_CopyImage(void);
extern void func_CallbackStateCallNextUnhooked(void);
extern void func_CalculatePopupWindowPosition(void);
extern void func_ChangeDisplaySettings(void);
extern void func_ChangeDisplaySettingsNoName(void);
extern void func_ChangeDisplaySettingsPanning(void);
extern void func_ChangeDisplaySettingsSize(void);
extern void func_CreateDialog(void);
extern void func_CreateIconFromResourceEx(void);
extern void func_CreateWindowAnsiName(void);
extern void func_CreateWindowEx(void);
extern void func_CreateWindowAtomNotRegistered(void);
extern void func_CreateWindowHookEnd(void);
extern void func_CreateWindowNameLength(void);
extern void func_DdeDataLifetime(void);
extern void func_DdeDataWithoutHandle(void);
extern void func_DdePeekReceiverData(void);
extern void func_DdePostForeignObject(void);
extern void func_DdePostLimit(void);
extern void func_DdePostWindowGone(void);
extern void func_DeferWindowPos(void);
extern void func_DestroyCursorIcon(void);
extern void func_DragCursorReference(void);
extern void func_DragDetect(void);
extern void func_DestroyCurrentCursor(void);
extern void func_DM_REPOSITION(void);
extern void func_DpiFunctions(void);
extern void func_DpiProcess(void);
extern void func_DrawEdge(void);
extern void func_DrawCaptionNoWindow(void);
extern void func_DrawFrameControlMarks(void);
extern void func_DrawIconEx(void);
extern void func_DrawText(void);
extern void func_DrawTextClip(void);
extern void func_DrawTextNoFont(void);
extern void func_EditChildUserObjects(void);
extern void func_EditGetLineGuard(void);
extern void func_EditInk(void);
extern void func_desktop(void);
extern void func_DesktopAttachAccess(void);
extern void func_DesktopHeapNonInteractive(void);
extern void func_DesktopOtherThreadApis(void);
extern void func_ClipboardCopyLifetime(void);
extern void func_ClipboardDibSection(void);
extern void func_ClipboardFormatListener(void);
extern void func_ClipboardInteractiveRows(void);
extern void func_InteractiveDesktopDacl(void);
extern void func_ClipboardSetData(void);
extern void func_ClipboardMedBatch(void);
extern void func_ClipboardMetafileCrossProcess(void);
extern void func_ClipboardMetafileLifetime(void);
extern void func_ClipboardMetafileSizeLimit(void);
extern void func_ClipboardMetafileRefused(void);
extern void func_ClipboardPoolCharge(void);
extern void func_ClipboardSynthBitmap(void);
extern void func_ConsoleClipText(void);
extern void func_DisplayModeCycle(void);
extern void func_EmptyClipboard(void);
extern void func_CbStateShell(void);
extern void func_NestedShellWindow(void);
extern void func_EnumDisplayDevices(void);
extern void func_UserMemorySpi(void);
extern void func_EnumDisplaySettings(void);
extern void func_EnumDisplaySettingsThreads(void);
extern void func_EndTask(void);
extern void func_ExitWindowsEx(void);
extern void func_NestedDeferWalk(void);
extern void func_FlashWindowDestroyRace(void);
extern void func_FlashWindowShellHook(void);
extern void func_FrameChangedClient(void);
extern void func_FrameMetrics(void);
extern void func_FramelessCaptionDrag(void);
extern void func_GetClassInfo(void);
extern void func_GlassMove(void);
extern void func_GetDCEx(void);
extern void func_UserMemoryIcon(void);
extern void func_GetIconInfo(void);
extern void func_GetKeyState(void);
extern void func_GetMessageTime(void);
extern void func_GetPeekMessage(void);
extern void func_PostMessageLimit(void);
extern void func_GetSetWindowInt(void);
extern void func_OwnerDuringDestroy(void);
extern void func_GetSystemMetrics(void);
extern void func_UserMemoryMisc(void);
extern void func_ProbeFollowups(void);
extern void func_ProbeFollowupsB(void);
extern void func_GetUpdatedClipboardFormats(void);
extern void func_GetUpdateRgnDestroy(void);
extern void func_GetUserObjectInformation(void);
extern void func_GetWindowPlacement(void);
extern void func_GuiThreadStart(void);
extern void func_GW_ENABLEDPOPUP(void);
extern void func_Handle32(void);
extern void func_HighStringAddress(void);
extern void func_HandleQuota(void);
extern void func_HandleQuotaChild(void);
extern void func_UserHandleTable(void);
extern void func_HookInputBatch(void);
extern void func_UserLowsBatch(void);
extern void func_HookChainUnhookUaf(void);
extern void func_ForegroundIdleHook(void);
extern void func_HookFamilies(void);
extern void func_DebugHookType(void);
extern void func_HookChainRecords(void);
extern void func_KernelProcWindowText(void);
extern void func_GlobalHookModule(void);
extern void func_HookModuleOtherProcess(void);
extern void func_HookUnhookByProcedure(void);
extern void func_GlobalHookCrossChain(void);
extern void func_GlobalHookCrossProcess(void);
extern void func_HookDetachDestroy(void);
extern void func_HiliteMenuItemCommand(void);
extern void func_HungWindow(void);
extern void func_WindowRectValues(void);
extern void func_WindowDCFrame(void);
extern void func_WindowMoveSubtree(void);
extern void func_WindowNestingLimit(void);
extern void func_WindowPosChanged(void);
extern void func_WindowRgnCovered(void);
extern void func_WindowRgnHandles(void);
extern void func_WindowListOrder(void);
extern void func_PowerSettingNotification(void);
extern void func_ScreenSaverSecurePolicy(void);
extern void func_OwnerZOrderNotice(void);
extern void func_OwnedWindowThreadExit(void);
extern void func_NcPaintLayered(void);
extern void func_SetWindowPosFlags(void);
extern void func_ClientAreaShift(void);
extern void func_MinimizeWindowPos(void);
extern void func_SetParentCrossProcess(void);
extern void func_SetParentKillOrder(void);
extern void func_SetParentLoop(void);
extern void func_SetCursorParentDestroys(void);
extern void func_SetWindowPosLastError(void);
extern void func_WmCancelModeLastError(void);
extern void func_KeyStateQueued(void);
extern void func_KeyWindowGone(void);
extern void func_LastInputInfo(void);
extern void func_WmGetDlgCode(void);
extern void func_WmDdeml(void);
extern void func_WaitForInputIdleStart(void);
extern void func_WaitMessageTimer(void);
extern void func_WmDde(void);
extern void func_WmMenuDragIme(void);
extern void func_WmPointerMessages(void);
extern void func_WmTimeChange(void);
extern void func_ImeCompositionFont(void);
extern void func_InitializeLpkHooks(void);
extern void func_InputDesktopDeleted(void);
extern void func_InputDesktopRouting(void);
extern void func_IsDialogMessage(void);
extern void func_DialogArrowKeys(void);
extern void func_IsServerSideWindow(void);
extern void func_IsWindowArranged(void);
extern void func_JobUIRestrictions(void);
extern void func_KbdLayout(void);
extern void func_KbdLayoutReplace(void);
extern void func_KbdLayoutReplaceCallback(void);
extern void func_KernelProcNullParam(void);
extern void func_keybd_event(void);
extern void func_MouseHookTransport(void);
extern void func_MoveSizeButtonUp(void);
extern void func_MouseButtonElsewhere(void);
extern void func_MouseWheel(void);
extern void func_WmCharAnsi(void);
extern void func_KeyboardLLHook(void);
extern void func_LayoutToggleSingle(void);
extern void func_WallpaperAccess(void);
extern void func_WallpaperBitmaps(void);
extern void func_WallpaperModeChange(void);
extern void func_KeyMessageLParam(void);
extern void func_LoadImage(void);
extern void func_LoadImageGCC(void);
extern void func_LoadImagePngIcon(void);
extern void func_LoadImageTwoColors(void);
extern void func_LookupIconIdFromDirectoryEx(void);
extern void func_MenuItemCallback(void);
extern void func_MenuHeld(void);
extern void func_MenuItemData(void);
extern void func_MenuPopupCallbackFailure(void);
extern void func_MenuPopupScroll(void);
extern void func_ModeChangeDdGlobalFailure(void);
extern void func_MenuProcessExit(void);
extern void func_MenuTreeDepth(void);
extern void func_MenuTwoProcesses(void);
extern void func_MaximizedMovedHidden(void);
extern void func_MaximizedRefit(void);
extern void func_MaximizedRefitBlock(void);
extern void func_MaximizedRefitNormal(void);
extern void func_MenuTwoThreads(void);
extern void func_MenuUI(void);
extern void func_MessageBoxSize(void);
extern void func_MessageBufferCopy(void);
extern void func_MessageBufferCopyHooked(void);
extern void func_MessageLargeBlock(void);
extern void func_MessageCopyDataQuota(void);
extern void func_MessageLargeCopyData(void);
extern void func_MessageLargeHooked(void);
extern void func_MessageMarshal(void);
extern void func_MessageMarshalRecords(void);
extern void func_MessageRecords(void);
extern void func_MessageRecordsBitness(void);
extern void func_MessageStateAnalyzer(void);
extern void func_MinimizedClientArea(void);
extern void func_MinimizedRestorePlacement(void);
extern void func_ForegroundQuantumShare(void);
extern void func_MdiCreateXproc(void);
extern void func_MessageWakeBoost(void);
extern void func_MovePendingPaint(void);
extern void func_MsgWaitForMultipleObjectsEx(void);
extern void func_NCRButtonDown(void);
extern void func_NcPaintActive(void);
extern void func_NcPaintClient(void);
extern void func_NcPaintMdiChild(void);
extern void func_NcPaintRgn(void);
extern void func_NcPaintSized(void);
extern void func_NextDlgItem(void);
extern void func_NextForeground(void);
extern void func_OwnDcDestroy(void);
extern void func_PaintDesktopSwitch(void);
extern void func_PaintHiddenShown(void);
extern void func_PrintWindow(void);
extern void func_ExtractIconAni(void);
extern void func_IconFileExtract(void);
extern void func_IconFileSizes(void);
extern void func_PrivateExtractIcons(void);
extern void func_PngIconRows(void);
extern void func_ProcessConnectTerminate(void);
extern void func_ProcessEndState(void);
extern void func_RawInput(void);
extern void func_QueueStatusFlags(void);
extern void func_RealGetWindowClass(void);
extern void func_RedirDesktop(void);
extern void func_RedirMoveResize(void);
extern void func_RedirIntegrity(void);
extern void func_RedirLowDraw(void);
extern void func_RedirResizeKeep(void);
extern void func_RedirGlassKeep(void);
extern void func_RedirGlassStrip(void);
extern void func_RedirHeldDc(void);
extern void func_RedirPresent(void);
extern void func_RedirSeeThrough(void);
extern void func_RedirScroll(void);
extern void func_RedrawWindow(void);
extern void func_RedrawWindowRgn(void);
extern void func_RedrawWindowThreadEnd(void);
extern void func_RegisterHotKey(void);
extern void func_RegisterClassEx(void);
extern void func_RestrictedTokenStart(void);
extern void func_SaveBits(void);
extern void func_ScrollBarRedraw(void);
extern void func_ScrollDesktopWindow(void);
extern void func_ScrollBarWndExtra(void);
extern void func_ScrollDC(void);
extern void func_ScrollDCUnits(void);
extern void func_ScrollChildrenInRect(void);
extern void func_ScrollChildWindows(void);
extern void func_ScrollHugeDistance(void);
extern void func_ScrollWindowEx(void);
extern void func_ScrollWindowExThreadEnd(void);
extern void func_SendMessageCallbackSenderDied(void);
extern void func_SendMessageCallbackReceiverExit(void);
extern void func_SendMessageSenderDied(void);
extern void func_SendMessageTimeout(void);
extern void func_SendMessageDeadWindow(void);
extern void func_SendMessageCopyData(void);
extern void func_SendMessageGetText(void);
extern void func_SentMessageCopyFailure(void);
extern void func_SetActiveWindow(void);
extern void func_SetCoalescableTimer(void);
extern void func_SetCursorPos(void);
extern void func_CallbackStateSendInput(void);
extern void func_SetSystemCursor(void);
extern void func_SetFocus(void);
extern void func_SetFocusCallbacks(void);
extern void func_SetParent(void);
extern void func_SetProp(void);
extern void func_SetScrollInfo(void);
extern void func_SetScrollRange(void);
extern void func_SetSysColorsWinsta(void);
extern void func_MaximizedWindowRestore(void);
extern void func_SetWindowPlacement(void);
extern void func_SetWindowPosOtherThread(void);
extern void func_SetWindowPosOwned(void);
extern void func_SetWindowPosThreadEnd(void);
extern void func_SetWindowPosDestroyed(void);
extern void func_SetWindowPosCovered(void);
extern void func_SetWindowLongNested(void);
extern void func_BlindDcIsolation(void);
extern void func_DesktopSwitchStalePicture(void);
extern void func_GetDCDesktopOverWindow(void);
extern void func_ScreenDesktopReads(void);
extern void func_ScreenDesktopSerial(void);
extern void func_ScreenSurfaceHandle(void);
extern void func_SetWindowLongVisible(void);
extern void func_SetWindowRgn(void);
extern void func_ShellHookDesktops(void);
extern void func_ShellHookFlood(void);
extern void func_ShowWindow(void);
extern void func_SizeNoMaxTrack(void);
extern void func_ShowWindowFrame(void);
extern void func_ShownWhileDestroyed(void);
extern void func_StyleChangingState(void);
extern void func_SwitchDesktop(void);
extern void func_SuspendResumeNotification(void);
extern void func_SwitchToThisWindow(void);
extern void func_SwitcherNoFocus(void);
extern void func_TaskButtonEvents(void);
extern void func_SysCommandHidden(void);
extern void func_SysTimerDispatch(void);
extern void func_SystemParametersInfo(void);
extern void func_SystemDpi(void);
extern void func_SystemMenu(void);
extern void func_WindowSystemMenu(void);
extern void func_WindowSystemMenuCallback(void);
extern void func_SystemParametersDesktop(void);
extern void func_TimerLifetime(void);
extern void func_TimerPublishRace(void);
extern void func_TimerRate(void);
extern void func_TaskButtonNotify(void);
extern void func_TrackMouseEvent(void);
extern void func_CallbackStateDestroyMessageSelfDestroy(void);
extern void func_TrackPopupMenuEx(void);
extern void func_UnicodeToAnsiMessage(void);
extern void func_LayeredBelow(void);
extern void func_LayeredColorKey(void);
extern void func_LayeredCompose(void);
extern void func_LayeredCovered(void);
extern void func_UpdateLayeredWindow(void);
extern void func_UserHandleGrantAccess(void);
extern void func_UserSrvRegistration(void);
extern void func_VirtualKey(void);
extern void func_Wow64WinArguments(void);
extern void func_WinEventHook(void);
extern void func_WinEventInContext(void);
extern void func_WinEventQueueLimit(void);
extern void func_WinEventUnhookOtherProcess(void);
extern void func_WinEventWow64(void);
extern void func_MouseCrossProcess(void);
extern void func_MouseHitTestChains(void);
extern void func_WindowWalkValid(void);
extern void func_XprocMessages(void);
extern void func_WindowStationAtomFailure(void);
extern void func_WindowStationDefaultDacl(void);
extern void func_WindowStationLeak(void);
extern void func_WmPrint(void);
extern void func_WndProc(void);
extern void func_WndProcCallbackFailure(void);
extern void func_Win8User(void);
extern void func_PhysicalCoords(void);
extern void func_DialogDpiBehavior(void);
extern void func_GetIconInfoEx(void);
extern void func_CreateAcceleratorTable(void);
extern void func_DialogProcException(void);
extern void func_CallbackFault(void);
extern void func_CreateDesktopEx(void);
extern void func_DesktopHeapLeak(void);
extern void func_LayeredPropLeak(void);
extern void func_UpdateLayeredChild(void);
extern void func_DesktopChildStart(void);
extern void func_StartupDesktopAccess(void);
extern void func_DesktopLabels(void);
extern void func_IndicatorHookLoad(void);
extern void func_DesktopViewNoAddressSpace(void);
extern void func_DesktopHandleNoProcessInfo(void);
extern void func_DesktopOpenCreateRace(void);
extern void func_DesktopCloseUserObjects(void);
extern void func_DesktopWindowSiblings(void);
extern void func_ShutdownBlockReason(void);
extern void func_PointerDeviceFunctions(void);
extern void func_WindowOwner(void);
extern void func_wsprintfApi(void);
extern void func_wsprintfShort(void);

const struct test winetest_testlist[] =
{
    { "ActivateCurrentLayout", func_ActivateCurrentLayout },
    { "AltTabSwitch", func_AltTabSwitch },
    { "AttachThreadInput", func_AttachThreadInput },
    { "AttachPendingInput", func_AttachPendingInput },
    { "AttachedMouseBits", func_AttachedMouseBits },
    { "AttachPendingScale", func_AttachPendingScale },
    { "AttachThreadInputGroup", func_AttachThreadInputGroup },
    { "AttachThreadInputQueue", func_AttachThreadInputQueue },
    { "AutoRotation", func_AutoRotation },
    { "BroadcastHung", func_BroadcastHung },
    { "AniEmpty", func_AniEmpty },
    { "AniMalformed", func_AniMalformed },
    { "LifetimeActivePrevFreed", func_LifetimeActivePrevFreed },
    { "LifetimeAttachSharedQueue", func_LifetimeAttachSharedQueue },
    { "LifetimeBeingActivatedExit", func_LifetimeBeingActivatedExit },
    { "LifetimeBroadcastDesktops", func_LifetimeBroadcastDesktops },
    { "LifetimeBroadcastListExitLeak", func_LifetimeBroadcastListExitLeak },
    { "LifetimeCallbackExitLeak", func_LifetimeCallbackExitLeak },
    { "LifetimeCaptureWinEvent", func_LifetimeCaptureWinEvent },
    { "LifetimeCbtActivateRecursion", func_LifetimeCbtActivateRecursion },
    { "LifetimeEventProcExitThread", func_LifetimeEventProcExitThread },
    { "LifetimeForegroundWinEvent", func_LifetimeForegroundWinEvent },
    { "LifetimeCreateNameExitLeak", func_LifetimeCreateNameExitLeak },
    { "LifetimeDebugHookCopyExitLeak", func_LifetimeDebugHookCopyExitLeak },
    { "LifetimeDesktopHeldDelete", func_LifetimeDesktopHeldDelete },
    { "GetMenuBarInfoObjects", func_GetMenuBarInfoObjects },
    { "EnableScrollBarArrows", func_EnableScrollBarArrows },
    { "CallbackStateWinEventUnhook", func_CallbackStateWinEventUnhook },
    { "GuiThreadInfoMenu", func_GuiThreadInfoMenu },
    { "LifetimeDesktopKeptByMenus", func_LifetimeDesktopKeptByMenus },
    { "LifetimeDesktopSenderHeld", func_LifetimeDesktopSenderHeld },
    { "LifetimeFreeExitClass", func_LifetimeFreeExitClass },
    { "LifetimeHookExitLeak", func_LifetimeHookExitLeak },
    { "LifetimeHookNamesExitLeak", func_LifetimeHookNamesExitLeak },
    { "LifetimeImcOtherThreadEnds", func_LifetimeImcOtherThreadEnds },
    { "LifetimeImeWindowGoneInNotify", func_LifetimeImeWindowGoneInNotify },
    { "LifetimeInfoCallbacks", func_LifetimeInfoCallbacks },
    { "LifetimeKeyboardLayoutWalk", func_LifetimeKeyboardLayoutWalk },
    { "LifetimeLayoutSenderEnds", func_LifetimeLayoutSenderEnds },
    { "LifetimeMetricsListExitLeak", func_LifetimeMetricsListExitLeak },
    { "LifetimeOtherDesktopOwner", func_LifetimeOtherDesktopOwner },
    { "LifetimeOwnerDestroyRace", func_LifetimeOwnerDestroyRace },
    { "LifetimeOwnerReparentedFreed", func_LifetimeOwnerReparentedFreed },
    { "LifetimeSendSenderEnds", func_LifetimeSendSenderEnds },
    { "LifetimeSenderCopyTerminated", func_LifetimeSenderCopyTerminated },
    { "LifetimeSentCopyExitLeak", func_LifetimeSentCopyExitLeak },
    { "LifetimeSetActiveHookAttach", func_LifetimeSetActiveHookAttach },
    { "LifetimeSetFocusTopDestroy", func_LifetimeSetFocusTopDestroy },
    { "LifetimeWinEventUnhook", func_LifetimeWinEventUnhook },
    { "LifetimeWindowListExitLeak", func_LifetimeWindowListExitLeak },
    { "CallProcAddress", func_CallProcAddress },
    { "CallProcHandle", func_CallProcHandle },
    { "CallNextHookCallWnd", func_CallNextHookCallWnd },
    { "DibSectionStaysWithProcess", func_DibSectionStaysWithProcess },
    { "CallNextHookCbtCreate", func_CallNextHookCbtCreate },
    { "CallbackStateDispatchPaint", func_CallbackStateDispatchPaint },
    { "CallbackStateCallWndProcDestroy", func_CallbackStateCallWndProcDestroy },
    { "CallbackResult", func_CallbackResult },
    { "CallbackNesting", func_CallbackNesting },
    { "CaretHideCount", func_CaretHideCount },
    { "CaretOwnDc", func_CaretOwnDc },
    { "CaretShowAtOnce", func_CaretShowAtOnce },
    { "CaretWinEventContext", func_CaretWinEventContext },
    { "CharFuncs", func_CharFuncs },
    { "ClassDCThreadExit", func_ClassDCThreadExit },
    { "OwnDcClipMove", func_OwnDcClipMove },
    { "ClassRegisterContract", func_ClassRegisterContract },
    { "ClassSmallIconCopy", func_ClassSmallIconCopy },
    { "ComboDroppedControlRect", func_ComboDroppedControlRect },
    { "EditGetLine", func_EditGetLine },
    { "ClientOriginShift", func_ClientOriginShift },
    { "CloseWindow", func_CloseWindow },
    { "ComboBoxInfo", func_ComboBoxInfo },
    { "ConsoleControl", func_ConsoleControl },
    { "CopyImage", func_CopyImage },
    { "CallbackStateCallNextUnhooked", func_CallbackStateCallNextUnhooked },
    { "CalculatePopupWindowPosition", func_CalculatePopupWindowPosition },
    { "ChangeDisplaySettings", func_ChangeDisplaySettings },
    { "ChangeDisplaySettingsNoName", func_ChangeDisplaySettingsNoName },
    { "ChangeDisplaySettingsPanning", func_ChangeDisplaySettingsPanning },
    { "ChangeDisplaySettingsSize", func_ChangeDisplaySettingsSize },
    { "CreateDialog", func_CreateDialog },
    { "CreateIconFromResourceEx", func_CreateIconFromResourceEx },
    { "CreateWindowAnsiName", func_CreateWindowAnsiName },
    { "CreateWindowEx", func_CreateWindowEx },
    { "CreateWindowAtomNotRegistered", func_CreateWindowAtomNotRegistered },
    { "CreateWindowHookEnd", func_CreateWindowHookEnd },
    { "CreateWindowNameLength", func_CreateWindowNameLength },
    { "DdeDataLifetime", func_DdeDataLifetime },
    { "DdeDataWithoutHandle", func_DdeDataWithoutHandle },
    { "DdePeekReceiverData", func_DdePeekReceiverData },
    { "DdePostForeignObject", func_DdePostForeignObject },
    { "DdePostLimit", func_DdePostLimit },
    { "DdePostWindowGone", func_DdePostWindowGone },
    { "DeferWindowPos", func_DeferWindowPos },
    { "DestroyCursorIcon", func_DestroyCursorIcon },
    { "DragCursorReference", func_DragCursorReference },
    { "DragDetect", func_DragDetect },
    { "DestroyCurrentCursor", func_DestroyCurrentCursor },
    { "DM_REPOSITION", func_DM_REPOSITION },
    { "DpiFunctions", func_DpiFunctions },
    { "DpiProcess", func_DpiProcess },
    { "DrawEdge", func_DrawEdge },
    { "DrawCaptionNoWindow", func_DrawCaptionNoWindow },
    { "DrawFrameControlMarks", func_DrawFrameControlMarks },
    { "DrawIconEx", func_DrawIconEx },
    { "DrawText", func_DrawText },
    { "DrawTextClip", func_DrawTextClip },
    { "DrawTextNoFont", func_DrawTextNoFont },
    { "EditChildUserObjects", func_EditChildUserObjects },
    { "EditGetLineGuard", func_EditGetLineGuard },
    { "EditInk", func_EditInk },
    { "desktop", func_desktop },
    { "DesktopAttachAccess", func_DesktopAttachAccess },
    { "DesktopHeapNonInteractive", func_DesktopHeapNonInteractive },
    { "DesktopOtherThreadApis", func_DesktopOtherThreadApis },
    { "ClipboardFormatListener", func_ClipboardFormatListener },
    { "ClipboardCopyLifetime", func_ClipboardCopyLifetime },
    { "ClipboardDibSection", func_ClipboardDibSection },
    { "ClipboardInteractiveRows", func_ClipboardInteractiveRows },
    { "InteractiveDesktopDacl", func_InteractiveDesktopDacl },
    { "ClipboardSetData", func_ClipboardSetData },
    { "ClipboardMedBatch", func_ClipboardMedBatch },
    { "ClipboardMetafileCrossProcess", func_ClipboardMetafileCrossProcess },
    { "ClipboardMetafileLifetime", func_ClipboardMetafileLifetime },
    { "ClipboardMetafileSizeLimit", func_ClipboardMetafileSizeLimit },
    { "ClipboardMetafileRefused", func_ClipboardMetafileRefused },
    { "ClipboardPoolCharge", func_ClipboardPoolCharge },
    { "ClipboardSynthBitmap", func_ClipboardSynthBitmap },
    { "ConsoleClipText", func_ConsoleClipText },
    { "DisplayModeCycle", func_DisplayModeCycle },
    { "EmptyClipboard", func_EmptyClipboard },
    { "CbStateShell", func_CbStateShell },
    { "NestedShellWindow", func_NestedShellWindow },
    { "EnumDisplayDevices", func_EnumDisplayDevices },
    { "UserMemorySpi", func_UserMemorySpi },
    { "EnumDisplaySettings", func_EnumDisplaySettings },
    { "EnumDisplaySettingsThreads", func_EnumDisplaySettingsThreads },
    { "EndTask", func_EndTask },
    { "ExitWindowsEx", func_ExitWindowsEx },
    { "NestedDeferWalk", func_NestedDeferWalk },
    { "FlashWindowDestroyRace", func_FlashWindowDestroyRace },
    { "FlashWindowShellHook", func_FlashWindowShellHook },
    { "FrameChangedClient", func_FrameChangedClient },
    { "FrameMetrics", func_FrameMetrics },
    { "FramelessCaptionDrag", func_FramelessCaptionDrag },
    { "GetClassInfo", func_GetClassInfo },
    { "GlassMove", func_GlassMove },
    { "GetDCEx", func_GetDCEx },
    { "UserMemoryIcon", func_UserMemoryIcon },
    { "GetIconInfo", func_GetIconInfo },
    { "GetKeyState", func_GetKeyState },
    { "GetMessageTime", func_GetMessageTime },
    { "GetPeekMessage", func_GetPeekMessage },
    { "PostMessageLimit", func_PostMessageLimit },
    { "GetSetWindowInt", func_GetSetWindowInt },
    { "OwnerDuringDestroy", func_OwnerDuringDestroy },
    { "GetSystemMetrics", func_GetSystemMetrics },
    { "UserMemoryMisc", func_UserMemoryMisc },
    { "ProbeFollowups", func_ProbeFollowups },
    { "ProbeFollowupsB", func_ProbeFollowupsB },
    { "GetUpdatedClipboardFormats", func_GetUpdatedClipboardFormats },
    { "GetUpdateRgnDestroy", func_GetUpdateRgnDestroy },
    { "GetUserObjectInformation", func_GetUserObjectInformation },
    { "GetWindowPlacement", func_GetWindowPlacement },
    { "GuiThreadStart", func_GuiThreadStart },
    { "GW_ENABLEDPOPUP", func_GW_ENABLEDPOPUP },
    { "Handle32", func_Handle32 },
    { "HighStringAddress", func_HighStringAddress },
    { "HandleQuota", func_HandleQuota },
    { "HandleQuotaChild", func_HandleQuotaChild },
    { "UserHandleTable", func_UserHandleTable },
    { "HookInputBatch", func_HookInputBatch },
    { "UserLowsBatch", func_UserLowsBatch },
    { "HookChainUnhookUaf", func_HookChainUnhookUaf },
    { "ForegroundIdleHook", func_ForegroundIdleHook },
    { "HookFamilies", func_HookFamilies },
    { "DebugHookType", func_DebugHookType },
    { "HookChainRecords", func_HookChainRecords },
    { "KernelProcWindowText", func_KernelProcWindowText },
    { "GlobalHookModule", func_GlobalHookModule },
    { "HookModuleOtherProcess", func_HookModuleOtherProcess },
    { "HookUnhookByProcedure", func_HookUnhookByProcedure },
    { "GlobalHookCrossChain", func_GlobalHookCrossChain },
    { "GlobalHookCrossProcess", func_GlobalHookCrossProcess },
    { "HookDetachDestroy", func_HookDetachDestroy },
    { "HiliteMenuItemCommand", func_HiliteMenuItemCommand },
    { "HungWindow", func_HungWindow },
    { "WindowRectValues", func_WindowRectValues },
    { "WindowDCFrame", func_WindowDCFrame },
    { "WindowMoveSubtree", func_WindowMoveSubtree },
    { "WindowNestingLimit", func_WindowNestingLimit },
    { "WindowPosChanged", func_WindowPosChanged },
    { "WindowRgnCovered", func_WindowRgnCovered },
    { "WindowRgnHandles", func_WindowRgnHandles },
    { "WindowListOrder", func_WindowListOrder },
    { "PowerSettingNotification", func_PowerSettingNotification },
    { "ScreenSaverSecurePolicy", func_ScreenSaverSecurePolicy },
    { "OwnerZOrderNotice", func_OwnerZOrderNotice },
    { "OwnedWindowThreadExit", func_OwnedWindowThreadExit },
    { "NcPaintLayered", func_NcPaintLayered },
    { "SetWindowPosFlags", func_SetWindowPosFlags },
    { "ClientAreaShift", func_ClientAreaShift },
    { "MinimizeWindowPos", func_MinimizeWindowPos },
    { "SetParentCrossProcess", func_SetParentCrossProcess },
    { "SetParentKillOrder", func_SetParentKillOrder },
    { "SetParentLoop", func_SetParentLoop },
    { "SetCursorParentDestroys", func_SetCursorParentDestroys },
    { "SetWindowPosLastError", func_SetWindowPosLastError },
    { "KeyStateQueued", func_KeyStateQueued },
    { "KeyWindowGone", func_KeyWindowGone },
    { "LastInputInfo", func_LastInputInfo },
    { "WmCancelModeLastError", func_WmCancelModeLastError },
    { "WmGetDlgCode", func_WmGetDlgCode },
    { "WmDdeml", func_WmDdeml },
    { "WaitForInputIdleStart", func_WaitForInputIdleStart },
    { "WaitMessageTimer", func_WaitMessageTimer },
    { "WmDde", func_WmDde },
    { "WmMenuDragIme", func_WmMenuDragIme },
    { "WmPointerMessages", func_WmPointerMessages },
    { "WmTimeChange", func_WmTimeChange },
    { "ImeCompositionFont", func_ImeCompositionFont },
    { "InitializeLpkHooks", func_InitializeLpkHooks },
    { "InputDesktopDeleted", func_InputDesktopDeleted },
    { "InputDesktopRouting", func_InputDesktopRouting },
    { "IsDialogMessage", func_IsDialogMessage },
    { "DialogArrowKeys", func_DialogArrowKeys },
    { "IsServerSideWindow", func_IsServerSideWindow },
    { "IsWindowArranged", func_IsWindowArranged },
    { "JobUIRestrictions", func_JobUIRestrictions },
    { "KbdLayout", func_KbdLayout },
    { "KbdLayoutReplace", func_KbdLayoutReplace },
    { "KbdLayoutReplaceCallback", func_KbdLayoutReplaceCallback },
    { "KernelProcNullParam", func_KernelProcNullParam },
    { "keybd_event", func_keybd_event },
    { "MouseHookTransport", func_MouseHookTransport },
    { "MoveSizeButtonUp", func_MoveSizeButtonUp },
    { "MouseButtonElsewhere", func_MouseButtonElsewhere },
    { "MouseWheel", func_MouseWheel },
    { "WmCharAnsi", func_WmCharAnsi },
    { "KeyboardLLHook", func_KeyboardLLHook },
    { "LayoutToggleSingle", func_LayoutToggleSingle },
    { "KeyMessageLParam", func_KeyMessageLParam },
    { "LoadImage", func_LoadImage },
    { "LoadImageGCC", func_LoadImageGCC },
    { "WallpaperAccess", func_WallpaperAccess },
    { "WallpaperBitmaps", func_WallpaperBitmaps },
    { "WallpaperModeChange", func_WallpaperModeChange },
    { "LoadImagePngIcon", func_LoadImagePngIcon },
    { "LoadImageTwoColors", func_LoadImageTwoColors },
    { "LookupIconIdFromDirectoryEx", func_LookupIconIdFromDirectoryEx },
    { "MenuItemCallback", func_MenuItemCallback },
    { "MenuHeld", func_MenuHeld },
    { "MenuItemData", func_MenuItemData },
    { "MenuPopupCallbackFailure", func_MenuPopupCallbackFailure },
    { "MenuPopupScroll", func_MenuPopupScroll },
    { "ModeChangeDdGlobalFailure", func_ModeChangeDdGlobalFailure },
    { "MenuProcessExit", func_MenuProcessExit },
    { "MenuTreeDepth", func_MenuTreeDepth },
    { "MenuTwoProcesses", func_MenuTwoProcesses },
    { "MaximizedMovedHidden", func_MaximizedMovedHidden },
    { "MaximizedRefit", func_MaximizedRefit },
    { "MaximizedRefitBlock", func_MaximizedRefitBlock },
    { "MaximizedRefitNormal", func_MaximizedRefitNormal },
    { "MenuTwoThreads", func_MenuTwoThreads },
    { "MenuUI", func_MenuUI },
    { "MessageBoxSize", func_MessageBoxSize },
    { "MessageBufferCopy", func_MessageBufferCopy },
    { "MessageBufferCopyHooked", func_MessageBufferCopyHooked },
    { "MessageLargeBlock", func_MessageLargeBlock },
    { "MessageCopyDataQuota", func_MessageCopyDataQuota },
    { "MessageLargeCopyData", func_MessageLargeCopyData },
    { "MessageLargeHooked", func_MessageLargeHooked },
    { "MessageMarshal", func_MessageMarshal },
    { "MessageMarshalRecords", func_MessageMarshalRecords },
    { "MessageRecords", func_MessageRecords },
    { "MessageRecordsBitness", func_MessageRecordsBitness },
    { "MessageStateAnalyzer", func_MessageStateAnalyzer },
    { "MinimizedClientArea", func_MinimizedClientArea },
    { "MinimizedRestorePlacement", func_MinimizedRestorePlacement },
    { "ForegroundQuantumShare", func_ForegroundQuantumShare },
    { "MdiCreateXproc", func_MdiCreateXproc },
    { "MessageWakeBoost", func_MessageWakeBoost },
    { "MovePendingPaint", func_MovePendingPaint },
    { "MsgWaitForMultipleObjectsEx", func_MsgWaitForMultipleObjectsEx },
    { "NCRButtonDown", func_NCRButtonDown },
    { "NcPaintActive", func_NcPaintActive },
    { "NcPaintClient", func_NcPaintClient },
    { "NcPaintMdiChild", func_NcPaintMdiChild },
    { "NcPaintRgn", func_NcPaintRgn },
    { "NcPaintSized", func_NcPaintSized },
    { "NextDlgItem", func_NextDlgItem },
    { "NextForeground", func_NextForeground },
    { "OwnDcDestroy", func_OwnDcDestroy },
    { "PaintDesktopSwitch", func_PaintDesktopSwitch },
    { "PaintHiddenShown", func_PaintHiddenShown },
    { "PrintWindow", func_PrintWindow },
    { "ExtractIconAni", func_ExtractIconAni },
    { "IconFileExtract", func_IconFileExtract },
    { "IconFileSizes", func_IconFileSizes },
    { "PrivateExtractIcons", func_PrivateExtractIcons },
    { "ProcessConnectTerminate", func_ProcessConnectTerminate },
    { "ProcessEndState", func_ProcessEndState },
    { "RawInput", func_RawInput },
    { "PngIconRows", func_PngIconRows },
    { "QueueStatusFlags", func_QueueStatusFlags },
    { "RealGetWindowClass", func_RealGetWindowClass },
    { "RedirDesktop", func_RedirDesktop },
    { "RedirMoveResize", func_RedirMoveResize },
    { "RedirIntegrity", func_RedirIntegrity },
    { "RedirLowDraw", func_RedirLowDraw },
    { "RedirResizeKeep", func_RedirResizeKeep },
    { "RedirGlassKeep", func_RedirGlassKeep },
    { "RedirGlassStrip", func_RedirGlassStrip },
    { "RedirHeldDc", func_RedirHeldDc },
    { "RedirPresent", func_RedirPresent },
    { "RedirSeeThrough", func_RedirSeeThrough },
    { "RedirScroll", func_RedirScroll },
    { "RedrawWindow", func_RedrawWindow },
    { "RedrawWindowRgn", func_RedrawWindowRgn },
    { "RedrawWindowThreadEnd", func_RedrawWindowThreadEnd },
    { "RegisterHotKey", func_RegisterHotKey },
    { "RegisterClassEx", func_RegisterClassEx },
    { "RestrictedTokenStart", func_RestrictedTokenStart },
    { "SaveBits", func_SaveBits },
    { "ScrollBarRedraw", func_ScrollBarRedraw },
    { "ScrollDesktopWindow", func_ScrollDesktopWindow },
    { "ScrollBarWndExtra", func_ScrollBarWndExtra },
    { "ScrollDC", func_ScrollDC },
    { "ScrollDCUnits", func_ScrollDCUnits },
    { "ScrollChildrenInRect", func_ScrollChildrenInRect },
    { "ScrollChildWindows", func_ScrollChildWindows },
    { "ScrollHugeDistance", func_ScrollHugeDistance },
    { "ScrollWindowEx", func_ScrollWindowEx },
    { "ScrollWindowExThreadEnd", func_ScrollWindowExThreadEnd },
    { "SendMessageCallbackSenderDied", func_SendMessageCallbackSenderDied },
    { "SendMessageCallbackReceiverExit", func_SendMessageCallbackReceiverExit },
    { "SendMessageSenderDied", func_SendMessageSenderDied },
    { "SendMessageTimeout", func_SendMessageTimeout },
    { "SendMessageDeadWindow", func_SendMessageDeadWindow },
    { "SendMessageCopyData", func_SendMessageCopyData },
    { "SendMessageGetText", func_SendMessageGetText },
    { "SentMessageCopyFailure", func_SentMessageCopyFailure },
    { "SetActiveWindow", func_SetActiveWindow },
    { "SetCoalescableTimer", func_SetCoalescableTimer },
    { "SetCursorPos", func_SetCursorPos },
    { "CallbackStateSendInput", func_CallbackStateSendInput },
    { "SetSystemCursor", func_SetSystemCursor },
    { "SetFocus", func_SetFocus },
    { "SetFocusCallbacks", func_SetFocusCallbacks },
    { "SetParent", func_SetParent },
    { "SetProp", func_SetProp },
    { "SetScrollInfo", func_SetScrollInfo },
    { "SetScrollRange", func_SetScrollRange },
    { "SetSysColorsWinsta", func_SetSysColorsWinsta },
    { "MaximizedWindowRestore", func_MaximizedWindowRestore },
    { "SetWindowPlacement", func_SetWindowPlacement },
    { "SetWindowPosOtherThread", func_SetWindowPosOtherThread },
    { "SetWindowPosOwned", func_SetWindowPosOwned },
    { "SetWindowPosThreadEnd", func_SetWindowPosThreadEnd },
    { "SetWindowPosDestroyed", func_SetWindowPosDestroyed },
    { "SetWindowPosCovered", func_SetWindowPosCovered },
    { "SetWindowLongNested", func_SetWindowLongNested },
    { "BlindDcIsolation", func_BlindDcIsolation },
    { "DesktopSwitchStalePicture", func_DesktopSwitchStalePicture },
    { "GetDCDesktopOverWindow", func_GetDCDesktopOverWindow },
    { "ScreenDesktopReads", func_ScreenDesktopReads },
    { "ScreenDesktopSerial", func_ScreenDesktopSerial },
    { "ScreenSurfaceHandle", func_ScreenSurfaceHandle },
    { "SetWindowLongVisible", func_SetWindowLongVisible },
    { "SetWindowRgn", func_SetWindowRgn },
    { "ShellHookDesktops", func_ShellHookDesktops },
    { "ShellHookFlood", func_ShellHookFlood },
    { "ShowWindow", func_ShowWindow },
    { "SizeNoMaxTrack", func_SizeNoMaxTrack },
    { "ShowWindowFrame", func_ShowWindowFrame },
    { "ShownWhileDestroyed", func_ShownWhileDestroyed },
    { "StyleChangingState", func_StyleChangingState },
    { "SwitchDesktop", func_SwitchDesktop },
    { "SuspendResumeNotification", func_SuspendResumeNotification },
    { "SwitchToThisWindow", func_SwitchToThisWindow },
    { "SwitcherNoFocus", func_SwitcherNoFocus },
    { "TaskButtonEvents", func_TaskButtonEvents },
    { "SysCommandHidden", func_SysCommandHidden },
    { "SysTimerDispatch", func_SysTimerDispatch },
    { "SystemDpi", func_SystemDpi },
    { "SystemMenu", func_SystemMenu },
    { "WindowSystemMenu", func_WindowSystemMenu },
    { "WindowSystemMenuCallback", func_WindowSystemMenuCallback },
    { "SystemParametersDesktop", func_SystemParametersDesktop },
    { "SystemParametersInfo", func_SystemParametersInfo },
    { "TimerLifetime", func_TimerLifetime },
    { "TimerPublishRace", func_TimerPublishRace },
    { "TimerRate", func_TimerRate },
    { "TaskButtonNotify", func_TaskButtonNotify },
    { "TrackMouseEvent", func_TrackMouseEvent },
    { "CallbackStateDestroyMessageSelfDestroy", func_CallbackStateDestroyMessageSelfDestroy },
    { "TrackPopupMenuEx", func_TrackPopupMenuEx },
    { "UnicodeToAnsiMessage", func_UnicodeToAnsiMessage },
    { "LayeredBelow", func_LayeredBelow },
    { "LayeredColorKey", func_LayeredColorKey },
    { "LayeredCompose", func_LayeredCompose },
    { "LayeredCovered", func_LayeredCovered },
    { "UpdateLayeredWindow", func_UpdateLayeredWindow },
    { "UserHandleGrantAccess", func_UserHandleGrantAccess },
    { "UserSrvRegistration", func_UserSrvRegistration },
    { "VirtualKey", func_VirtualKey },
    { "Win8User", func_Win8User },
    { "PhysicalCoords", func_PhysicalCoords },
    { "DialogDpiBehavior", func_DialogDpiBehavior },
    { "GetIconInfoEx", func_GetIconInfoEx },
    { "CreateAcceleratorTable", func_CreateAcceleratorTable },
    { "DialogProcException", func_DialogProcException },
    { "CallbackFault", func_CallbackFault },
    { "CreateDesktopEx", func_CreateDesktopEx },
    { "DesktopHeapLeak", func_DesktopHeapLeak },
    { "LayeredPropLeak", func_LayeredPropLeak },
    { "UpdateLayeredChild", func_UpdateLayeredChild },
    { "DesktopChildStart", func_DesktopChildStart },
    { "StartupDesktopAccess", func_StartupDesktopAccess },
    { "DesktopLabels", func_DesktopLabels },
    { "IndicatorHookLoad", func_IndicatorHookLoad },
    { "DesktopViewNoAddressSpace", func_DesktopViewNoAddressSpace },
    { "DesktopHandleNoProcessInfo", func_DesktopHandleNoProcessInfo },
    { "DesktopOpenCreateRace", func_DesktopOpenCreateRace },
    { "DesktopCloseUserObjects", func_DesktopCloseUserObjects },
    { "DesktopWindowSiblings", func_DesktopWindowSiblings },
    { "ShutdownBlockReason", func_ShutdownBlockReason },
    { "PointerDeviceFunctions", func_PointerDeviceFunctions },
    { "Wow64WinArguments", func_Wow64WinArguments },
    { "WinEventHook", func_WinEventHook },
    { "WinEventInContext", func_WinEventInContext },
    { "WinEventQueueLimit", func_WinEventQueueLimit },
    { "WinEventUnhookOtherProcess", func_WinEventUnhookOtherProcess },
    { "WinEventWow64", func_WinEventWow64 },
    { "MouseCrossProcess", func_MouseCrossProcess },
    { "MouseHitTestChains", func_MouseHitTestChains },
    { "WindowWalkValid", func_WindowWalkValid },
    { "XprocMessages", func_XprocMessages },
    { "WindowStationAtomFailure", func_WindowStationAtomFailure },
    { "WindowStationDefaultDacl", func_WindowStationDefaultDacl },
    { "WindowStationLeak", func_WindowStationLeak },
    { "WmPrint", func_WmPrint },
    { "WndProc", func_WndProc },
    { "WndProcCallbackFailure", func_WndProcCallbackFailure },
    { "WindowOwner", func_WindowOwner },
    { "wsprintfApi", func_wsprintfApi },
    { "wsprintfShort", func_wsprintfShort },
    { 0, 0 }
};



add_subdirectory(dllinitdep)
add_subdirectory(loadsearch)
add_subdirectory(redirptest)
add_subdirectory(tlsdyn)

add_message_headers(ANSI FormatMessage.mc)

list(APPEND SOURCE
    AlertableWaitOrder.c
    GetFileInformationByHandleEx.c
    LoadLibrarySearchOrder.c
    VirtualAlloc2.c
    VirtualAllocLarge.c
    WriteWatch.c
    WriteWatchChunks.c
    ProtectViewDirtyFlush.c
    ProtectViewRange.c
    ProtectViewNoChange.c
    ProtectViewRegions.c
    ProtectViewShapes.c
    ViewGuardTiling.c
    ViewGuardTilingInterior.c
    MapViewOfFileBase.c
    MapViewCopyExecute.c
    Placeholder.c
    PageTargetsFlag.c
    Wow64ReviewThreads.c
    Wow64RemoteThread.c
    Wow64ThreadApc.c
    Wow64ThreadSegments.c
    Wow64ThreadInitialContext.c
    Wow64Threads.c
    Wow64ThreadAddressCost.c
    Wow64ThreadNativeStack.c
    Wow64Debugger.c
    Wow64CreateThreadAccess.c
    Wow64Environment.c
    Wow64Tools.c
    BindIoCompletionCallback.c
    CacheMapFailure.c
    CancelIo.c
    CancelIoEx.c
    IocpCancelStatus.c
    IocpThreadExit.c
    IoCompletionWait.c
    TerminateProcessWait.c
    TerminateThreadStack.c
    TerminateProcessExitCode.c
    ApplicationRestart.c
    AppModel.c
    CalendarDayNames.c
    CalendarInfo.c
    CompareStringEqualPrefix.c
    CompareStringDigitsAsNumbers.c
    CompareStringScriptDigits.c
    ConditionVariableEndedSleeper.c
    ProcessExitThreads.c
    ConsoleCP.c
    ConsoleHistoryBounds.c
    ConsoleHistoryBoundsPrivate.c
    ConsoleHistoryLazyCount.c
    ConsoleHistoryPopup.c
    ConsolePropsHistory.c
    CopyFile2.c
    CopyFile2Identity.c
    CopyFileStreams.c
    CopyOverExisting.c
    ConsoleBufferSwitch.c
    ConsoleCaret.c
    ConsoleWinEvents.c
    ConsoleRedraw.c
    GetModuleHandleLoaderLock.c
    GetProcAddressLoaderLock.c
    ConsoleTitleBytes.c
    ConsoleUtf8CP.c
    ConsoleCreateRace.c
    ConsoleOrphanChild.c
    ConsoleOutputRegion.c
    ConsoleViewMinimized.c
    UnbufferedReadLimit.c
    ConsoleInheritForeign.c
    ConsoleCancelIo.c
    ConsoleCloseTerminate.c
    ConsoleCsrRequests.c
    ConsoleCtrlEventRace.c
    ConsoleCtrlHandler.c
    ConsoleAltEnter.c
    ConsoleEndInMenu.c
    ConsoleWindowLeader.c
    ConsoleDisplayMode.c
    ConsoleFont.c
    ConsoleKeyShortcuts.c
    ConsoleDropFiles.c
    ConsoleQuickEdit.c
    ConsoleEscapeEmptyLine.c
    ConsoleReadInitialChars.c
    ConsoleReadInitialCharsPrivate.c
    ConsoleStartupCounts.c
    ConsoleReflow.c
    ConsoleResize.c
    ConsoleViewFollow.c
    ConsoleViewWithinLargest.c
    ConsoleVdmRegister.c
    ConsoleVdmRegisterChecks.c
    ConsoleWindowRectBounds.c
    ConsoleWindowRectBeyondBuffer.c
    ConsoleStartupSizes.c
    ConsoleFramebufferCommit.c
    ConsoleGraphicsBuffer.c
    ConsoleGraphicsRepaint.c
    ConsoleVirtualTerminal.c
    ConsoleVirtualTerminalInput.c
    ConPty.c
    ConPtyBuffer.c
    ConPtySize.c
    ConsoleWriteLatency.c
    ConsoleBadBuffer.c
    ConsoleAliases.c
    ConsoleAliasEmpty.c
    ConsoleCaptureLastPiece.c
    ConsoleAliasLongStrings.c
    ConsoleAliasesMultiByte.c
    ConsoleBigWrite.c
    ConsoleBufferInfoEx.c
    ConsoleBigCellWrite.c
    ConsoleFillWide.c
    ConsoleBufferShrink.c
    ConsoleBufferWidthSetAtStart.c
    ConsoleBufferWidthKept.c
    ConsoleLastRowWide.c
    ConsoleReadLargeBuffer.c
    ConsoleWaitHandle.c
    ConsoleWriteOutputLastRow.c
    CopyFile2.c
    CopyFile2Identity.c
    CreateEventMutexEx.c
    CreateFile2.c
    CreateFileBackupIntent.c
    CreateFileDirectory.c
    CreateRemoteThreadEx.c
    CreateThreadFromUserThread.c
    CreateThreadRefused.c
    CsrAdoptedThreadChurn.c
    CreateProcess.c
    CreateProcessILOnly.c
    CreateSymbolicLink.c
    CreateProcessRace.c
    ManyProcesses.c
    CreateProcessStdHandles.c
    CreateWaitableTimerEx.c
    DefaultDllDirectories.c
    ThreadImpersonationToken.c
    DebugApi.c
    DebugBreakinPass.c
    DebugChildInherit.c
    DebugFreezeNested.c
    DebugInitialBreak.c
    DebugSecondChanceBreak.c
    DebugTrapInterrupts.c
    ActCtxResDirBound.c
    DefaultActCtx.c
    DiscardVirtualMemory.c
    DeleteFilePosix.c
    OmahaExports.c
    DeleteTimerQueueEx.c
    DeriveCapabilitySidsFromName.c
    CallbackCompletion.c
    CallbackContextRead.c
    AppDirNtName.c
    DosNtNamePrefix.c
    DosProgramStart.c
    GetAppContainerNamedObjectPath.c
    CreateAppContainerToken.c
    AppContainerNamedObjects.c
    CompareObjectHandles.c
    PrivateNamespaceSecurity.c
    PrivateNamespaceBoundary.c
    PrivateNamespaceRace.c
    CancelSynchronousIo.c
    IdnTo.c
    NormalizeString.c
    NotifyChangeFailure.c
    IsWow64Process2.c
    AppPolicy.c
    FileMappingFromApp.c
    ThreadpoolEx.c
    CtrlRoutine.c
    VirtualAllocExNuma.c
    Win10Exports.c
    DepPolicy.c
    DeviceIoControl.c
    DllInitParentPrecondition.c
    DnsHostnameToComputerName.c
    dosdev.c
    DynamicTls.c
    DynamicTimeZone.c
    GetTimeZoneInformationForYear.c
    EnumSystemCodePages.c
    EnumUILanguages.c
    ExceptionDispatchContext.c
    ExceptionModuleList.c
    ExitPendingIo.c
    ExitThread.c
    ThreadReturnClobber.c
    FindActCtxSectionStringW.c
    FindFiles.c
    FindFirstFileEx.c
    FindFirstStream.c
    FindNextBoundary.c
    FindNLSString.c
    FindNLSStringEx.c
    FindResourceNumberName.c
    FindStringOrdinal.c
    FlushProcessWriteBuffers.c
    RegCurrentVersion.c
    FLS.c
    FlsGetValue2.c
    ForcedRelocation.c
    FormatMessage.c
    FormatMessageInsert.c
    GetBinaryType.c
    GetComputerNameEx.c
    GetCurrentThreadStackLimits.c
    GetCPInfo.c
    GetCurrentDirectory.c
    GetDriveType.c
    GetEnvironmentVariable.c
    GlobalAtomSession.c
    GetFileType.c
    GetFinalPathNameByHandle.c
    GetUserDefaultGeoName.c
    DefaultCalendarDates.c
    GetLocaleInfo.c
    IsNLSDefinedString.c
    GetLogicalProcessorInformationEx.c
    GetModuleFileName.c
    GetNamedPipeServerProcessId.c
    GetNumaProcessorNodeEx.c
    GetSystemCpuSetInformation.c
    GetOverlappedResultEx.c
    GetQueuedCompletionStatusEx.c
    GetSystemFileCacheSize.c
    GetSystemTimePrecise.c
    GetTempFileNameRetry.c
    GetTempFileNameUnique.c
    GetThreadUILanguage.c
    GetTimeFormat.c
    DiskPerformance.c
    GetVolumeInformation.c
    HandleList.c
    HeapCreateExecute.c
    HeapWalk.c
    IdleProcessor.c
    InitOnce.c
    InterlockedPushListSListEx.c
    KernelBaseForwarders.c
    KernelBaseTime.c
    interlck.c
    IsApiSetImplemented.c
    IsDBCSLeadByteEx.c
    JapaneseCalendar.c
    JobList.c
    IsProcessInJobRights.c
    JobObject.c
    JobObjectAffinity.c
    LCMapString.c
    LCMapStringHash.c
    LoadString.c
    LoadLibraryAppDirName.c
    LoadLibraryErrorMode.c
    LoadLibraryExW.c
    LongObjectName.c
    LoadLibraryMalformed.c
    LoadLibraryILOnly.c
    LoadLibraryMachine.c
    LoadLibraryForwarder.c
    LoadLibraryMissingImport.c
    LoadLibraryNoExecute.c
    LocalDumps.c
    CrashDialog.c
    LocaleDerivedFields.c
    LocaleEveryName.c
    LocaleNameRows.c
    LCIDToLocaleNameRows.c
    LocaleNameToLCID.c
    LocaleTable.c
    LocalTimeZone.c
    SetTimeZoneInformation.c
    lstrcpynW.c
    lstrlen.c
    Mailslot.c
    FlushViewOfFile.c
    MappedFileGrowth.c
    FileCloseLockedDup.c
    FileCutAfterClose.c
    FileCutRegrowNoncached.c
    FileDeleteMapped.c
    FileFlushAllocCut.c
    FileFlushSelfWrite.c
    FileLockCloseOther.c
    FileLockSpan.c
    FileLockZeroLength.c
    FileDispositionEx.c
    MappedViewEvict.c
    MultiByteToWideChar.c
    MupQueryFailure.c
    NamedPipeInstanceReuse.c
    NonCanonicalContext.c
    KernelAddressContext.c
    NamedPipeListenCancel.c
    PerformanceCounter.c
    Pipes.c
    PipeSqos.c
    PreferredUILanguages.c
    PowerRequest.c
    PrefetchVirtualMemory.c
    RelocatedImageProtection.c
    MoveFileReparse.c
    ReparseFollow.c
    PrivMoveFileIdentityW.c
    ProcessAffinity.c
    ProcessorFeatures.c
    ProcessorNumber.c
    ProcessInformation.c
    ProcessMitigationPolicy.c
    ProcessIdToSessionId.c
    AdvapiModules.c
    ProcThreadMitigation.c
    GatherScatterOverlapped.c
    QueryCycleTime.c
    QueryIdleCycleTimeEx.c
    QueryUnbiasedInterruptTime.c
    ProcessToken.c
    PrivateNamespaceHandleOut.c
    ProcessorGroups.c
    PssSnapshot.c
    QueueUserAPC.c
    QueueUserWorkItem.c
    QueueUserWorkItemStream.c
    RaiseFailFastException.c
    ReadDirectoryChanges.c
    ReadDirectoryChangesEx.c
    ReadDirectoryChangesMatrix.c
    ReadDirectoryChangesNames.c
    ReadDirectoryChangesRename.c
    ReadFile.c
    ReplaceFile.c
    ReplaceFileSecurity.c
    RestrictedTokenAdvapi32.c
    NlsDirectory.c
    RegisterWait.c
    ResolveDelayLoadedAPI.c
    RmapEntryFailure.c
    ResolveLocaleName.c
    ServiceCrashDebugger.c
    SetComputerNameExW.c
    SetConsoleWindowInfo.c
    SetCurrentDirectory.c
    SetSearchPathMode.c
    SetThreadStackGuarantee.c
    StackOverflowRearm.c
    ThreadStackCommit.c
    ThreadExitAddressSpace.c
    SetUnhandledExceptionFilter.c
    SuspendThreadContext.c
    SuspendThreadSelf.c
    SuspendedSyscallContext.c
    SetWaitableTimerEx.c
    SleepNeverEarly.c
    DiskCacheInformation.c
    SystemFirmware.c
    PhysicallyInstalledMemory.c
    Toolhelp32.c
    UnalignedDiskRead.c
    TerminateProcess.c
    ThreadContextNpx.c
    ThreadFloatContext.c
    ThreadContextObjects.c
    ThreadFairness.c
    ThreadGroupAffinity.c
    ThreadHandleLeak.c
    ThreadInformation.c
    ThreadStartFrame.c
    ThreadTimesTimerResolution.c
    TunnelCache.c
    VolumeMountPoint.c
    VolumeMountPointDatabase.c
    VolumeOpen.c
    GetVolumePathNameJunction.c
    TzPrivilegedWriter.c
    TzSetPrivilege.c
    UEFIFirmware.c
    UnattendedCrash.c
    UnhandledExceptionExit.c
    UnmapViewOfFileEx.c
    WaitOnAddress.c
    WaitQuantum.c
    WerFlags.c
    WorkingSetQuota.c
    WriteCopyView.c
    WerRegisterMemoryFile.c
    WerRuntimeExceptionModule.c
    WideCharToMultiByte.c
    WindowsDirJunction.c
    Wow64Process.c
    Wow64NtContinue.c
    Wow64Run.c
    Wow64ContextLies.c
    Wow64StartContext.c
    Wow64SystemDlls.c
    WriteFile.c
    XState.c
    XStateContext.c
    PartialContext.c
    ReadProcessMemory.c
    WriteProcessMemory.c
    SetFileInformationByHandle.c
    NtOpenDotDot.c
    OpenFileById.c
    ReOpenFile.c
    UserModeScheduling.c
)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(kernel32_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    kernel32_apitest.rc)

target_link_libraries(kernel32_apitest wine ${PSEH_LIB})
set_module_type(kernel32_apitest win32cui)
add_delay_importlibs(kernel32_apitest advapi32 shlwapi user32 gdi32)
add_importlibs(kernel32_apitest netapi32 msvcrt kernel32 ntdll)
add_dependencies(kernel32_apitest FormatMessage cvexit_dll uhexit_dll gmhblock_dll gpablock_dll gpafwd_dll gpafwdx_dll gpafwdblk_dll gpaimp_dll)
add_message_rc_deps(kernel32_apitest.rc FormatMessage)
set_source_files_properties(CopyFile2Identity.c PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/copy2_embedded")
add_pch(kernel32_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET kernel32_apitest)

add_executable(nls_codepage_child nls_codepage_child.c)
set_module_type(nls_codepage_child win32cui ENTRYPOINT ChildEntry 0)
add_importlibs(nls_codepage_child kernel32)
add_dependencies(kernel32_apitest nls_codepage_child)
add_rostests_file(TARGET nls_codepage_child)

add_executable(win32klock_child win32klock_child.c)
set_module_type(win32klock_child win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(win32klock_child kernel32)
add_dependencies(kernel32_apitest win32klock_child)
add_rostests_file(TARGET win32klock_child)

add_executable(advapi32_modules_child advapi32_modules_child.c)
set_module_type(advapi32_modules_child win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(advapi32_modules_child advapi32 kernel32)
add_dependencies(kernel32_apitest advapi32_modules_child)
add_rostests_file(TARGET advapi32_modules_child)

add_executable(manyproc_child manyproc_child.c)
set_module_type(manyproc_child win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(manyproc_child kernel32)
add_dependencies(kernel32_apitest manyproc_child)
add_rostests_file(TARGET manyproc_child)

add_executable(wow64_native wow64_native.c)
set_module_type(wow64_native win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(wow64_native kernel32)
add_rostests_file(TARGET wow64_native)

if(ARCH STREQUAL "i386")
    add_executable(wow64_hello wow64_hello.c)
    set_module_type(wow64_hello win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_hello kernel32 ntdll)
    add_rostests_file(TARGET wow64_hello)

    add_executable(wow64_dbgbp wow64_dbgbp.c)
    set_module_type(wow64_dbgbp win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_dbgbp kernel32)
    add_rostests_file(TARGET wow64_dbgbp)

    add_executable(wow64_errors wow64_errors.c)
    set_module_type(wow64_errors win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_errors kernel32 ntdll)
    add_rostests_file(TARGET wow64_errors)

    spec2def(wow64_local.dll wow64_local.spec ADD_IMPORTLIB)
    add_library(wow64_local MODULE wow64_local.c ${CMAKE_CURRENT_BINARY_DIR}/wow64_local.def)
    set_module_type(wow64_local win32dll ENTRYPOINT 0)
    add_rostests_file(TARGET wow64_local)
    add_executable(wow64_localhello wow64_localhello.c)
    set_module_type(wow64_localhello win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_localhello wow64_local kernel32)
    add_rostests_file(TARGET wow64_localhello)

    add_executable(wow64_procnum wow64_procnum.c)
    set_module_type(wow64_procnum win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_procnum msvcrt kernel32)
    add_rostests_file(TARGET wow64_procnum)
endif()

list(APPEND MANIFEST_FILES
    classtest.manifest
    classtest2.manifest
    comctl32dep.manifest
    dep1.manifest
    deptest.manifest
    xmlns.manifest)

foreach(item ${MANIFEST_FILES})
    add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/${item}")
endforeach(item)

add_executable(handlelist_gui handlelist_gui.c)
set_module_type(handlelist_gui win32gui ENTRYPOINT WinMainCRTStartup)
add_importlibs(handlelist_gui kernel32)
add_dependencies(kernel32_apitest handlelist_gui)
add_rostests_file(TARGET handlelist_gui)
spec2def(wow64_thread.dll wow64_thread.spec ADD_IMPORTLIB)
add_library(wow64_thread MODULE wow64_thread.c ${CMAKE_CURRENT_BINARY_DIR}/wow64_thread.def)
set_module_type(wow64_thread win32dll ENTRYPOINT DllMain 12)
add_importlibs(wow64_thread kernel32)
add_rostests_file(TARGET wow64_thread)

spec2def(cvexit_dll.dll cvexit_dll.spec)
add_library(cvexit_dll MODULE cvexit_dll.c ${CMAKE_CURRENT_BINARY_DIR}/cvexit_dll.def)
set_module_type(cvexit_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(cvexit_dll kernel32)
add_rostests_file(TARGET cvexit_dll)

spec2def(uhexit_dll.dll uhexit_dll.spec)
add_library(uhexit_dll MODULE uhexit_dll.c ${CMAKE_CURRENT_BINARY_DIR}/uhexit_dll.def)
set_module_type(uhexit_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(uhexit_dll kernel32)
add_rostests_file(TARGET uhexit_dll)

spec2def(gmhblock_dll.dll gmhblock_dll.spec)
add_library(gmhblock_dll MODULE gmhblock_dll.c ${CMAKE_CURRENT_BINARY_DIR}/gmhblock_dll.def)
set_module_type(gmhblock_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gmhblock_dll kernel32)
add_rostests_file(TARGET gmhblock_dll)

spec2def(gpablock_dll.dll gpablock_dll.spec)
add_library(gpablock_dll MODULE gpablock_dll.c ${CMAKE_CURRENT_BINARY_DIR}/gpablock_dll.def)
set_module_type(gpablock_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gpablock_dll kernel32)
add_rostests_file(TARGET gpablock_dll)

spec2def(gpafwd_dll.dll gpafwd_dll.spec)
add_library(gpafwd_dll MODULE gpafwd_dll.c ${CMAKE_CURRENT_BINARY_DIR}/gpafwd_dll.def)
set_module_type(gpafwd_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gpafwd_dll kernel32)
add_rostests_file(TARGET gpafwd_dll)

add_library(gpafwdx_dll MODULE gpafwdx_dll.c gpafwdx_dll.def)
set_module_type(gpafwdx_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gpafwdx_dll kernel32)
add_rostests_file(TARGET gpafwdx_dll)

spec2def(gpafwdblk_dll.dll gpafwdblk_dll.spec ADD_IMPORTLIB)
add_library(gpafwdblk_dll MODULE gpafwdblk_dll.c ${CMAKE_CURRENT_BINARY_DIR}/gpafwdblk_dll.def)
set_module_type(gpafwdblk_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gpafwdblk_dll kernel32)
add_rostests_file(TARGET gpafwdblk_dll)

spec2def(gpaimp_dll.dll gpaimp_dll.spec)
add_library(gpaimp_dll MODULE gpaimp_dll.c ${CMAKE_CURRENT_BINARY_DIR}/gpaimp_dll.def)
set_module_type(gpaimp_dll win32dll ENTRYPOINT DllMain 12)
add_importlibs(gpaimp_dll gpafwdblk_dll kernel32)
add_rostests_file(TARGET gpaimp_dll)

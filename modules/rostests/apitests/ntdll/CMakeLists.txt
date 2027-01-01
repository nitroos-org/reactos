
add_subdirectory(load_notifications)
add_subdirectory(empty_dll)
add_subdirectory(shared_ro_dll)
add_subdirectory(notcached_dll)
add_subdirectory(shrpage_dll)
add_subdirectory(crtkeydtor)
add_subdirectory(imgplace_nonlaa)
add_subdirectory(loadinit)
add_subdirectory(apiset_win10)

include_directories($<TARGET_FILE_DIR:load_notifications>)
include_directories($<TARGET_FILE_DIR:empty_dll>)
include_directories($<TARGET_FILE_DIR:shared_ro_dll>)
include_directories($<TARGET_FILE_DIR:notcached_dll>)
include_directories($<TARGET_FILE_DIR:shrpage_dll>)
include_directories($<TARGET_FILE_DIR:crtkeydtor>)
include_directories($<TARGET_FILE_DIR:imgplace_nonlaa>)
spec2def(ntdll_apitest.exe ntdll_apitest.spec)

list(APPEND SOURCE_CRT_TESTS
    ../crt/_snprintf.c
    ../crt/_snwprintf.c
    ../crt/_stricmp.c
    ../crt/_strlwr.c
    ../crt/_strnicmp.c
    ../crt/_strupr.c
    ../crt/_vscwprintf.c
    ../crt/_vsnprintf.c
    ../crt/_vsnwprintf.c
    ../crt/_wcsicmp.c
    ../crt/_wcslwr.c
    ../crt/_wcsnicmp.c
    ../crt/_wcsupr.c
    ../crt/mbstowcs.c
    ../crt/setjmp.c
    ../crt/sprintf.c
    ../crt/strcpy.c
    ../crt/strlen.c
    ../crt/strtoul.c
    ../crt/wcstombs.c
    ../crt/wcstoul.c
)

add_library(ntdll_crt_test_lib ${SOURCE_CRT_TESTS})
target_compile_definitions(ntdll_crt_test_lib PRIVATE TEST_NTDLL TEST_DLL_NAME="ntdll.dll")
target_link_libraries(ntdll_crt_test_lib ${PSEH_LIB})
add_dependencies(ntdll_crt_test_lib psdk)

list(APPEND SOURCE
    BeepRequests.c
    CrtSecure.c
    PortableOperatingSystem.c
    RtlBitmapRanges.c
    RtlCrc64.c
    RtlCreateUserStack.c
    RtlExtractBitMap.c
    RtlGetPreciseTime.c
    RtlFlsValue.c
    RtlUtf8String.c
    NtQueryWnfStateData.c
    NtAlertThreadByThreadId.c
    NtAllocateReserveObject.c
    NtWaitCompletionPacket.c
    NtSetIoCompletionEx.c
    NtRemoveIoCompletionTerminate.c
    NtQueryObjectHandleFlags.c
    NtQueryObjectLongName.c
    NtQueryOutputPointers.c
    RtlWin10Helpers.c
    RtlConvertDeviceFamilyInfo.c
    ZeroBits.c
    JobObjectInfoPadding.c
    ImagePlacement.c
    InputClassAccess.c
    CommitCharge.c
    CommitStress.c
    RtlCurrentTransaction.c
    CreatorAccess.c
    DllLoadNotification.c
    EmptyPxe.c
    ApiSetQueryApiSetPresence.c
    LdrEnumResources.c
    LdrFindResource_U.c
    LdrResourceNameAddress.c
    LdrGetDllHandleEx.c
    LdrLoadDll.c
    KUserBuildNumber.c
    LdrImportFullPath.c
    LdrInitQueueEscape.c
    LdrLoadDllPendingInit.c
    LdrLoadUnloadStress.c
    LdrRelocateNotCached.c
    LdrSharedReadOnlySection.c
    LdrShutdownThread.c
    load_notifications.c
    locale.c
    LpcCallbackRequest.c
    LpcDatagramAfterClose.c
    LpcMessageSizes.c
    LpcPortClosedMessage.c
    LpcRequestData.c
    LpcReceiveTimeout.c
    MxCsrMask.c
    NtAcceptConnectPort.c
    NtAccessCheck.c
    NtAccessCheckByType.c
    NtAccessCheckByTypeResultList.c
    NtAccessCheckByTypeResultListAndAuditAlarmByHandle.c
    NtAdjustGroupsToken.c
    NtAdjustPrivilegesToken.c
    NtAllocateVirtualMemory.c
    NtAllocateVirtualMemoryStatuses.c
    NtApphelpCacheControl.c
    NtCompareTokens.c
    NtCloseDebugObject.c
    NtConnectPortTerminate.c
    ContextExceptionRequest.c
    NtContinue.c
    ThreadDebugRegisters.c
    Wow64Continue.c
    Wow64ServiceArguments.c
    Wow64FloatState.c
    Wow64QuerySystemTime.c
    NtCreateDirectoryObject.c
    NtCreateFile.c
    NtCreateFileReplace.c
    NtCreateKey.c
    NtCreateLowBoxToken.c
    NtCreateProfile.c
    NtCreateSectionImage.c
    NtCreateSectionSize.c
    NtCreateThread.c
    NtCreateTimer2.c
    NtDeleteKey.c
    NtDelayExecution.c
    NtDuplicateObject.c
    NtDuplicateToken.c
    NtExtendSection.c
    NtFilterToken.c
    MupDeviceDescriptor.c
    DeviceOpenDescriptor.c
    NtFreeVirtualMemory.c
    NtGetNlsSectionPtr.c
    RtlQueryHeapInformation.c
    NtGetCurrentProcessorNumberEx.c
    NtGetNextProcess.c
    NtHandleOutPointer.c
    NtGetNextThread.c
    NtImpersonateAnonymousToken.c
    NtKeyedEvent.c
    NtLoadKeyEx.c
    NtLoadUnloadKey.c
    NtLoadUnloadMany.c
    NtMapViewOfSection.c
    NtMutant.c
    NtNotifyChangeDirectoryFile.c
    NtNotifyChangeMultipleKeys.c
    NtOpenKey.c
    NtOpenKeyTransacted.c
    NtOpenKeyConcurrent.c
    NtOpenKeyDenied.c
    NtOpenKeyEx.c
    NtOpenProcess.c
    NtOpenProcessImplied.c
    NtOpenProcessProtected.c
    PerflibTextKeyOpen.c
    NtOpenProcessToken.c
    NtOpenSection.c
    NtOpenThread.c
    NtOpenThreadToken.c
    NtProtectOldProtection.c
    NtProtectVirtualMemory.c
    ProtectMappedView.c
    NtQueryDirectoryFile.c
    NtQueryDirectoryFileEx.c
    DefineDosDevice.c
    NtFlushBuffersFile.c
    NtFlushBuffersFileEx.c
    NtFsControlFilePipe.c
    NpfsServerEndInstance.c
    NtFlushVirtualMemory.c
    NtEaFile.c
    VolumeControlCodes.c
    IoctlAllowlist.c
    ScsiPassThrough.c
    DiskPortAccess.c
    NtQueryInformationFile.c
    NtQueryInformationFileNormalizedName.c
    NtOpenFileBackupIntent.c
    NtQueryInformationProcess.c
    NtQueryInformationThread.c
    NtQueryInformationToken.c
    NtQueryKey.c
    NtSetInformationKey.c
    NtQueryDirectoryObject.c
    NtQueryObject.c
    NtQueryOpenSubKeys.c
    NtOpenSubKeysRace.c
    NtOpenCreateRace.c
    DefaultFileDescriptor.c
    NtQuerySecurityObject.c
    NtQuerySection.c
    NtQuerySystemEnvironmentValue.c
    NtQuerySystemHandleList.c
    NtQueryInformationAtom_Buffers.c
    NtSetInformationToken_PrimaryGroup.c
    NtQuerySystemProcessList.c
    NtQuerySystemModuleList.c
    NtQuerySystemModuleListEx.c
    NtQuerySystemHandleListIdentification.c
    NtQuerySystemModuleListIdentification.c
    NtQuerySystemHandleTypeIndex.c
    NtQuerySystemInformation.c
    NtQuerySystemTime.c
    RtlCreateProcessReflection.c
    NtQuerySecurityAttributesToken.c
    NtConvertBetweenAuxiliaryCounterAndPerformanceCounter.c
    NtSetInformationVirtualMemory.c
    NtQuerySystemProcessorPerformance.c
    NtQuerySystemProcessInformationTail.c
    NtQueryValueKey.c
    NtRegistryServices.c
    NtRegisterThreadTerminatePort.c
    NtQueryVirtualMemory.c
    NtQueryVirtualMemoryRegion.c
    NtQueryVolumeInformationFile.c
    NtRaiseHardErrorMode.c
    NtReadFile.c
    NtRestoreKey.c
    NtSaveKey.c
    NtSaveMergedKeys.c
    NtSetDefaultLocale.c
    NtWmiDataDevice.c
    NtSetInformationDebugObject.c
    NtQueryInformationProcess_DebugObject.c
    NtSetInformationFile.c
    NtSetInformationProcess.c
    NtSetInformationThread.c
    NtSetInformationToken.c
    SeSidCapture.c
    NtTokenPseudoHandles.c
    NtTokenQueryParity.c
    NtSetLdtEntries.c
    NtSetSecurityObject_Device.c
    NtSetValueKey.c
    NtSetVolumeInformationFile.c
    NtStartProfile.c
    NtCallerBuffers.c
    NtUnloadDriver.c
    NtUnloadKeyBuffer.c
    NtWriteFile.c
    PagerBasic.c
    probelib.c
    RtlAllocateHeap.c
    RtlAtomNameAddress.c
    RtlBitmap.c
    RtlComputePrivatizedDllName_U.c
    RtlConditionVariable.c
    RtlCopyMappedMemory.c
    RtlCriticalSection.c
    RtlCriticalSectionRace.c
    RtlCriticalSectionTimeout.c
    RtlDebugInformation.c
    RtlDeleteAce.c
    RtlDetermineDosPathNameType.c
    RtlDoesFileExists.c
    RtlDosApplyFileIsolationRedirection_Ustr.c
    RtlDosApplyFileIsolationRedirection_LoadFrom.c
    RtlDosPathNameToNtPathName_PebLock.c
    RtlDosPathNameToNtPathName_U.c
    RtlDosSearchPath_U.c
    RtlDosSearchPath_Ustr.c
    RtlFailFast.c
    RtlFirstFreeAce.c
    RtlFindMessage.c
    RtlFls.c
    RtlGenerate8dot3Name.c
    RtlGenericTable.c
    RtlGetFullPathName_U.c
    RtlGetFullPathName_UEx.c
    RtlGetFullPathName_Ustr.c
    RtlGetFullPathName_UstrEx.c
    RtlGetLengthWithoutLastFullDosOrNtPathElement.c
    RtlGetLengthWithoutTrailingPathSeperators.c
    RtlGetLongestNtPathLength.c
    RtlGetNtProductType.c
    RtlGrowableFunctionTable.c
    RtlGetProcessHeaps.c
    RtlGetProductInfo.c
    RtlGetUnloadEventTrace.c
    RtlPlaceholderCompatibilityMode.c
    RtlHandle.c
    RtlHeapChurn.c
    RtlHeapCompact.c
    RtlHeapDecommit.c
    RtlHeapExtendReuse.c
    RtlHeapLargeFree.c
    RtlHeapFrontEnd.c
    RtlHeapGrowFail.c
    RtlHeapSegments.c
    RtlHeapMaxBlock.c
    RtlHeapSweep.c
    RtlHeapValidate.c
    RtlHeapTailCheck.c
    RtlImageDirectoryEntryToData.c
    RtlValidateHeap.c
    RtlImageRvaToVa.c
    RtlCreateUserThreadReturn.c
    RtlInitializeContext.c
    RtlInitializeSidEx.c
    RtlInitializeNtUserPfn.c
    RtlIsNameInExpression.c
    RtlIsEcCode.c
    RtlIsNameLegalDOS8Dot3.c
    RtlLocale.c
    RtlMemIoResource.c
    RtlMemoryStream.c
    RtlMultipleAllocateHeap.c
    RtlNtPathNameToDosPathName.c
    RtlNtStatusToDosError.c
    RtlpApplyLengthFunction.c
    RtlpEnsureBufferSize.c
    RtlQueryEnvironmentVariable.c
    RtlQueryEnvironmentVariable_U.c
    RtlQueryProcessDebugModules.c
    RtlQueryRegistryValues.c
    RtlDeriveCapabilitySidsFromName.c
    RtlQueryPerformanceCounter.c
    RtlQueryTimeZoneInfo.c
    RtlSetTimeZoneInformation.c
    RtlReAllocateHeap.c
    RtlRegisterWaitThread.c
    RtlRemovePrivileges.c
    RtlSRWLock.c
    RtlSRWLockStress.c
    RtlSRWLockThroughput.c
    RtlSRWLockWait.c
    RtlRetrieveNtUserPfn.c
    RtlUnhandledExceptionFilter.c
    RtlUnwindExConsolidate.c
    RtlVerifyVersionInfo.c
    RtlUnicodeStringToAnsiString.c
    SectionMapExArguments.c
    RtlUnicodeStringToCountedOemString.c
    RtlUnicodeToOemN.c
    RtlUnwindIndirect.c
    RtlUTF8.c
    RtlUpcaseUnicodeStringToCountedOemString.c
    RtlValidateUnicodeString.c
    RtlNullAcl.c
    RtlStringSdBounds.c
    FaultContext.c
    FpuStateSwitch.c
    PageFaultAddress.c
    SectionFaultCost.c
    SectionImageProtectCopy.c
    SectionPageLeak.c
    SectionSharedImagePages.c
    SectionSparseStore.c
    SectionViewConcurrent.c
    SectionViewGuardPageOut.c
    SectionViewGuardTouch.c
    SectionViewProtect.c
    SectionViewProtectModifiers.c
    SectionViewRegions.c
    SectionVirtualLockLeak.c
    SharedDllPageOut.c
    StackGuardCommitLimit.c
    strcpy_s.c
    RtlWaitOnAddress.c
    RtlWow64GetProcessMachines.c
    RtlxUnicodeStringToAnsiSize.c
    RtlxUnicodeStringToOemSize.c
    BadSegmentFault.c
    RaiseExceptionLeak.c
    ExceptionInfoLeak.c
    X87Fault.c
    StackOverflow.c
    StackOverflowDispatch.c
    StackOverflowHeap.c
    SystemCallStubs.c
    SystemDllTls.c
    SystemInfo.c
    ThreadLockStress.c
    UserModeException.c
    VectoredHandlerChurn.c
    ModuleRangeTable.c
    RamdiskAccess.c
    ZwQuerySystemInformationEx.c
    ZeroedPageList.c
    Timer.c
    precomp.h
    RtlMapSecurityErrorToNtStatus.c
    SacDevice.c)

if(ARCH STREQUAL "i386")
    add_asm_files(ntdll_apitest_asm
        ../crt/i386/setjmp_helper.s
        i386/NtContinue.S
        i386/Wow64Continue.S
        i386/NtCreateThread.S
        i386/StackOverflowDispatch.S
        i386/FaultContext.S
        i386/FpuStateSwitch.S
    )
elseif(ARCH STREQUAL "amd64")
    add_asm_files(ntdll_apitest_asm
        ../crt/amd64/setjmp_helper.s
        amd64/NtContinue.S
        amd64/Wow64Continue.S
        amd64/NtCreateThread.S
        amd64/StackOverflowDispatch.S
        amd64/FaultContext.S
        amd64/FpuStateSwitch.S
        amd64/BadSegmentFault.S
        amd64/RtlUnwindExConsolidate.S
    )
    if(NOT MSVC)
        # Hand-written unwind data in GAS syntax
        list(APPEND ntdll_apitest_asm amd64/RtlUnwindIndirect.S)
    endif()
endif()

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

# One call: add_rc_deps replaces the list
add_rc_deps(testdata.rc
    ${CMAKE_CURRENT_BINARY_DIR}/load_notifications/load_notifications.dll
    ${CMAKE_CURRENT_BINARY_DIR}/empty_dll/empty_dll.dll
    ${CMAKE_CURRENT_BINARY_DIR}/shared_ro_dll/shared_ro_dll.dll
    ${CMAKE_CURRENT_BINARY_DIR}/notcached_dll/notcached_dll.dll
    ${CMAKE_CURRENT_BINARY_DIR}/shrpage_dll/shrpage_dll.dll
    ${CMAKE_CURRENT_BINARY_DIR}/imgplace_nonlaa/imgplace_nonlaa.exe
    ${CMAKE_CURRENT_BINARY_DIR}/crtkeydtor/crtkeydtor.dll
    ${CMAKE_CURRENT_BINARY_DIR}/crtkeydtor/crtkeydtor_static.exe
    ${CMAKE_CURRENT_BINARY_DIR}/crtkeydtor/crtkeydtor_tls.dll
    ${CMAKE_CURRENT_BINARY_DIR}/crtkeydtor/crtkeydtor_tls_static.exe)

add_executable(ntdll_apitest
    ${SOURCE}
    ${ntdll_apitest_asm}
    ${PCH_SKIP_SOURCE}
    testdata.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ntdll_apitest.def)
add_pch(ntdll_apitest precomp.h "${PCH_SKIP_SOURCE}")

target_include_directories(ntdll_apitest PRIVATE ${REACTOS_SOURCE_DIR}/ntoskrnl/include)

if(NOT MSVC)
    set_source_files_properties(
        RtlGetFullPathName_UstrEx.c
        RtlLocale.c
        PROPERTIES COMPILE_OPTIONS "-Wno-format")
endif()

set_target_properties(ntdll_apitest
    PROPERTIES
    ENABLE_EXPORTS TRUE
    DEFINE_SYMBOL "")

target_link_libraries(ntdll_apitest ntdll_crt_test_lib rtl_test_lib wine uuid ${PSEH_LIB})
set_module_type(ntdll_apitest win32cui)
add_delay_importlibs(ntdll_apitest advapi32)
add_importlibs(ntdll_apitest msvcrt kernel32 ntdll)
add_dependencies(ntdll_apitest imgplace_nonlaa load_notifications empty_dll shared_ro_dll notcached_dll shrpage_dll crtkeydtor crtkeydtor_static crtkeydtor_tls crtkeydtor_tls_static)

add_rostests_file(TARGET ntdll_apitest)
add_rostests_file(TARGET ntdll_apitest SUBDIR testdata)
# These are empty files
add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/ntdll_apitest.exe.local" SUBDIR testdata)
add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/shell32.dll" SUBDIR testdata)
# add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/test.dll" SUBDIR testdata)
add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/ntdlltest.manifest" SUBDIR testdata)
add_rostests_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/fil1.txt" SUBDIR testdata)

# Convenience target for running from IDE
if(MSVC_IDE)
    set(NTDLL_APITEST_DATADIR $<TARGET_FILE_DIR:ntdll_apitest>/testdata/)
    add_custom_command(TARGET ntdll_apitest
                       POST_BUILD
                       COMMAND "${CMAKE_COMMAND}" -E make_directory ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy $<TARGET_FILE:ntdll_apitest> ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy ntdll_apitest.exe.local ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy shell32.dll ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy test.dll ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy ntdlltest.manifest ${NTDLL_APITEST_DATADIR}
                       COMMAND "${CMAKE_COMMAND}" -E copy fil1.txt ${NTDLL_APITEST_DATADIR}
                       WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()

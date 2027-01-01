
#define STANDALONE
#include <apitest.h>

extern void func_PortableOperatingSystem(void);
extern void func_RtlCreateUserStack(void);
extern void func_ZeroBits(void);
extern void func_JobObjectInfoPadding(void);
extern void func_ImagePlacement(void);
extern void func_InputClassAccess(void);

extern void func__snprintf(void);
extern void func__snwprintf(void);
extern void func__stricmp(void);
extern void func__strlwr(void);
extern void func__strnicmp(void);
extern void func__strupr(void);
extern void func__vscwprintf(void);
extern void func__vsnprintf(void);
extern void func__vsnwprintf(void);
extern void func__wcsicmp(void);
extern void func__wcslwr(void);
extern void func__wcsnicmp(void);
extern void func__wcsupr(void);
extern void func_mbstowcs(void);
extern void func_setjmp(void);
extern void func_sprintf(void);
extern void func_strcpy(void);
extern void func_strlen(void);
extern void func_strtoul(void);
extern void func_wcstoul(void);
extern void func_wcstombs(void);

extern void func_BeepRequests(void);
extern void func_CommitCharge(void);
extern void func_CommitStress(void);
extern void func_RtlCurrentTransaction(void);
extern void func_CreatorAccess(void);
extern void func_DllLoadNotification(void);
extern void func_EmptyPxeFree(void);
extern void func_EmptyPxeProtect(void);
extern void func_ApiSetQueryApiSetPresence(void);
extern void func_CrtSecure(void);
extern void func_LdrEnumResources(void);
extern void func_LdrFindResource_U(void);
extern void func_LdrResourceNameAddress(void);
extern void func_LdrGetDllHandleEx(void);
extern void func_LdrLoadDll(void);
extern void func_KUserBuildNumber(void);
extern void func_LdrImportFullPath(void);
extern void func_LdrInitQueueEscape(void);
extern void func_LdrLoadDllPendingInit(void);
extern void func_LdrLoadUnloadStress(void);
extern void func_LdrRelocateNotCached(void);
extern void func_LdrSharedReadOnlySection(void);
extern void func_LdrShutdownThread(void);
extern void func_load_notifications(void);
extern void func_LpcCallbackRequest(void);
extern void func_LpcDatagramAfterClose(void);
extern void func_LpcMessageSizes(void);
extern void func_LpcPortClosedMessage(void);
extern void func_LpcRequestData(void);
extern void func_LpcReceiveTimeout(void);
extern void func_MxCsrMask(void);
extern void func_NtAcceptConnectPort(void);
extern void func_NtAccessCheck(void);
extern void func_NtAccessCheckByType(void);
extern void func_NtAccessCheckByTypeResultList(void);
extern void func_NtAccessCheckByTypeResultListAndAuditAlarmByHandle(void);
extern void func_NtAdjustGroupsToken(void);
extern void func_NtAdjustPrivilegesToken(void);
extern void func_NtAllocateVirtualMemory(void);
extern void func_NtAllocateVirtualMemoryStatuses(void);
extern void func_NtApphelpCacheControl(void);
extern void func_NtCompareTokens(void);
extern void func_NtCloseDebugObject(void);
extern void func_NtConnectPortTerminate(void);
extern void func_ContextExceptionRequest(void);
extern void func_NtContinue(void);
extern void func_ThreadDebugRegisters(void);
extern void func_ThreadLockStress(void);
extern void func_RtlBitmapRanges(void);
extern void func_RtlFlsValue(void);
extern void func_RtlUtf8String(void);
extern void func_RtlWin10Helpers(void);
extern void func_RtlConvertDeviceFamilyInfo(void);
extern void func_Wow64Continue(void);
extern void func_Wow64ServiceArguments(void);
extern void func_Wow64FloatState(void);
extern void func_Wow64QuerySystemTime(void);
extern void func_NtCreateDirectoryObject(void);
extern void func_NtCreateFile(void);
extern void func_NtCreateFileReplace(void);
extern void func_NtCreateKey(void);
extern void func_NtCreateLowBoxToken(void);
extern void func_NtCreateProfile(void);
extern void func_NtCreateSectionImage(void);
extern void func_NtCreateSectionSize(void);
extern void func_NtCreateThread(void);
extern void func_NtCreateTimer2(void);
extern void func_NtGetNextProcess(void);
extern void func_NtHandleOutPointer(void);
extern void func_NtGetNextThread(void);
extern void func_NtDeleteKey(void);
extern void func_NtDelayExecution(void);
extern void func_NtDuplicateObject(void);
extern void func_NtDuplicateToken(void);
extern void func_NtExtendSection(void);
extern void func_NtFilterToken(void);
extern void func_MupDeviceDescriptor(void);
extern void func_DeviceOpenDescriptor(void);
extern void func_NtFreeVirtualMemory(void);
extern void func_NtGetNlsSectionPtr(void);
extern void func_RtlQueryHeapInformation(void);
extern void func_NtImpersonateAnonymousToken(void);
extern void func_NtKeyedEvent(void);
extern void func_NtLoadKeyEx(void);
extern void func_NtLoadUnloadKey(void);
extern void func_NtLoadUnloadMany(void);
extern void func_NtMapViewOfSection(void);
extern void func_NtMutant(void);
extern void func_NtNotifyChangeDirectoryFile(void);
extern void func_NtNotifyChangeMultipleKeys(void);
extern void func_NtOpenKey(void);
extern void func_NtOpenKeyConcurrent(void);
extern void func_NtOpenKeyDenied(void);
extern void func_NtOpenKeyEx(void);
extern void func_NtOpenProcess(void);
extern void func_NtOpenProcessImplied(void);
extern void func_NtOpenProcessProtected(void);
extern void func_PerflibTextKeyOpen(void);
extern void func_NtOpenProcessToken(void);
extern void func_NtOpenSection(void);
extern void func_NtOpenThread(void);
extern void func_NtOpenThreadToken(void);
extern void func_NtProtectOldProtection(void);
extern void func_NtProtectVirtualMemory(void);
extern void func_ProtectMappedView(void);
extern void func_ProtectMappedViewRace(void);
extern void func_ProtectMappedViewReprotect(void);
extern void func_NtQueryDirectoryFile(void);
extern void func_NtQueryDirectoryFileEx(void);
extern void func_DefineDosDevice(void);
extern void func_NtFlushBuffersFile(void);
extern void func_NtFsControlFilePipe(void);
extern void func_NpfsServerEndInstance(void);
extern void func_NtFlushVirtualMemory(void);
extern void func_NtEaFile(void);
extern void func_VolumeControlCodes(void);
extern void func_IoctlAllowlist(void);
extern void func_ScsiPassThrough(void);
extern void func_DiskPortAccess(void);
extern void func_NtQueryInformationFile(void);
extern void func_NtQueryInformationFileNormalizedName(void);
extern void func_NtOpenFileBackupIntent(void);
extern void func_NtQueryInformationProcess(void);
extern void func_NtQueryInformationThread(void);
extern void func_NtQueryInformationToken(void);
extern void func_NtQueryKey(void);
extern void func_NtSetInformationKey(void);
extern void func_NtQueryDirectoryObject(void);
extern void func_NtQueryObject(void);
extern void func_NtQueryOpenSubKeys(void);
extern void func_NtOpenSubKeysRace(void);
extern void func_NtOpenCreateRace(void);
extern void func_NtQueryWnfStateData(void);
extern void func_NtAlertThreadByThreadId(void);
extern void func_NtAllocateReserveObject(void);
extern void func_NtWaitCompletionPacket(void);
extern void func_NtSetIoCompletionEx(void);
extern void func_NtRemoveIoCompletionTerminate(void);
extern void func_NtQueryObjectHandleFlags(void);
extern void func_NtQueryObjectLongName(void);
extern void func_NtQueryOutputPointers(void);
extern void func_NtOpenKeyTransacted(void);
extern void func_DefaultFileDescriptor(void);
extern void func_NtQuerySecurityObject(void);
extern void func_NtQuerySection(void);
extern void func_NtQuerySystemEnvironmentValue(void);
extern void func_NtQuerySystemHandleList(void);
extern void func_NtQueryInformationAtom_Buffers(void);
extern void func_NtSetInformationToken_PrimaryGroup(void);
extern void func_NtQuerySystemHandleListLow(void);
extern void func_NtQuerySystemProcessList(void);
extern void func_NtQuerySystemProcessListLow(void);
extern void func_NtQuerySystemModuleList(void);
extern void func_NtQuerySystemModuleListLow(void);
extern void func_NtQuerySystemModuleListEx(void);
extern void func_NtQuerySystemHandleListIdentification(void);
extern void func_NtQuerySystemHandleListIdentificationWorker(void);
extern void func_NtQuerySystemModuleListIdentification(void);
extern void func_NtQuerySystemModuleListIdentificationWorker(void);
extern void func_NtQuerySystemHandleTypeIndex(void);
extern void func_NtQuerySystemInformation(void);
extern void func_NtQuerySystemTime(void);
extern void func_RtlCreateProcessReflection(void);
extern void func_NtQuerySecurityAttributesToken(void);
extern void func_NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(void);
extern void func_NtSetInformationVirtualMemory(void);
extern void func_NtQuerySystemProcessorPerformance(void);
extern void func_NtQuerySystemProcessInformationTail(void);
extern void func_NtQueryValueKey(void);
extern void func_NtRegistryServices(void);
extern void func_NtRegisterThreadTerminatePort(void);
extern void func_NtQueryVirtualMemory(void);
extern void func_NtQueryVirtualMemoryRegion(void);
extern void func_NtQueryVolumeInformationFile(void);
extern void func_NtRaiseHardErrorMode(void);
extern void func_NtReadFile(void);
extern void func_NtRestoreKey(void);
extern void func_NtSaveKey(void);
extern void func_NtSaveMergedKeys(void);
extern void func_NtSetDefaultLocale(void);
extern void func_NtWmiDataDevice(void);
extern void func_NtSetInformationDebugObject(void);
extern void func_NtQueryInformationProcess_DebugObject(void);
extern void func_NtSetInformationFile(void);
extern void func_NtSetInformationProcess(void);
extern void func_NtSetInformationThread(void);
extern void func_NtSetInformationToken(void);
extern void func_NtTokenPseudoHandles(void);
extern void func_NtTokenQueryParity(void);
extern void func_NtSetLdtEntries(void);
extern void func_NtSetSecurityObject_Device(void);
extern void func_NtSetValueKey(void);
extern void func_NtSetVolumeInformationFile(void);
extern void func_NtStartProfile(void);
extern void func_NtSystemInformation(void);
extern void func_NtCallerBuffers(void);
extern void func_NtUnloadDriver(void);
extern void func_NtUnloadKeyBuffer(void);
extern void func_NtWriteFile(void);
extern void func_SeSidCapture(void);
extern void func_PagerBasic(void);
extern void func_RtlAllocateHeap(void);
extern void func_RtlAtomNameAddress(void);
extern void func_RtlBitmapApi(void);
extern void func_RtlCaptureContext(void);
extern void func_RtlComputePrivatizedDllName_U(void);
extern void func_RtlConditionVariable(void);
extern void func_RtlCopyMappedMemory(void);
extern void func_RtlCriticalSection(void);
extern void func_RtlCriticalSectionRace(void);
extern void func_RtlCriticalSectionTimeout(void);
extern void func_RtlDebugInformation(void);
extern void func_RtlDeleteAce(void);
extern void func_RtlDetermineDosPathNameType(void);
extern void func_RtlDosApplyFileIsolationRedirection_Ustr(void);
extern void func_RtlDosApplyFileIsolationRedirection_LoadFrom(void);
extern void func_RtlDoesFileExists(void);
extern void func_RtlDosPathNameToNtPathName_PebLock(void);
extern void func_RtlDosPathNameToNtPathName_U(void);
extern void func_RtlDosSearchPath_U(void);
extern void func_RtlDosSearchPath_Ustr(void);
extern void func_RtlFailFast(void);
extern void func_RtlFirstFreeAce(void);
extern void func_RtlFindMessage(void);
extern void func_RtlGenerate8dot3Name(void);
extern void func_RtlGenericTable(void);
extern void func_RtlGetFullPathName_U(void);
extern void func_RtlGetFullPathName_UEx(void);
extern void func_RtlGetFullPathName_Ustr(void);
extern void func_RtlGetFullPathName_UstrEx(void);
extern void func_RtlGetLengthWithoutLastFullDosOrNtPathElement(void);
extern void func_RtlGetLengthWithoutTrailingPathSeperators(void);
extern void func_RtlGetLongestNtPathLength(void);
extern void func_RtlGetNtProductType(void);
extern void func_RtlGetProcessHeaps(void);
extern void func_RtlGrowableFunctionTable(void);
extern void func_RtlGetProductInfo(void);
extern void func_RtlGetUnloadEventTrace(void);
extern void func_RtlPlaceholderCompatibilityMode(void);
extern void func_RtlHandle(void);
extern void func_RtlHeapChurn(void);
extern void func_RtlHeapCompact(void);
extern void func_RtlHeapDecommit(void);
extern void func_RtlHeapExtendReuse(void);
extern void func_RtlHeapLargeFree(void);
extern void func_RtlHeapFrontEnd(void);
extern void func_RtlHeapGrowFail(void);
extern void func_RtlHeapSegments(void);
extern void func_RtlHeapMaxBlock(void);
extern void func_RtlHeapSweep(void);
extern void func_RtlHeapTailCheck(void);
extern void func_RtlHeapValidate(void);
extern void func_RtlImageDirectoryEntryToData(void);
extern void func_RtlValidateHeap(void);
extern void func_RtlImageRvaToVa(void);
extern void func_RtlInitializeNtUserPfn(void);
extern void func_RtlRetrieveNtUserPfn(void);
extern void func_RtlInitializeSidEx(void);
extern void func_RtlIntSafe(void);
extern void func_RtlIsNameInExpression(void);
extern void func_RtlIsEcCode(void);
extern void func_RtlIsNameLegalDOS8Dot3(void);
extern void func_RtlLocale(void);
extern void func_RtlMemIoResource(void);
extern void func_RtlMemoryStream(void);
extern void func_RtlMultipleAllocateHeap(void);
extern void func_RtlNtPathNameToDosPathName(void);
extern void func_RtlNtStatusToDosError(void);
extern void func_RtlpApplyLengthFunction(void);
extern void func_RtlpEnsureBufferSize(void);
extern void func_RtlQueryEnvironmentVariable(void);
extern void func_RtlQueryEnvironmentVariable_U(void);
extern void func_RtlQueryProcessDebugModules(void);
extern void func_RtlQueryRegistryValues(void);
extern void func_RtlDeriveCapabilitySidsFromName(void);
extern void func_RtlQueryPerformanceCounter(void);
extern void func_RtlQueryTimeZoneInformation(void);
extern void func_RtlSetTimeZoneInformation(void);
extern void func_RtlReAllocateHeap(void);
extern void func_RtlRegisterWaitThread(void);
extern void func_RtlRemovePrivileges(void);
extern void func_RtlSRWLock(void);
extern void func_RtlSRWLockStress(void);
extern void func_RtlSRWLockThroughput(void);
extern void func_RtlSRWLockWait(void);
extern void func_RtlUnhandledExceptionFilter(void);
extern void func_RtlUnwindExConsolidate(void);
extern void func_RtlUnicodeStringToAnsiString(void);
extern void func_SectionMapExArguments(void);
extern void func_RtlUnicodeStringToCountedOemString(void);
extern void func_RtlUnicodeToOemN(void);
extern void func_RtlUnwindIndirect(void);
extern void func_RtlUTF8(void);
extern void func_RtlUnwind(void);
extern void func_RtlUnwindEx(void);
extern void func_RtlUpcaseUnicodeStringToCountedOemString(void);
extern void func_RtlValidateUnicodeString(void);
extern void func_RtlNullAcl(void);
extern void func_RtlStringSdBounds(void);
extern void func_RtlVerifyVersionInfo(void);
extern void func_RtlWaitOnAddress(void);
extern void func_RtlVirtualUnwind(void);
extern void func_RtlxUnicodeStringToAnsiSize(void);
extern void func_RtlxUnicodeStringToOemSize(void);
extern void func_FaultContext(void);
extern void func_FpuStateSwitch(void);
extern void func_PageFaultAddress(void);
extern void func_SectionFaultCost(void);
extern void func_SectionImageProtectCopy(void);
extern void func_SectionPageLeak(void);
extern void func_SectionSharedImagePages(void);
extern void func_SectionSparseChild(void);
extern void func_SectionSparseCommitLimit(void);
extern void func_SectionSparseStore(void);
extern void func_SectionViewConcurrentFile(void);
extern void func_SectionViewConcurrentCopy(void);
extern void func_SectionViewConcurrentGuard(void);
extern void func_SectionViewGuardPageOut(void);
extern void func_SectionViewGuardTouch(void);
extern void func_SectionViewProtect(void);
extern void func_SectionViewProtectModifiers(void);
extern void func_SectionViewRegionsFile(void);
extern void func_SectionViewRegionsImage(void);
extern void func_SectionViewRegionsPagefile(void);
extern void func_SectionViewRegionsStep(void);
extern void func_SectionVirtualLockLeak(void);
extern void func_SharedDllPageOut(void);
extern void func_StackGuardCommitLimit(void);
extern void func_StackDeepRecursion(void);
extern void func_BadSegmentFault(void);
extern void func_ExceptionInfoLeak(void);
extern void func_X87Fault(void);
extern void func_RaiseExceptionLeak(void);
extern void func_StackOverflow(void);
extern void func_StackOverflowThread(void);
extern void func_SystemCallStubs(void);
extern void func_strcpy_s(void);
extern void func_SystemDllTls(void);
extern void func_TimerResolution(void);
extern void func_UserModeException(void);
extern void func_VectoredHandlerChurn(void);
extern void func_ModuleRangeTable(void);
extern void func_StackOverflowDispatch(void);
extern void func_StackOverflowHeap(void);
extern void func_NtFlushBuffersFileEx(void);
extern void func_NtGetCurrentProcessorNumberEx(void);
extern void func_RamdiskAccess(void);
extern void func_RtlCrc64(void);
extern void func_RtlExtractBitMap(void);
extern void func_RtlFls(void);
extern void func_RtlGetPreciseTime(void);
extern void func_RtlCreateUserThreadReturn(void);
extern void func_RtlInitializeContext(void);
extern void func_RtlWow64GetProcessMachines(void);
extern void func_ZwQuerySystemInformationEx(void);
extern void func_ZeroedPageList(void);
extern void func_RtlMapSecurityErrorToNtStatus(void);
extern void func_SacDevice(void);

const struct test winetest_testlist[] =
{
    { "PortableOperatingSystem", func_PortableOperatingSystem },
    { "RtlCreateUserStack", func_RtlCreateUserStack },
    { "ZeroBits", func_ZeroBits },
    { "JobObjectInfoPadding", func_JobObjectInfoPadding },
    { "ImagePlacement", func_ImagePlacement },
    { "InputClassAccess", func_InputClassAccess },
    // CRT tests from ../crt
    { "_snprintf", func__snprintf },
    { "_snwprintf", func__snwprintf },
    { "_stricmp", func__stricmp },
    { "_strlwr", func__strlwr },
    { "_strnicmp", func__strnicmp },
    { "_strupr", func__strupr },
    { "_vscwprintf", func__vscwprintf },
    { "_vsnprintf", func__vsnprintf },
    { "_vsnwprintf", func__vsnwprintf },
    { "_wcsicmp", func__wcsicmp },
    { "_wcslwr", func__wcslwr },
    { "_wcsnicmp", func__wcsnicmp },
    { "_wcsupr", func__wcsupr },
    { "mbstowcs", func_mbstowcs },
    { "setjmp", func_setjmp },
    { "sprintf", func_sprintf },
    { "strcpy", func_strcpy },
    { "strlen", func_strlen },
    { "strtoul", func_strtoul },
    { "wcstoul", func_wcstoul },
    { "wcstombs", func_wcstombs },

    { "BeepRequests",                   func_BeepRequests },
    { "CommitCharge",                   func_CommitCharge },
    { "CommitStress",                   func_CommitStress },
    { "RtlCurrentTransaction",          func_RtlCurrentTransaction },
    { "CreatorAccess",                  func_CreatorAccess },
    { "DllLoadNotification",            func_DllLoadNotification },
    { "EmptyPxeFree",                   func_EmptyPxeFree },
    { "EmptyPxeProtect",                func_EmptyPxeProtect },
    { "ApiSetQueryApiSetPresence",     func_ApiSetQueryApiSetPresence },
    { "CrtSecure",                      func_CrtSecure },
    { "LdrEnumResources",               func_LdrEnumResources },
    { "LdrFindResource_U",              func_LdrFindResource_U },
    { "LdrResourceNameAddress",         func_LdrResourceNameAddress },
    { "LdrGetDllHandleEx",             func_LdrGetDllHandleEx },
    { "LdrLoadDll",                     func_LdrLoadDll },
    { "KUserBuildNumber",              func_KUserBuildNumber },
    { "LdrImportFullPath",             func_LdrImportFullPath },
    { "LdrInitQueueEscape",            func_LdrInitQueueEscape },
    { "LdrLoadDllPendingInit",          func_LdrLoadDllPendingInit },
    { "LdrLoadUnloadStress",            func_LdrLoadUnloadStress },
    { "LdrRelocateNotCached",          func_LdrRelocateNotCached },
    { "LdrSharedReadOnlySection",      func_LdrSharedReadOnlySection },
    { "LdrShutdownThread",              func_LdrShutdownThread },
    { "load_notifications",             func_load_notifications },
    { "LpcCallbackRequest",             func_LpcCallbackRequest },
    { "LpcDatagramAfterClose",          func_LpcDatagramAfterClose },
    { "LpcMessageSizes",                func_LpcMessageSizes },
    { "LpcPortClosedMessage",           func_LpcPortClosedMessage },
    { "LpcRequestData",                 func_LpcRequestData },
    { "LpcReceiveTimeout",              func_LpcReceiveTimeout },
    { "MxCsrMask",                      func_MxCsrMask },
    { "NtAcceptConnectPort",            func_NtAcceptConnectPort },
    { "NtAccessCheck",                  func_NtAccessCheck },
    { "NtAccessCheckByType",            func_NtAccessCheckByType },
    { "NtAccessCheckByTypeResultList",  func_NtAccessCheckByTypeResultList },
    { "NtAccessCheckByTypeResultListAndAuditAlarmByHandle", func_NtAccessCheckByTypeResultListAndAuditAlarmByHandle },
    { "NtAdjustGroupsToken",            func_NtAdjustGroupsToken },
    { "NtAdjustPrivilegesToken",        func_NtAdjustPrivilegesToken },
    { "NtAllocateVirtualMemory",        func_NtAllocateVirtualMemory },
    { "NtAllocateVirtualMemoryStatuses", func_NtAllocateVirtualMemoryStatuses },
    { "NtApphelpCacheControl",          func_NtApphelpCacheControl },
    { "NtCompareTokens",                func_NtCompareTokens },
    { "NtCloseDebugObject",             func_NtCloseDebugObject },
    { "NtConnectPortTerminate",         func_NtConnectPortTerminate },
    { "ContextExceptionRequest",       func_ContextExceptionRequest },
    { "NtContinue",                     func_NtContinue },
    { "ThreadDebugRegisters",           func_ThreadDebugRegisters },
    { "ThreadLockStress",               func_ThreadLockStress },
    { "RtlBitmapRanges",                func_RtlBitmapRanges },
    { "RtlFlsValue",                    func_RtlFlsValue },
    { "RtlUtf8String",                  func_RtlUtf8String },
    { "RtlWin10Helpers",                func_RtlWin10Helpers },
    { "RtlConvertDeviceFamilyInfo",     func_RtlConvertDeviceFamilyInfo },
    { "Wow64Continue",                  func_Wow64Continue },
    { "Wow64ServiceArguments",          func_Wow64ServiceArguments },
    { "Wow64FloatState",                func_Wow64FloatState },
    { "Wow64QuerySystemTime",           func_Wow64QuerySystemTime },
    { "NtCreateDirectoryObject",        func_NtCreateDirectoryObject },
    { "NtCreateFile",                   func_NtCreateFile },
    { "NtCreateFileReplace",            func_NtCreateFileReplace },
    { "NtCreateKey",                    func_NtCreateKey },
    { "NtCreateLowBoxToken",            func_NtCreateLowBoxToken },
    { "NtCreateProfile",                func_NtCreateProfile },
    { "NtCreateSectionImage",           func_NtCreateSectionImage },
    { "NtCreateSectionSize",            func_NtCreateSectionSize },
    { "NtCreateThread",                 func_NtCreateThread },
    { "NtCreateTimer2",                 func_NtCreateTimer2 },
    { "NtGetNextProcess",               func_NtGetNextProcess },
    { "NtHandleOutPointer",             func_NtHandleOutPointer },
    { "NtGetNextThread",                func_NtGetNextThread },
    { "NtDeleteKey",                    func_NtDeleteKey },
    { "NtDelayExecution",               func_NtDelayExecution },
    { "NtDuplicateObject",              func_NtDuplicateObject },
    { "NtDuplicateToken",               func_NtDuplicateToken },
    { "NtExtendSection",                func_NtExtendSection },
    { "NtFilterToken",                  func_NtFilterToken },
    { "MupDeviceDescriptor",            func_MupDeviceDescriptor },
    { "DeviceOpenDescriptor",           func_DeviceOpenDescriptor },
    { "NtFreeVirtualMemory",            func_NtFreeVirtualMemory },
    { "NtGetNlsSectionPtr",             func_NtGetNlsSectionPtr },
    { "RtlQueryHeapInformation",        func_RtlQueryHeapInformation },
    { "NtImpersonateAnonymousToken",    func_NtImpersonateAnonymousToken },
    { "NtKeyedEvent",                   func_NtKeyedEvent },
    { "NtLoadKeyEx",                    func_NtLoadKeyEx },
    { "NtLoadUnloadKey",                func_NtLoadUnloadKey },
    { "NtLoadUnloadMany",               func_NtLoadUnloadMany },
    { "NtMapViewOfSection",             func_NtMapViewOfSection },
    { "NtMutant",                       func_NtMutant },
    { "NtNotifyChangeDirectoryFile",    func_NtNotifyChangeDirectoryFile },
    { "NtNotifyChangeMultipleKeys",     func_NtNotifyChangeMultipleKeys },
    { "NtOpenKey",                      func_NtOpenKey },
    { "NtOpenKeyConcurrent",            func_NtOpenKeyConcurrent },
    { "NtOpenKeyDenied",                func_NtOpenKeyDenied },
    { "NtOpenKeyEx",                    func_NtOpenKeyEx },
    { "NtOpenProcess",                  func_NtOpenProcess },
    { "NtOpenProcessImplied",           func_NtOpenProcessImplied },
    { "NtOpenProcessProtected",         func_NtOpenProcessProtected },
    { "PerflibTextKeyOpen", func_PerflibTextKeyOpen },
    { "NtOpenProcessToken",             func_NtOpenProcessToken },
    { "NtOpenSection",                  func_NtOpenSection },
    { "NtOpenThread",                   func_NtOpenThread },
    { "NtOpenThreadToken",              func_NtOpenThreadToken },
    { "NtProtectOldProtection",         func_NtProtectOldProtection },
    { "NtProtectVirtualMemory",         func_NtProtectVirtualMemory },
    { "ProtectMappedView",              func_ProtectMappedView },
    { "ProtectMappedViewRace",          func_ProtectMappedViewRace },
    { "ProtectMappedViewReprotect",     func_ProtectMappedViewReprotect },
    { "NtQueryDirectoryFile",           func_NtQueryDirectoryFile },
    { "NtQueryDirectoryFileEx",         func_NtQueryDirectoryFileEx },
    { "DefineDosDevice",                func_DefineDosDevice },
    { "NtFlushBuffersFile",             func_NtFlushBuffersFile },
    { "NtFsControlFilePipe",            func_NtFsControlFilePipe },
    { "NpfsServerEndInstance",          func_NpfsServerEndInstance },
    { "NtFlushVirtualMemory",           func_NtFlushVirtualMemory },
    { "NtEaFile",                       func_NtEaFile },
    { "VolumeControlCodes",             func_VolumeControlCodes },
    { "IoctlAllowlist",                 func_IoctlAllowlist },
    { "ScsiPassThrough",                func_ScsiPassThrough },
    { "DiskPortAccess",                 func_DiskPortAccess },
    { "NtQueryInformationFile",         func_NtQueryInformationFile },
    { "NtQueryInformationFileNormalizedName", func_NtQueryInformationFileNormalizedName },
    { "NtOpenFileBackupIntent", func_NtOpenFileBackupIntent },
    { "NtQueryInformationProcess",      func_NtQueryInformationProcess },
    { "NtQueryInformationThread",       func_NtQueryInformationThread },
    { "NtQueryInformationToken",        func_NtQueryInformationToken },
    { "NtQueryKey",                     func_NtQueryKey },
    { "NtSetInformationKey",            func_NtSetInformationKey },
    { "NtQueryDirectoryObject",         func_NtQueryDirectoryObject },
    { "NtQueryObject",                  func_NtQueryObject },
    { "NtQueryOpenSubKeys",             func_NtQueryOpenSubKeys },
    { "NtOpenSubKeysRace",              func_NtOpenSubKeysRace },
    { "NtOpenCreateRace",               func_NtOpenCreateRace },
    { "NtQueryWnfStateData",           func_NtQueryWnfStateData },
    { "NtAlertThreadByThreadId",       func_NtAlertThreadByThreadId },
    { "NtAllocateReserveObject",       func_NtAllocateReserveObject },
    { "NtWaitCompletionPacket",         func_NtWaitCompletionPacket },
    { "NtSetIoCompletionEx",            func_NtSetIoCompletionEx },
    { "NtRemoveIoCompletionTerminate",  func_NtRemoveIoCompletionTerminate },
    { "NtQueryObjectHandleFlags",       func_NtQueryObjectHandleFlags },
    { "NtQueryObjectLongName",          func_NtQueryObjectLongName },
    { "NtQueryOutputPointers",          func_NtQueryOutputPointers },
    { "NtOpenKeyTransacted",           func_NtOpenKeyTransacted },
    { "DefaultFileDescriptor", func_DefaultFileDescriptor },
    { "NtQuerySecurityObject", func_NtQuerySecurityObject },
    { "NtQuerySection",                 func_NtQuerySection },
    { "NtQuerySystemEnvironmentValue",  func_NtQuerySystemEnvironmentValue },
    { "NtQuerySystemHandleList",        func_NtQuerySystemHandleList },
    { "NtQueryInformationAtom_Buffers", func_NtQueryInformationAtom_Buffers },
    { "NtSetInformationToken_PrimaryGroup", func_NtSetInformationToken_PrimaryGroup },
    { "NtQuerySystemHandleListLow", func_NtQuerySystemHandleListLow },
    { "NtQuerySystemProcessList",       func_NtQuerySystemProcessList },
    { "NtQuerySystemProcessListLow",    func_NtQuerySystemProcessListLow },
    { "NtQuerySystemModuleList",        func_NtQuerySystemModuleList },
    { "NtQuerySystemModuleListLow",     func_NtQuerySystemModuleListLow },
    { "NtQuerySystemModuleListEx",      func_NtQuerySystemModuleListEx },
    { "NtQuerySystemHandleListIdentification", func_NtQuerySystemHandleListIdentification },
    { "NtQuerySystemHandleListIdentificationWorker", func_NtQuerySystemHandleListIdentificationWorker },
    { "NtQuerySystemModuleListIdentification", func_NtQuerySystemModuleListIdentification },
    { "NtQuerySystemModuleListIdentificationWorker", func_NtQuerySystemModuleListIdentificationWorker },
    { "NtQuerySystemHandleTypeIndex",   func_NtQuerySystemHandleTypeIndex },
    { "NtQuerySystemInformation",       func_NtQuerySystemInformation },
    { "NtQuerySystemTime",              func_NtQuerySystemTime },
    { "RtlCreateProcessReflection", func_RtlCreateProcessReflection },
    { "NtQuerySecurityAttributesToken", func_NtQuerySecurityAttributesToken },
    { "NtConvertBetweenAuxiliaryCounterAndPerformanceCounter", func_NtConvertBetweenAuxiliaryCounterAndPerformanceCounter },
    { "NtSetInformationVirtualMemory", func_NtSetInformationVirtualMemory },
    { "NtQuerySystemProcessorPerformance", func_NtQuerySystemProcessorPerformance },
    { "NtQuerySystemProcessInformationTail", func_NtQuerySystemProcessInformationTail },
    { "NtQueryValueKey",                func_NtQueryValueKey },
    { "NtRegistryServices",             func_NtRegistryServices },
    { "NtRegisterThreadTerminatePort",  func_NtRegisterThreadTerminatePort },
    { "NtQueryVirtualMemory",           func_NtQueryVirtualMemory },
    { "NtQueryVirtualMemoryRegion",     func_NtQueryVirtualMemoryRegion },
    { "NtQueryVolumeInformationFile",   func_NtQueryVolumeInformationFile },
    { "NtRaiseHardErrorMode",           func_NtRaiseHardErrorMode },
    { "NtReadFile",                     func_NtReadFile },
    { "NtRestoreKey",                   func_NtRestoreKey },
    { "NtSaveKey",                      func_NtSaveKey},
    { "NtSaveMergedKeys",               func_NtSaveMergedKeys },
    { "NtSetDefaultLocale",             func_NtSetDefaultLocale },
    { "NtWmiDataDevice",                func_NtWmiDataDevice },
    { "NtSetInformationDebugObject",   func_NtSetInformationDebugObject },
    { "NtQueryInformationProcess_DebugObject", func_NtQueryInformationProcess_DebugObject },
    { "NtSetInformationFile",           func_NtSetInformationFile },
    { "NtSetInformationProcess",        func_NtSetInformationProcess },
    { "NtSetInformationThread",         func_NtSetInformationThread },
    { "NtSetInformationToken",          func_NtSetInformationToken },
    { "NtTokenPseudoHandles",          func_NtTokenPseudoHandles },
    { "NtTokenQueryParity",            func_NtTokenQueryParity },
    { "NtSetLdtEntries",                func_NtSetLdtEntries },
    { "NtSetSecurityObject_Device",     func_NtSetSecurityObject_Device },
    { "NtSetValueKey",                  func_NtSetValueKey},
    { "NtSetVolumeInformationFile",     func_NtSetVolumeInformationFile },
    { "NtStartProfile",                 func_NtStartProfile },
    { "NtSystemInformation",            func_NtSystemInformation },
    { "NtCallerBuffers",                func_NtCallerBuffers },
    { "NtUnloadDriver",                 func_NtUnloadDriver },
    { "NtUnloadKeyBuffer",              func_NtUnloadKeyBuffer },
    { "NtWriteFile",                    func_NtWriteFile },
    { "SeSidCapture",                   func_SeSidCapture },
    { "PagerBasic",                     func_PagerBasic },
    { "RtlAllocateHeap",                func_RtlAllocateHeap },
    { "RtlAtomNameAddress",             func_RtlAtomNameAddress },
    { "RtlBitmapApi",                   func_RtlBitmapApi },
    { "RtlComputePrivatizedDllName_U",  func_RtlComputePrivatizedDllName_U },
    { "RtlConditionVariable",           func_RtlConditionVariable },
    { "RtlCopyMappedMemory",            func_RtlCopyMappedMemory },
    { "RtlCriticalSection",             func_RtlCriticalSection },
    { "RtlCriticalSectionRace",         func_RtlCriticalSectionRace },
    { "RtlCriticalSectionTimeout",      func_RtlCriticalSectionTimeout },
    { "RtlDebugInformation",            func_RtlDebugInformation },
    { "RtlDeleteAce",                   func_RtlDeleteAce },
    { "RtlDetermineDosPathNameType",    func_RtlDetermineDosPathNameType },
    { "RtlDosApplyFileIsolationRedirection_LoadFrom",
      func_RtlDosApplyFileIsolationRedirection_LoadFrom },
    { "RtlDosApplyFileIsolationRedirection_Ustr", func_RtlDosApplyFileIsolationRedirection_Ustr },
    { "RtlDoesFileExists",              func_RtlDoesFileExists },
    { "RtlDosPathNameToNtPathName_PebLock", func_RtlDosPathNameToNtPathName_PebLock },
    { "RtlDosPathNameToNtPathName_U",   func_RtlDosPathNameToNtPathName_U },
    { "RtlDosSearchPath_U",             func_RtlDosSearchPath_U },
    { "RtlDosSearchPath_Ustr",          func_RtlDosSearchPath_Ustr },
    { "RtlFailFast",                    func_RtlFailFast },
    { "RtlFirstFreeAce",                func_RtlFirstFreeAce },
    { "RtlFindMessage",                 func_RtlFindMessage },
    { "RtlGenerate8dot3Name",           func_RtlGenerate8dot3Name },
    { "RtlGenericTable",                func_RtlGenericTable },
    { "RtlGetFullPathName_U",           func_RtlGetFullPathName_U },
    { "RtlGetFullPathName_UEx",         func_RtlGetFullPathName_UEx },
    { "RtlGetFullPathName_Ustr",        func_RtlGetFullPathName_Ustr },
    { "RtlGetFullPathName_UstrEx",      func_RtlGetFullPathName_UstrEx },
    { "RtlGetLengthWithoutLastFullDosOrNtPathElement", func_RtlGetLengthWithoutLastFullDosOrNtPathElement },
    { "RtlGetLengthWithoutTrailingPathSeperators", func_RtlGetLengthWithoutTrailingPathSeperators },
    { "RtlGetLongestNtPathLength",      func_RtlGetLongestNtPathLength },
    { "RtlGetNtProductType",            func_RtlGetNtProductType },
    { "RtlGetProcessHeaps",             func_RtlGetProcessHeaps },
    { "RtlGrowableFunctionTable",       func_RtlGrowableFunctionTable },
    { "RtlGetProductInfo",              func_RtlGetProductInfo },
    { "RtlGetUnloadEventTrace",         func_RtlGetUnloadEventTrace },
    { "RtlPlaceholderCompatibilityMode", func_RtlPlaceholderCompatibilityMode },
    { "RtlHandle",                      func_RtlHandle },
    { "RtlHeapChurn",                   func_RtlHeapChurn },
    { "RtlHeapCompact",                 func_RtlHeapCompact },
    { "RtlHeapDecommit",                func_RtlHeapDecommit },
    { "RtlHeapExtendReuse",             func_RtlHeapExtendReuse },
    { "RtlHeapLargeFree",               func_RtlHeapLargeFree },
    { "RtlHeapFrontEnd",                func_RtlHeapFrontEnd },
    { "RtlHeapGrowFail",                func_RtlHeapGrowFail },
    { "RtlHeapSegments",                func_RtlHeapSegments },
    { "RtlHeapMaxBlock",                func_RtlHeapMaxBlock },
    { "RtlHeapSweep",                   func_RtlHeapSweep },
    { "RtlHeapTailCheck",               func_RtlHeapTailCheck },
    { "RtlHeapValidate",                func_RtlHeapValidate },
    { "RtlImageDirectoryEntryToData",   func_RtlImageDirectoryEntryToData },
    { "RtlValidateHeap",                func_RtlValidateHeap },
    { "RtlImageRvaToVa",                func_RtlImageRvaToVa },
    { "RtlInitializeNtUserPfn",         func_RtlInitializeNtUserPfn },
    { "RtlInitializeSidEx",         func_RtlInitializeSidEx },
    { "RtlIntSafe",                     func_RtlIntSafe },
    { "RtlIsNameInExpression",          func_RtlIsNameInExpression},
    { "RtlIsEcCode",                    func_RtlIsEcCode },
    { "RtlIsNameLegalDOS8Dot3",         func_RtlIsNameLegalDOS8Dot3 },
    { "RtlLocale",                      func_RtlLocale },
    { "RtlMemIoResource",               func_RtlMemIoResource },
    { "RtlMemoryStream",                func_RtlMemoryStream },
    { "RtlMultipleAllocateHeap",        func_RtlMultipleAllocateHeap },
    { "RtlNtPathNameToDosPathName",     func_RtlNtPathNameToDosPathName },
    { "RtlNtStatusToDosError",          func_RtlNtStatusToDosError },
    { "RtlpApplyLengthFunction",        func_RtlpApplyLengthFunction },
    { "RtlpEnsureBufferSize",           func_RtlpEnsureBufferSize },
    { "RtlQueryEnvironmentVariable",    func_RtlQueryEnvironmentVariable },
    { "RtlQueryEnvironmentVariable_U",  func_RtlQueryEnvironmentVariable_U },
    { "RtlQueryProcessDebugModules",    func_RtlQueryProcessDebugModules },
    { "RtlQueryRegistryValues",         func_RtlQueryRegistryValues },
    { "RtlDeriveCapabilitySidsFromName", func_RtlDeriveCapabilitySidsFromName },
    { "RtlQueryPerformanceCounter",     func_RtlQueryPerformanceCounter },
    { "RtlQueryTimeZoneInformation",    func_RtlQueryTimeZoneInformation },
    { "RtlSetTimeZoneInformation",      func_RtlSetTimeZoneInformation },
    { "RtlReAllocateHeap",              func_RtlReAllocateHeap },
    { "RtlRegisterWaitThread",          func_RtlRegisterWaitThread },
    { "RtlRemovePrivileges",            func_RtlRemovePrivileges },
    { "RtlRetrieveNtUserPfn",         func_RtlRetrieveNtUserPfn },
    { "RtlSRWLock",                     func_RtlSRWLock },
    { "RtlSRWLockStress",               func_RtlSRWLockStress },
    { "RtlSRWLockThroughput",          func_RtlSRWLockThroughput },
    { "RtlSRWLockWait",                 func_RtlSRWLockWait },
    { "RtlUnhandledExceptionFilter",    func_RtlUnhandledExceptionFilter },
    { "RtlUnwindExConsolidate",         func_RtlUnwindExConsolidate },
    { "RtlUnicodeStringToAnsiSize",     func_RtlxUnicodeStringToAnsiSize }, /* For some reason, starting test name with Rtlx hides it */
    { "RtlUnicodeStringToAnsiString",   func_RtlUnicodeStringToAnsiString },
    { "SectionMapExArguments", func_SectionMapExArguments },
    { "RtlUnicodeStringToCountedOemString", func_RtlUnicodeStringToCountedOemString },
    { "RtlUnicodeStringToOemSize",      func_RtlxUnicodeStringToOemSize },
    { "RtlUTF8",                        func_RtlUTF8 },
    { "RtlUnicodeToOemN",               func_RtlUnicodeToOemN },
    { "RtlUnwindIndirect",              func_RtlUnwindIndirect },
    { "RtlUpcaseUnicodeStringToCountedOemString", func_RtlUpcaseUnicodeStringToCountedOemString },
    { "RtlValidateUnicodeString",       func_RtlValidateUnicodeString },
    { "RtlNullAcl",                    func_RtlNullAcl },
    { "RtlStringSdBounds",              func_RtlStringSdBounds },
    { "RtlVerifyVersionInfo",           func_RtlVerifyVersionInfo },
    { "RtlWaitOnAddress",               func_RtlWaitOnAddress },
    { "FaultContext",                   func_FaultContext },
    { "FpuStateSwitch",                 func_FpuStateSwitch },
    { "PageFaultAddress",               func_PageFaultAddress },
    { "SectionFaultCost",               func_SectionFaultCost },
    { "SectionImageProtectCopy",        func_SectionImageProtectCopy },
    { "SectionPageLeak",                func_SectionPageLeak },
    { "SectionSharedImagePages",        func_SectionSharedImagePages },
    { "SectionSparseChild",             func_SectionSparseChild },
    { "SectionSparseCommitLimit",       func_SectionSparseCommitLimit },
    { "SectionSparseStore",             func_SectionSparseStore },
    { "SectionViewConcurrentFile",      func_SectionViewConcurrentFile },
    { "SectionViewConcurrentCopy",      func_SectionViewConcurrentCopy },
    { "SectionViewConcurrentGuard",     func_SectionViewConcurrentGuard },
    { "SectionViewGuardPageOut",        func_SectionViewGuardPageOut },
    { "SectionViewGuardTouch",          func_SectionViewGuardTouch },
    { "SectionViewProtect",             func_SectionViewProtect },
    { "SectionViewProtectModifiers",    func_SectionViewProtectModifiers },
    { "SectionViewRegionsFile",         func_SectionViewRegionsFile },
    { "SectionViewRegionsImage",        func_SectionViewRegionsImage },
    { "SectionViewRegionsPagefile",     func_SectionViewRegionsPagefile },
    { "SectionViewRegionsStep",         func_SectionViewRegionsStep },
    { "SectionVirtualLockLeak",         func_SectionVirtualLockLeak },
    { "SharedDllPageOut",               func_SharedDllPageOut },
    { "StackGuardCommitLimit",          func_StackGuardCommitLimit },
    { "StackDeepRecursion",             func_StackDeepRecursion },
    { "BadSegmentFault",                func_BadSegmentFault },
    { "ExceptionInfoLeak",              func_ExceptionInfoLeak },
    { "X87Fault",                       func_X87Fault },
    { "RaiseExceptionLeak",             func_RaiseExceptionLeak },
    { "StackOverflow",                  func_StackOverflow },
    { "StackOverflowThread",            func_StackOverflowThread },
    { "SystemCallStubs",                func_SystemCallStubs },
    { "strcpy_s",                       func_strcpy_s },
    { "SystemDllTls",                   func_SystemDllTls },
    { "TimerResolution",                func_TimerResolution },
    { "UserModeException",              func_UserModeException },
    { "VectoredHandlerChurn",           func_VectoredHandlerChurn },
    { "ModuleRangeTable",               func_ModuleRangeTable },
    { "StackOverflowDispatch",          func_StackOverflowDispatch },
    { "StackOverflowHeap",              func_StackOverflowHeap },
    { "NtFlushBuffersFileEx",           func_NtFlushBuffersFileEx },
    { "NtGetCurrentProcessorNumberEx",  func_NtGetCurrentProcessorNumberEx },
    { "RamdiskAccess",                  func_RamdiskAccess },
    { "RtlCrc64",                       func_RtlCrc64 },
    { "RtlExtractBitMap",               func_RtlExtractBitMap },
    { "RtlFls",                         func_RtlFls },
    { "RtlGetPreciseTime",              func_RtlGetPreciseTime },
    { "RtlCreateUserThreadReturn",      func_RtlCreateUserThreadReturn },
    { "RtlInitializeContext",           func_RtlInitializeContext },
    { "RtlWow64GetProcessMachines",     func_RtlWow64GetProcessMachines },
    { "ZwQuerySystemInformationEx",     func_ZwQuerySystemInformationEx },
    { "ZeroedPageList",                 func_ZeroedPageList },
#ifdef _M_IX86
    { "RtlUnwind",                      func_RtlUnwind },
#endif
#ifdef _M_AMD64
    { "RtlCaptureContext",              func_RtlCaptureContext },
    { "RtlUnwindEx",                    func_RtlUnwindEx },
    { "RtlVirtualUnwind",               func_RtlVirtualUnwind },
#endif

    { "RtlMapSecurityErrorToNtStatus",  func_RtlMapSecurityErrorToNtStatus },
    { "SacDevice",                      func_SacDevice },
    { 0, 0 }
};

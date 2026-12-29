
# The client side of the service control manager's interface, for the raw calls of NotifyServiceScm
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/svcctl.idl)
# The client side of the event log interface, for the raw calls of EventLogCountedNames
add_rpc_files(client
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/eventlogrpc.idl
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/eventlogrpc.acf)

# The client side of the winreg interface, for the raw calls of WinregStubs
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/winreg.idl)

list(APPEND SOURCE
    AccessCheckAuditAlarm.c
    AccessCheckAuditAlarmArgs.c
    AccessCheckAuditAlarmStress.c
    AccessCheckDifferential.c
    AccessCheckMandatory.c
    AccessCheckNoAccess.c
    AccessCheckWriteRestrictedOwner.c
    AccessCheckGenericAce.c
    AccessCheckMalformedAcl.c
    AccessCheckAppContainer.c
    AccessCheckAppContainerLabel.c
    AppContainerNamespace.c
    AdjustTokenGroupsRows.c
    AdjustTokenPreviousState.c
    AccessCheckObjectTypeList.c
    AddMandatoryAce.c
    RegSaveKeyExFormat.c
    RegSaveKeyBigValue.c
    RegSaveKeyLink.c
    SddlLabelAce.c
    SddlMandatoryLabel.c
    SddlNullAcl.c
    AuditCategories.c
    AuditPolicyQuery.c
    CredProtect.c
    EventAccessArgs.c
    CveEventWrite.c
    DynamicTimeZone.c
    EnumerateTraceGuidsEx.c
    NotifyServiceStatusChange.c
    NotifyServiceMany.c
    NotifyServiceGiveBack.c
    NotifyServiceScm.c
    ServiceRequestChecks.c
    ServiceRequestChecksRefused.c
    ServicePasswordSize.c
    TimeZoneKeys.c
    BuildSecurityDescriptor.c
    NamedPipeSD.c
    OpenProcessTokenSystemSecurity.c
    ConvertStringSidToSid.c
    RegWow64.c
    RegWow64Review.c
    RegWow64RelativeView.c
    OwnerRightsAccess.c
    RestrictedSidsCopy.c
    RestrictedTokenAccess.c
    RestrictedTokenCrypt.c
    CreateService.c
    CreateProcessAsUserToken.c
    CreateProcessAsUserRights.c
    CreateProcessAsUserTokenSd.c
    CreateProcessAsUserDefaultDacl.c
    CreateProcessWithLogon.c
    CreateProcessWithToken.c
    CreateEnvironmentBlockProfile.c
    CreateEnvironmentBlockSession.c
    CloseTrace.c
    DuplicateTokenEx.c
    EnableTraceEx2.c
    EncryptFile.c
    eventlog.c
    eventlog_full.c
    EventLogSecurityAccess.c
    EventLogCallerAccess.c
    EventLogCountedNames.c
    EventLogErrorPort.c
    EventLogNullNames.c
    WinregStubs.c
    ReportEventNullArray.c
    ReportEventNullStrings.c
    AnonymousLocalServers.c
    AnonymousTokenRows.c
    ShutdownCallsPrivilege.c
    ShutdownExitCode.c
    LookupPrivilegeImpersonated.c
    EventRegister.c
    EventProvider.c
    EventSetInformation.c
    GetSecurityInfoSaclReopen.c
    GetSecurityInfoSequence.c
    ObjectLockStress.c
    ObjectOwner.c
    KeyCreateIntegrity.c
    OpenThreadTokenLeak.c
    Hash.c
    CryptSimd.c
    HKEY_CLASSES_ROOT.c
    GetUserNameImpersonated.c
    ImpersonateRestrictedToken.c
    IsTextUnicode.c
    LockServiceDatabase.c
    InheritedAceFlags.c
    RegKeyProtectedReport.c
    LabelAutoInherit.c
    LabelRelabel.c
    LookupPrivilegeNames.c
    ThreadTokenIdentificationOpen.c
    TokenIncreaseWorkingSet.c
    LookupAccountSidCaller.c
    LookupAccountSidPackages.c
    LogonUser.c
    LogonUserCleartext.c
    LogonUserServiceSecret.c
    LogonUserSession.c
    LogonUserTypes.c
    LogonUserAccountState.c
    LogonUserBlankPassword.c
    AccountLockout.c
    SddlSidAliases.c
    LogonUserUserRights.c
    LsaCountedRefusals.c
    LsaDomainNameCounted.c
    LsaLookupCounts.c
    LsaLookupNameSplit.c
    LsaLookupLeak.c
    LsaLookupHandles.c
    LsaLookupNamesUnmapped.c
    LsaPolicyInfoLeak.c
    LsassLeak.c
    LsassServerLeak.c
    LsaLogonUserFailure.c
    LsaLogonUserLocalGroups.c
    LsaClientAccess.c
    LsaDeleteHandle.c
    LsaPortClients.c
    LsaRemoveAccountRights.c
    LsaPrivateDataCaller.c
    LsaCreateSecretResult.c
    LsaPrivilegeNameCounted.c
    LsaSubmitLength.c
    LsaLogonUserS4U.c
    LsaTrustedClientToken.c
    LsaManageSidNameMapping.c
    LsaSecretStorage.c
    LsaSecretNameCounted.c
    ServiceAccountPassword.c
    MandatoryLabelOpen.c
    TokenDuplicateLimit.c
    ProcessThreadLabel.c
    ProcessTokenCopy.c
    QueryServiceConfig.c
    QueryServiceConfig2.c
    QueryServiceObjectSecurity.c
    RegConcurrentWrite.c
    RegCreateDeleteStress.c
    RegClosedKeysDrain.c
    RegCreateKeyEx.c
    RegCreateKeyTransacted.c
    RegDeleteTreeOpenHandles.c
    RegEnumKey.c
    RegEnumKeyClass.c
    RegEnumValueW.c
    RegValueLookup.c
    RegFlushKey.c
    RegFreedCells.c
    RegNotifyChangeKeyValue.c
    RegNotifyLeak.c
    RegLoadCraftedHive.c
    RegBigData.c
    RegLoadKey.c
    RegOpenKeyExW.c
    RegPerformanceData.c
    InitiateShutdown.c
    RegMaxValueDataLen.c
    RegHiveFiles.c
    RegRestoreKey.c
    RegQueryInfoKey.c
    RegQueryValueExW.c
    RegViewIEVersion.c
    RegQueryMultipleValues.c
    RegKeyNameCase.c
    RegLoadAppKey.c
    RegRenameKey.c
    RegHiveKeyControl.c
    RegAuditShare.c
    RegEnforceGaps.c
    RegEnforceTransition.c
    RegHiveRootStamp.c
    RegOpenCurrentUserToken.c
    RegSdTemplates.c
    RegSecurity.c
    RegSecurityEnforce.c
    RegSecurityQuerySet.c
    RegSharedKeyName.c
    RestrictedWorkerToken.c
    KnownDllsRestricted.c
    RegGetValue.c
    RtlEncryptMemory.c
    RtlGenRandom.c
    KsecDeviceOutput.c
    RngCallersFailure.c
    RngKnownAnswer.c
    SaferIdentifyLevel.c
    FileInheritedAce.c
    TokenDenyOnlyAttributes.c
    TokenFilteredFlags.c
    TokenCreateLabel.c
    TokenDefaultDacl.c
    TokenElevation.c
    TokenIntegrity.c
    TraverseRestricted.c
    TokenLogonSid.c
    WorkingSetMinimumToken.c
    WriteRestrictedToken.c
    WellKnownSidTypes.c
    TokenQueryParity.c
    OpenProcessTokenLimited.c
    ScmContextHandleKinds.c
    SecondaryLogonDesktop.c
    ServiceAccessCheck.c
    ServiceArgs.c
    ServiceControlLock.c
    ServiceControllerQuery.c
    ServiceHostProcessAccess.c
    ServiceDependency.c
    ServiceEnv.c
    ServiceFailureActions.c
    ServiceRecovery.c
    ServiceScreenDC.c
    ServiceManagerSecurity.c
    ServiceSetOwner.c
    ServiceSid.c
    ServiceVirtualAccount.c
    ServiceNetwork.c
    SetEntriesInAclOld.c
    SetPrivateObjectSecurityEx.c
    SetSecurityGenericMap.c
    SetSecurityTypeMask.c
    SetSecurityInfoKey.c
    SetSecurityInfoKeyInherit.c
    SetSecurityInfoSplit.c
    RegistryRestrictedOpen.c
    SetNamedSecurityInfoInherit.c
    SetNamedSecurityInfoPropagate.c
    SddlRights.c
    SddlSids.c
    ServiceProcess.c
    ServiceInheritOnlyGeneric.c
    ServiceSharedToken.c
    ServiceProcessIdentity.c
    ServiceQuickStop.c
    ServiceStartPending.c
    ServiceTokenSd.c
    SystemVolumeRootControl.c
    ProcessSecurityImpersonating.c
    TokenAdminQuery.c
    ServiceSidToken.c
    PerfCounterValues.c
    PerfProvider.c
    ServiceStructLayout.c
    ServiceTriggerPrivileges.c
    SecurityAccessMask.c
    Win10Exports.c
    TreeSetNamedSecurityInfo.c
    ControlServiceEx.c
    ServiceLoadedDriverStatus.c
    LsaLookupSids2.c
    svchlp.c)

list(APPEND PCH_SKIP_SOURCE
    NotifyServiceScmRpc.c
    ServiceRequestChecksRpc.c
    ScmContextHandleKindsRpc.c
    EventLogNamesRpc.c
    WinregStubsRpc.c
    ${CMAKE_CURRENT_BINARY_DIR}/winreg_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/svcctl_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/eventlogrpc_c.c
    Saferi.c
    testlist.c)

add_executable(advapi32_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(advapi32_apitest wine evtlib cryptlib ${PSEH_LIB})
set_module_type(advapi32_apitest win32cui)
add_importlibs(advapi32_apitest advapi32 user32 gdi32 iphlpapi ws2_32 netapi32 userenv rpcrt4 msvcrt kernel32 ntdll)
add_pch(advapi32_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET advapi32_apitest)

add_executable(restrictedworker_child restrictedworker_child.c)
set_module_type(restrictedworker_child win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(restrictedworker_child advapi32 msvcrt kernel32)
add_dependencies(advapi32_apitest restrictedworker_child)
add_rostests_file(TARGET restrictedworker_child)

add_executable(knowndlls_child knowndlls_child.c)
set_module_type(knowndlls_child win32cui ENTRYPOINT ChildEntry 0)
add_importlibs(knowndlls_child kernel32)
add_dependencies(advapi32_apitest knowndlls_child)
add_rostests_file(TARGET knowndlls_child)

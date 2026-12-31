
#define STANDALONE
#include <apitest.h>

extern void func_AccessCheckAuditAlarm(void);
extern void func_AccessCheckAuditAlarmArgs(void);
extern void func_AccessCheckAuditAlarmStress(void);
extern void func_AccessCheckDifferential(void);
extern void func_AccessCheckMandatory(void);
extern void func_AccessCheckNoAccess(void);
extern void func_AccessCheckWriteRestrictedOwner(void);
extern void func_AccessCheckGenericAce(void);
extern void func_AccessCheckMalformedAcl(void);
extern void func_AccessCheckAppContainer(void);
extern void func_AccessCheckAppContainerLabel(void);
extern void func_AppContainerNamespace(void);
extern void func_AdjustTokenGroupsRows(void);
extern void func_AdjustTokenPreviousState(void);
extern void func_AccessCheckObjectTypeList(void);
extern void func_AddMandatoryAce(void);
extern void func_RegSaveKeyExFormat(void);
extern void func_RegSaveKeyBigValue(void);
extern void func_RegSaveKeyLink(void);
extern void func_ShutdownCallsPrivilege(void);
extern void func_ShutdownExitCode(void);
extern void func_SddlLabelAce(void);
extern void func_SddlMandatoryLabel(void);
extern void func_SddlNullAcl(void);
extern void func_AuditCategories(void);
extern void func_AuditPolicyQuery(void);
extern void func_CredProtect(void);
extern void func_EventAccessArgs(void);
extern void func_CveEventWrite(void);
extern void func_DynamicTimeZone(void);
extern void func_EnumerateTraceGuidsEx(void);
extern void func_NotifyServiceMany(void);
extern void func_NotifyServiceManyLong(void);
extern void func_NotifyServiceGiveBack(void);
extern void func_NotifyServiceScm(void);
extern void func_ServiceRequestChecks(void);
extern void func_ServiceRequestChecksRefused(void);
extern void func_ServicePasswordSize(void);
extern void func_NotifyServiceStatusChange(void);
extern void func_TimeZoneKeys(void);
extern void func_PerfCounterValues(void);
extern void func_BuildSecurityDescriptor(void);
extern void func_NamedPipeSD(void);
extern void func_OpenProcessTokenSystemSecurity(void);
extern void func_ConvertStringSidToSid(void);
extern void func_CreateService(void);
extern void func_CreateProcessAsUserToken(void);
extern void func_CreateProcessAsUserRights(void);
extern void func_CreateProcessAsUserTokenSd(void);
extern void func_CreateProcessAsUserDefaultDacl(void);
extern void func_CreateProcessWithLogon(void);
extern void func_CreateProcessWithToken(void);
extern void func_CreateEnvironmentBlockProfile(void);
extern void func_CreateEnvironmentBlockSession(void);
extern void func_CloseTrace(void);
extern void func_DuplicateTokenEx(void);
extern void func_EnableTraceEx2(void);
extern void func_EncryptFile(void);
extern void func_eventlog_supp(void);
extern void func_eventlog_full(void);
extern void func_EventLogSecurityAccess(void);
extern void func_EventLogBackupRecords(void);
extern void func_EventLogCallerAccess(void);
extern void func_EventLogCountedNames(void);
extern void func_EventLogErrorPort(void);
extern void func_EventLogNullNames(void);
extern void func_ReportEventNullArray(void);
extern void func_ReportEventNullStrings(void);
extern void func_AnonymousLocalServers(void);
extern void func_AnonymousTokenRows(void);
extern void func_LookupPrivilegeImpersonated(void);
extern void func_EventRegister(void);
extern void func_EventProvider(void);
extern void func_EventSetInformation(void);
extern void func_EventSetInformationFault(void);
extern void func_GetSecurityInfoSaclReopen(void);
extern void func_GetSecurityInfoSequence(void);
extern void func_ObjectLockStress(void);
extern void func_ObjectOwner(void);
extern void func_KeyCreateIntegrity(void);
extern void func_KsecDeviceOutput(void);
extern void func_OpenThreadTokenLeak(void);
extern void func_OwnerRightsAccess(void);
extern void func_Hash(void);
extern void func_CryptSimd(void);
extern void func_HKEY_CLASSES_ROOT(void);
extern void func_GetUserNameImpersonated(void);
extern void func_ImpersonateRestrictedToken(void);
extern void func_IsTextUnicode(void);
extern void func_LockServiceDatabase(void);
extern void func_InheritedAceFlags(void);
extern void func_RegKeyProtectedReport(void);
extern void func_LabelAutoInherit(void);
extern void func_LabelRelabel(void);
extern void func_LookupPrivilegeNames(void);
extern void func_ThreadTokenIdentificationOpen(void);
extern void func_TokenIncreaseWorkingSet(void);
extern void func_LookupAccountSidCaller(void);
extern void func_LookupAccountSidPackages(void);
extern void func_LogonUser(void);
extern void func_LogonUserCleartext(void);
extern void func_LogonUserServiceSecret(void);
extern void func_LogonUserSession(void);
extern void func_LogonUserTypes(void);
extern void func_LogonUserAccountState(void);
extern void func_LogonUserBlankPassword(void);
extern void func_AccountLockout(void);
extern void func_SddlSidAliases(void);
extern void func_LogonUserUserRights(void);
extern void func_LsaLogonSession(void);
extern void func_LsaTrustedClientToken(void);
extern void func_LsaCountedRefusals(void);
extern void func_LsaDomainNameCounted(void);
extern void func_LsaLookupCounts(void);
extern void func_LsaLookupNameSplit(void);
extern void func_LsaLookupLeak(void);
extern void func_LsaLookupHandles(void);
extern void func_LsaLookupNamesUnmapped(void);
extern void func_LsaPolicyInfoLeak(void);
extern void func_LsassLeak(void);
extern void func_LsassServerLeak(void);
extern void func_LsaLogonUserFailure(void);
extern void func_LsaLogonUserLocalGroups(void);
extern void func_LsaClientAccess(void);
extern void func_LsaDeleteHandle(void);
extern void func_LsaPortClients(void);
extern void func_LsaRemoveAccountRights(void);
extern void func_LsaPrivateDataCaller(void);
extern void func_LsaCreateSecretResult(void);
extern void func_LsaPrivilegeNameCounted(void);
extern void func_LsaSubmitLength(void);
extern void func_LsaLogonUserS4U(void);
extern void func_LsaManageSidNameMapping(void);
extern void func_LsaSecretStorage(void);
extern void func_LsaSecretNameCounted(void);
extern void func_ServiceAccountPassword(void);
extern void func_NetUserChangePassword(void);
extern void func_MandatoryLabelOpen(void);
extern void func_TokenDuplicateLimit(void);
extern void func_ProcessThreadLabel(void);
extern void func_ProcessTokenCopy(void);
extern void func_SuspendedChildToken(void);
extern void func_QueryServiceConfig(void);
extern void func_QueryServiceConfig2(void);
extern void func_QueryServiceObjectSecurity(void);
extern void func_RegConcurrentWrite(void);
extern void func_RegCreateDeleteStress(void);
extern void func_RegClosedKeysDrain(void);
extern void func_RegCreateKeyEx(void);
extern void func_RegCreateKeyTransacted(void);
extern void func_RegDeleteTreeOpenHandles(void);
extern void func_RegEnumKey(void);
extern void func_RegEnumKeyClass(void);
extern void func_RegEnumKeyClasses(void);
extern void func_RegEnumValueW(void);
extern void func_RegValueLookup(void);
extern void func_RegFlushKey(void);
extern void func_RegFreedCells(void);
extern void func_RegNotifyChangeKeyValue(void);
extern void func_RegNotifyLeak(void);
extern void func_RegLoadCraftedHive(void);
extern void func_RegBigData(void);
extern void func_RegLoadKeyBadBinSize(void);
extern void func_RegLoadKeyBadSecondBin(void);
extern void func_RegLoadKeyUnloadPool(void);
extern void func_RegLoadKeyZeroBin(void);
extern void func_RegLoadKeyZeroCell(void);
extern void func_RegOpenKeyExW(void);
extern void func_RegOpenKeyFailed(void);
extern void func_RegOverridePredefKey(void);
extern void func_PerfProvider(void);
extern void func_RegPerformanceData(void);
extern void func_InitiateShutdown(void);
extern void func_RegMaxValueDataLen(void);
extern void func_RegHiveFiles(void);
extern void func_RegRestoreKey(void);
extern void func_RegQueryInfoKey(void);
extern void func_RegQueryValueExW(void);
extern void func_RegViewIEVersion(void);
extern void func_RegQueryMultipleValues(void);
extern void func_RegKeyNameCase(void);
extern void func_RegLoadAppKey(void);
extern void func_RegRenameKey(void);
extern void func_RegRenameKeyPersist(void);
extern void func_RegRenameKeyStress(void);
extern void func_RegGetValue(void);
extern void func_RegHiveKeyControl(void);
extern void func_RegAuditShare(void);
extern void func_RegEnforceGaps(void);
extern void func_RegEnforceTransition(void);
extern void func_RegHiveRootStamp(void);
extern void func_RegSdTemplates(void);
extern void func_RegOpenCurrentUserToken(void);
extern void func_RegSecurityDump(void);
extern void func_RegSecurityDefaultSd(void);
extern void func_RegSecurityAccess(void);
extern void func_RegSecurityMapping(void);
extern void func_RegSecurityRoundTrip(void);
extern void func_RegSecurityCreate(void);
extern void func_RegSecurityEnforce(void);
extern void func_RegSecurityQuerySet(void);
extern void func_RegSharedKeyName(void);
extern void func_RestrictedWorkerToken(void);
extern void func_KnownDllsRestricted(void);
extern void func_RestrictedSidsCopy(void);
extern void func_RestrictedTokenAccess(void);
extern void func_RestrictedTokenCrypt(void);
extern void func_RtlEncryptMemory(void);
extern void func_RtlGenRandom(void);
extern void func_RtlGenRandomChild(void);
extern void func_KsecUnknownIoctl(void);
extern void func_RngKnownAnswer(void);
extern void func_RngCallersFailure(void);
extern void func_SaferIdentifyLevel(void);
extern void func_FileInheritedAce(void);
extern void func_TokenDenyOnlyAttributes(void);
extern void func_TokenFilteredFlags(void);
extern void func_TokenCreateLabel(void);
extern void func_TokenDefaultDacl(void);
extern void func_TokenElevation(void);
extern void func_TokenIntegrity(void);
extern void func_TraverseRestricted(void);
extern void func_TokenLogonSid(void);
extern void func_WellKnownSidTypes(void);
extern void func_WorkingSetMinimumToken(void);
extern void func_WriteRestrictedToken(void);
extern void func_TokenQueryParity(void);
extern void func_OpenProcessTokenLimited(void);
extern void func_ScmContextHandleKinds(void);
extern void func_SecondaryLogonCaller(void);
extern void func_SecondaryLogonDesktop(void);
extern void func_ServiceAccessCheck(void);
extern void func_ServiceArgs(void);
extern void func_ServiceControlLock(void);
extern void func_ServiceControllerQuery(void);
extern void func_ServiceHandlerNoDispatcher(void);
extern void func_ServiceHostProcessAccess(void);
extern void func_ServiceDeadStart(void);
extern void func_ServiceDependency(void);
extern void func_ServiceDependents(void);
extern void func_ServiceEnv(void);
extern void func_ServiceFailureActions(void);
extern void func_ServiceRecovery(void);
extern void func_ServiceScreenDC(void);
extern void func_ServiceManagerSecurity(void);
extern void func_ServiceSetOwner(void);
extern void func_ServiceSid(void);
extern void func_ServiceVirtualAccount(void);
extern void func_ServiceNetwork(void);
extern void func_SetEntriesInAclOld(void);
extern void func_SetPrivateObjectSecurityEx(void);
extern void func_SetSecurityGenericMap(void);
extern void func_SetSecurityTypeMask(void);
extern void func_SetSecurityInfoKey(void);
extern void func_SetSecurityInfoKeyInherit(void);
extern void func_SetSecurityInfoSplit(void);
extern void func_RegistryRestrictedOpen(void);
extern void func_SetNamedSecurityInfoInherit(void);
extern void func_SetNamedSecurityInfoPropagate(void);
extern void func_SetNamedSecurityInfoPropagatePerf(void);
extern void func_SddlRights(void);
extern void func_SddlSids(void);

extern void func_RegWow64(void);
extern void func_RegWow64Unicode(void);
extern void func_RegWow64Views(void);
extern void func_RegWow64Matrix(void);
extern void func_RegWow64LongName(void);
extern void func_RegWow64SharedLongName(void);
extern void func_RegWow64Volatile(void);
extern void func_RegWow64SharedCreate(void);
extern void func_RegWow64Aliases(void);
extern void func_RegWow64RelativeView(void);
extern void func_ServiceProcess(void);
extern void func_ServiceInheritOnlyGeneric(void);
extern void func_ServiceSharedToken(void);
extern void func_ServiceProcessIdentity(void);
extern void func_ServiceQuickStop(void);
extern void func_ServiceStartPending(void);
extern void func_ServiceTokenSd(void);
extern void func_SystemVolumeRootControl(void);
extern void func_ProcessSecurityImpersonating(void);
extern void func_TokenAdminQuery(void);
extern void func_ServiceSidToken(void);
extern void func_ServiceStructLayout(void);
extern void func_ServiceTriggerPrivileges(void);
extern void func_Saferi(void);
extern void func_SecurityAccessMask(void);
extern void func_Win10Exports(void);
extern void func_TreeSetNamedSecurityInfo(void);
extern void func_ControlServiceEx(void);
extern void func_WinregStubs(void);
extern void func_ServiceLoadedDriverStatus(void);
extern void func_LsaLookupSids2(void);

const struct test winetest_testlist[] =
{
    { "AccessCheckAuditAlarm", func_AccessCheckAuditAlarm },
    { "AccessCheckAuditAlarmArgs", func_AccessCheckAuditAlarmArgs },
    { "AccessCheckAuditAlarmStress", func_AccessCheckAuditAlarmStress },
    { "AccessCheckDifferential", func_AccessCheckDifferential },
    { "AccessCheckMandatory", func_AccessCheckMandatory },
    { "AccessCheckNoAccess", func_AccessCheckNoAccess },
    { "AccessCheckWriteRestrictedOwner", func_AccessCheckWriteRestrictedOwner },
    { "AccessCheckGenericAce", func_AccessCheckGenericAce },
    { "AccessCheckMalformedAcl", func_AccessCheckMalformedAcl },
    { "AccessCheckAppContainer", func_AccessCheckAppContainer },
    { "AccessCheckAppContainerLabel", func_AccessCheckAppContainerLabel },
    { "AppContainerNamespace", func_AppContainerNamespace },
    { "AdjustTokenGroupsRows", func_AdjustTokenGroupsRows },
    { "AdjustTokenPreviousState", func_AdjustTokenPreviousState },
    { "AccessCheckObjectTypeList", func_AccessCheckObjectTypeList },
    { "AddMandatoryAce", func_AddMandatoryAce },
    { "RegSaveKeyExFormat", func_RegSaveKeyExFormat },
    { "RegSaveKeyBigValue", func_RegSaveKeyBigValue },
    { "RegSaveKeyLink", func_RegSaveKeyLink },
    { "ShutdownCallsPrivilege", func_ShutdownCallsPrivilege },
    { "ShutdownExitCode", func_ShutdownExitCode },
    { "SddlLabelAce", func_SddlLabelAce },
    { "SddlMandatoryLabel", func_SddlMandatoryLabel },
    { "SddlNullAcl", func_SddlNullAcl },
    { "AuditCategories", func_AuditCategories },
    { "AuditPolicyQuery", func_AuditPolicyQuery },
    { "CredProtect", func_CredProtect },
    { "EventAccessArgs", func_EventAccessArgs },
    { "CveEventWrite", func_CveEventWrite },
    { "DynamicTimeZone", func_DynamicTimeZone },
    { "EnumerateTraceGuidsEx", func_EnumerateTraceGuidsEx },
    { "NotifyServiceMany", func_NotifyServiceMany },
    { "NotifyServiceManyLong", func_NotifyServiceManyLong },
    { "NotifyServiceGiveBack", func_NotifyServiceGiveBack },
    { "NotifyServiceScm", func_NotifyServiceScm },
    { "ServiceRequestChecks", func_ServiceRequestChecks },
    { "ServiceRequestChecksRefused", func_ServiceRequestChecksRefused },
    { "ServicePasswordSize", func_ServicePasswordSize },
    { "NotifyServiceStatusChange", func_NotifyServiceStatusChange },
    { "TimeZoneKeys", func_TimeZoneKeys },
    { "PerfCounterValues", func_PerfCounterValues },
    { "BuildSecurityDescriptor", func_BuildSecurityDescriptor },
    { "NamedPipeSD", func_NamedPipeSD },
    { "OpenProcessTokenSystemSecurity", func_OpenProcessTokenSystemSecurity },
    { "ConvertStringSidToSid", func_ConvertStringSidToSid },
    { "RegWow64", func_RegWow64 },
    { "RegWow64Unicode", func_RegWow64Unicode },
    { "RegWow64Views", func_RegWow64Views },
    { "RegWow64SharedCreate", func_RegWow64SharedCreate },
    { "RegWow64Matrix", func_RegWow64Matrix },
    { "RegWow64LongName", func_RegWow64LongName },
    { "RegWow64SharedLongName", func_RegWow64SharedLongName },
    { "RegWow64Volatile", func_RegWow64Volatile },
    { "RegWow64Aliases", func_RegWow64Aliases },
    { "RegWow64RelativeView", func_RegWow64RelativeView },
    { "CreateService", func_CreateService },
    { "CreateProcessAsUserToken", func_CreateProcessAsUserToken },
    { "CreateProcessAsUserRights", func_CreateProcessAsUserRights },
    { "CreateProcessAsUserTokenSd", func_CreateProcessAsUserTokenSd },
    { "CreateProcessAsUserDefaultDacl", func_CreateProcessAsUserDefaultDacl },
    { "CreateProcessWithLogon", func_CreateProcessWithLogon },
    { "CreateProcessWithToken", func_CreateProcessWithToken },
    { "CreateEnvironmentBlockProfile", func_CreateEnvironmentBlockProfile },
    { "CreateEnvironmentBlockSession", func_CreateEnvironmentBlockSession },
    { "CloseTrace", func_CloseTrace },
    { "DuplicateTokenEx", func_DuplicateTokenEx },
    { "EnableTraceEx2", func_EnableTraceEx2 },
    { "EncryptFile", func_EncryptFile },
    { "eventlog_supp", func_eventlog_supp },
    { "eventlog_full", func_eventlog_full },
    { "EventLogSecurityAccess", func_EventLogSecurityAccess },
    { "EventLogBackupRecords", func_EventLogBackupRecords },
    { "EventLogCallerAccess", func_EventLogCallerAccess },
    { "EventLogCountedNames", func_EventLogCountedNames },
    { "EventLogErrorPort", func_EventLogErrorPort },
    { "EventLogNullNames", func_EventLogNullNames },
    { "ReportEventNullArray", func_ReportEventNullArray },
    { "ReportEventNullStrings", func_ReportEventNullStrings },
    { "AnonymousLocalServers", func_AnonymousLocalServers },
    { "AnonymousTokenRows", func_AnonymousTokenRows },
    { "LookupPrivilegeImpersonated", func_LookupPrivilegeImpersonated },
    { "EventRegister", func_EventRegister },
    { "EventProvider", func_EventProvider },
    { "EventSetInformation", func_EventSetInformation },
    { "EventSetInformationFault", func_EventSetInformationFault },
    { "GetSecurityInfoSaclReopen", func_GetSecurityInfoSaclReopen },
    { "GetSecurityInfoSequence", func_GetSecurityInfoSequence },
    { "ObjectLockStress", func_ObjectLockStress },
    { "ObjectOwner", func_ObjectOwner },
    { "KeyCreateIntegrity", func_KeyCreateIntegrity },
    { "KsecDeviceOutput", func_KsecDeviceOutput },
    { "OpenThreadTokenLeak", func_OpenThreadTokenLeak },
    { "OwnerRightsAccess", func_OwnerRightsAccess },
    { "Hash", func_Hash },
    { "CryptSimd", func_CryptSimd },
    { "HKEY_CLASSES_ROOT", func_HKEY_CLASSES_ROOT },
    { "GetUserNameImpersonated", func_GetUserNameImpersonated },
    { "ImpersonateRestrictedToken", func_ImpersonateRestrictedToken },
    { "IsTextUnicode" , func_IsTextUnicode },
    { "LockServiceDatabase" , func_LockServiceDatabase },
    { "InheritedAceFlags", func_InheritedAceFlags },
    { "RegKeyProtectedReport", func_RegKeyProtectedReport },
    { "LabelAutoInherit", func_LabelAutoInherit },
    { "LabelRelabel", func_LabelRelabel },
    { "LookupPrivilegeNames", func_LookupPrivilegeNames },
    { "ThreadTokenIdentificationOpen", func_ThreadTokenIdentificationOpen },
    { "TokenIncreaseWorkingSet", func_TokenIncreaseWorkingSet },
    { "LookupAccountSidCaller", func_LookupAccountSidCaller },
    { "LookupAccountSidPackages", func_LookupAccountSidPackages },
    { "LogonUser", func_LogonUser },
    { "LogonUserCleartext", func_LogonUserCleartext },
    { "LogonUserServiceSecret", func_LogonUserServiceSecret },
    { "LogonUserSession", func_LogonUserSession },
    { "LogonUserTypes", func_LogonUserTypes },
    { "LogonUserAccountState", func_LogonUserAccountState },
    { "LogonUserBlankPassword", func_LogonUserBlankPassword },
    { "AccountLockout", func_AccountLockout },
    { "SddlSidAliases", func_SddlSidAliases },
    { "LogonUserUserRights", func_LogonUserUserRights },
    { "LsaLogonSession", func_LsaLogonSession },
    { "LsaCountedRefusals", func_LsaCountedRefusals },
    { "LsaDomainNameCounted", func_LsaDomainNameCounted },
    { "LsaLookupCounts", func_LsaLookupCounts },
    { "LsaLookupNameSplit", func_LsaLookupNameSplit },
    { "LsaLookupLeak", func_LsaLookupLeak },
    { "LsaLookupHandles", func_LsaLookupHandles },
    { "LsaLookupNamesUnmapped", func_LsaLookupNamesUnmapped },
    { "LsaPolicyInfoLeak", func_LsaPolicyInfoLeak },
    { "LsassLeak", func_LsassLeak },
    { "LsassServerLeak", func_LsassServerLeak },
    { "LsaLogonUserFailure", func_LsaLogonUserFailure },
    { "LsaLogonUserLocalGroups", func_LsaLogonUserLocalGroups },
    { "LsaClientAccess", func_LsaClientAccess },
    { "LsaDeleteHandle", func_LsaDeleteHandle },
    { "LsaPortClients", func_LsaPortClients },
    { "LsaRemoveAccountRights", func_LsaRemoveAccountRights },
    { "LsaPrivateDataCaller", func_LsaPrivateDataCaller },
    { "LsaCreateSecretResult", func_LsaCreateSecretResult },
    { "LsaPrivilegeNameCounted", func_LsaPrivilegeNameCounted },
    { "LsaSubmitLength", func_LsaSubmitLength },
    { "LsaLogonUserS4U", func_LsaLogonUserS4U },
    { "LsaTrustedClientToken", func_LsaTrustedClientToken },
    { "LsaManageSidNameMapping", func_LsaManageSidNameMapping },
    { "LsaSecretStorage", func_LsaSecretStorage },
    { "LsaSecretNameCounted", func_LsaSecretNameCounted },
    { "ServiceAccountPassword", func_ServiceAccountPassword },
    { "NetUserChangePassword", func_NetUserChangePassword },
    { "MandatoryLabelOpen", func_MandatoryLabelOpen },
    { "TokenDuplicateLimit", func_TokenDuplicateLimit },
    { "ProcessThreadLabel", func_ProcessThreadLabel },
    { "ProcessTokenCopy", func_ProcessTokenCopy },
    { "SuspendedChildToken", func_SuspendedChildToken },
    { "QueryServiceConfig", func_QueryServiceConfig },
    { "QueryServiceConfig2", func_QueryServiceConfig2 },
    { "QueryServiceObjectSecurity", func_QueryServiceObjectSecurity },
    { "RegConcurrentWrite", func_RegConcurrentWrite },
    { "RegCreateDeleteStress", func_RegCreateDeleteStress },
    { "RegClosedKeysDrain", func_RegClosedKeysDrain },
    { "RegCreateKeyEx", func_RegCreateKeyEx },
    { "RegCreateKeyTransacted", func_RegCreateKeyTransacted },
    { "RegDeleteTreeOpenHandles", func_RegDeleteTreeOpenHandles },
    { "RegEnumKey", func_RegEnumKey },
    { "RegEnumKeyClass", func_RegEnumKeyClass },
    { "RegEnumKeyClasses", func_RegEnumKeyClasses },
    { "RegEnumValueW", func_RegEnumValueW },
    { "RegValueLookup", func_RegValueLookup },
    { "RegFlushKey", func_RegFlushKey },
    { "RegFreedCells", func_RegFreedCells },
    { "RegNotifyChangeKeyValue", func_RegNotifyChangeKeyValue },
    { "RegNotifyLeak", func_RegNotifyLeak },
    { "RegLoadCraftedHive", func_RegLoadCraftedHive },
    { "RegBigData", func_RegBigData },
    { "RegLoadKeyBadBinSize", func_RegLoadKeyBadBinSize },
    { "RegLoadKeyBadSecondBin", func_RegLoadKeyBadSecondBin },
    { "RegLoadKeyUnloadPool", func_RegLoadKeyUnloadPool },
    { "RegLoadKeyZeroBin", func_RegLoadKeyZeroBin },
    { "RegLoadKeyZeroCell", func_RegLoadKeyZeroCell },
    { "RegMaxValueDataLen", func_RegMaxValueDataLen },
    { "RegHiveFiles", func_RegHiveFiles },
    { "RegRestoreKey", func_RegRestoreKey },
    { "RegQueryInfoKey", func_RegQueryInfoKey },
    { "RegOpenKeyExW", func_RegOpenKeyExW },
    { "RegOpenKeyFailed", func_RegOpenKeyFailed },
    { "RegOverridePredefKey", func_RegOverridePredefKey },
    { "PerfProvider", func_PerfProvider },
    { "RegPerformanceData", func_RegPerformanceData },
    { "InitiateShutdown", func_InitiateShutdown },
    { "RegQueryValueExW", func_RegQueryValueExW },
    { "RegViewIEVersion", func_RegViewIEVersion },
    { "RegQueryMultipleValues", func_RegQueryMultipleValues },
    { "RegKeyNameCase", func_RegKeyNameCase },
    { "RegLoadAppKey", func_RegLoadAppKey },
    { "RegRenameKey", func_RegRenameKey },
    { "RegRenameKeyPersist", func_RegRenameKeyPersist },
    { "RegRenameKeyStress", func_RegRenameKeyStress },
    { "RegGetValue", func_RegGetValue },
    { "RegHiveKeyControl", func_RegHiveKeyControl },
    { "RegAuditShare", func_RegAuditShare },
    { "RegEnforceGaps", func_RegEnforceGaps },
    { "RegEnforceTransition", func_RegEnforceTransition },
    { "RegHiveRootStamp", func_RegHiveRootStamp },
    { "RegSdTemplates", func_RegSdTemplates },
    { "RegOpenCurrentUserToken", func_RegOpenCurrentUserToken },
    { "RegSecurityDump", func_RegSecurityDump },
    { "RegSecurityDefaultSd", func_RegSecurityDefaultSd },
    { "RegSecurityAccess", func_RegSecurityAccess },
    { "RegSecurityMapping", func_RegSecurityMapping },
    { "RegSecurityRoundTrip", func_RegSecurityRoundTrip },
    { "RegSecurityCreate", func_RegSecurityCreate },
    { "RegSecurityEnforce", func_RegSecurityEnforce },
    { "RegSecurityQuerySet", func_RegSecurityQuerySet },
    { "RegSharedKeyName", func_RegSharedKeyName },
    { "RestrictedWorkerToken", func_RestrictedWorkerToken },
    { "KnownDllsRestricted", func_KnownDllsRestricted },
    { "RestrictedSidsCopy", func_RestrictedSidsCopy },
    { "RestrictedTokenAccess", func_RestrictedTokenAccess },
    { "RestrictedTokenCrypt", func_RestrictedTokenCrypt },
    { "RtlEncryptMemory", func_RtlEncryptMemory },
    { "RtlGenRandom", func_RtlGenRandom },
    { "RtlGenRandomChild", func_RtlGenRandomChild },
    { "KsecUnknownIoctl", func_KsecUnknownIoctl },
    { "RngKnownAnswer", func_RngKnownAnswer },
    { "RngCallersFailure", func_RngCallersFailure },
    { "SaferIdentifyLevel", func_SaferIdentifyLevel },
    { "FileInheritedAce", func_FileInheritedAce },
    { "TokenDenyOnlyAttributes", func_TokenDenyOnlyAttributes },
    { "TokenFilteredFlags", func_TokenFilteredFlags },
    { "TokenCreateLabel", func_TokenCreateLabel },
    { "TokenDefaultDacl", func_TokenDefaultDacl },
    { "TokenElevation", func_TokenElevation },
    { "TokenIntegrity", func_TokenIntegrity },
    { "TraverseRestricted", func_TraverseRestricted },
    { "TokenLogonSid", func_TokenLogonSid },
    { "WellKnownSidTypes", func_WellKnownSidTypes },
    { "WorkingSetMinimumToken", func_WorkingSetMinimumToken },
    { "WriteRestrictedToken", func_WriteRestrictedToken },
    { "TokenQueryParity", func_TokenQueryParity },
    { "OpenProcessTokenLimited", func_OpenProcessTokenLimited },
    { "ScmContextHandleKinds", func_ScmContextHandleKinds },
    { "SecondaryLogonCaller", func_SecondaryLogonCaller },
    { "SecondaryLogonDesktop", func_SecondaryLogonDesktop },
    { "ServiceAccessCheck", func_ServiceAccessCheck },
    { "ServiceArgs", func_ServiceArgs },
    { "ServiceControlLock", func_ServiceControlLock },
    { "ServiceControllerQuery", func_ServiceControllerQuery },
    { "ServiceHandlerNoDispatcher", func_ServiceHandlerNoDispatcher },
    { "ServiceHostProcessAccess", func_ServiceHostProcessAccess },
    { "ServiceDeadStart", func_ServiceDeadStart },
    { "ServiceDependency", func_ServiceDependency },
    { "ServiceDependents", func_ServiceDependents },
    { "ServiceEnv", func_ServiceEnv },
    { "ServiceFailureActions", func_ServiceFailureActions },
    { "ServiceRecovery", func_ServiceRecovery },
    { "ServiceScreenDC", func_ServiceScreenDC },
    { "ServiceManagerSecurity", func_ServiceManagerSecurity },
    { "ServiceSetOwner", func_ServiceSetOwner },
    { "ServiceSid", func_ServiceSid },
    { "ServiceVirtualAccount", func_ServiceVirtualAccount },
    { "ServiceNetwork", func_ServiceNetwork },
    { "SetEntriesInAclOld", func_SetEntriesInAclOld },
    { "SetPrivateObjectSecurityEx", func_SetPrivateObjectSecurityEx },
    { "SetSecurityGenericMap", func_SetSecurityGenericMap },
    { "SetSecurityTypeMask", func_SetSecurityTypeMask },
    { "SetSecurityInfoKey", func_SetSecurityInfoKey },
    { "SetSecurityInfoKeyInherit", func_SetSecurityInfoKeyInherit },
    { "SetSecurityInfoSplit", func_SetSecurityInfoSplit },
    { "RegistryRestrictedOpen", func_RegistryRestrictedOpen },
    { "SetNamedSecurityInfoInherit", func_SetNamedSecurityInfoInherit },
    { "SetNamedSecurityInfoPropagate", func_SetNamedSecurityInfoPropagate },
    { "SetNamedSecurityInfoPropagatePerf", func_SetNamedSecurityInfoPropagatePerf },
    { "SddlRights", func_SddlRights },
    { "SddlSids", func_SddlSids },
    { "ServiceProcess", func_ServiceProcess },
    { "ServiceInheritOnlyGeneric", func_ServiceInheritOnlyGeneric },
    { "ServiceSharedToken", func_ServiceSharedToken },
    { "ServiceProcessIdentity", func_ServiceProcessIdentity },
    { "ServiceQuickStop", func_ServiceQuickStop },
    { "ServiceStartPending", func_ServiceStartPending },
    { "ServiceTokenSd", func_ServiceTokenSd },
    { "SystemVolumeRootControl", func_SystemVolumeRootControl },
    { "ProcessSecurityImpersonating", func_ProcessSecurityImpersonating },
    { "TokenAdminQuery", func_TokenAdminQuery },
    { "ServiceSidToken", func_ServiceSidToken },
    { "ServiceStructLayout", func_ServiceStructLayout },
    { "ServiceTriggerPrivileges", func_ServiceTriggerPrivileges },
    { "Saferi", func_Saferi },
    { "SecurityAccessMask", func_SecurityAccessMask },
    { "Win10Exports", func_Win10Exports },
    { "TreeSetNamedSecurityInfo", func_TreeSetNamedSecurityInfo },
    { "ControlServiceEx", func_ControlServiceEx },
    { "WinregStubs", func_WinregStubs },
    { "ServiceLoadedDriverStatus", func_ServiceLoadedDriverStatus },
    { "LsaLookupSids2", func_LsaLookupSids2 },
    { 0, 0 }
};


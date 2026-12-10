/*
 * PROJECT:     ReactOS advapi32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Exports of the advapi32.dll of Windows 10 that were missing: relative security descriptors,
 *              ControlServiceEx, LsaLookupSids2, and a few small ones
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The results were measured on Windows 10 22H2 (build 19045), x64 and x86; each function says what it does the
 * same way and where it differs.
 */

#include <advapi32.h>

#include <ndk/rtlfuncs.h>
#include <ntsecapi.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/******************************************************************************
 * IsValidRelativeSecurityDescriptor [ADVAPI32.@]
 *
 * Windows forwards this to kernelbase. A descriptor that is not valid is FALSE with
 * ERROR_INVALID_SECURITY_DESCR as the last error.
 */
BOOL
WINAPI
IsValidRelativeSecurityDescriptor(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ ULONG SecurityDescriptorLength,
    _In_ SECURITY_INFORMATION RequiredInformation)
{
    if (!RtlValidRelativeSecurityDescriptor(SecurityDescriptor, SecurityDescriptorLength, RequiredInformation))
    {
        SetLastError(ERROR_INVALID_SECURITY_DESCR);
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * TreeSetNamedSecurityInfoA [ADVAPI32.@]
 *
 * The ANSI version is not implemented on Windows 10 either: it answers ERROR_CALL_NOT_IMPLEMENTED whatever it is given.
 */
DWORD
WINAPI
TreeSetNamedSecurityInfoA(
    _In_ LPSTR pObjectName,
    _In_ SE_OBJECT_TYPE ObjectType,
    _In_ SECURITY_INFORMATION SecurityInfo,
    _In_opt_ PSID pOwner,
    _In_opt_ PSID pGroup,
    _In_opt_ PACL pDacl,
    _In_opt_ PACL pSacl,
    _In_ DWORD dwAction,
    _In_opt_ PVOID fnProgress,
    _In_ DWORD ProgressInvokeSetting,
    _In_opt_ PVOID Args)
{
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/******************************************************************************
 * TreeSetNamedSecurityInfoW [ADVAPI32.@]
 *
 * Measured on Windows 10 19045 for files and keys: the named object gets the
 * information as SetNamedSecurityInfoW sets it; below it (ntmarta's NitroAccTreeSetNamedSecurityInfo)
 * every descendant gets the owner, and with a DACL the inheritable ACEs of its parent after its
 * explicit ones, which TREE_SEC_INFO_RESET drops and every other action keeps (also the values
 * outside 1..3), and is no longer protected. The progress function is called for the root last; a
 * root that cannot be set is the result, with one call (Status, SecuritySet FALSE).
 * Not measured: a group or SACL is set on the root only; object types other than files and keys
 * answer ERROR_CALL_NOT_IMPLEMENTED. Nothing changes that the caller could not change with
 * SetNamedSecurityInfoW on each object itself.
 */
typedef DWORD (WINAPI *PNITRO_TREE_SET)(LPWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID, BOOL, FN_PROGRESSW,
                                        PROG_INVOKE_SETTING *, PVOID);

DWORD
WINAPI
TreeSetNamedSecurityInfoW(
    _In_ LPWSTR pObjectName,
    _In_ SE_OBJECT_TYPE ObjectType,
    _In_ SECURITY_INFORMATION SecurityInfo,
    _In_opt_ PSID pOwner,
    _In_opt_ PSID pGroup,
    _In_opt_ PACL pDacl,
    _In_opt_ PACL pSacl,
    _In_ DWORD dwAction,
    _In_opt_ PVOID fnProgress,
    _In_ DWORD ProgressInvokeSetting,
    _In_opt_ PVOID Args)
{
    FN_PROGRESSW Progress = (FN_PROGRESSW)fnProgress;
    PROG_INVOKE_SETTING Setting = (PROG_INVOKE_SETTING)ProgressInvokeSetting;
    PNITRO_TREE_SET Walk;
    DWORD Ret, Walked;

    if (ObjectType != SE_FILE_OBJECT && ObjectType != SE_REGISTRY_KEY)
    {
        FIXME("object type %d is not implemented\n", ObjectType);
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    Ret = SetNamedSecurityInfoW(pObjectName, ObjectType, SecurityInfo, pOwner, pGroup, pDacl, pSacl);
    if (Ret == ERROR_SUCCESS && CheckNtMartaPresent() == ERROR_SUCCESS)
    {
        Walk = (PNITRO_TREE_SET)GetProcAddress(NtMartaStatic.hDllInstance, "NitroAccTreeSetNamedSecurityInfo");
        if (Walk != NULL)
        {
            /* A progress function that cancels the walk is the end of the call: its result, no call for the root */
            Walked = Walk(pObjectName, ObjectType, SecurityInfo & (OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION),
                          pOwner, dwAction != TREE_SEC_INFO_RESET, Progress, &Setting, Args);
            if (Walked != ERROR_SUCCESS)
                return Walked;
        }
    }

    if (Progress != NULL && pObjectName != NULL &&
        (Setting == ProgressInvokeEveryObject || (Setting == ProgressInvokeOnError && Ret != ERROR_SUCCESS)))
    {
        PROG_INVOKE_SETTING Passed = Setting;
        Progress(pObjectName, Ret, &Passed, Args, Ret == ERROR_SUCCESS);
    }
    return Ret;
}

/******************************************************************************
 * FreeEncryptedFileMetadata [ADVAPI32.@]
 *
 * Windows 10 returns at once (the metadata of an encrypted file is not allocated by a call that can be made here).
 */
VOID
WINAPI
FreeEncryptedFileMetadata(
    _In_ PBYTE pbMetadata)
{
    UNREFERENCED_PARAMETER(pbMetadata);
}

/******************************************************************************
 * LsaLookupSids2 [ADVAPI32.@]
 *
 * LookupOptions (LSA_LOOKUP_ISOLATED_AS_LOCAL and the like) change only how a name without a domain is treated on a
 * domain controller, which is not told to the local authority here; the names and domains are those of LsaLookupSids.
 */
NTSTATUS
WINAPI
LsaLookupSids2(
    _In_ LSA_HANDLE PolicyHandle,
    _In_ ULONG LookupOptions,
    _In_ ULONG Count,
    _In_ PSID *Sids,
    _Out_ PLSA_REFERENCED_DOMAIN_LIST *ReferencedDomains,
    _Out_ PLSA_TRANSLATED_NAME *Names)
{
    TRACE("LsaLookupSids2(%p %lx %lu %p %p %p)\n", PolicyHandle, LookupOptions, Count, Sids, ReferencedDomains, Names);

    /* The failures of Windows 10 for these arguments, which the lookup would only see as a marshalling error */
    if (Count == 0)
    {
        *Names = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    if (Sids == NULL)
        return STATUS_INVALID_PARAMETER;
    if (PolicyHandle == NULL)
        return STATUS_INVALID_HANDLE;

    return LsaLookupSids(PolicyHandle, Count, Sids, ReferencedDomains, Names);
}

/******************************************************************************
 * ControlServiceExW and ControlServiceExA [ADVAPI32.@]
 *
 * Information level 1 (SERVICE_CONTROL_STATUS_REASON_INFO) is the only one; its parameters carry the reason and
 * comment of a stop or restart, and the status of the service on return. The control is sent as ControlService sends
 * it and the status is the one the service answered, completed with the process ID and flags that the service
 * control manager has (when the handle may query the status). The reason and the comment are not passed on to the
 * service control manager, which has no call for them.
 */
/* SERVICE_CONTROL_STATUS_REASON_PARAMS of winsvc.h in Windows 10 */
typedef struct _CONTROL_STATUS_REASON_PARAMS
{
    DWORD dwReason;
    PVOID pszComment;
    SERVICE_STATUS_PROCESS ServiceStatus;
} CONTROL_STATUS_REASON_PARAMS, *PCONTROL_STATUS_REASON_PARAMS;

#ifndef SERVICE_CONTROL_STATUS_REASON_INFO
#define SERVICE_CONTROL_STATUS_REASON_INFO 1
#endif

static
BOOL
ControlServiceExCommon(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwControl,
    _In_ DWORD dwInfoLevel,
    _Inout_ PVOID pControlParams)
{
    PCONTROL_STATUS_REASON_PARAMS Params = pControlParams;
    SERVICE_STATUS_PROCESS *Status;
    SERVICE_STATUS ControlStatus;
    SERVICE_STATUS_PROCESS Queried;
    DWORD Needed;

    if (dwInfoLevel != SERVICE_CONTROL_STATUS_REASON_INFO)
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }

    if (pControlParams == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Status = &Params->ServiceStatus;

    if (!ControlService(hService, dwControl, &ControlStatus))
        return FALSE;

    ZeroMemory(Status, sizeof(*Status));
    memcpy(Status, &ControlStatus, sizeof(ControlStatus));
    if (QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Queried, sizeof(Queried), &Needed))
    {
        Status->dwProcessId = Queried.dwProcessId;
        Status->dwServiceFlags = Queried.dwServiceFlags;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL
WINAPI
ControlServiceExW(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwControl,
    _In_ DWORD dwInfoLevel,
    _Inout_ PVOID pControlParams)
{
    TRACE("ControlServiceExW(%p %lu %lu %p)\n", hService, dwControl, dwInfoLevel, pControlParams);

    return ControlServiceExCommon(hService, dwControl, dwInfoLevel, pControlParams);
}

BOOL
WINAPI
ControlServiceExA(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwControl,
    _In_ DWORD dwInfoLevel,
    _Inout_ PVOID pControlParams)
{
    TRACE("ControlServiceExA(%p %lu %lu %p)\n", hService, dwControl, dwInfoLevel, pControlParams);

    /* The comment is not sent anywhere, so the ANSI form needs no conversion */
    return ControlServiceExCommon(hService, dwControl, dwInfoLevel, pControlParams);
}

/******************************************************************************
 * EventWriteStartScenario and EventWriteEndScenario [ADVAPI32.@]
 *
 * Windows forwards these to ntdll (EtwEventWriteStartScenario and ...EndScenario), which is a stub here, and which
 * would raise an exception. What Windows 10 22H2 answers was measured with no descriptor (ERROR_INVALID_PARAMETER),
 * and with a descriptor for a null, a bad and a registered handle (all ERROR_INVALID_HANDLE); nothing here makes
 * a provider that Windows would accept, so every call with a descriptor is the second.
 */
ULONG
WINAPI
EventWriteStartScenario(
    _In_ ULONGLONG RegHandle,
    _In_ const VOID *EventDescriptor,
    _In_ ULONG UserDataCount,
    _In_opt_ const VOID *UserData)
{
    if (EventDescriptor == NULL)
        return ERROR_INVALID_PARAMETER;
    return ERROR_INVALID_HANDLE;
}

ULONG
WINAPI
EventWriteEndScenario(
    _In_ ULONGLONG RegHandle,
    _In_ const VOID *EventDescriptor,
    _In_ ULONG UserDataCount,
    _In_opt_ const VOID *UserData)
{
    if (EventDescriptor == NULL)
        return ERROR_INVALID_PARAMETER;
    return ERROR_INVALID_HANDLE;
}

/******************************************************************************
 * CveEventWrite [ADVAPI32.@]
 *
 * Windows 10 writes an event of its audit provider for the CVE (an application that detects the exploit of a known
 * vulnerability reports it); the call is a success whatever the identifier is, even an empty or an unusual one,
 * when no session listens, and does not touch the last error. Only a NULL identifier is
 * ERROR_INVALID_PARAMETER. There is no event tracing session controller here (EnableTraceEx2 and the others
 * do not start sessions), so the event has no listener and is not written anywhere.
 */
ULONG
WINAPI
CveEventWrite(
    _In_ PCWSTR CveId,
    _In_opt_ PCWSTR AdditionalDetails)
{
    UNREFERENCED_PARAMETER(AdditionalDetails);

    if (CveId == NULL)
        return ERROR_INVALID_PARAMETER;
    return ERROR_SUCCESS;
}

/* Dynamic time zones: the zones are the subkeys of the Time Zones key, like Windows (and Wine) reads them */
#define TZ_KEY_PATH L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones"

typedef struct _TZ_REG_TZI
{
    LONG Bias;
    LONG StandardBias;
    LONG DaylightBias;
    SYSTEMTIME StandardDate;
    SYSTEMTIME DaylightDate;
} TZ_REG_TZI;

static
VOID
TzQueryName(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName,
    _Out_writes_(32) PWSTR Buffer)
{
    /* The name fields hold 31 characters; a longer registry value is cut (hivesft.inf has one of 32) */
    WCHAR Value[128];
    DWORD Type, Size = sizeof(Value) - sizeof(WCHAR);

    Buffer[0] = L'\0';
    if (RegQueryValueExW(Key, ValueName, NULL, &Type, (PBYTE)Value, &Size) != ERROR_SUCCESS || Type != REG_SZ)
        return;
    Value[Size / sizeof(WCHAR)] = L'\0';
    wcsncpy(Buffer, Value, 31);
    Buffer[31] = L'\0';
}

/******************************************************************************
 * EnumDynamicTimeZoneInformation [ADVAPI32.@]
 *
 * Index i is the i-th zone in the order of the Time Zones key; the end is ERROR_NO_MORE_ITEMS (also for an index
 * far beyond it); a NULL buffer is ERROR_INVALID_PARAMETER. The zone is returned with its base values (the
 * TZI value), DynamicDaylightTimeDisabled FALSE.
 */
DWORD
WINAPI
EnumDynamicTimeZoneInformation(
    _In_ DWORD dwIndex,
    _Out_ PDYNAMIC_TIME_ZONE_INFORMATION lpTimeZoneInformation)
{
    DYNAMIC_TIME_ZONE_INFORMATION Zone;
    TZ_REG_TZI Tzi;
    HKEY Zones, Key;
    DWORD Size, Type, Ret;

    if (!lpTimeZoneInformation)
        return ERROR_INVALID_PARAMETER;

    Ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, TZ_KEY_PATH, 0, KEY_READ, &Zones);
    if (Ret != ERROR_SUCCESS)
        return Ret;

    RtlZeroMemory(&Zone, sizeof(Zone));
    Size = ARRAYSIZE(Zone.TimeZoneKeyName);
    Ret = RegEnumKeyExW(Zones, dwIndex, Zone.TimeZoneKeyName, &Size, NULL, NULL, NULL, NULL);
    if (Ret == ERROR_SUCCESS)
    {
        Ret = RegOpenKeyExW(Zones, Zone.TimeZoneKeyName, 0, KEY_READ, &Key);
        if (Ret == ERROR_SUCCESS)
        {
            Size = sizeof(Tzi);
            Ret = RegQueryValueExW(Key, L"TZI", NULL, &Type, (PBYTE)&Tzi, &Size);
            if (Ret == ERROR_SUCCESS && (Type != REG_BINARY || Size != sizeof(Tzi)))
                Ret = ERROR_BADDB;
            if (Ret == ERROR_SUCCESS)
            {
                Zone.Bias = Tzi.Bias;
                Zone.StandardBias = Tzi.StandardBias;
                Zone.DaylightBias = Tzi.DaylightBias;
                Zone.StandardDate = Tzi.StandardDate;
                Zone.DaylightDate = Tzi.DaylightDate;
                TzQueryName(Key, L"Std", Zone.StandardName);
                TzQueryName(Key, L"Dlt", Zone.DaylightName);
                Zone.DynamicDaylightTimeDisabled = FALSE;
            }
            RegCloseKey(Key);
        }
    }
    RegCloseKey(Zones);

    if (Ret == ERROR_SUCCESS)
    {
        *lpTimeZoneInformation = Zone;
        /* Windows leaves the last error at ERROR_SUCCESS after a zone was returned (the MUI string loads end with it) */
        SetLastError(ERROR_SUCCESS);
    }
    return Ret;
}

/******************************************************************************
 * GetDynamicTimeZoneInformationEffectiveYears [ADVAPI32.@]
 *
 * The years of the zone's "Dynamic DST" key (FirstEntry and LastEntry). A zone without the key, and a name that is
 * not a zone (an empty one too), is ERROR_FILE_NOT_FOUND and leaves both outputs alone; the name is not case
 * sensitive. NULL arguments are ERROR_INVALID_PARAMETER (not measured).
 */
DWORD
WINAPI
GetDynamicTimeZoneInformationEffectiveYears(
    _In_ const DYNAMIC_TIME_ZONE_INFORMATION *lpTimeZoneInformation,
    _Out_ LPDWORD FirstYear,
    _Out_ LPDWORD LastYear)
{
    WCHAR Path[ARRAYSIZE(TZ_KEY_PATH) + ARRAYSIZE(lpTimeZoneInformation->TimeZoneKeyName) + 16];
    HKEY Key;
    DWORD Type, Size, First, Last, Ret;
    SIZE_T Length;

    if (!lpTimeZoneInformation || !FirstYear || !LastYear)
        return ERROR_INVALID_PARAMETER;

    for (Length = 0; Length < ARRAYSIZE(lpTimeZoneInformation->TimeZoneKeyName); Length++)
    {
        if (!lpTimeZoneInformation->TimeZoneKeyName[Length])
            break;
    }
    if (Length == ARRAYSIZE(lpTimeZoneInformation->TimeZoneKeyName) || Length == 0)
        return ERROR_FILE_NOT_FOUND;

    wcscpy(Path, TZ_KEY_PATH L"\\");
    wcscat(Path, lpTimeZoneInformation->TimeZoneKeyName);
    wcscat(Path, L"\\Dynamic DST");
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return ERROR_FILE_NOT_FOUND;

    Ret = ERROR_FILE_NOT_FOUND;
    Size = sizeof(DWORD);
    if (RegQueryValueExW(Key, L"FirstEntry", NULL, &Type, (PBYTE)&First, &Size) == ERROR_SUCCESS && Type == REG_DWORD)
    {
        Size = sizeof(DWORD);
        if (RegQueryValueExW(Key, L"LastEntry", NULL, &Type, (PBYTE)&Last, &Size) == ERROR_SUCCESS && Type == REG_DWORD)
        {
            *FirstYear = First;
            *LastYear = Last;
            Ret = ERROR_SUCCESS;
        }
    }
    RegCloseKey(Key);
    return Ret;
}

/*
 * PROJECT:     ReactOS DCOM launcher
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start the service that hosts a COM class (AppID LocalService) for the activating client
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A COM class whose AppID has a LocalService value runs in that service. On Windows the client needs no
 * right on the service: the DCOM launcher (LocalSystem) starts it. The activating process (combase) asks
 * here when it may not start the service itself, which is the case for a standard user and most services.
 * Only the machine's registration is read (never the caller's own classes), the AppID's service parameters
 * are passed, and only a Win32 service is started. The caller needs the launch right of the AppID's launch
 * permission, or of the machine's default when the AppID has none, and must not be an AppContainer.
 *
 * Before the activating process launches a class's server itself, it asks DcomLaunchCheckLaunch whether the
 * AppID refuses it the launch.
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <stdarg.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winerror.h>
#include <sddl.h>
#include <dcomlaunch_s.h>

#define NDEBUG
#include <debug.h>

/* A REG_SZ value of an HKLM key, NUL terminated; FALSE when it is missing or not a string */
static BOOL
ReadMachineString(PCWSTR SubKey, REGSAM View, PCWSTR Value, PWSTR Buffer, DWORD Cch)
{
    HKEY Key;
    DWORD Type, Size = (Cch - 1) * sizeof(WCHAR);
    LONG Error;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE | View, &Key) != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExW(Key, Value, NULL, &Type, (LPBYTE)Buffer, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS || Type != REG_SZ)
        return FALSE;
    Buffer[Size / sizeof(WCHAR)] = UNICODE_NULL;
    return Buffer[0] != UNICODE_NULL;
}

/* COM access rights of launch and access permission descriptors (documented values) */
#define COM_RIGHTS_EXECUTE          0x01
#define COM_RIGHTS_EXECUTE_LOCAL    0x02
#define COM_RIGHTS_EXECUTE_REMOTE   0x04
#define COM_RIGHTS_ACTIVATE_LOCAL   0x08
#define COM_RIGHTS_ACTIVATE_REMOTE  0x10
#define COM_RIGHTS_ALL              0x1f

/* Used when neither the AppID nor the machine has a launch permission: SYSTEM, administrators and interactive
   users may launch. This matches the behaviour seen on Windows 10 with no launch permission set (interactive users
   and administrators start the service, LocalService and NetworkService callers do not); the descriptor itself is
   ours, it was not read from Windows. */
#define DEFAULT_LAUNCH_PERMISSION L"O:BAG:BAD:(A;;0xb;;;SY)(A;;0xb;;;BA)(A;;0xb;;;IU)"

NTSYSAPI BOOLEAN NTAPI RtlValidRelativeSecurityDescriptor(PSECURITY_DESCRIPTOR, ULONG, SECURITY_INFORMATION);

/*
 * A REG_BINARY value of an HKLM key, in *Data (allocated). ERROR_FILE_NOT_FOUND when the key or the value is not
 * there: that is the only result that lets the caller fall back to another descriptor. A value that is there but
 * of another type, empty or larger than 64 KiB, an allocation that fails and a second read that fails or finds
 * the value changed are errors, and the caller refuses.
 */
static LONG
ReadMachineBinary(PCWSTR SubKey, PCWSTR Value, PVOID *Data, PDWORD Size)
{
    HKEY Key;
    DWORD Type;
    LONG Error;
    PVOID Buffer = NULL;

    *Data = NULL;
    *Size = 0;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = RegQueryValueExW(Key, Value, NULL, &Type, NULL, Size);
    if (Error == ERROR_SUCCESS && (Type != REG_BINARY || *Size == 0 || *Size > 0x10000))
        Error = ERROR_INVALID_DATA;
    if (Error == ERROR_SUCCESS)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, *Size);
        if (Buffer == NULL)
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
        }
        else
        {
            Error = RegQueryValueExW(Key, Value, NULL, &Type, Buffer, Size);
            /* A value that went away or changed between the two reads is not "absent" */
            if (Error == ERROR_FILE_NOT_FOUND ||
                (Error == ERROR_SUCCESS && (Type != REG_BINARY || *Size == 0)))
            {
                Error = ERROR_INVALID_DATA;
            }
            if (Error != ERROR_SUCCESS)
            {
                HeapFree(GetProcessHeap(), 0, Buffer);
                Buffer = NULL;
            }
        }
    }
    RegCloseKey(Key);

    *Data = Buffer;
    return Error;
}

/*
 * Whether the impersonated caller (Token) may launch under the self-relative descriptor Data. Owner and group
 * default to SYSTEM when the descriptor has none (AccessCheck needs both). A descriptor whose ACEs carry only
 * COM_RIGHTS_EXECUTE is the older form, meaning every launch right; otherwise the local launch right is needed too.
 */
static BOOL
MayLaunch(HANDLE Token, PVOID Data, DWORD Size)
{
    static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    static GENERIC_MAPPING Mapping = { COM_RIGHTS_EXECUTE, 0, COM_RIGHTS_ALL, COM_RIGHTS_ALL };
    SECURITY_DESCRIPTOR Absolute;
    PSECURITY_DESCRIPTOR Relative = Data;
    PACL Dacl = NULL, Sacl = NULL;
    PSID Owner = NULL, Group = NULL, System = NULL;
    BOOL DaclPresent, SaclPresent, Defaulted, Status = FALSE, Granted = FALSE, Modern = FALSE;
    PRIVILEGE_SET Privileges;
    DWORD PrivilegesLength = sizeof(Privileges), Access = 0, Desired, i;
    PACE_HEADER Ace;

    /* Every offset of the descriptor must lie inside the value read */
    if (!RtlValidRelativeSecurityDescriptor(Relative, Size, 0) ||
        !GetSecurityDescriptorDacl(Relative, &DaclPresent, &Dacl, &Defaulted) ||
        !GetSecurityDescriptorSacl(Relative, &SaclPresent, &Sacl, &Defaulted) ||
        !GetSecurityDescriptorOwner(Relative, &Owner, &Defaulted) ||
        !GetSecurityDescriptorGroup(Relative, &Group, &Defaulted))
    {
        return FALSE;
    }
    if (!DaclPresent)
        Dacl = NULL;
    if (!SaclPresent)
        Sacl = NULL;

    for (i = 0; Dacl != NULL && i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) &&
            (Ace->AceType == ACCESS_ALLOWED_ACE_TYPE || Ace->AceType == ACCESS_DENIED_ACE_TYPE) &&
            (((PACCESS_ALLOWED_ACE)Ace)->Mask & ~COM_RIGHTS_EXECUTE))
        {
            Modern = TRUE;
        }
    }
    Desired = COM_RIGHTS_EXECUTE | (Modern ? COM_RIGHTS_EXECUTE_LOCAL : 0);

    if ((Owner == NULL || Group == NULL) &&
        !AllocateAndInitializeSid(&Nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &System))
    {
        return FALSE;
    }
    if (InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) &&
        SetSecurityDescriptorDacl(&Absolute, DaclPresent, Dacl, FALSE) &&
        SetSecurityDescriptorSacl(&Absolute, SaclPresent, Sacl, FALSE) &&
        SetSecurityDescriptorOwner(&Absolute, Owner ? Owner : System, FALSE) &&
        SetSecurityDescriptorGroup(&Absolute, Group ? Group : System, FALSE))
    {
        Status = AccessCheck(&Absolute, Token, Desired, &Mapping, &Privileges, &PrivilegesLength, &Access, &Granted);
    }
    if (System != NULL)
        FreeSid(System);
    return Status && Granted && (Access & Desired) == Desired;
}

/* Whether Token is an AppContainer token; TRUE also when that cannot be read */
static BOOL
IsAppContainerToken(HANDLE Token)
{
    DWORD AppContainer = 1, Length;

    if (!GetTokenInformation(Token, TokenIsAppContainer, &AppContainer, sizeof(AppContainer), &Length))
        return TRUE;
    return AppContainer != 0;
}

/*
 * The launch permission of the caller for the AppID key AppIdKey (HKLM): the AppID's LaunchPermission, else the
 * machine's DefaultLaunchPermission, else DEFAULT_LAUNCH_PERMISSION. Only a value that is not there falls back to
 * the next one; a value that is there but cannot be read as a binary value, or is not a usable descriptor,
 * refuses. An AppContainer caller (its process token or the token its thread impersonates) is refused whatever the
 * launch permission grants: combase does not come here for one (rpcss refuses an AppContainer process, and a thread
 * that impersonates an AppContainer token starts no server), so only a caller that calls here directly would get a
 * service started. The caller is impersonated for the check only.
 */
static HRESULT
CheckLaunchPermission(handle_t BindingHandle, PCWSTR AppIdKey)
{
    PVOID Data;
    DWORD Size;
    LONG Error;
    HANDLE Token;
    BOOL Allowed = FALSE;
    PSECURITY_DESCRIPTOR Default = NULL;
    ULONG DefaultSize = 0;

    Error = ReadMachineBinary(AppIdKey, L"LaunchPermission", &Data, &Size);
    if (Error == ERROR_FILE_NOT_FOUND)
        Error = ReadMachineBinary(L"Software\\Microsoft\\Ole", L"DefaultLaunchPermission", &Data, &Size);
    if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
    {
        DPRINT1("The launch permission cannot be read (error %ld): refused\n", Error);
        return E_ACCESSDENIED;
    }
    if (Data == NULL)
    {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(DEFAULT_LAUNCH_PERMISSION, SDDL_REVISION_1,
                                                                  &Default, &DefaultSize))
        {
            return E_ACCESSDENIED;
        }
    }

    if (RpcImpersonateClient(BindingHandle) == RPC_S_OK)
    {
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        {
            if (IsAppContainerToken(Token))
                DPRINT1("The caller is an AppContainer: refused\n");
            else
                Allowed = Data ? MayLaunch(Token, Data, Size) : MayLaunch(Token, Default, DefaultSize);
            CloseHandle(Token);
        }
        RpcRevertToSelf();
    }

    if (Data != NULL)
        HeapFree(GetProcessHeap(), 0, Data);
    if (Default != NULL)
        LocalFree(Default);
    return Allowed ? S_OK : E_ACCESSDENIED;
}

/*
 * The HKLM key of the AppID of the machine's registration of the class (Key, 96 characters: "Software\Classes\
 * AppID\{...}"), the class's AppID value read from the registry view View, or with View 0 from the 64-bit view,
 * else the 32-bit view; ClsidString gets the class as a string (39 characters). FALSE when the class has no
 * well-formed AppID.
 */
static BOOL
AppIdKeyOfClass(const GUID *Clsid, REGSAM View, PWSTR ClsidString, PWSTR Key)
{
    static const REGSAM BothViews[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    const REGSAM *Views = View ? &View : BothViews;
    ULONG NumViews = View ? 1 : ARRAYSIZE(BothViews);
    WCHAR AppId[40];
    ULONG i;

    _snwprintf(ClsidString, 39, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               Clsid->Data1, Clsid->Data2, Clsid->Data3, Clsid->Data4[0], Clsid->Data4[1], Clsid->Data4[2],
               Clsid->Data4[3], Clsid->Data4[4], Clsid->Data4[5], Clsid->Data4[6], Clsid->Data4[7]);
    ClsidString[38] = UNICODE_NULL;

    wcscpy(Key, L"Software\\Classes\\CLSID\\");
    wcscat(Key, ClsidString);
    for (i = 0; i < NumViews; i++)
    {
        if (ReadMachineString(Key, Views[i], L"AppID", AppId, ARRAYSIZE(AppId)))
            break;
    }
    if (i == NumViews || AppId[0] != L'{' || wcslen(AppId) != 38)
        return FALSE;

    wcscpy(Key, L"Software\\Classes\\AppID\\");
    wcscat(Key, AppId);
    return TRUE;
}

HRESULT
__cdecl
DcomLaunchStartLocalService(
    handle_t BindingHandle,
    const GUID *Clsid)
{
    WCHAR ClsidString[39], Key[96], Name[257], Params[512], *p;
    LPCWSTR Args[16];
    DWORD NumArgs = 0, Needed;
    LPQUERY_SERVICE_CONFIGW Config = NULL;
    SC_HANDLE Scm, Service;
    SERVICE_STATUS Status;
    HRESULT hr;

    if (Clsid == NULL)
        return E_INVALIDARG;

    if (!AppIdKeyOfClass(Clsid, 0, ClsidString, Key))
        return REGDB_E_CLASSNOTREG;
    if (!ReadMachineString(Key, KEY_WOW64_64KEY, L"LocalService", Name, ARRAYSIZE(Name)))
        return REGDB_E_CLASSNOTREG;

    /* Windows documents ServiceParameters; Wine used ServiceParams. Split on spaces. */
    if (ReadMachineString(Key, KEY_WOW64_64KEY, L"ServiceParameters", Params, ARRAYSIZE(Params)) ||
        ReadMachineString(Key, KEY_WOW64_64KEY, L"ServiceParams", Params, ARRAYSIZE(Params)))
    {
        for (p = Params; *p && NumArgs < ARRAYSIZE(Args); )
        {
            while (*p == L' ')
                *p++ = UNICODE_NULL;
            if (*p == UNICODE_NULL)
                break;
            Args[NumArgs++] = p;
            while (*p && *p != L' ')
                p++;
        }
    }

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (Scm == NULL)
        return HRESULT_FROM_WIN32(GetLastError());
    Service = OpenServiceW(Scm, Name, SERVICE_START | SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    CloseServiceHandle(Scm);
    if (Service == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    /* A service that runs already is not launched: the launch permission does not apply then */
    if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED)
    {
        CloseServiceHandle(Service);
        return S_OK;
    }

    /* The caller must have the launch right of the AppID (or of the machine) */
    hr = CheckLaunchPermission(BindingHandle, Key);
    if (FAILED(hr))
    {
        DPRINT1("Launch of %S for %S refused\n", Name, ClsidString);
        CloseServiceHandle(Service);
        return hr;
    }

    hr = E_ACCESSDENIED;
    Needed = 8192; /* the most QueryServiceConfig returns */
    Config = HeapAlloc(GetProcessHeap(), 0, Needed);
    if (Config != NULL &&
        QueryServiceConfigW(Service, Config, Needed, &Needed) &&
        (Config->dwServiceType & SERVICE_WIN32))
    {
        DPRINT("Starting %S for %S\n", Name, ClsidString);
        if (StartServiceW(Service, NumArgs, NumArgs ? Args : NULL) ||
            GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
            hr = S_OK;
        else
            hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (Config != NULL)
        HeapFree(GetProcessHeap(), 0, Config);
    CloseServiceHandle(Service);
    return hr;
}

/* Whether the user of Token is LocalService or NetworkService */
static BOOL
IsLocalOrNetworkService(HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    DWORD Needed;

    if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Needed))
        return FALSE;
    return IsWellKnownSid(User->User.Sid, WinLocalServiceSid) || IsWellKnownSid(User->User.Sid, WinNetworkServiceSid);
}

/*
 * Whether the caller, impersonated, is LocalService or NetworkService and DEFAULT_LAUNCH_PERMISSION refuses it. Only
 * a machine without a DefaultLaunchPermission value uses DEFAULT_LAUNCH_PERMISSION: when the value is there (usable
 * or not) nobody is refused here, and every other caller, and a caller that cannot be impersonated, is not refused
 * here either.
 */
static BOOL
DefaultLaunchRefuses(handle_t BindingHandle)
{
    PVOID Data;
    DWORD Size;
    HANDLE Token;
    PSECURITY_DESCRIPTOR Default = NULL;
    ULONG DefaultSize = 0;
    BOOL Refused = FALSE;
    LONG Error;

    Error = ReadMachineBinary(L"Software\\Microsoft\\Ole", L"DefaultLaunchPermission", &Data, &Size);
    if (Data != NULL)
        HeapFree(GetProcessHeap(), 0, Data);
    if (Error != ERROR_FILE_NOT_FOUND)
        return FALSE;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(DEFAULT_LAUNCH_PERMISSION, SDDL_REVISION_1,
                                                              &Default, &DefaultSize))
    {
        return FALSE;
    }

    if (RpcImpersonateClient(BindingHandle) == RPC_S_OK)
    {
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        {
            Refused = IsLocalOrNetworkService(Token) && !MayLaunch(Token, Default, DefaultSize);
            CloseHandle(Token);
        }
        RpcRevertToSelf();
    }

    LocalFree(Default);
    return Refused;
}

/* Whether the machine's registration of the class has a LocalServer32 key in the registry view View */
static BOOL
HasLocalServer(PCWSTR ClsidString, REGSAM View)
{
    WCHAR SubKey[96];
    HKEY Key;

    wcscpy(SubKey, L"Software\\Classes\\CLSID\\");
    wcscat(SubKey, ClsidString);
    wcscat(SubKey, L"\\LocalServer32");
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE | View, &Key) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(Key);
    return TRUE;
}

/* The launch rights of a launch permission entry: execute, local execute and local activation */
#define LAUNCH_RIGHTS_LOCAL (COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL | COM_RIGHTS_ACTIVATE_LOCAL)

/* Whether entry Index of Dacl has type Type, no flags, exactly the local launch rights and the SID Sid */
static BOOL
IsLaunchEntry(PACL Dacl, DWORD Index, BYTE Type, PSID Sid)
{
    PACCESS_ALLOWED_ACE Ace;

    return GetAce(Dacl, Index, (PVOID *)&Ace) &&
           Ace->Header.AceType == Type &&
           Ace->Header.AceFlags == 0 &&
           Ace->Mask == LAUNCH_RIGHTS_LOCAL &&
           IsValidSid((PSID)&Ace->SidStart) &&
           EqualSid((PSID)&Ace->SidStart, Sid);
}

/*
 * Whether the DACL of the self-relative descriptor Data is exactly two entries: the local launch rights denied to
 * administrators, then allowed to SYSTEM. Only this form was compared with Windows; any other keeps the launch.
 */
static BOOL
DeniesAdministratorsOnly(PVOID Data, PSID Administrators, PSID System)
{
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted;

    if (!GetSecurityDescriptorDacl(Data, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL ||
        Dacl->AceCount != 2)
    {
        return FALSE;
    }
    return IsLaunchEntry(Dacl, 0, ACCESS_DENIED_ACE_TYPE, Administrators) &&
           IsLaunchEntry(Dacl, 1, ACCESS_ALLOWED_ACE_TYPE, System);
}

/* Whether the integrity level of Token is exactly High */
static BOOL
IsHighIntegrity(HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    PSID Sid;
    DWORD Length;

    if (!GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        return FALSE;
    Sid = Label->Label.Sid;
    if (!Sid || !IsValidSid(Sid) || *GetSidSubAuthorityCount(Sid) == 0)
        return FALSE;
    return *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1) == SECURITY_MANDATORY_HIGH_RID;
}

/*
 * Whether the impersonation token Token is one the refusal applies to: administrators enabled, at least the
 * impersonation level, High integrity exactly (not SYSTEM, not a lowered token) and not an AppContainer token
 */
static BOOL
IsPlainAdministrator(HANDLE Token, PSID Administrators)
{
    SECURITY_IMPERSONATION_LEVEL Level = SecurityAnonymous;
    DWORD AppContainer = 1, Length;
    BOOL Member = FALSE;

    return GetTokenInformation(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Length) &&
           Level >= SecurityImpersonation &&
           GetTokenInformation(Token, TokenIsAppContainer, &AppContainer, sizeof(AppContainer), &Length) &&
           !AppContainer &&
           IsHighIntegrity(Token) &&
           CheckTokenMembership(Token, Administrators, &Member) && Member;
}

/*
 * Asked by the activating process before it launches a class's server itself (its LocalService through the
 * service manager, its LocalServer32 as a process): E_ACCESSDENIED when the AppID's own LaunchPermission is
 * exactly "local launch denied to administrators, allowed to SYSTEM" and the caller, impersonated, is an
 * administrator at the impersonation level and at High integrity, outside an AppContainer, whom it refuses; also
 * when the AppID has no LaunchPermission value, the machine has no DefaultLaunchPermission value and the caller,
 * impersonated, is LocalService or NetworkService, whom DEFAULT_LAUNCH_PERMISSION refuses, as on Windows. Then
 * nothing is to be started.
 * Otherwise S_OK and the caller launches as it does without asking; that includes an AppID with any other
 * LaunchPermission value, a class without an AppID, a LocalService that is not stopped (a running service is not
 * launched), a class with neither a LocalService nor a LocalServer32, and a caller that cannot be impersonated.
 * The class is looked up in the caller's registry view (Wow64Caller: the 32-bit one). Nothing is started here.
 */
HRESULT
__cdecl
DcomLaunchCheckLaunch(
    handle_t BindingHandle,
    const GUID *Clsid,
    BOOL Wow64Caller)
{
    static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    REGSAM View = Wow64Caller ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    WCHAR ClsidString[39], Key[96], Name[257];
    PSID Administrators = NULL, System = NULL;
    PVOID Data = NULL;
    DWORD Size;
    HANDLE Token;
    SC_HANDLE Scm, Service;
    SERVICE_STATUS Status;
    BOOL Stopped = FALSE, Refused = FALSE;
    LONG Error;

    if (Clsid == NULL)
        return E_INVALIDARG;
    if (!AppIdKeyOfClass(Clsid, View, ClsidString, Key))
        return S_OK;

    if (ReadMachineString(Key, KEY_WOW64_64KEY, L"LocalService", Name, ARRAYSIZE(Name)))
    {
        Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
        if (Scm != NULL)
        {
            Service = OpenServiceW(Scm, Name, SERVICE_QUERY_STATUS);
            if (Service != NULL)
            {
                Stopped = QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED;
                CloseServiceHandle(Service);
            }
            CloseServiceHandle(Scm);
        }
        if (!Stopped)
            return S_OK;
    }
    else if (!HasLocalServer(ClsidString, View))
    {
        /* No server of its own to launch (a surrogate class) */
        return S_OK;
    }

    /* An AppID without a LaunchPermission value: the machine's default decides */
    Error = ReadMachineBinary(Key, L"LaunchPermission", &Data, &Size);
    if (Error == ERROR_FILE_NOT_FOUND && DefaultLaunchRefuses(BindingHandle))
    {
        DPRINT1("Launch of the server of %S refused under the machine's default\n", ClsidString);
        return E_ACCESSDENIED;
    }
    if (Error != ERROR_SUCCESS)
        return S_OK;
    if (RtlValidRelativeSecurityDescriptor(Data, Size, 0) &&
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &Administrators) &&
        AllocateAndInitializeSid(&Nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &System) &&
        DeniesAdministratorsOnly(Data, Administrators, System) &&
        RpcImpersonateClient(BindingHandle) == RPC_S_OK)
    {
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        {
            Refused = IsPlainAdministrator(Token, Administrators) && !MayLaunch(Token, Data, Size);
            CloseHandle(Token);
        }
        RpcRevertToSelf();
    }

    if (Administrators != NULL)
        FreeSid(Administrators);
    if (System != NULL)
        FreeSid(System);
    HeapFree(GetProcessHeap(), 0, Data);
    if (Refused)
    {
        DPRINT1("Launch of the server of %S refused\n", ClsidString);
        return E_ACCESSDENIED;
    }
    return S_OK;
}

VOID
StartServiceStartServer(VOID)
{
    RPC_STATUS Status;

    Status = RpcServerUseProtseqEpW((RPC_WSTR)DCOMLAUNCH_START_PROTSEQ,
                                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    (RPC_WSTR)DCOMLAUNCH_START_ENDPOINT,
                                    NULL);
    if (Status != RPC_S_OK)
    {
        DPRINT1("RpcServerUseProtseqEpW() failed (Status %lx)\n", Status);
        return;
    }

    /* An interface is served on every endpoint of the process (the Plug and Play service of this svchost listens on
       a named pipe): only local callers may use this one */
    Status = RpcServerRegisterIfEx(IDcomLaunchServiceStart_v1_0_s_ifspec, NULL, NULL,
                                   RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT, NULL);
    if (Status != RPC_S_OK)
    {
        DPRINT1("RpcServerRegisterIf() failed (Status %lx)\n", Status);
        return;
    }

    /* Another service of this svchost process may listen already */
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (Status != RPC_S_OK && Status != RPC_S_ALREADY_LISTENING)
        DPRINT1("RpcServerListen() failed (Status %lx)\n", Status);
}

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), 0, len);
}

void __RPC_USER midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

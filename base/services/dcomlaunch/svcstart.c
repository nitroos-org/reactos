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
 * permission, or of the machine's default when the AppID has none.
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

/*
 * The launch permission of the caller for the AppID key AppIdKey (HKLM): the AppID's LaunchPermission, else the
 * machine's DefaultLaunchPermission, else DEFAULT_LAUNCH_PERMISSION. Only a value that is not there falls back to
 * the next one; a value that is there but cannot be read as a binary value, or is not a usable descriptor,
 * refuses. The caller is impersonated for the check only.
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

HRESULT
__cdecl
DcomLaunchStartLocalService(
    handle_t BindingHandle,
    const GUID *Clsid)
{
    static const REGSAM Views[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    WCHAR ClsidString[39], AppId[40], Key[96], Name[257], Params[512], *p;
    LPCWSTR Args[16];
    DWORD NumArgs = 0, Needed;
    LPQUERY_SERVICE_CONFIGW Config = NULL;
    SC_HANDLE Scm, Service;
    SERVICE_STATUS Status;
    ULONG i;
    HRESULT hr;

    if (Clsid == NULL)
        return E_INVALIDARG;

    _snwprintf(ClsidString, ARRAYSIZE(ClsidString), L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               Clsid->Data1, Clsid->Data2, Clsid->Data3, Clsid->Data4[0], Clsid->Data4[1], Clsid->Data4[2],
               Clsid->Data4[3], Clsid->Data4[4], Clsid->Data4[5], Clsid->Data4[6], Clsid->Data4[7]);
    ClsidString[ARRAYSIZE(ClsidString) - 1] = UNICODE_NULL;

    wcscpy(Key, L"Software\\Classes\\CLSID\\");
    wcscat(Key, ClsidString);
    for (i = 0; i < ARRAYSIZE(Views); i++)
    {
        if (ReadMachineString(Key, Views[i], L"AppID", AppId, ARRAYSIZE(AppId)))
            break;
    }
    if (i == ARRAYSIZE(Views) || AppId[0] != L'{' || wcslen(AppId) != 38)
        return REGDB_E_CLASSNOTREG;

    wcscpy(Key, L"Software\\Classes\\AppID\\");
    wcscat(Key, AppId);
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

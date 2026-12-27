/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared parts of the tests of the DCOM launcher's start of an AppID LocalService
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A test registers a scratch service whose image is the test executable, a class whose AppID names that
 * service as its LocalService, and asks the launcher (dcomlaunch_svcstart) to start the service for the class.
 * The service process runs ServiceProcess: it reports running until it is stopped.
 */

#pragma once

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <objbase.h>
#include <sddl.h>
#include <rpc.h>
#include <rpcndr.h>

#include "dcomlaunch_c.h"

typedef struct
{
    WCHAR Name[64];
    WCHAR ClsidKey[96];
    WCHAR AppIdKey[96];
    GUID Clsid;
    SC_HANDLE Scm;
    SC_HANDLE Service;
} LAUNCH_CASE;

/* The service process */
static SERVICE_STATUS_HANDLE LaunchStatusHandle;
static HANDLE LaunchStop;
static WCHAR LaunchServiceName[64];
static ULONG LaunchCount;

static void LaunchSetState(DWORD State)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS, State, State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0 };

    SetServiceStatus(LaunchStatusHandle, &Status);
}

static VOID WINAPI LaunchHandler(DWORD Control)
{
    if (Control == SERVICE_CONTROL_STOP)
    {
        LaunchSetState(SERVICE_STOP_PENDING);
        SetEvent(LaunchStop);
    }
}

static void WINAPI LaunchServiceMain(DWORD Argc, WCHAR **Argv)
{
    LaunchStatusHandle = RegisterServiceCtrlHandlerW(LaunchServiceName, LaunchHandler);
    if (!LaunchStatusHandle)
        return;
    LaunchStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    LaunchSetState(SERVICE_RUNNING);
    WaitForSingleObject(LaunchStop, 60000);
    LaunchSetState(SERVICE_STOPPED);
}

/* TRUE when this process was started as the scratch service (argv: exe test name) */
static BOOL LaunchServiceProcess(void)
{
    SERVICE_TABLE_ENTRYW Table[] = { { LaunchServiceName, LaunchServiceMain }, { NULL, NULL } };
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc < 3)
        return FALSE;
    MultiByteToWideChar(CP_ACP, 0, Argv[2], -1, LaunchServiceName, ARRAYSIZE(LaunchServiceName));
    StartServiceCtrlDispatcherW(Table);
    return TRUE;
}

/* The test process */
static void LaunchGuidString(const GUID *Guid, PWSTR Buffer)
{
    StringFromGUID2(Guid, Buffer, 39);
}

static BOOL LaunchSetString(HKEY Key, PCWSTR Value, PCWSTR Data)
{
    return RegSetValueExW(Key, Value, 0, REG_SZ, (const BYTE *)Data, (DWORD)(wcslen(Data) + 1) * sizeof(WCHAR)) ==
           ERROR_SUCCESS;
}

/* Registers the class, its AppID (with the launch permission Sddl unless it is NULL) and the stopped service */
static BOOL LaunchSetup(LAUNCH_CASE *Case, PCSTR TestName, PCWSTR Sddl)
{
    WCHAR ClsidString[39], AppIdString[39], Module[MAX_PATH], Command[MAX_PATH + 200];
    GUID AppId;
    HKEY Key;
    PSECURITY_DESCRIPTOR Sd = NULL;
    ULONG SdSize = 0;
    BOOL Ok;

    ZeroMemory(Case, sizeof(*Case));
    CoCreateGuid(&Case->Clsid);
    CoCreateGuid(&AppId);
    LaunchGuidString(&Case->Clsid, ClsidString);
    LaunchGuidString(&AppId, AppIdString);
    _snwprintf(Case->Name, ARRAYSIZE(Case->Name), L"DcomLaunchT%lu_%lu", GetCurrentProcessId(), ++LaunchCount);
    _snwprintf(Case->ClsidKey, ARRAYSIZE(Case->ClsidKey), L"Software\\Classes\\CLSID\\%ls", ClsidString);
    _snwprintf(Case->AppIdKey, ARRAYSIZE(Case->AppIdKey), L"Software\\Classes\\AppID\\%ls", AppIdString);

    Case->Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Case->Scm)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return FALSE;
    }
    GetModuleFileNameW(NULL, Module, ARRAYSIZE(Module));
    _snwprintf(Command, ARRAYSIZE(Command), L"\"%ls\" %S %ls", Module, TestName, Case->Name);
    Case->Service = CreateServiceW(Case->Scm, Case->Name, Case->Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                   SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, Command, NULL, NULL, NULL, NULL, NULL);
    if (!Case->Service)
    {
        skip("CreateService failed: %lu\n", GetLastError());
        return FALSE;
    }

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Case->ClsidKey, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &Key,
                        NULL) != ERROR_SUCCESS)
    {
        skip("no class key\n");
        return FALSE;
    }
    Ok = LaunchSetString(Key, L"AppID", AppIdString);
    RegCloseKey(Key);
    if (Ok && RegCreateKeyExW(HKEY_LOCAL_MACHINE, Case->AppIdKey, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL,
                              &Key, NULL) == ERROR_SUCCESS)
    {
        Ok = LaunchSetString(Key, L"LocalService", Case->Name);
        if (Ok && Sddl)
        {
            Ok = ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, &SdSize) &&
                 RegSetValueExW(Key, L"LaunchPermission", 0, REG_BINARY, Sd, SdSize) == ERROR_SUCCESS;
            if (Sd)
                LocalFree(Sd);
        }
        RegCloseKey(Key);
    }
    else
    {
        Ok = FALSE;
    }
    if (!Ok)
        skip("the registration of the class failed\n");
    return Ok;
}

/* Asks the launcher to start the service of the class; RPC_S_* when the launcher can not be reached */
static HRESULT LaunchStart(const GUID *Clsid)
{
    RPC_WSTR String = NULL;
    handle_t Binding = NULL;
    HRESULT hr;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)DCOMLAUNCH_START_PROTSEQ, NULL, (RPC_WSTR)DCOMLAUNCH_START_ENDPOINT,
                                 NULL, &String) != RPC_S_OK)
        return HRESULT_FROM_WIN32(RPC_S_INVALID_BINDING);
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&String);
    if (!Binding)
        return HRESULT_FROM_WIN32(RPC_S_INVALID_BINDING);

    RpcTryExcept
    {
        hr = DcomLaunchStartLocalService(Binding, Clsid);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        hr = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;
    RpcBindingFree(&Binding);
    return hr;
}

/* The state of the service once it has left the pending states (or after five seconds) */
static DWORD LaunchState(LAUNCH_CASE *Case)
{
    SERVICE_STATUS Status = { 0 };
    DWORD i;

    for (i = 0; i < 50; i++)
    {
        if (!QueryServiceStatus(Case->Service, &Status))
            return 0;
        if (Status.dwCurrentState == SERVICE_RUNNING || Status.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(100);
    }
    return Status.dwCurrentState;
}

/* A primary token of this process with administrators deny-only, and interactive users too when NoInteractive */
static HANDLE LaunchNonAdminToken(BOOL NoInteractive)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    SID_AND_ATTRIBUTES Disable[2] = { { NULL, 0 }, { NULL, 0 } };
    HANDLE Process = NULL, Restricted = NULL;

    if (AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &Disable[0].Sid) &&
        AllocateAndInitializeSid(&Nt, 1, SECURITY_INTERACTIVE_RID, 0, 0, 0, 0, 0, 0, 0, &Disable[1].Sid) &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Process))
    {
        if (!CreateRestrictedToken(Process, 0, NoInteractive ? 2 : 1, Disable, 0, NULL, 0, NULL, &Restricted))
            Restricted = NULL;
    }
    if (Process)
        CloseHandle(Process);
    if (Disable[0].Sid)
        FreeSid(Disable[0].Sid);
    if (Disable[1].Sid)
        FreeSid(Disable[1].Sid);
    return Restricted;
}

/* LaunchStart while impersonating Token */
static HRESULT LaunchStartAs(HANDLE Token, const GUID *Clsid)
{
    HRESULT hr;

    if (!ImpersonateLoggedOnUser(Token))
        return HRESULT_FROM_WIN32(GetLastError());
    hr = LaunchStart(Clsid);
    RevertToSelf();
    return hr;
}

static void LaunchCleanup(LAUNCH_CASE *Case)
{
    SERVICE_STATUS Status;
    DWORD i;

    if (Case->Service)
    {
        if (ControlService(Case->Service, SERVICE_CONTROL_STOP, &Status))
        {
            for (i = 0; i < 100; i++)
            {
                if (!QueryServiceStatus(Case->Service, &Status) || Status.dwCurrentState == SERVICE_STOPPED)
                    break;
                Sleep(100);
            }
        }
        DeleteService(Case->Service);
        CloseServiceHandle(Case->Service);
    }
    if (Case->Scm)
        CloseServiceHandle(Case->Scm);
    if (Case->AppIdKey[0])
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, Case->AppIdKey, KEY_WOW64_64KEY, 0);
    if (Case->ClsidKey[0])
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, Case->ClsidKey, KEY_WOW64_64KEY, 0);
    ZeroMemory(Case, sizeof(*Case));
}

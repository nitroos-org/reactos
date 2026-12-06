/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoPnpRemove test, user-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * iopnpremove_drv.sys reports a root device and attaches its own device to it. This part disables
 * that device: the PnP manager sends IRP_MN_REMOVE_DEVICE, the driver deletes its only device while it
 * handles the request and checks that it was not unloaded meanwhile. Then the driver must be unloaded
 * (the PnP manager unloads a PnP driver which has no device left after IRP_MN_REMOVE_DEVICE).
 * One run per boot for now: the driver object of the driver, which the service manager started, stays
 * after that unload, so the service counts as running and cannot be started again.
 */

#include <kmt_test.h>
#include <cfgmgr32.h>
#include <strsafe.h>

#define SERVICE_KEY L"SYSTEM\\CurrentControlSet\\Services\\Kmtest-IoPnpRemove"
#define DEVICE_PREFIX L"ROOT\\KMTEST-IOPNPREMOVE\\"

static
DWORD
ReadValue(
    _In_ PCWSTR Name)
{
    HKEY Key;
    DWORD Value = 0, Type, Size = sizeof(Value), Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICE_KEY, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return 0;
    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Value, &Size);
    RegCloseKey(Key);
    return (Error == ERROR_SUCCESS && Type == REG_DWORD) ? Value : 0;
}

static
DWORD
WaitForValue(
    _In_ PCWSTR Name,
    _In_ DWORD Milliseconds)
{
    DWORD Waited, Value = 0;

    for (Waited = 0; Waited <= Milliseconds; Waited += 100)
    {
        Value = ReadValue(Name);
        if (Value)
            break;
        Sleep(100);
    }
    return Value;
}

static
VOID
ClearValues(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICE_KEY, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    RegDeleteValueW(Key, L"Reported");
    RegDeleteValueW(Key, L"Removed");
    RegDeleteValueW(Key, L"Unloaded");
    RegCloseKey(Key);
}

/* The present device of the driver (an earlier run may have left a disabled one behind) */
static
BOOLEAN
FindDevice(
    _Out_ DEVINST *DevInst)
{
    WCHAR Filter[] = L"ROOT";
    PWSTR List, Id;
    ULONG Length = 0;
    CONFIGRET Cr;
    BOOLEAN Found = FALSE;

    Cr = CM_Get_Device_ID_List_SizeW(&Length, Filter, CM_GETIDLIST_FILTER_ENUMERATOR);
    if (Cr != CR_SUCCESS || !Length)
        return FALSE;
    List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length * sizeof(WCHAR));
    if (!List)
        return FALSE;
    Cr = CM_Get_Device_ID_ListW(Filter, List, Length, CM_GETIDLIST_FILTER_ENUMERATOR);
    if (Cr == CR_SUCCESS)
    {
        for (Id = List; *Id && !Found; Id += wcslen(Id) + 1)
        {
            ULONG Status, Problem;

            if (_wcsnicmp(Id, DEVICE_PREFIX, wcslen(DEVICE_PREFIX)) != 0)
                continue;
            if (CM_Locate_DevNodeW(DevInst, Id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
                continue;
            if (CM_Get_DevNode_Status(&Status, &Problem, *DevInst, 0) != CR_SUCCESS)
                continue;
            if (Status & DN_HAS_PROBLEM)
                continue;
            trace("Device %ls\n", Id);
            Found = TRUE;
        }
    }
    HeapFree(GetProcessHeap(), 0, List);
    return Found;
}

START_TEST(IoPnpRemove)
{
    DEVINST DevInst;
    CONFIGRET Cr;
    DWORD Error, Value, Tries;

    ClearValues();

    Error = KmtLoadDriver(L"IoPnpRemove", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Value = WaitForValue(L"Reported", 10000);
    ok_eq_ulong(Value, 1UL);
    if (Value != 1)
        goto Cleanup;

    /* The PnP manager starts the reported device in the background */
    for (Tries = 0; Tries < 100 && !FindDevice(&DevInst); Tries++)
        Sleep(100);
    if (!ok(Tries < 100, "The reported device was not found\n"))
        goto Cleanup;

    Cr = CM_Disable_DevNode(DevInst, 0);
    ok_eq_int(Cr, CR_SUCCESS);
    if (Cr != CR_SUCCESS)
        goto Cleanup;

    Value = WaitForValue(L"Removed", 10000);
    ok_eq_ulong(Value, 1UL);

    /* Unloaded = 1: after the removal, as the PnP manager does it; 2: before the removal had returned */
    Value = WaitForValue(L"Unloaded", 10000);
    ok_eq_ulong(Value, 1UL);

    /* Remove the disabled device again where the system supports it (not a part of the test) */
    Cr = CM_Uninstall_DevNode(DevInst, 0);
    if (Cr != CR_SUCCESS)
        trace("CM_Uninstall_DevNode returned %lu\n", Cr);

Cleanup:
    /* Stopping fails when the PnP manager has unloaded the driver already */
    KmtUnloadDriver();
}

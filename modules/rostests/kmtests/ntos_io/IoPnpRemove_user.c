/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoPnpRemove test, user-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * iopnpremove_drv.sys reports two root devices and attaches its own devices to them (two on the first
 * one). This part disables them one after the other: the PnP manager sends IRP_MN_REMOVE_DEVICE, the
 * driver deletes its devices of that stack while it handles the request and checks that it was not
 * unloaded meanwhile. After the first stack the driver still has a device and must stay loaded; after
 * the second it must be unloaded (the PnP manager unloads a PnP driver which has no device left after
 * IRP_MN_REMOVE_DEVICE).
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
    RegDeleteValueW(Key, L"Removed0");
    RegDeleteValueW(Key, L"Removed1");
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

/*
 * Disables one present device of the driver. The driver numbers the removed stacks (Removed0/Removed1 =
 * 1 for the first one, 2 for the second): returns the highest number, once it is Expected or after 10 s.
 */
static
DWORD
DisableOneDevice(
    _In_ DWORD Expected)
{
    DEVINST DevInst;
    CONFIGRET Cr;
    DWORD Tries, Removed = 0;

    /* The PnP manager starts the reported devices in the background */
    for (Tries = 0; Tries < 100 && !FindDevice(&DevInst); Tries++)
        Sleep(100);
    if (!ok(Tries < 100, "No present device of the driver found\n"))
        return 0;

    Cr = CM_Disable_DevNode(DevInst, 0);
    ok_eq_int(Cr, CR_SUCCESS);
    if (Cr != CR_SUCCESS)
        return 0;

    for (Tries = 0; Tries <= 100; Tries++)
    {
        Removed = max(ReadValue(L"Removed0"), ReadValue(L"Removed1"));
        if (Removed >= Expected)
            break;
        Sleep(100);
    }
    return Removed;
}

START_TEST(IoPnpRemove)
{
    DWORD Error, Value;

    ClearValues();

    Error = KmtLoadDriver(L"IoPnpRemove", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Value = WaitForValue(L"Reported", 10000);
    ok_eq_ulong(Value, 1UL);
    if (Value != 1)
        goto Cleanup;

    /* The first removal leaves the driver a device in the other stack: it stays loaded */
    Value = DisableOneDevice(1);
    ok_eq_ulong(Value, 1UL);
    if (Value != 1)
        goto Cleanup;
    Sleep(500);
    ok_eq_ulong(ReadValue(L"Unloaded"), 0UL);

    Value = DisableOneDevice(2);
    ok_eq_ulong(Value, 2UL);

    /* Unloaded = 1: after the last removal, as the PnP manager does it; 2: inside a removal */
    Value = WaitForValue(L"Unloaded", 10000);
    ok_eq_ulong(Value, 1UL);

Cleanup:
    /* Stopping fails when the PnP manager has unloaded the driver already */
    KmtUnloadDriver();
}

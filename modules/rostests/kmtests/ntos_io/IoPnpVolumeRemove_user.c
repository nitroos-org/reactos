/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoPnpVolumeRemove test, user-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * iopnpvolumeremove_drv.sys reports a root device with a bus device on it, which enumerates one
 * disk PDO; the driver mounts a volume device of its own on the disk's VPB and then stops reporting
 * the disk. The PnP manager sends the removal requests to the mounted volume device and must hold a
 * reference of its own on it while it does (the file system may delete a dismounted volume device at
 * any time): the volume device records its references while it handles each request. This part loads
 * the driver, waits for the steps (written to the service key), and disables the root device at the
 * end, which removes the bus device and unloads the driver.
 * One run per boot, as IoPnpRemove: the driver object stays after the PnP manager unloaded the driver.
 */

#include <kmt_test.h>
#include <cfgmgr32.h>

#define SERVICE_KEY L"SYSTEM\\CurrentControlSet\\Services\\Kmtest-IoPnpVolumeRemove"
#define DEVICE_PREFIX L"ROOT\\KMTEST-IOPNPVOLUMEREMOVE\\"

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
    static PCWSTR Names[] = { L"Reported", L"Enumerated", L"Mounted", L"SurpriseRemoved", L"Removed",
                              L"SurpriseReferences", L"RemoveReferences", L"Done", L"BusRemoved", L"Unloaded" };
    HKEY Key;
    ULONG i;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICE_KEY, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    for (i = 0; i < sizeof(Names) / sizeof(Names[0]); i++)
        RegDeleteValueW(Key, Names[i]);
    RegCloseKey(Key);
}

/* The present root device of the driver (an earlier run may have left a disabled one behind) */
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
            Found = TRUE;
        }
    }
    HeapFree(GetProcessHeap(), 0, List);
    return Found;
}

START_TEST(IoPnpVolumeRemove)
{
    DEVINST DevInst;
    DWORD Error, Tries, References;

    ClearValues();

    Error = KmtLoadDriver(L"IoPnpVolumeRemove", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    ok_eq_ulong(WaitForValue(L"Reported", 10000), 1UL);
    ok_eq_ulong(WaitForValue(L"Enumerated", 25000), 1UL);
    ok_eq_ulong(WaitForValue(L"Mounted", 10000), 1UL);
    ok_eq_ulong(WaitForValue(L"SurpriseRemoved", 25000), 1UL);
    ok_eq_ulong(WaitForValue(L"Removed", 25000), 1UL);
    ok_eq_ulong(WaitForValue(L"Done", 10000), 1UL);

    /* The requests reached the volume device (100 = no extra reference), and the PnP manager held a reference
       of its own besides the one the call takes on the top of the stack */
    References = ReadValue(L"SurpriseReferences");
    ok(References != 99, "IRP_MN_SURPRISE_REMOVAL did not reach the mounted volume device\n");
    ok(References >= 102, "The volume device had %ld references more during IRP_MN_SURPRISE_REMOVAL, expected 2 or more\n",
       (LONG)References - 100);
    References = ReadValue(L"RemoveReferences");
    ok(References != 99, "IRP_MN_REMOVE_DEVICE did not reach the mounted volume device\n");
    ok(References >= 102, "The volume device had %ld references more during IRP_MN_REMOVE_DEVICE, expected 2 or more\n",
       (LONG)References - 100);

    /* Disable the root device: the bus device goes, and the driver with it */
    for (Tries = 0; Tries < 50 && !FindDevice(&DevInst); Tries++)
        Sleep(100);
    if (ok(Tries < 50, "No present root device of the driver found\n"))
    {
        ok_eq_int(CM_Disable_DevNode(DevInst, 0), CR_SUCCESS);
        ok_eq_ulong(WaitForValue(L"BusRemoved", 10000), 1UL);
    }

    /* Stopping fails when the PnP manager has unloaded the driver already */
    KmtUnloadDriver();
}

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
 * The driver is started by the service manager. After the PnP manager's unload its driver object must be
 * gone (\Driver\Kmtest-IoPnpRemove) and its image unloaded, as for a driver that the PnP manager loaded,
 * so that the service can be started again: the test runs twice.
 * A third round has the driver's work item report and attach its devices before DriverEntry returns
 * (with two processors that happens by chance): DriverEntry created no device itself, so the driver is
 * still a PnP driver and must be unloaded in the same way.
 * A fourth round has a work item of the driver create a device before DriverEntry returns, and
 * DriverEntry delete that device and keep one it created itself: the driver is a legacy driver, which
 * stays loaded and which the service stop unloads.
 */

#include <kmt_test.h>
#include <ndk/exfuncs.h>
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
    RegDeleteValueW(Key, L"ReportedBeforeReturn");
    RegDeleteValueW(Key, L"KeptOwnDevice");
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

/* Whether \Driver has the driver object of the test driver: 1 yes, 0 no, -1 the directory cannot be read */
static
INT
DriverObjectExists(VOID)
{
    UNICODE_STRING DirectoryName = RTL_CONSTANT_STRING(L"\\Driver");
    UNICODE_STRING DriverName = RTL_CONSTANT_STRING(L"Kmtest-IoPnpRemove");
    OBJECT_ATTRIBUTES ObjectAttributes;
    POBJECT_DIRECTORY_INFORMATION Info;
    ULONG_PTR Buffer[512 / sizeof(ULONG_PTR)];
    ULONG Context = 0, ReturnLength;
    HANDLE Directory;
    NTSTATUS Status;
    BOOLEAN Restart = TRUE;
    INT Found = 0;

    InitializeObjectAttributes(&ObjectAttributes, &DirectoryName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Directory, DIRECTORY_QUERY, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return -1;
    for (;;)
    {
        Status = NtQueryDirectoryObject(Directory, Buffer, sizeof(Buffer), TRUE, Restart, &Context, &ReturnLength);
        Restart = FALSE;
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (!NT_SUCCESS(Status))
        {
            Found = -1;
            break;
        }
        Info = (POBJECT_DIRECTORY_INFORMATION)Buffer;
        if (RtlEqualUnicodeString(&Info->Name, &DriverName, TRUE))
        {
            Found = 1;
            break;
        }
    }
    NtClose(Directory);
    return Found;
}

/* Whether the image of the test driver is loaded: 1 yes, 0 no, -1 the module list cannot be read */
static
INT
DriverImageLoaded(VOID)
{
    PRTL_PROCESS_MODULES Modules;
    ULONG Length = 64 * 1024, i;
    NTSTATUS Status;
    INT Found = -1;

    for (;;)
    {
        Modules = HeapAlloc(GetProcessHeap(), 0, Length);
        if (!Modules)
            return -1;
        Status = NtQuerySystemInformation(SystemModuleInformation, Modules, Length, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Modules);
        Length += 4096;
    }
    if (NT_SUCCESS(Status))
    {
        Found = 0;
        for (i = 0; i < Modules->NumberOfModules; i++)
        {
            PRTL_PROCESS_MODULE_INFORMATION Module = &Modules->Modules[i];

            if (!_stricmp((PCSTR)Module->FullPathName + Module->OffsetToFileName, "iopnpremove_drv.sys"))
            {
                Found = 1;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Modules);
    return Found;
}

#define OPTIONS_KEY L"SOFTWARE\\ReactOS-Kmtest\\IoPnpRemove"

/* Asks the driver to wait in DriverEntry until its work item has reported and attached its devices (1),
 * or for the legacy case (2) */
static
VOID
SetReportBeforeReturn(
    _In_ DWORD Value)
{
    HKEY Key;

    if (!Value)
    {
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, OPTIONS_KEY);
        return;
    }
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, OPTIONS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        ok(0, "Cannot create the options key\n");
        return;
    }
    RegSetValueExW(Key, L"ReportBeforeReturn", 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
    RegCloseKey(Key);
}

static
VOID
RunRound(
    _In_ ULONG Round,
    _In_ BOOLEAN BeforeReturn)
{
    DWORD Error, Value;
    INT Exists = 1, Loaded = 1;
    ULONG Waited;

    trace("Round %lu%s\n", Round, BeforeReturn ? ": devices created before DriverEntry returns" : "");
    ClearValues();

    SetReportBeforeReturn(BeforeReturn ? 1 : 0);
    Error = KmtLoadDriver(L"IoPnpRemove", TRUE);
    SetReportBeforeReturn(0);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Value = WaitForValue(L"Reported", 10000);
    ok_eq_ulong(Value, 1UL);
    if (Value != 1)
        goto Cleanup;
    if (BeforeReturn)
        ok(ReadValue(L"ReportedBeforeReturn") == 1, "Round %lu: the devices were not created before DriverEntry returned: %lu\n",
           Round, ReadValue(L"ReportedBeforeReturn"));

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
    ok(Value == 1, "Round %lu: Unloaded = %lu, expected 1\n", Round, Value);

    /* The driver object and the image go with the unload */
    for (Waited = 0; Waited <= 5000; Waited += 100)
    {
        Exists = DriverObjectExists();
        Loaded = DriverImageLoaded();
        if (Exists != 1 && Loaded != 1)
            break;
        Sleep(100);
    }
    ok(Exists == 0, "Round %lu: \\Driver\\Kmtest-IoPnpRemove after the unload: %d\n", Round, Exists);
    ok(Loaded == 0, "Round %lu: iopnpremove_drv.sys loaded after the unload: %d\n", Round, Loaded);

Cleanup:
    /* Stopping fails when the PnP manager has unloaded the driver already */
    KmtUnloadDriver();
}

/*
 * The legacy case: a work item of the driver creates a device before DriverEntry returns, and
 * DriverEntry deletes it and keeps a device it created itself. The driver is a legacy driver: it stays
 * loaded with its device, and the service stop unloads it.
 */
static
VOID
RunLegacyRound(
    _In_ ULONG Round)
{
    DWORD Error, Value;
    INT Exists = 1, Loaded = 1;
    ULONG Waited;

    trace("Round %lu: DriverEntry keeps its own device and deletes the work item's device\n", Round);
    ClearValues();

    SetReportBeforeReturn(2);
    Error = KmtLoadDriver(L"IoPnpRemove", TRUE);
    SetReportBeforeReturn(0);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Value = WaitForValue(L"KeptOwnDevice", 10000);
    ok(Value == 1, "Round %lu: KeptOwnDevice = %lu, expected 1\n", Round, Value);
    if (Value != 1)
        goto Cleanup;

    /* A legacy driver stays loaded */
    Sleep(500);
    ok_eq_ulong(ReadValue(L"Unloaded"), 0UL);
    ok(DriverObjectExists() == 1, "Round %lu: \\Driver\\Kmtest-IoPnpRemove missing before the service stop\n", Round);

    /* The service stop unloads it */
    KmtUnloadDriverKeepService();
    Value = WaitForValue(L"Unloaded", 10000);
    ok(Value == 1, "Round %lu: Unloaded = %lu after the service stop, expected 1\n", Round, Value);

    for (Waited = 0; Waited <= 5000; Waited += 100)
    {
        Exists = DriverObjectExists();
        Loaded = DriverImageLoaded();
        if (Exists != 1 && Loaded != 1)
            break;
        Sleep(100);
    }
    ok(Exists == 0, "Round %lu: \\Driver\\Kmtest-IoPnpRemove after the service stop: %d\n", Round, Exists);
    ok(Loaded == 0, "Round %lu: iopnpremove_drv.sys loaded after the service stop: %d\n", Round, Loaded);

Cleanup:
    KmtUnloadDriver();
}

START_TEST(IoPnpRemove)
{
    RunRound(1, FALSE);
    RunRound(2, FALSE);
    RunRound(3, TRUE);
    RunLegacyRound(4);
}

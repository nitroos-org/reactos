/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfDeviceSecurity test driver: a KMDF driver with devices that ask for different security
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <ntddk.h>
#include <windef.h>
#include <wdf.h>
#include <wdmsec.h>

static
NTSTATUS
CreateControlDevice(
    _In_ WDFDRIVER Driver,
    _In_ PCWSTR Sddl,
    _In_ PCWSTR Name,
    _In_ PCWSTR LinkName)
{
    PWDFDEVICE_INIT DeviceInit;
    UNICODE_STRING String;
    WDFDEVICE Device;
    NTSTATUS Status;

    RtlInitUnicodeString(&String, Sddl);
    DeviceInit = WdfControlDeviceInitAllocate(Driver, &String);
    if (!DeviceInit)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitUnicodeString(&String, Name);
    Status = WdfDeviceInitAssignName(DeviceInit, &String);
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &Device);
    if (!NT_SUCCESS(Status))
    {
        DbgPrint("WdfDeviceSecurity: %ls failed with 0x%lx\n", Name, Status);
        if (DeviceInit)
            WdfDeviceInitFree(DeviceInit);
        return Status;
    }

    RtlInitUnicodeString(&String, LinkName);
    Status = WdfDeviceCreateSymbolicLink(Device, &String);
    WdfControlFinishInitializing(Device);
    return Status;
}

/* A named function device, for which the driver gives no string */
static
NTSTATUS
NTAPI
TestDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    DECLARE_CONST_UNICODE_STRING(Name, L"\\Device\\KmtWdfDefault");
    DECLARE_CONST_UNICODE_STRING(LinkName, L"\\DosDevices\\Global\\KmtWdfDefault");
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    Status = WdfDeviceInitAssignName(DeviceInit, &Name);
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &Device);
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreateSymbolicLink(Device, &LinkName);
    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    PDEVICE_OBJECT Pdo = NULL;
    WDFDRIVER Driver;
    NTSTATUS Status;

    WDF_DRIVER_CONFIG_INIT(&Config, TestDeviceAdd);
    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, &Driver);
    if (NT_SUCCESS(Status))
    {
        Status = CreateControlDevice(Driver, SDDL_DEVOBJ_SYS_ALL_ADM_ALL,
                                     L"\\Device\\KmtWdfAdmins", L"\\DosDevices\\Global\\KmtWdfAdmins");
    }
    if (NT_SUCCESS(Status))
    {
        Status = CreateControlDevice(Driver, SDDL_DEVOBJ_SYS_ALL_ADM_RWX_WORLD_R_RES_R,
                                     L"\\Device\\KmtWdfReaders", L"\\DosDevices\\Global\\KmtWdfReaders");
    }
    if (NT_SUCCESS(Status))
    {
        Status = CreateControlDevice(Driver, SDDL_DEVOBJ_KERNEL_ONLY,
                                     L"\\Device\\KmtWdfKernel", L"\\DosDevices\\Global\\KmtWdfKernel");
    }
    if (NT_SUCCESS(Status))
    {
        Status = CreateControlDevice(Driver, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;UD)",
                                     L"\\Device\\KmtWdfUmdf", L"\\DosDevices\\Global\\KmtWdfUmdf");
    }
    if (NT_SUCCESS(Status))
    {
        /* Accounts of a domain: the other entries of the string apply */
        Status = CreateControlDevice(Driver, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;DA)(A;;GR;;;WD)",
                                     L"\\Device\\KmtWdfDomain", L"\\DosDevices\\Global\\KmtWdfDomain");
    }
    if (NT_SUCCESS(Status))
    {
        /* A string that cannot be read: the system and administrators */
        Status = CreateControlDevice(Driver, L"D:P(A;;GA;;;SY)(A;;GRGW;;;WD)(A;;GA;;;ZZ)",
                                     L"\\Device\\KmtWdfUnread", L"\\DosDevices\\Global\\KmtWdfUnread");
    }
    if (NT_SUCCESS(Status))
        Status = IoReportDetectedDevice(DriverObject, InterfaceTypeUndefined, -1, -1, NULL, NULL, FALSE, &Pdo);
    if (NT_SUCCESS(Status))
        Status = DriverObject->DriverExtension->AddDevice(DriverObject, Pdo);
    return Status;
}

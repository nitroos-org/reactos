/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A request that a USB hub, its ports or its controller do not serve is completed with an error
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <winioctl.h>
#include <usbioctl.h>

/* A property request of kernel streaming, and a USB request code that is not assigned */
#define IOCTL_KS_PROPERTY_      CTL_CODE(0x2f, 0x000, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_USB_UNASSIGNED_   CTL_CODE(FILE_DEVICE_USB, 0x3ff, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* As USB_CYCLE_PORT_PARAMS */
typedef struct _CYCLE_PORT
{
    ULONG ConnectionIndex;
    ULONG StatusReturned;
} CYCLE_PORT;

static
NTSTATUS
Send(HANDLE Device, ULONG Code, PVOID Buffer, ULONG Length, PIO_STATUS_BLOCK Iosb)
{
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    NTSTATUS Status;

    Iosb->Status = STATUS_PENDING;
    Iosb->Information = 0;
    Status = NtDeviceIoControlFile(Device, Event, NULL, NULL, Iosb, Code, Buffer, Length, Buffer, Length);
    if (Status == STATUS_PENDING)
    {
        /* A request that nobody completes stays pending */
        if (WaitForSingleObject(Event, 5000) == WAIT_OBJECT_0)
            Status = Iosb->Status;
    }
    CloseHandle(Event);
    return Status;
}

static
void
TestDevice(PCWSTR Name, PULONG Hubs, PULONG Devices)
{
    CYCLE_PORT Cycle;
    USB_NODE_INFORMATION Node;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING NameString;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Device;
    ULONG Buffer[16];
    UCHAR Ports;

    RtlInitUnicodeString(&NameString, Name);
    InitializeObjectAttributes(&Attributes, &NameString, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* Not synchronous: a request that stays pending must not hold the test */
    Status = NtOpenFile(&Device, FILE_READ_DATA | FILE_WRITE_DATA, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    if (!NT_SUCCESS(Status))
    {
        if (Status != STATUS_OBJECT_NAME_NOT_FOUND)
            trace("%ls: open 0x%lx\n", Name, Status);
        return;
    }
    ++*Devices;

    ZeroMemory(&Node, sizeof(Node));
    Status = Send(Device, IOCTL_USB_GET_NODE_INFORMATION, &Node, sizeof(Node), &Iosb);
    Ports = Node.u.HubInformation.HubDescriptor.bNumberOfPorts;
    if (wcsstr(Name, L"PDO") && NT_SUCCESS(Status) && Iosb.Information == sizeof(Node) && Node.NodeType == UsbHub && Ports)
    {
        ++*Hubs;
        trace("%ls: hub with %u ports\n", Name, Ports);

        /* Port 0 is no port: nothing is cycled where the request is served */
        ZeroMemory(&Cycle, sizeof(Cycle));
        Status = Send(Device, IOCTL_USB_HUB_CYCLE_PORT, &Cycle, sizeof(Cycle), &Iosb);
        ok(NT_ERROR(Status), "%ls: cycle port 0x%lx\n", Name, Status);
        trace("%ls: cycle port 0x%lx\n", Name, Status);

        ZeroMemory(&Node, sizeof(Node));
        Status = Send(Device, IOCTL_USB_GET_NODE_INFORMATION, &Node, sizeof(Node), &Iosb);
        ok(Status == STATUS_SUCCESS, "%ls: node information 0x%lx\n", Name, Status);
        ok(Node.u.HubInformation.HubDescriptor.bNumberOfPorts == Ports, "%ls: %u ports, before %u\n",
           Name, Node.u.HubInformation.HubDescriptor.bNumberOfPorts, Ports);
    }

    ZeroMemory(Buffer, sizeof(Buffer));
    Status = Send(Device, IOCTL_KS_PROPERTY_, Buffer, sizeof(Buffer), &Iosb);
    ok(NT_ERROR(Status), "%ls: property request 0x%lx\n", Name, Status);
    trace("%ls: property request 0x%lx\n", Name, Status);

    ZeroMemory(Buffer, sizeof(Buffer));
    Status = Send(Device, IOCTL_USB_UNASSIGNED_, Buffer, sizeof(Buffer), &Iosb);
    ok(NT_ERROR(Status), "%ls: unassigned request 0x%lx\n", Name, Status);
    trace("%ls: unassigned request 0x%lx\n", Name, Status);

    NtClose(Device);
}

START_TEST(UsbHubControl)
{
    static const PCWSTR Formats[] = { L"\\Device\\USBFDO-%lu", L"\\Device\\USBPDO-%lu" };
    ULONG Hubs = 0, Devices = 0, i, j;
    WCHAR Name[64];

    if (!is_reactos())
    {
        skip("The hub may cycle a port\n");
        return;
    }

    for (i = 0; i < RTL_NUMBER_OF(Formats); i++)
    {
        for (j = 0; j < 16; j++)
        {
            _snwprintf(Name, RTL_NUMBER_OF(Name), Formats[i], j);
            TestDevice(Name, &Hubs, &Devices);
        }
    }
    trace("%lu devices, %lu hubs\n", Devices, Hubs);
    if (!Hubs)
        skip("No USB hub\n");
}

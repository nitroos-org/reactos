/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the requests which acpi.sys accepts from a program
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <windows.h>
#include <winioctl.h>
#include <acpiioct.h>
#include <setupapi.h>

/* from poclass.h, which needs the kernel headers */
static const GUID GUID_DEVICE_SYS_BUTTON = {0x4AFA3D53, 0x74A7, 0x11d0, {0xbe, 0x5e, 0x00, 0xA0, 0xC9, 0x06, 0x28, 0x57}};
#define IOCTL_GET_SYS_BUTTON_CAPS   CTL_CODE(FILE_DEVICE_BATTERY, 0x50, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_GET_SYS_BUTTON_EVENT  CTL_CODE(FILE_DEVICE_BATTERY, 0x51, METHOD_BUFFERED, FILE_READ_ACCESS)
#define SYS_BUTTON_POWER            0x00000001
#define SYS_BUTTON_SLEEP            0x00000002
#define SYS_BUTTON_LID              0x00000004

static HANDLE OpenButtonDevice(void)
{
    struct
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Data;
        WCHAR Path[MAX_PATH];
    } Detail;
    SP_DEVICE_INTERFACE_DATA Interface;
    HDEVINFO DevInfo;
    HANDLE Device = INVALID_HANDLE_VALUE;

    DevInfo = SetupDiGetClassDevsW(&GUID_DEVICE_SYS_BUTTON, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (DevInfo == INVALID_HANDLE_VALUE)
        return Device;

    Interface.cbSize = sizeof(Interface);
    Detail.Data.cbSize = sizeof(Detail.Data);
    if (SetupDiEnumDeviceInterfaces(DevInfo, NULL, &GUID_DEVICE_SYS_BUTTON, 0, &Interface) &&
        SetupDiGetDeviceInterfaceDetailW(DevInfo, &Interface, &Detail.Data, sizeof(Detail), NULL, NULL))
    {
        Device = CreateFileW(Detail.Data.DevicePath, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }

    SetupDiDestroyDeviceInfoList(DevInfo);
    return Device;
}

START_TEST(DeviceRequests)
{
    ACPI_EVAL_INPUT_BUFFER Input;
    ULONG Output[16], Value;
    DWORD Returned;
    HANDLE Device;
    BOOL Success;

    Device = OpenButtonDevice();
    if (Device == INVALID_HANDLE_VALUE)
    {
        skip("No button device, error %lu\n", GetLastError());
        return;
    }

    /* the capabilities can be read */
    Value = 0;
    Success = DeviceIoControl(Device, IOCTL_GET_SYS_BUTTON_CAPS, NULL, 0, &Value, sizeof(Value), &Returned, NULL);
    ok(Success, "Error %lu\n", GetLastError());
    ok(Returned == sizeof(Value), "%lu bytes\n", Returned);
    ok(Value != 0 && !(Value & ~(SYS_BUTTON_POWER | SYS_BUTTON_SLEEP | SYS_BUTTON_LID)), "Capabilities %lx\n", Value);

    /* a program does not wait for the buttons */
    SetLastError(0xdeadbeef);
    Success = DeviceIoControl(Device, IOCTL_GET_SYS_BUTTON_EVENT, NULL, 0, &Value, sizeof(Value), &Returned, NULL);
    ok(!Success && GetLastError() == ERROR_ACCESS_DENIED, "Success %d, error %lu\n", Success, GetLastError());

    /* a program does not evaluate methods */
    ZeroMemory(&Input, sizeof(Input));
    Input.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE;
    Input.MethodNameAsUlong = 'ATS_'; // _STA
    SetLastError(0xdeadbeef);
    Success = DeviceIoControl(Device, IOCTL_ACPI_EVAL_METHOD, &Input, sizeof(Input), Output, sizeof(Output), &Returned, NULL);
    ok(!Success && GetLastError() == ERROR_ACCESS_DENIED, "Success %d, error %lu\n", Success, GetLastError());

    SetLastError(0xdeadbeef);
    Success = DeviceIoControl(Device, IOCTL_ACPI_ASYNC_EVAL_METHOD, &Input, sizeof(Input), Output, sizeof(Output), &Returned, NULL);
    ok(!Success && GetLastError() == ERROR_ACCESS_DENIED, "Success %d, error %lu\n", Success, GetLastError());

    CloseHandle(Device);
}

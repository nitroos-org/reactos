/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for NtUserEnumDisplaySettings
 * PROGRAMMERS:
 */

#include "../win32nt.h"



static struct
{
    DEVMODEW devmode;
    CHAR buffer[0xffff];
} data;

START_TEST(NtUserEnumDisplaySettings)
{
    UNICODE_STRING usDeviceName;
    WCHAR szName[] = L"DISPLAY";
    NTSTATUS Status;
    INT i;

    SetLastError(ERROR_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, 0, 0, 0);
    TEST(Status == STATUS_ACCESS_VIOLATION);
    TEST(GetLastError() == ERROR_SUCCESS);

    data.devmode.dmDriverExtra = 0;
    for (i = 0; i < 2 * sizeof(DEVMODEW); i++)
    {
        data.devmode.dmSize = i;
        Status = NtUserEnumDisplaySettings(NULL, 1000, (DEVMODEW*)&data, 0);
        if (i != sizeof(DEVMODEW))
        {
            TEST(Status == STATUS_BUFFER_TOO_SMALL);
        }
    }
    TEST(GetLastError() == ERROR_SUCCESS);

    usDeviceName.Buffer = NULL;
    usDeviceName.Length = 0;
    usDeviceName.MaximumLength = 0;
    Status = NtUserEnumDisplaySettings(&usDeviceName, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_BUFFER_TOO_SMALL);
    Status = NtUserEnumDisplaySettings(&usDeviceName, -4, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_BUFFER_TOO_SMALL);

    data.devmode.dmSize = sizeof(DEVMODEW);
    data.devmode.dmDriverExtra = 0xffff;
    Status = NtUserEnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);

    data.devmode.dmSize = sizeof(DEVMODEW);
    data.devmode.dmDriverExtra = 0;
    Status = NtUserEnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);

    usDeviceName.Buffer = NULL;
    usDeviceName.Length = 0;
    usDeviceName.MaximumLength = 0;
    Status = NtUserEnumDisplaySettings(&usDeviceName, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_INVALID_PARAMETER_1);
    Status = NtUserEnumDisplaySettings(&usDeviceName, -4, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_INVALID_PARAMETER_1);

    Status = NtUserEnumDisplaySettings(NULL, 0, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, 1, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, 2, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, 4, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, 8, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);

    /* iModeNum out of range */
    Status = NtUserEnumDisplaySettings(NULL, 5000, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_INVALID_PARAMETER_2);

    /* Secret values? */
    Status = NtUserEnumDisplaySettings(NULL, -1, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);
    Status = NtUserEnumDisplaySettings(NULL, -2, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_SUCCESS);

    /* Windows 10 22H2 (measured): -3 returns STATUS_SUCCESS and writes only dmFields (width, height and frequency)
       and these three values, the current ones; everything else of the structure stays as it was */
    {
        DEVMODEW Current, Size;

        ZeroMemory(&Current, sizeof(Current));
        Current.dmSize = sizeof(Current);
        Status = NtUserEnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &Current, 0);
        ok_ntstatus(Status, STATUS_SUCCESS);

        memset(&Size, 0xCC, sizeof(Size));
        Size.dmSize = sizeof(Size);
        Size.dmDriverExtra = 0;
        Status = NtUserEnumDisplaySettings(NULL, -3, &Size, 0);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_hex(Size.dmFields, DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY);
        ok_int(Size.dmPelsWidth, Current.dmPelsWidth);
        ok_int(Size.dmPelsHeight, Current.dmPelsHeight);
        ok_int(Size.dmDisplayFrequency, Current.dmDisplayFrequency);
        ok_hex(Size.dmSpecVersion, 0xCCCC);
        ok_hex(Size.dmDriverVersion, 0xCCCC);
        ok_hex(Size.dmBitsPerPel, 0xCCCCCCCC);
        ok_hex(Size.dmDisplayFlags, 0xCCCCCCCC);
        ok_int(Size.dmDeviceName[0], 0xCCCC);
    }
    Status = NtUserEnumDisplaySettings(NULL, -4, (DEVMODEW*)&data, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);

    Status = NtUserEnumDisplaySettings(&usDeviceName, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_INVALID_PARAMETER_1);

    usDeviceName.Buffer = szName;
    usDeviceName.Length = (USHORT)wcslen(szName);
    usDeviceName.MaximumLength = usDeviceName.Length;
    Status = NtUserEnumDisplaySettings(&usDeviceName, ENUM_CURRENT_SETTINGS, (DEVMODEW*)&data, 0);
    TEST(Status == STATUS_INVALID_PARAMETER_1);

    Status = NtUserEnumDisplaySettings(&usDeviceName, 1000, (DEVMODEW*)&data, 123456);
    TEST(Status == STATUS_INVALID_PARAMETER_1);

    TEST(GetLastError() == ERROR_SUCCESS);

}

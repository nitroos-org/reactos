/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test for ChangeDisplaySettingsEx without a device name: the request is for the primary display
 *
 * Each request gets the answer that it gets with the name of the primary display. This matters with several displays.
 */

#include "precomp.h"

static LONG
Request(const WCHAR *Device, DWORD Width, DWORD Height, DWORD Fields, DWORD Bpp, DWORD Freq)
{
    DEVMODEW dm;

    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | Fields;
    dm.dmPelsWidth = Width;
    dm.dmPelsHeight = Height;
    dm.dmBitsPerPel = Bpp;
    dm.dmDisplayFrequency = Freq;
    return ChangeDisplaySettingsExW(Device, &dm, NULL, CDS_TEST, NULL);
}

START_TEST(ChangeDisplaySettingsNoName)
{
    DISPLAY_DEVICEW Device, Primary;
    DEVMODEW Current, Named;
    DWORD i, Attached = 0, W, H, B, F;
    LONG NoName, WithName;
    struct { DWORD Width, Height, Fields, Bpp, Freq; } Requests[9];

    ZeroMemory(&Primary, sizeof(Primary));
    for (i = 0; ; i++)
    {
        ZeroMemory(&Device, sizeof(Device));
        Device.cb = sizeof(Device);
        if (!EnumDisplayDevicesW(NULL, i, &Device, 0))
            break;
        if (Device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)
            Attached++;
        if (Device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
            Primary = Device;
    }
    trace("%lu displays attached, %d monitors\n", Attached, GetSystemMetrics(SM_CMONITORS));

    ZeroMemory(&Current, sizeof(Current));
    Current.dmSize = sizeof(Current);
    ZeroMemory(&Named, sizeof(Named));
    Named.dmSize = sizeof(Named);
    if (!Primary.cb ||
        !EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Current) ||
        !EnumDisplaySettingsW(Primary.DeviceName, ENUM_CURRENT_SETTINGS, &Named))
    {
        skip("No primary display with a current mode\n");
        return;
    }
    W = Current.dmPelsWidth;
    H = Current.dmPelsHeight;
    B = Current.dmBitsPerPel;
    F = Current.dmDisplayFrequency;
    ok(Named.dmPelsWidth == W && Named.dmPelsHeight == H, "%ls has %lux%lu, without a name it is %lux%lu\n",
       Primary.DeviceName, Named.dmPelsWidth, Named.dmPelsHeight, W, H);

    ZeroMemory(Requests, sizeof(Requests));
    for (i = 0; i < _countof(Requests); i++)
    {
        Requests[i].Width = W;
        Requests[i].Height = H;
    }
    /* 0: only the size */
    Requests[1].Fields = DM_BITSPERPEL;
    Requests[1].Bpp = B;
    Requests[2].Fields = DM_DISPLAYFREQUENCY; /* the rate 0 */
    Requests[3].Fields = DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    Requests[3].Bpp = B;
    Requests[3].Freq = F;
    Requests[4].Fields = DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    Requests[4].Bpp = B;
    Requests[4].Freq = 97;
    Requests[5].Width = W + 3;
    Requests[6].Width = W + 3;
    Requests[6].Fields = DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    Requests[6].Bpp = B;
    Requests[7].Fields = DM_BITSPERPEL; /* the depth 0 */
    Requests[8].Fields = DM_BITSPERPEL;
    Requests[8].Bpp = 16;

    for (i = 0; i < _countof(Requests); i++)
    {
        WithName = Request(Primary.DeviceName, Requests[i].Width, Requests[i].Height, Requests[i].Fields,
                           Requests[i].Bpp, Requests[i].Freq);
        NoName = Request(NULL, Requests[i].Width, Requests[i].Height, Requests[i].Fields,
                         Requests[i].Bpp, Requests[i].Freq);
        ok(NoName == WithName, "Request %lu: %ld without a name, %ld for %ls\n", i, NoName, WithName, Primary.DeviceName);
        if (i <= 3)
            ok_long(NoName, DISP_CHANGE_SUCCESSFUL);
    }

    /* The mode in the registry */
    NoName = ChangeDisplaySettingsExW(NULL, NULL, NULL, CDS_TEST, NULL);
    ok(NoName == DISP_CHANGE_SUCCESSFUL || NoName == DISP_CHANGE_BADMODE, "Registry mode: %ld\n", NoName);

    /* A real change to the mode that is there */
    Current.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    ok_long(ChangeDisplaySettingsExW(NULL, &Current, NULL, 0, NULL), DISP_CHANGE_SUCCESSFUL);
    ZeroMemory(&Named, sizeof(Named));
    Named.dmSize = sizeof(Named);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Named), "\n");
    ok(Named.dmPelsWidth == W && Named.dmPelsHeight == H && Named.dmBitsPerPel == B, "The mode is %lux%lux%lu\n",
       Named.dmPelsWidth, Named.dmPelsHeight, Named.dmBitsPerPel);
}

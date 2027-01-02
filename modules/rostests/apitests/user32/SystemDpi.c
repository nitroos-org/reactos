/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The DPI setting of the display reaches the programs, and the metrics and fonts follow it
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winreg.h>

/*
 * The expected values come from the stored DPI, so the test says the same at every setting. It is of most use on a
 * system that was started with another DPI than 96. A DPI that was stored after the start is not in use yet.
 */

static DWORD GetStoredDword(HKEY hRoot, PCWSTR Key, PCWSTR Name, DWORD Default)
{
    DWORD Value, Size = sizeof(Value);

    if (RegGetValueW(hRoot, Key, Name, RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS)
        return Default;
    return Value;
}

static void TestMetrics(int Dpi)
{
    int (WINAPI *pGetSystemMetricsForDpi)(int, UINT);
    static const int Same[] =
    {
        SM_CXICON, SM_CYICON, SM_CXSMICON, SM_CYSMICON, SM_CXCURSOR, SM_CYCURSOR, SM_CYCAPTION, SM_CYSMCAPTION,
        SM_CXVSCROLL, SM_CYHSCROLL, SM_CYMENU, SM_CXMENUSIZE, SM_CYMENUSIZE, SM_CXICONSPACING, SM_CYICONSPACING
    };
    int i, Cursor = MulDiv(32, Dpi, 96) / 16 * 16;

    ok_int(GetSystemMetrics(SM_CXICON), MulDiv(32, Dpi, 96));
    ok_int(GetSystemMetrics(SM_CYICON), MulDiv(32, Dpi, 96));
    ok_int(GetSystemMetrics(SM_CXSMICON), MulDiv(16, Dpi, 96) & ~1);
    ok_int(GetSystemMetrics(SM_CYSMICON), MulDiv(16, Dpi, 96) & ~1);
    ok_int(GetSystemMetrics(SM_CXCURSOR), min(max(Cursor, 32), 128));

    pGetSystemMetricsForDpi = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi");
    if (!pGetSystemMetricsForDpi)
    {
        skip("No GetSystemMetricsForDpi\n");
        return;
    }
    for (i = 0; i < _countof(Same); i++)
    {
        ok(GetSystemMetrics(Same[i]) == pGetSystemMetricsForDpi(Same[i], Dpi), "metric %d: %d, for the DPI %d: %d\n",
           Same[i], GetSystemMetrics(Same[i]), Dpi, pGetSystemMetricsForDpi(Same[i], Dpi));
    }
}

START_TEST(SystemDpi)
{
    BOOL (WINAPI *pSetProcessDPIAware)(void);
    UINT (WINAPI *pGetDpiForSystem)(void);
    WCHAR Buffer[16];
    HDC hDC;
    DWORD StoredDpi, Dpi, Size;
    int IconSize;
    HKEY hKey;

    /* Where the display settings store it */
    StoredDpi = GetStoredDword(HKEY_LOCAL_MACHINE,
                               L"SYSTEM\\CurrentControlSet\\Hardware Profiles\\Current\\Software\\Fonts",
                               L"LogPixels", 96);
    if (StoredDpi < 96 || StoredDpi > 480)
        StoredDpi = 96;

    /* Safe Mode and base video do not use it, and leave the values of the user as they are stored */
    Dpi = StoredDpi;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\BaseVideo", 0, KEY_READ,
                      &hKey) == ERROR_SUCCESS)
    {
        RegCloseKey(hKey);
        Dpi = 96;
    }
    if (GetSystemMetrics(SM_CLEANBOOT) != 0)
        Dpi = 96;
    trace("The stored DPI is %lu, the one in use %lu\n", StoredDpi, Dpi);

    /* A process that does not know about the DPI may be told 96 */
    pSetProcessDPIAware = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDPIAware");
    if (pSetProcessDPIAware)
        pSetProcessDPIAware();

    hDC = GetDC(NULL);
    ok_int(GetDeviceCaps(hDC, LOGPIXELSX), (int)Dpi);
    ok_int(GetDeviceCaps(hDC, LOGPIXELSY), (int)Dpi);
    ReleaseDC(NULL, hDC);

    pGetDpiForSystem = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem");
    if (pGetDpiForSystem)
        ok_int((int)pGetDpiForSystem(), (int)Dpi);

    /* The pixels that are stored for the user are for the stored DPI */
    ok_int((int)GetStoredDword(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"AppliedDPI", 96),
           (int)StoredDpi);

    /* So is the size of the shell's icons: 32 pixels at 96 DPI, or 48 for large icons */
    Size = sizeof(Buffer);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"Shell Icon Size", RRF_RT_REG_SZ,
                     NULL, Buffer, &Size) == ERROR_SUCCESS)
    {
        IconSize = _wtoi(Buffer);
        ok(IconSize == MulDiv(32, StoredDpi, 96) || IconSize == MulDiv(48, StoredDpi, 96),
           "The shell's icon size is %d\n", IconSize);
    }

    TestMetrics(Dpi);
}

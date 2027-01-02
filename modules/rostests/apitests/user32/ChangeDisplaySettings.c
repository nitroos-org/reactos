/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Tests for ChangeDisplaySettingsEx with CDS_TEST, and the refusals of a real change
 *
 * The expectations were measured on Windows Server 2022 (QEMU standard VGA, every mode listed at one rate, 32 bits):
 * a listed mode is supported with or without a color depth or refresh rate in dmFields; a refresh rate of 0 or 1
 * means the adapter's default; any other rate the mode is not listed at, any resolution that is not listed, a color
 * depth that is not listed and a color depth of 0 named in dmFields give DISP_CHANGE_BADMODE. A change without
 * CDS_TEST, with or without CDS_FULLSCREEN, answers the same and keeps the mode when it refuses.
 */

#include "precomp.h"
#include <winreg.h>

static BOOL
IsListed(DWORD Width, DWORD Height, DWORD Bpp)
{
    DEVMODEW dm;
    DWORD i;

    for (i = 0; ; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(NULL, i, &dm))
            break;
        if (dm.dmPelsWidth == Width && dm.dmPelsHeight == Height && dm.dmBitsPerPel == Bpp)
            return TRUE;
    }
    return FALSE;
}

static LONG
Change(DWORD Flags, DWORD Width, DWORD Height, DWORD UseBpp, DWORD Bpp, DWORD UseFreq, DWORD Freq)
{
    DEVMODEW dm;

    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    dm.dmPelsWidth = Width;
    dm.dmPelsHeight = Height;
    if (UseBpp)
    {
        dm.dmFields |= DM_BITSPERPEL;
        dm.dmBitsPerPel = Bpp;
    }
    if (UseFreq)
    {
        dm.dmFields |= DM_DISPLAYFREQUENCY;
        dm.dmDisplayFrequency = Freq;
    }
    return ChangeDisplaySettingsExW(NULL, &dm, NULL, Flags, NULL);
}

static LONG
Test(DWORD Width, DWORD Height, DWORD UseBpp, DWORD Bpp, DWORD UseFreq, DWORD Freq)
{
    return Change(CDS_TEST, Width, Height, UseBpp, Bpp, UseFreq, Freq);
}

/* The values that a stored mode consists of, and what the registry held of them before the test */
static const WCHAR * const StoredNames[] =
{
    L"DefaultSettings.BitsPerPel", L"DefaultSettings.XResolution", L"DefaultSettings.YResolution",
    L"DefaultSettings.Flags", L"DefaultSettings.VRefresh", L"DefaultSettings.XPanning", L"DefaultSettings.YPanning",
    L"DefaultSettings.Orientation", L"DefaultSettings.FixedOutput", L"Attach.RelativeX", L"Attach.RelativeY"
};

typedef struct
{
    LONG Error; /* ERROR_SUCCESS, or ERROR_FILE_NOT_FOUND for a value that is not there */
    DWORD Type, Size;
    BYTE Data[32];
} STORED_VALUE;

static BOOL
ReadStoredValues(HKEY Key, STORED_VALUE *Values)
{
    DWORD i;

    ZeroMemory(Values, sizeof(*Values) * _countof(StoredNames));
    for (i = 0; i < _countof(StoredNames); i++)
    {
        Values[i].Size = sizeof(Values[i].Data);
        Values[i].Error = RegQueryValueExW(Key, StoredNames[i], NULL, &Values[i].Type, Values[i].Data, &Values[i].Size);
        if (Values[i].Error == ERROR_FILE_NOT_FOUND)
            Values[i].Type = Values[i].Size = 0;
        else if (Values[i].Error != ERROR_SUCCESS)
            return FALSE;
    }
    return TRUE;
}

static DWORD
StoredDword(const STORED_VALUE *Value)
{
    return Value->Error == ERROR_SUCCESS && Value->Type == REG_DWORD ? *(const DWORD *)Value->Data : 0;
}

/* Open the key that holds the stored mode and remember its values. Fails if the values cannot be put back: the key
 * cannot be written, or the stored mode of the display is not the one in it. */
static HKEY
SaveStoredMode(STORED_VALUE *Values, DEVMODEW *Mode)
{
    static const WCHAR Machine[] = L"\\Registry\\Machine\\";
    DISPLAY_DEVICEW Device;
    HKEY Key;

    ZeroMemory(&Device, sizeof(Device));
    Device.cb = sizeof(Device);
    if (!EnumDisplayDevicesW(NULL, 0, &Device, 0) ||
        _wcsnicmp(Device.DeviceKey, Machine, _countof(Machine) - 1) != 0 ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, Device.DeviceKey + _countof(Machine) - 1, 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
    {
        return NULL;
    }

    ZeroMemory(Mode, sizeof(*Mode));
    Mode->dmSize = sizeof(*Mode);
    if (!ReadStoredValues(Key, Values) ||
        !EnumDisplaySettingsW(NULL, ENUM_REGISTRY_SETTINGS, Mode) ||
        Mode->dmBitsPerPel != StoredDword(&Values[0]) ||
        Mode->dmPelsWidth != StoredDword(&Values[1]) ||
        Mode->dmPelsHeight != StoredDword(&Values[2]) ||
        Mode->dmDisplayFrequency != StoredDword(&Values[4]))
    {
        RegCloseKey(Key);
        return NULL;
    }
    return Key;
}

/* Write the remembered values back as they were, remove the ones that were not there, and check the result */
static VOID
RestoreStoredMode(HKEY Key, const STORED_VALUE *Values, const DEVMODEW *Mode)
{
    STORED_VALUE Now[_countof(StoredNames)];
    DEVMODEW ModeNow;
    BOOL Restored;
    DWORD i;

    for (i = 0; i < _countof(StoredNames); i++)
    {
        if (Values[i].Error == ERROR_SUCCESS)
            RegSetValueExW(Key, StoredNames[i], 0, Values[i].Type, Values[i].Data, Values[i].Size);
        else
            RegDeleteValueW(Key, StoredNames[i]);
    }

    Restored = ReadStoredValues(Key, Now);
    for (i = 0; i < _countof(StoredNames) && Restored; i++)
        Restored = memcmp(&Now[i], &Values[i], sizeof(Now[i])) == 0;

    ZeroMemory(&ModeNow, sizeof(ModeNow));
    ModeNow.dmSize = sizeof(ModeNow);
    if (!EnumDisplaySettingsW(NULL, ENUM_REGISTRY_SETTINGS, &ModeNow) ||
        ModeNow.dmBitsPerPel != Mode->dmBitsPerPel ||
        ModeNow.dmPelsWidth != Mode->dmPelsWidth ||
        ModeNow.dmPelsHeight != Mode->dmPelsHeight ||
        ModeNow.dmDisplayFrequency != Mode->dmDisplayFrequency)
    {
        Restored = FALSE;
    }

    ok(Restored, "THE DISPLAY MODE IN THE REGISTRY IS NOT RESTORED: it was %lux%lux%lu at %lu Hz, it is %lux%lux%lu at "
       "%lu Hz, and the next start uses it\n", Mode->dmPelsWidth, Mode->dmPelsHeight, Mode->dmBitsPerPel,
       Mode->dmDisplayFrequency, ModeNow.dmPelsWidth, ModeNow.dmPelsHeight, ModeNow.dmBitsPerPel,
       ModeNow.dmDisplayFrequency);
    RegCloseKey(Key);
}

static BOOL
IsListedAt(DWORD Width, DWORD Height, DWORD Bpp, DWORD Freq)
{
    DEVMODEW dm;
    DWORD i;

    for (i = 0; ; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(NULL, i, &dm))
            break;
        if (dm.dmPelsWidth == Width && dm.dmPelsHeight == Height && dm.dmBitsPerPel == Bpp &&
            (dm.dmDisplayFrequency == Freq || dm.dmDisplayFrequency <= 1))
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* From the listed mode Index on, find one whose resolution is not listed at the refresh rate */
static BOOL
FindNotListedAt(DWORD *Index, DWORD Bpp, DWORD Freq, DEVMODEW *Mode)
{
    for (; ; (*Index)++)
    {
        ZeroMemory(Mode, sizeof(*Mode));
        Mode->dmSize = sizeof(*Mode);
        if (!EnumDisplaySettingsW(NULL, *Index, Mode))
            return FALSE;
        if (Mode->dmBitsPerPel == Bpp && !IsListedAt(Mode->dmPelsWidth, Mode->dmPelsHeight, Bpp, Freq))
            return TRUE;
    }
}

/* The refresh rate in the registry does not refuse a listed resolution to a request that names no rate, also if that
 * resolution is not listed at that rate. Not measured on Windows. Needs a display with different rates. The caller
 * restores the registry. */
static VOID
TestStoredRate(const DEVMODEW *Current)
{
    static const struct { DWORD UseBpp, UseFreq, Freq; } Requests[] = { {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1} };
    DEVMODEW Stored, dm;
    DWORD Rates[8], Count = 0, Tested = 0, B = Current->dmBitsPerPel, i, j, k;

    for (i = 0; Count < _countof(Rates); i++)
    {
        ZeroMemory(&Stored, sizeof(Stored));
        Stored.dmSize = sizeof(Stored);
        if (!EnumDisplaySettingsW(NULL, i, &Stored))
            break;
        if (Stored.dmBitsPerPel != B || Stored.dmDisplayFrequency <= 1)
            continue;
        for (j = 0; j < Count && Rates[j] != Stored.dmDisplayFrequency; j++);
        if (j < Count)
            continue;
        Rates[Count++] = Stored.dmDisplayFrequency;
        j = 0;
        if (!FindNotListedAt(&j, B, Stored.dmDisplayFrequency, &dm))
            continue;

        /* Only the registry changes, not the mode */
        if (ChangeDisplaySettingsExW(NULL, &Stored, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL) != DISP_CHANGE_SUCCESSFUL)
        {
            skip("%lux%lu at %lu Hz was not stored\n", Stored.dmPelsWidth, Stored.dmPelsHeight, Stored.dmDisplayFrequency);
            continue;
        }

        for (; FindNotListedAt(&j, B, Stored.dmDisplayFrequency, &dm); j++)
        {
            DWORD W = dm.dmPelsWidth, H = dm.dmPelsHeight;

            Tested++;
            for (k = 0; k < _countof(Requests); k++)
            {
                LONG Result = Test(W, H, Requests[k].UseBpp, B, Requests[k].UseFreq, Requests[k].Freq);
                ok(Result == DISP_CHANGE_SUCCESSFUL, "%lu Hz stored, %lux%lu, request %lu: got %ld\n",
                   Stored.dmDisplayFrequency, W, H, k, Result);
            }
            ok_long(Test(W, H, 1, B, 1, Stored.dmDisplayFrequency), DISP_CHANGE_BADMODE);
        }
    }

    if (!Tested)
        skip("Every resolution is listed at the same refresh rates\n");
}

START_TEST(ChangeDisplaySettings)
{
    STORED_VALUE Values[_countof(StoredNames)];
    DEVMODEW Current, After, Registry;
    DWORD W, H, B, F, Flags;
    HKEY Key;

    ZeroMemory(&Current, sizeof(Current));
    Current.dmSize = sizeof(Current);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Current))
    {
        skip("No current display settings\n");
        return;
    }
    W = Current.dmPelsWidth;
    H = Current.dmPelsHeight;
    B = Current.dmBitsPerPel;
    F = Current.dmDisplayFrequency;

    Key = SaveStoredMode(Values, &Registry);

    /* The current mode, with and without a depth and a rate */
    ok_long(Test(W, H, 0, 0, 0, 0), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 1, B, 0, 0), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 1, B, 1, F), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 0, 0, 1, F), DISP_CHANGE_SUCCESSFUL);

    /* A rate of 0 or 1 is the adapter's default */
    ok_long(Test(W, H, 1, B, 1, 0), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 1, B, 1, 1), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 0, 0, 1, 0), DISP_CHANGE_SUCCESSFUL);
    ok_long(Test(W, H, 0, 0, 1, 1), DISP_CHANGE_SUCCESSFUL);

    /* A rate the mode is not listed at (a mode listed at 0 or 1 is available at any rate) */
    if (F > 1)
    {
        ok_long(Test(W, H, 1, B, 1, 97), DISP_CHANGE_BADMODE);
        ok_long(Test(W, H, 0, 0, 1, 97), DISP_CHANGE_BADMODE);
    }
    else
    {
        ok_long(Test(W, H, 1, B, 1, 97), DISP_CHANGE_SUCCESSFUL);
    }

    /* A resolution the display does not list, whatever else is named */
    if (IsListed(W + 3, H + 1, B))
    {
        skip("The odd resolution is listed\n");
    }
    else
    {
        ok_long(Test(W + 3, H + 1, 0, 0, 0, 0), DISP_CHANGE_BADMODE);
        ok_long(Test(W + 3, H + 1, 1, B, 0, 0), DISP_CHANGE_BADMODE);
        ok_long(Test(W + 3, H + 1, 1, B, 1, F), DISP_CHANGE_BADMODE);
        ok_long(Test(W + 3, H + 1, 1, B, 1, 0), DISP_CHANGE_BADMODE);
        ok_long(Test(W + 3, H + 1, 1, B, 1, 1), DISP_CHANGE_BADMODE);
    }
    ok_long(Test(1, 1, 1, B, 0, 0), DISP_CHANGE_BADMODE);

    /* A color depth the display does not list, and a depth of 0 that is named */
    ok_long(Test(W, H, 1, 7, 0, 0), DISP_CHANGE_BADMODE);
    ok_long(Test(W, H, 1, 0, 0, 0), DISP_CHANGE_BADMODE);

    /* Windows lists 8 and 16 bit modes to a 32 bit program (it emulates them) and accepts them; a 64 bit program is
     * refused a depth the display does not list */
    ok_long(Test(W, H, 1, 16, 0, 0), (IsListed(W, H, 16) || sizeof(void *) == 4) ? DISP_CHANGE_SUCCESSFUL : DISP_CHANGE_BADMODE);
    ok_long(Test(W, H, 1, 8, 0, 0), (IsListed(W, H, 8) || sizeof(void *) == 4) ? DISP_CHANGE_SUCCESSFUL : DISP_CHANGE_BADMODE);
    if (sizeof(void *) == 4 && IsListed(W + 3, H + 1, 16) == FALSE && !IsListed(W + 3, H + 1, B))
        ok_long(Test(W + 3, H + 1, 1, 16, 0, 0), DISP_CHANGE_BADMODE);

    /* The tests did not change the mode */
    ZeroMemory(&After, sizeof(After));
    After.dmSize = sizeof(After);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &After), "\n");
    ok(After.dmPelsWidth == W && After.dmPelsHeight == H && After.dmBitsPerPel == B,
       "Mode changed to %lux%lu\n", After.dmPelsWidth, After.dmPelsHeight);

    /* The same requests without CDS_TEST, with and without CDS_FULLSCREEN (measured on Windows Server 2022: the
     * answer is the one of the test and a refused change leaves the mode as it was). Only refusals and the change
     * to the current mode are made here: a change to another mode would be seen by whatever else runs */
    for (Flags = 0; Flags < 2; Flags++)
    {
        DWORD Fl = Flags ? CDS_FULLSCREEN : 0;

        ok_long(Change(Fl, W, H, 1, B, 1, 0), DISP_CHANGE_SUCCESSFUL);
        ok_long(Change(Fl, W, H, 1, B, 1, 1), DISP_CHANGE_SUCCESSFUL);
        ok_long(Change(Fl, W, H, 0, 0, 0, 0), DISP_CHANGE_SUCCESSFUL);
        if (F > 1)
            ok_long(Change(Fl, W, H, 1, B, 1, 97), DISP_CHANGE_BADMODE);
        if (!IsListed(W + 3, H + 1, B))
        {
            ok_long(Change(Fl, W + 3, H + 1, 0, 0, 0, 0), DISP_CHANGE_BADMODE);
            ok_long(Change(Fl, W + 3, H + 1, 1, B, 1, F), DISP_CHANGE_BADMODE);
        }
        ok_long(Change(Fl, 1, 1, 1, B, 0, 0), DISP_CHANGE_BADMODE);
        ok_long(Change(Fl, W, H, 1, 7, 0, 0), DISP_CHANGE_BADMODE);
        ok_long(Change(Fl, W, H, 1, 0, 0, 0), DISP_CHANGE_BADMODE);

        ZeroMemory(&After, sizeof(After));
        After.dmSize = sizeof(After);
        ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &After), "\n");
        ok(After.dmPelsWidth == W && After.dmPelsHeight == H && After.dmBitsPerPel == B,
           "Mode changed to %lux%lu\n", After.dmPelsWidth, After.dmPelsHeight);
    }
    /* A test never changes the mode or the registry, also for a depth that is found another way (a 32 bit program that
     * asks for 8 or 16 bits). Another listed resolution, so that a change would show */
    {
        DEVMODEW dm;
        DWORD i, OtherW = 0, OtherH = 0, Depths[2] = { 8, 16 }, d;

        for (i = 0; ; i++)
        {
            ZeroMemory(&dm, sizeof(dm));
            dm.dmSize = sizeof(dm);
            if (!EnumDisplaySettingsW(NULL, i, &dm))
                break;
            if (dm.dmBitsPerPel == B && (dm.dmPelsWidth != W || dm.dmPelsHeight != H))
            {
                OtherW = dm.dmPelsWidth;
                OtherH = dm.dmPelsHeight;
                break;
            }
        }

        if (!OtherW)
        {
            skip("No other listed resolution\n");
        }
        else
        {
            DWORD TestFlags[2] = { CDS_TEST, CDS_TEST | CDS_UPDATEREGISTRY };

            for (i = 0; i < 2; i++)
            {
                /* The listed depth first, then 8 and 16 bits (the answer for those depends on the process, see above) */
                for (d = 0; d < 3; d++)
                {
                    DWORD Bpp = d == 0 ? B : Depths[d - 1];
                    LONG Want = DISP_CHANGE_SUCCESSFUL;

                    if (d != 0 && !IsListed(OtherW, OtherH, Bpp) && sizeof(void *) == 8)
                        Want = DISP_CHANGE_BADMODE;
                    ok_long(Change(TestFlags[i], OtherW, OtherH, 1, Bpp, 0, 0), Want);

                    ZeroMemory(&After, sizeof(After));
                    After.dmSize = sizeof(After);
                    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &After), "\n");
                    ok(After.dmPelsWidth == W && After.dmPelsHeight == H && After.dmBitsPerPel == B,
                       "Flags %lx, %lux%lux%lu: mode changed to %lux%lux%lu\n", TestFlags[i], OtherW, OtherH, Bpp,
                       After.dmPelsWidth, After.dmPelsHeight, After.dmBitsPerPel);
                    if (After.dmPelsWidth != W || After.dmPelsHeight != H || After.dmBitsPerPel != B)
                    {
                        /* Put it back, whatever the registry says now */
                        ZeroMemory(&dm, sizeof(dm));
                        dm.dmSize = sizeof(dm);
                        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
                        dm.dmPelsWidth = W;
                        dm.dmPelsHeight = H;
                        dm.dmBitsPerPel = B;
                        ChangeDisplaySettingsExW(NULL, &dm, NULL, CDS_UPDATEREGISTRY, NULL);
                    }
                }

                /* What the registry holds is what a change without a mode applies: it is still the current mode */
                ChangeDisplaySettingsExW(NULL, NULL, NULL, 0, NULL);
                ZeroMemory(&After, sizeof(After));
                After.dmSize = sizeof(After);
                ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &After), "\n");
                ok(After.dmPelsWidth == W && After.dmPelsHeight == H && After.dmBitsPerPel == B,
                   "Flags %lx: the registry mode is %lux%lux%lu\n", TestFlags[i],
                   After.dmPelsWidth, After.dmPelsHeight, After.dmBitsPerPel);
            }
        }
    }
    ChangeDisplaySettingsExW(NULL, NULL, NULL, 0, NULL);

    if (!Key)
    {
        skip("The display mode in the registry could not be restored: no other one is stored\n");
        return;
    }
    TestStoredRate(&Current);
    RestoreStoredMode(Key, Values, &Registry);
}

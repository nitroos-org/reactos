
#include "precomp.h"

#include <ndk/umtypes.h>

#include <pshpack2.h>
typedef struct
{
    BYTE Width, Height, Colors, Reserved;
    WORD Planes, BitCount;
    DWORD Bytes;
    WORD Id;
} ICON_ENTRY;

typedef struct
{
    WORD Reserved, Type, Count;
    ICON_ENTRY Entries[9];
} ICON_DIR;
#include <poppack.h>

/* A size between those of the pictures: the picture with the most colours of the nearest size, whatever the order */
static void Test_BetweenSizes(void)
{
    static const BYTE Sizes[] = { 16, 32, 48 }, Depths[] = { 4, 8, 32 };
    static const struct { int Desired, Taken; } Tests[] =
    {
        { 16, 16 }, { 24, 32 }, { 28, 32 }, { 32, 32 }, { 40, 48 }, { 44, 48 }, { 48, 48 }, { 64, 48 }
    };
    ICON_DIR Dir;
    UINT Order, i, j, n;
    HDC hDC;
    int Id, Bpp;

    hDC = GetDC(NULL);
    Bpp = GetDeviceCaps(hDC, BITSPIXEL);
    ReleaseDC(NULL, hDC);
    if (Bpp != 32)
    {
        skip("The display has %d bits per pixel\n", Bpp);
        return;
    }

    for (Order = 0; Order < 4; Order++)
    {
        ZeroMemory(&Dir, sizeof(Dir));
        Dir.Type = 1;
        for (i = 0; i < 9; i++)
        {
            /* Few colours first or last, and all depths of a size together or all sizes of a depth */
            n = (Order & 1) ? 8 - i : i;
            j = (Order & 2) ? n % 3 : n / 3;
            n = (Order & 2) ? n / 3 : n % 3;
            Dir.Entries[i].Width = Dir.Entries[i].Height = Sizes[j];
            Dir.Entries[i].Planes = 1;
            Dir.Entries[i].BitCount = Depths[n];
            Dir.Entries[i].Colors = Depths[n] == 4 ? 16 : 0;
            Dir.Entries[i].Bytes = 40 + Sizes[j] * Sizes[j] * Depths[n] / 8;
            Dir.Entries[i].Id = Sizes[j] * 100 + Depths[n];
        }
        Dir.Count = 9;
        for (i = 0; i < _countof(Tests); i++)
        {
            Id = LookupIconIdFromDirectoryEx((PBYTE)&Dir, TRUE, Tests[i].Desired, Tests[i].Desired, LR_DEFAULTCOLOR);
            ok(Id == Tests[i].Taken * 100 + 32, "Order %u, size %d: got %d pixels with %d bits, expected %d with 32\n",
               Order, Tests[i].Desired, Id / 100, Id % 100, Tests[i].Taken);
        }
    }
}

START_TEST(LookupIconIdFromDirectoryEx)
{
    HRSRC hResource;
    HGLOBAL hMem;
    HMODULE hMod;
    int wResId;
    DEVMODEW dm;
    DWORD dwOrigBpp;
    UINT i;
    BYTE* lpResource;

    /* This tests assumes that default icon size is 32x32 */

    struct
    {
        DWORD bpp;
        int wResId;
        int cxDesired;
        int cyDesired;
        UINT flags;
    }
    TestData[] =
    {
        {8,  1,  0,  0,  0},
        {8,  1,  48, 48, 0},
        {8,  2,  32, 32, 0},
        {8,  3,  24, 24, 0},
        {8,  4,  16, 16, 0},
        {8,  1,  0,  0,  LR_MONOCHROME},
        {8,  1,  48, 48, LR_MONOCHROME},
        {8,  2,  32, 32, LR_MONOCHROME},
        {8,  3,  24, 24, LR_MONOCHROME},
        {8,  4,  16, 16, LR_MONOCHROME},
        {8,  2,  0,  0,  LR_DEFAULTSIZE},
        {8,  1,  48, 48, LR_DEFAULTSIZE},
        /* Non exact sizes */
        {8,  1,  41, 41, 0},
        {8,  1,  40, 40, 0},
        /* Non square sizes */
        {8,  1,  16, 48, 0},
        {8,  1,  48, 16, 0},
        {16, 5,  0,  0,  0},
        {16, 5,  48, 48, 0},
        {16, 6,  32, 32, 0},
        {16, 7,  24, 24, 0},
        {16, 1,  0,  0,  LR_MONOCHROME},
        {16, 1,  48, 48, LR_MONOCHROME},
        {16, 2,  32, 32, LR_MONOCHROME},
        {16, 3,  24, 24, LR_MONOCHROME},
        {16, 4,  16, 16, LR_MONOCHROME},
        {16, 6,  0,  0,  LR_DEFAULTSIZE},
        {16, 5,  48, 48, LR_DEFAULTSIZE},
        {24, 5,  0,  0,  0},
        {24, 5,  48, 48, 0},
        {24, 6,  32, 32, 0},
        {24, 7,  24, 24, 0},
        {24, 8,  16, 16, 0},
        {16, 8,  16, 16, 0},
        {24, 1,  0,  0,  LR_MONOCHROME},
        {24, 1,  48, 48, LR_MONOCHROME},
        {24, 2,  32, 32, LR_MONOCHROME},
        {24, 3,  24, 24, LR_MONOCHROME},
        {24, 4,  16, 16, LR_MONOCHROME},
        {24, 6,  0,  0,  LR_DEFAULTSIZE},
        {24, 5,  48, 48, LR_DEFAULTSIZE},
        {32, 9,  0,  0,  0},
        {32, 9,  48, 48, 0},
        {32, 10, 32, 32, 0},
        {32, 11, 24, 24, 0},
        {32, 12, 16, 16, 0},
        {32, 1,  0,  0,  LR_MONOCHROME},
        {32, 1,  48, 48, LR_MONOCHROME},
        {32, 2,  32, 32, LR_MONOCHROME},
        {32, 3,  24, 24, LR_MONOCHROME},
        {32, 4,  16, 16, LR_MONOCHROME},
        {32, 10, 0,  0,  LR_DEFAULTSIZE},
        {32, 9,  48, 48, LR_DEFAULTSIZE},
    };

    hMod = GetModuleHandle(NULL);
    ok(hMod != NULL, "\n");
    /* Find our cursor directory resource */
    hResource = FindResourceA(hMod,
                            MAKEINTRESOURCE(IDI_TEST),
                            RT_GROUP_ICON);
    ok(hResource != NULL, "\n");

    hMem = LoadResource(hMod, hResource);
    ok(hMem != NULL, "\n");

    lpResource = LockResource(hMem);
    ok(lpResource != NULL, "\n");

    dm.dmSize = sizeof(dm);
    dm.dmDriverExtra = 0;

    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm), "\n");

    dwOrigBpp = dm.dmBitsPerPel;

    for (i = 0; i < sizeof(TestData)/sizeof(TestData[0]); i++)
    {
        dm.dmBitsPerPel = TestData[i].bpp;
        if (ChangeDisplaySettingsExW(NULL, &dm, NULL, 0, NULL) != DISP_CHANGE_SUCCESSFUL)
        {
            skip("Unable to change bpp to %lu.\n", dm.dmBitsPerPel);
            continue;
        }
        wResId = LookupIconIdFromDirectoryEx(lpResource, TRUE, TestData[i].cxDesired, TestData[i].cyDesired, TestData[i].flags);
        ok(wResId == TestData[i].wResId, "Got %d, expected %d for %dx%dx%lu, flags %x.\n",
            wResId,
            TestData[i].wResId,
            TestData[i].cxDesired,
            TestData[i].cyDesired,
            TestData[i].bpp,
            TestData[i].flags);
    }

    /* Restore */
    dm.dmBitsPerPel = dwOrigBpp;
    ok(ChangeDisplaySettingsExW(NULL, &dm, NULL, 0, NULL) == DISP_CHANGE_SUCCESSFUL, "\n");

    FreeResource(hMem);

    Test_BetweenSizes();

    /* Test invalid directory */
    StartSeh()
        SetLastError(0xdeadbeef);
        wResId = LookupIconIdFromDirectoryEx((PBYTE)(LONG_PTR)0xdeadbeef, TRUE, 0, 0, LR_DEFAULTSIZE);
        ok_eq_int(wResId, 0);
        ok_eq_ulong(GetLastError(), 0xdeadbeef);
    EndSeh(STATUS_SUCCESS);
}

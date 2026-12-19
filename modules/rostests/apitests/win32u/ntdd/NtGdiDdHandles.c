/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DirectDraw calls with handles that are not valid: they fail with a
 *              status, the caller's structures are not changed, and the next
 *              valid call still works
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

#define MARKER 0x5A5A1234

/* The GUID of the "more surface caps" driver information */
static const GUID GuidMoreSurfaceCaps =
    { 0x3b8a0466, 0xf269, 0x11d1, { 0x88, 0x0b, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5 } };

static
BOOL
GetDirectDraw(HDC *phdc, HANDLE *phDirectDraw)
{
    if (!is_reactos())
    {
        skip("DirectDraw kernel calls of ReactOS only\n");
        return FALSE;
    }

    *phdc = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    ok(*phdc != NULL, "CreateDCW() failed\n");
    if (*phdc == NULL)
        return FALSE;

    *phDirectDraw = NtGdiDdCreateDirectDrawObject(*phdc);
    if (*phDirectDraw == NULL)
    {
        skip("No DirectDraw object\n");
        DeleteDC(*phdc);
        return FALSE;
    }

    return TRUE;
}

static
VOID
ReleaseDirectDraw(HDC hdc, HANDLE hDirectDraw)
{
    NtGdiDdDeleteDirectDrawObject(hDirectDraw);
    DeleteDC(hdc);
}

/* A call that must work whatever happened before: ask for driver information */
static
VOID
CheckDriverInfoWorks(HANDLE hDirectDraw)
{
    DD_GETDRIVERINFODATA Info;
    BYTE Buffer[256];
    DWORD ret;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwSize = sizeof(Info);
    Info.guidInfo = GuidMoreSurfaceCaps;
    Info.dwExpectedSize = sizeof(Buffer);
    Info.lpvData = Buffer;
    ret = NtGdiDdGetDriverInfo(hDirectDraw, &Info);
    ok(ret != 0, "NtGdiDdGetDriverInfo() failed after the bad calls\n");
}

/* The miscellaneous and the NT callback tables */
static const GUID GuidMiscellaneousCallbacks =
    { 0xefd60cc0, 0x49e7, 0x11d0, { 0x88, 0x9d, 0x00, 0xaa, 0x00, 0xbb, 0xb7, 0x6a } };
static const GUID GuidNTCallbacks =
    { 0x6fe9ecde, 0xdf89, 0x11d1, { 0x9d, 0xb0, 0x00, 0x60, 0x08, 0x27, 0x71, 0xba } };
static const GUID GuidMiscellaneous2Callbacks =
    { 0x406b2f00, 0x3e5a, 0x11d1, { 0xb6, 0x40, 0x00, 0xaa, 0x00, 0xa1, 0xf9, 0x6a } };
static const GUID GuidVideoPortCallbacks =
    { 0xefd60cc1, 0x49e7, 0x11d0, { 0x88, 0x9d, 0x00, 0xaa, 0x00, 0xbb, 0xb7, 0x6a } };
static const GUID GuidColorControlCallbacks =
    { 0xefd60cc2, 0x49e7, 0x11d0, { 0x88, 0x9d, 0x00, 0xaa, 0x00, 0xbb, 0xb7, 0x6a } };

static
VOID
CheckTableAnswers(HANDLE hDirectDraw, const GUID *pGuid)
{
    DD_GETDRIVERINFODATA Info;
    BYTE Buffer[256];
    DWORD Size, i, Written = 0;
    BOOL bBad;

    for (Size = 0; Size <= 80; Size++)
    {
        FillMemory(Buffer, sizeof(Buffer), 0xCC);
        ZeroMemory(&Info, sizeof(Info));
        Info.dwSize = sizeof(Info);
        Info.guidInfo = *pGuid;
        Info.dwExpectedSize = Size;
        Info.lpvData = Buffer;
        NtGdiDdGetDriverInfo(hDirectDraw, &Info);

        /* Bytes that were not written are still 0xCC; a written byte of a
           pointer slot (from offset 8 on) is the low byte 0 or 1, or a zero */
        bBad = FALSE;
        for (i = 2 * sizeof(DWORD); i < Size; i++)
        {
            BOOL bLow = ((i - 2 * sizeof(DWORD)) % sizeof(PVOID)) == 0;

            if (Buffer[i] == 0xCC)
                continue;
            if (Buffer[i] > (bLow ? 1 : 0))
                bBad = TRUE;
        }
        for (i = 0; i < Size; i++)
            if (Buffer[i] != 0xCC)
                Written++;
        ok(!bBad, "Size %lu: a slot holds more than set/not set\n", Size);
        if (bBad)
            break;
    }

    trace("table %08lx: %lu bytes written over all sizes\n", pGuid->Data1, Written);
}

START_TEST(NtGdiDdUnlockHandle)
{
    HDC hdc;
    HANDLE hDirectDraw;
    DD_UNLOCKDATA Data;
    DWORD ret;

    if (!GetDirectDraw(&hdc, &hDirectDraw))
        return;

    /* A handle that names no surface fails and the data is not written */
    ZeroMemory(&Data, sizeof(Data));
    Data.ddRVal = MARKER;
    ret = NtGdiDdUnlock(NULL, &Data);
    ok_long(ret, DDHAL_DRIVER_NOTHANDLED);
    ok_long(Data.ddRVal, MARKER);

    ret = NtGdiDdUnlock((HANDLE)(ULONG_PTR)0x1234, &Data);
    ok_long(ret, DDHAL_DRIVER_NOTHANDLED);
    ok_long(Data.ddRVal, MARKER);

    /* The handle of a DirectDraw object is not a surface */
    ret = NtGdiDdUnlock(hDirectDraw, &Data);
    ok_long(ret, DDHAL_DRIVER_NOTHANDLED);
    ok_long(Data.ddRVal, MARKER);

    CheckDriverInfoWorks(hDirectDraw);
    ReleaseDirectDraw(hdc, hDirectDraw);
}

static
VOID
CanCreate(HANDLE hDirectDraw, BOOL bBuffer, DWORD ExpectedForBadHandle)
{
    DD_CANCREATESURFACEDATA Data;
    DDSURFACEDESC Desc;
    DWORD ret;

    ZeroMemory(&Desc, sizeof(Desc));
    Desc.dwSize = sizeof(Desc);
    ZeroMemory(&Data, sizeof(Data));
    Data.lpDDSurfaceDesc = &Desc;
    Data.ddRVal = MARKER;

    ret = bBuffer ? NtGdiDdCanCreateD3DBuffer(NULL, &Data) : NtGdiDdCanCreateSurface(NULL, &Data);
    ok_long(ret, ExpectedForBadHandle);
    ok_long(Data.ddRVal, MARKER);
    ok(Data.lpDD == NULL, "lpDD was written: %p\n", Data.lpDD);

    ret = bBuffer ? NtGdiDdCanCreateD3DBuffer((HANDLE)(ULONG_PTR)0x1234, &Data)
                  : NtGdiDdCanCreateSurface((HANDLE)(ULONG_PTR)0x1234, &Data);
    ok_long(ret, ExpectedForBadHandle);
    ok_long(Data.ddRVal, MARKER);
    ok(Data.lpDD == NULL, "lpDD was written: %p\n", Data.lpDD);

    /* With the DirectDraw object the answer depends on the driver; what the
       caller passed stays as it was, except for the result */
    ret = bBuffer ? NtGdiDdCanCreateD3DBuffer(hDirectDraw, &Data) : NtGdiDdCanCreateSurface(hDirectDraw, &Data);
    (void)ret;
    ok(Data.lpDD == NULL, "lpDD was written with a kernel pointer: %p\n", Data.lpDD);
    ok(Data.lpDDSurfaceDesc == &Desc, "lpDDSurfaceDesc was changed\n");
}

START_TEST(NtGdiDdCanCreateSurfaceHandle)
{
    HDC hdc;
    HANDLE hDirectDraw;

    if (!GetDirectDraw(&hdc, &hDirectDraw))
        return;

    CanCreate(hDirectDraw, FALSE, DDHAL_DRIVER_NOTHANDLED);
    CheckDriverInfoWorks(hDirectDraw);
    ReleaseDirectDraw(hdc, hDirectDraw);
}

START_TEST(NtGdiDdCanCreateD3DBufferHandle)
{
    HDC hdc;
    HANDLE hDirectDraw;

    if (!GetDirectDraw(&hdc, &hDirectDraw))
        return;

    CanCreate(hDirectDraw, TRUE, DDHAL_DRIVER_NOTHANDLED);
    CheckDriverInfoWorks(hDirectDraw);
    ReleaseDirectDraw(hdc, hDirectDraw);
}

START_TEST(NtGdiDdGetDriverInfoHandle)
{
    HDC hdc;
    HANDLE hDirectDraw;
    DD_GETDRIVERINFODATA Info;
    BYTE Buffer[256];
    DWORD ret;

    if (!GetDirectDraw(&hdc, &hDirectDraw))
        return;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwSize = sizeof(Info);
    Info.guidInfo = GuidMoreSurfaceCaps;
    Info.dwExpectedSize = sizeof(Buffer);
    Info.lpvData = Buffer;
    FillMemory(Buffer, sizeof(Buffer), 0xCC);

    /* No such object */
    ret = NtGdiDdGetDriverInfo(NULL, &Info);
    ok_long(ret, 0);
    ret = NtGdiDdGetDriverInfo((HANDLE)(ULONG_PTR)0x1234, &Info);
    ok_long(ret, 0);
    ok_int(Buffer[0], 0xCC);

    /* With the object, a GUID that nothing answers leaves the buffer alone */
    ZeroMemory(&Info.guidInfo, sizeof(Info.guidInfo));
    Info.guidInfo.Data1 = 0x12345678;
    ret = NtGdiDdGetDriverInfo(hDirectDraw, &Info);
    ok(ret != 0, "NtGdiDdGetDriverInfo() failed\n");
    ok_int(Buffer[0], 0xCC);
    ok_int(Buffer[sizeof(Buffer) - 1], 0xCC);

    /* A buffer size of zero copies nothing */
    Info.guidInfo = GuidMoreSurfaceCaps;
    Info.dwExpectedSize = 0;
    ret = NtGdiDdGetDriverInfo(hDirectDraw, &Info);
    ok(ret != 0, "NtGdiDdGetDriverInfo() failed\n");
    ok_int(Buffer[0], 0xCC);

    /* A table of driver functions is answered as set (1) or not set (0) per
       slot, whatever size the caller asks for: no byte of a slot holds
       anything else, also when the size cuts a slot */
    CheckTableAnswers(hDirectDraw, &GuidMiscellaneousCallbacks);
    CheckTableAnswers(hDirectDraw, &GuidNTCallbacks);
    CheckTableAnswers(hDirectDraw, &GuidMiscellaneous2Callbacks);
    CheckTableAnswers(hDirectDraw, &GuidVideoPortCallbacks);
    CheckTableAnswers(hDirectDraw, &GuidColorControlCallbacks);

    ReleaseDirectDraw(hdc, hDirectDraw);
}

START_TEST(NtGdiDdQueryDirectDrawObjectHandle)
{
    HDC hdc;
    HANDLE hDirectDraw;
    DD_HALINFO HalInfo;
    DWORD Flags[3], NumHeaps, NumFourCC;
    BOOL ret;

    if (!GetDirectDraw(&hdc, &hDirectDraw))
        return;

    ZeroMemory(&HalInfo, sizeof(HalInfo));
    HalInfo.dwSize = MARKER;
    ZeroMemory(Flags, sizeof(Flags));
    NumHeaps = 0;
    NumFourCC = 0;

    /* No such object, and no result structure */
    ret = NtGdiDdQueryDirectDrawObject(NULL, &HalInfo, Flags, NULL, NULL, NULL, NULL, &NumHeaps, NULL, &NumFourCC, NULL);
    ok_int(ret, FALSE);
    ret = NtGdiDdQueryDirectDrawObject((HANDLE)(ULONG_PTR)0x1234, &HalInfo, Flags, NULL, NULL, NULL, NULL, &NumHeaps, NULL, &NumFourCC, NULL);
    ok_int(ret, FALSE);
    ret = NtGdiDdQueryDirectDrawObject(hDirectDraw, NULL, Flags, NULL, NULL, NULL, NULL, &NumHeaps, NULL, &NumFourCC, NULL);
    ok_int(ret, FALSE);
    ok_long(HalInfo.dwSize, MARKER);

    /* A valid query after the bad ones: the answer holds no kernel pointer of the object */
    /* No array for the FourCC codes: only their number is asked for */
    ret = NtGdiDdQueryDirectDrawObject(hDirectDraw, &HalInfo, Flags, NULL, NULL, NULL, NULL, &NumHeaps, NULL, &NumFourCC, NULL);
    ok_int(ret, TRUE);
    ok(HalInfo.vmiData.pvPrimary == NULL, "pvPrimary is %p\n", HalInfo.vmiData.pvPrimary);
    ok(HalInfo.lpD3DGlobalDriverData == NULL, "lpD3DGlobalDriverData is %p\n", HalInfo.lpD3DGlobalDriverData);
    ok(HalInfo.lpD3DHALCallbacks == NULL, "lpD3DHALCallbacks is %p\n", HalInfo.lpD3DHALCallbacks);

    ReleaseDirectDraw(hdc, hDirectDraw);
}

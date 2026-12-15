/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for NtGdiOpenDCW: the DC type
 */

#include "../win32nt.h"

START_TEST(NtGdiOpenDCW)
{
    /* Windows 10: a type other than display (0), memory (1) or information (2) gives no DC and leaves the last error alone */
    static const ULONG aiBadType[] = { 3, 4, 5, 0x10, 0x7fffffff, 0x80000000, 0xffffffff };
    HDC hdc;
    UINT i;

    for (i = 0; i < _countof(aiBadType); i++)
    {
        SetLastError(0xdeadbeef);
        hdc = NtGdiOpenDCW(NULL, NULL, NULL, aiBadType[i], TRUE, NULL, NULL);
        ok(hdc == NULL, "iType 0x%lx: got a DC\n", aiBadType[i]);
        ok(GetLastError() == 0xdeadbeef, "iType 0x%lx: last error %lu\n", aiBadType[i], GetLastError());
        if (hdc)
            DeleteDC(hdc);
    }

    /* The three types still open: display DC and memory DC as on Windows 10, and an information DC */
    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 0, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 0: no DC\n");
    if (hdc)
    {
        ok(GetObjectType(hdc) == OBJ_DC, "iType 0: object type %lu\n", GetObjectType(hdc));
        DeleteDC(hdc);
    }

    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 1, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 1: no DC\n");
    if (hdc)
    {
        ok(GetObjectType(hdc) == OBJ_MEMDC, "iType 1: object type %lu\n", GetObjectType(hdc));
        DeleteDC(hdc);
    }

    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 2, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 2: no DC\n");
    if (hdc)
        DeleteDC(hdc);
}

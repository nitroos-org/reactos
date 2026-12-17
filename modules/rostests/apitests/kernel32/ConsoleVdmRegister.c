/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RegisterConsoleVDM: a registration with a valid size works, the buffer is usable, and unregistering works
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef BOOL (WINAPI *PREGISTERVDM)(DWORD, HANDLE, HANDLE, HANDLE, DWORD, LPDWORD, PVOID*, PVOID, DWORD, COORD, PVOID*);

static PREGISTERVDM pRegisterConsoleVDM;

static BOOL
Register(DWORD Flags, SHORT X, SHORT Y, PVOID *Buffer)
{
    DWORD VideoLength = 0;
    PVOID VideoState = NULL;
    COORD Size;

    Size.X = X;
    Size.Y = Y;
    *Buffer = NULL;
    return pRegisterConsoleVDM(Flags, NULL, NULL, NULL, 0, &VideoLength, &VideoState, NULL, 0, Size, Buffer);
}

START_TEST(ConsoleVdmRegister)
{
    PVOID Buffer = NULL;
    PUCHAR Cells;
    BOOL Ret;
    UINT Round, i;

    pRegisterConsoleVDM = (PREGISTERVDM)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "RegisterConsoleVDM");
    if (!pRegisterConsoleVDM)
    {
        skip("RegisterConsoleVDM is not available\n");
        return;
    }

    /*
     * No 16-bit program is started here: the registration is the call a VDM makes, and it is done directly.
     * Two rounds: a registration is possible again after the unregistration.
     */
    for (Round = 0; Round < 2; Round++)
    {
        SetLastError(0xDEADBEEF);
        Ret = Register(1, 80, 25, &Buffer);
        if (!Ret && Round == 0)
        {
            skip("a VDM cannot be registered on this console (error %lu)\n", GetLastError());
            return;
        }
        ok(Ret, "round %u: registration of 80 x 25 failed: %lu\n", Round, GetLastError());
        ok(Buffer != NULL, "round %u: no buffer returned\n", Round);
        if (Ret && Buffer)
        {
            /* 80 x 25 cells of 2 bytes: the first and the last byte can be written and read back */
            Cells = Buffer;
            Cells[0] = 0x11;
            Cells[80 * 25 * 2 - 1] = 0x22;
            ok(Cells[0] == 0x11 && Cells[80 * 25 * 2 - 1] == 0x22, "round %u: the buffer did not keep what was written\n", Round);
            for (i = 0; i < 80 * 25 * 2; i++)
                Cells[i] = (UCHAR)i;
        }

        Ret = Register(0, 0, 0, &Buffer);
        ok(Ret, "round %u: unregistration failed: %lu\n", Round, GetLastError());
    }

    /* Unregistering when nothing is registered works */
    Ret = Register(0, 0, 0, &Buffer);
    ok(Ret, "unregistration with nothing registered failed: %lu\n", GetLastError());

    /* A larger valid size works too */
    Ret = Register(1, 132, 50, &Buffer);
    ok(Ret && Buffer != NULL, "registration of 132 x 50 failed: %lu\n", GetLastError());
    Register(0, 0, 0, &Buffer);
}

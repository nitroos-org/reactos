/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WriteConsoleOutput with a region that ends at row 32767, and with a buffer it cannot read
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Windows 10 (measured): a write that ends at row 32767 is answered as one that ends at row 32000. A write from a
 * buffer that cannot be read raises an access violation in the caller; ReactOS fails the call instead. What the console
 * does afterwards is asked on ReactOS only.
 */

#include "precomp.h"

#define ROW_CELLS 10

/*
 * A region that ends at row 32767 lies below every screen buffer, like one that ends at row 32000.
 * The source buffer is exactly the cells of the region and ends at a page with no access.
 */
static
VOID
TestLastRow(
    _In_ HANDLE hOutput,
    _In_ BOOL Unicode,
    _In_ SHORT Rows)
{
    SYSTEM_INFO Info;
    PBYTE Pages;
    PCHAR_INFO Cells;
    COORD Size, Zero = { 0, 0 };
    SMALL_RECT Region;
    DWORD Error, OldProtect, ExpectedError;
    BOOL Ret, ExpectedRet;
    PCSTR Name = Unicode ? "W" : "A";
    SHORT Bottom[2] = { 32000, 32767 };
    ULONG i;

    GetSystemInfo(&Info);
    Pages = VirtualAlloc(NULL, 2 * Info.dwPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Pages != NULL, "VirtualAlloc failed, error %lu\n", GetLastError());
    if (!Pages)
        return;
    VirtualProtect(Pages + Info.dwPageSize, Info.dwPageSize, PAGE_NOACCESS, &OldProtect);
    Cells = (PCHAR_INFO)(Pages + Info.dwPageSize) - ROW_CELLS * Rows;

    Size.X = ROW_CELLS;
    Size.Y = Rows;
    ExpectedRet = FALSE;
    ExpectedError = 0;
    for (i = 0; i < 2; i++)
    {
        Region.Left = 0;
        Region.Right = ROW_CELLS - 1;
        Region.Top = Bottom[i] - Rows + 1;
        Region.Bottom = Bottom[i];

        SetLastError(0xdeadbeef);
        if (Unicode)
            Ret = WriteConsoleOutputW(hOutput, Cells, Size, Zero, &Region);
        else
            Ret = WriteConsoleOutputA(hOutput, Cells, Size, Zero, &Region);
        Error = Ret ? 0 : GetLastError();

        if (i == 0)
        {
            ExpectedRet = Ret;
            ExpectedError = Error;
            continue;
        }
        ok(Ret == ExpectedRet && Error == ExpectedError,
           "%s, %d rows: got %d, error %lu; at row 32000 %d, error %lu\n",
           Name, Rows, Ret, Error, ExpectedRet, ExpectedError);
    }

    VirtualFree(Pages, 0, MEM_RELEASE);
}

/* Writes that fail on the caller's buffer leave the process able to use the console */
static
VOID
TestUnreadableBuffer(
    _In_ HANDLE hOutput)
{
    static CHAR_INFO ReadBack[80 * 25];
    COORD Size = { 80, 25 }, Zero = { 0, 0 };
    SMALL_RECT Region;
    PVOID NoAccess;
    ULONG i, Succeeded = 0;
    BOOL Ret;

    NoAccess = VirtualAlloc(NULL, sizeof(ReadBack), MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
    ok(NoAccess != NULL, "VirtualAlloc failed, error %lu\n", GetLastError());
    if (!NoAccess)
        return;

    for (i = 0; i < 64; i++)
    {
        Region.Left = 0;
        Region.Top = 0;
        Region.Right = Size.X - 1;
        Region.Bottom = Size.Y - 1;
        _SEH2_TRY
        {
            if (WriteConsoleOutputW(hOutput, NoAccess, Size, Zero, &Region))
                Succeeded++;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ok(_SEH2_GetExceptionCode() == STATUS_ACCESS_VIOLATION, "Exception %lx\n", _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    ok(Succeeded == 0, "%lu writes from a buffer with no access succeeded\n", Succeeded);
    if (!is_reactos())
    {
        VirtualFree(NoAccess, 0, MEM_RELEASE);
        return;
    }

    Region.Left = 0;
    Region.Top = 0;
    Region.Right = Size.X - 1;
    Region.Bottom = Size.Y - 1;
    SetLastError(0xdeadbeef);
    Ret = ReadConsoleOutputW(hOutput, ReadBack, Size, Zero, &Region);
    ok(Ret, "ReadConsoleOutputW failed after the writes, error %lu\n", GetLastError());

    VirtualFree(NoAccess, 0, MEM_RELEASE);
}

START_TEST(ConsoleWriteOutputLastRow)
{
    HANDLE hOutput;

    hOutput = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                        CONSOLE_TEXTMODE_BUFFER, NULL);
    if (hOutput == INVALID_HANDLE_VALUE)
    {
        skip("No console, error %lu\n", GetLastError());
        return;
    }

    TestLastRow(hOutput, TRUE, 1);
    TestLastRow(hOutput, TRUE, 2);
    TestLastRow(hOutput, FALSE, 1);
    TestLastRow(hOutput, FALSE, 2);
    TestUnreadableBuffer(hOutput);

    CloseHandle(hOutput);
}

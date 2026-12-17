/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RegisterConsoleVDM: sizes that are refused, a second registration, and drawing a small VDM buffer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef BOOL (WINAPI *PREGISTERVDM)(DWORD, HANDLE, HANDLE, HANDLE, DWORD, LPDWORD, PVOID*, PVOID, DWORD, COORD, PVOID*);
typedef BOOL (WINAPI *PINVALIDATEDIBITS)(HANDLE, PSMALL_RECT);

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

static WCHAR
CharAt(HANDLE hOut, SHORT X, SHORT Y)
{
    WCHAR Ch = 0;
    DWORD Read = 0;
    COORD Pos;

    Pos.X = X;
    Pos.Y = Y;
    ReadConsoleOutputCharacterW(hOut, &Ch, 1, Pos, &Read);
    return Ch;
}

START_TEST(ConsoleVdmRegisterChecks)
{
    static const SHORT Bad[][2] = { { 0, 0 }, { 0, 25 }, { 80, 0 }, { -1, 5 }, { 5, -1 }, { -80, -25 }, { 8193, 8192 }, { 32767, 32767 } };
    PINVALIDATEDIBITS pInvalidate;
    PVOID Buffer = NULL, Buffer2 = NULL;
    HANDLE hBuf;
    SMALL_RECT Rect;
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Origin = { 0, 0 };
    DWORD Written;
    PUCHAR Cells;
    BOOL Ret;
    UINT i;
    SHORT x, y;

    pRegisterConsoleVDM = (PREGISTERVDM)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "RegisterConsoleVDM");
    pInvalidate = (PINVALIDATEDIBITS)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "InvalidateConsoleDIBits");
    if (!pRegisterConsoleVDM || !pInvalidate)
    {
        skip("the VDM console calls are not available\n");
        return;
    }
    Ret = Register(1, 80, 25, &Buffer);
    if (!Ret)
    {
        skip("a VDM cannot be registered on this console (error %lu)\n", GetLastError());
        return;
    }
    Register(0, 0, 0, &Buffer);

    /* Sizes that are not positive, or with more cells than a screen buffer holds, are refused with 87 */
    for (i = 0; i < _countof(Bad); i++)
    {
        SetLastError(0xDEADBEEF);
        Ret = Register(1, Bad[i][0], Bad[i][1], &Buffer);
        ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "size %d x %d: ret %d, error %lu\n",
           Bad[i][0], Bad[i][1], Ret, GetLastError());
        if (Ret)
            Register(0, 0, 0, &Buffer);
    }

    /* A registration that is still there is replaced by a new one; the new buffer works */
    Ret = Register(1, 80, 25, &Buffer);
    ok(Ret && Buffer, "first registration failed: %lu\n", GetLastError());
    Ret = Register(1, 40, 10, &Buffer2);
    ok(Ret && Buffer2, "second registration failed: %lu\n", GetLastError());
    if (Ret && Buffer2)
    {
        Cells = Buffer2;
        Cells[0] = 0x33;
        Cells[40 * 10 * 2 - 1] = 0x44;
        ok(Cells[0] == 0x33 && Cells[40 * 10 * 2 - 1] == 0x44, "the second buffer did not keep what was written\n");
    }
    Ret = Register(0, 0, 0, &Buffer);
    ok(Ret, "unregistration failed: %lu\n", GetLastError());

    /* A VDM buffer of 10 x 5 cells draws only those cells into a larger screen buffer */
    hBuf = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (hBuf == INVALID_HANDLE_VALUE)
    {
        skip("no screen buffer\n");
        return;
    }
    GetConsoleScreenBufferInfo(hBuf, &Info);
    FillConsoleOutputCharacterW(hBuf, L'Z', (DWORD)Info.dwSize.X * Info.dwSize.Y, Origin, &Written);
    Rect.Left = 0; Rect.Top = 0; Rect.Right = 79; Rect.Bottom = 24;
    ok(Info.dwSize.X >= 80 && Info.dwSize.Y >= 25, "the screen buffer is smaller than 80 x 25\n");
    Ret = Register(1, 10, 5, &Buffer);
    ok(Ret && Buffer, "registration of 10 x 5 failed: %lu\n", GetLastError());
    if (Ret && Buffer)
    {
        Cells = Buffer;
        for (y = 0; y < 5; y++)
            for (x = 0; x < 10; x++)
            {
                Cells[(y * 10 + x) * 2] = 'V';
                Cells[(y * 10 + x) * 2 + 1] = 7;
            }
        Ret = pInvalidate(hBuf, &Rect);
        trace("InvalidateConsoleDIBits returned %d (error %lu)\n", Ret, GetLastError());
        ok(CharAt(hBuf, 0, 0) == L'V' && CharAt(hBuf, 9, 4) == L'V', "the cells of the VDM buffer were not drawn\n");
        ok(CharAt(hBuf, 10, 0) == L'Z' && CharAt(hBuf, 0, 5) == L'Z' && CharAt(hBuf, 50, 10) == L'Z' &&
           CharAt(hBuf, 79, 24) == L'Z', "cells outside the VDM buffer were changed\n");
        Register(0, 0, 0, &Buffer);
    }
    CloseHandle(hBuf);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A DIB section put on the clipboard as CF_BITMAP reads right in another program, also after its owner ended
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The bits of a DIB section are in the memory of the program that made it. Two cases: the owner is alive while another
 * program pastes (the child reads), and the owner has ended when this program pastes (the child sets).
 */

#include "precomp.h"

#define MODE_VARIABLE L"CLIPBOARDDIBSECTION_MODE"
#define CX 256
#define CY 64

static DWORD Pixel(int x, int y)
{
    return 0xFF000000 | ((x * 7 + y) & 0xFF) << 16 | ((x + y * 13) & 0xFF) << 8 | ((x * 3 + y * 5) & 0xFF);
}

static HBITMAP MakePattern(VOID)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    DWORD *pBits;
    HDC hdc = GetDC(NULL);
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    int x, y;

    ReleaseDC(NULL, hdc);
    if (hbm)
        for (y = 0; y < CY; y++)
            for (x = 0; x < CX; x++)
                pBits[y * CX + x] = Pixel(x, y);
    return hbm;
}

static BOOL OpenClip(VOID)
{
    int i;

    for (i = 0; i < 50; i++)
    {
        if (OpenClipboard(NULL))
            return TRUE;
        Sleep(20);
    }
    return FALSE;
}

/* Failures counted as the exit code of a child */
static LONG CheckPaste(VOID)
{
    LONG Bad = 0;
    HGLOBAL hDib;
    HBITMAP hbm;
    BITMAPINFOHEADER *pbih;
    DWORD *pPixels;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    DWORD *pCopy;
    HDC hdc;
    int x, y, Wrong;

    if (!OpenClip())
        return 100;

    hDib = GetClipboardData(CF_DIB);
    if (!hDib)
        Bad++;
    else
    {
        pbih = GlobalLock(hDib);
        if (pbih && pbih->biBitCount == 32 && abs(pbih->biWidth) == CX && abs(pbih->biHeight) == CY)
        {
            /* the bits follow the header; rows bottom up for a positive height */
            pPixels = (DWORD *)((BYTE *)pbih + pbih->biSize + (pbih->biCompression == BI_BITFIELDS ? 12 : 0));
            Wrong = 0;
            for (y = 0; y < CY; y++)
                for (x = 0; x < CX; x++)
                {
                    int Row = pbih->biHeight > 0 ? CY - 1 - y : y;
                    if ((pPixels[Row * CX + x] & 0xFFFFFF) != (Pixel(x, y) & 0xFFFFFF))
                        Wrong++;
                }
            if (Wrong)
                Bad++;
        }
        else
            Bad++;
        if (pbih)
            GlobalUnlock(hDib);
    }

    hbm = GetClipboardData(CF_BITMAP);
    if (!hbm)
        Bad++;
    else
    {
        pCopy = HeapAlloc(GetProcessHeap(), 0, CX * CY * 4);
        hdc = GetDC(NULL);
        if (pCopy && GetDIBits(hdc, hbm, 0, CY, pCopy, &bmi, DIB_RGB_COLORS) == CY)
        {
            Wrong = 0;
            for (y = 0; y < CY; y++)
                for (x = 0; x < CX; x++)
                    if ((pCopy[y * CX + x] & 0xFFFFFF) != (Pixel(x, y) & 0xFFFFFF))
                        Wrong++;
            if (Wrong)
                Bad++;
        }
        else
            Bad++;
        ReleaseDC(NULL, hdc);
        HeapFree(GetProcessHeap(), 0, pCopy);
    }
    CloseClipboard();
    return Bad;
}

static BOOL SetPattern(VOID)
{
    HBITMAP hbm = MakePattern();
    BOOL Ok = FALSE;

    if (!hbm || !OpenClip())
        return FALSE;
    EmptyClipboard();
    Ok = SetClipboardData(CF_BITMAP, hbm) != NULL;
    CloseClipboard();
    return Ok;
}

static DWORD RunChild(PCWSTR Mode)
{
    WCHAR Path[MAX_PATH + 64];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Code = 1000;

    Path[0] = L'"';
    GetModuleFileNameW(NULL, Path + 1, MAX_PATH);
    wcscat(Path, L"\" ClipboardDibSection");
    SetEnvironmentVariableW(MODE_VARIABLE, Mode);
    if (CreateProcessW(NULL, Path, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        WaitForSingleObject(Pi.hProcess, 60000);
        GetExitCodeProcess(Pi.hProcess, &Code);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
    SetEnvironmentVariableW(MODE_VARIABLE, NULL);
    return Code;
}

START_TEST(ClipboardDibSection)
{
    WCHAR Mode[16];
    DWORD Code;

    if (GetEnvironmentVariableW(MODE_VARIABLE, Mode, _countof(Mode)))
    {
        if (!wcscmp(Mode, L"read"))
            ExitProcess(CheckPaste());
        ExitProcess(SetPattern() ? 0 : 1);
    }

    /* the owner is alive while another program pastes */
    ok(SetPattern(), "SetClipboardData failed: %lu\n", GetLastError());
    Code = RunChild(L"read");
    ok(Code == 0, "The other program read wrong data (%lu)\n", Code);

    /* the owner has ended */
    Code = RunChild(L"set");
    ok(Code == 0, "The other program could not set the data (%lu)\n", Code);
    ok(CheckPaste() == 0, "The data of an ended program reads wrong\n");
}

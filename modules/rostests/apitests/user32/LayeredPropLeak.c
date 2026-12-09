/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A layered window gives back what SetLayeredWindowAttributes and UpdateLayeredWindow allocated for it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The attributes of a layered window (colour key, alpha, "content was given") live in a block of paged pool
 * that hangs on the window as a property. Destroying the window removed the property but never freed the
 * block: every layered window that was given attributes or content leaked 32 bytes (amd64) for good.
 */

#include "precomp.h"

#include <ndk/exfuncs.h>

#define ROUNDS 1000
/* "Urdr", the tag of the block */
#define LAYER_TAG 0x72647255
/* More than a few unrelated allocations of other threads, far below what 1000 leaked blocks hold (32000 bytes) */
#define SLACK_BYTES 8000

typedef struct
{
    ULONG Count;
    struct
    {
        ULONG Tag;
        ULONG PagedAllocs;
        ULONG PagedFrees;
        SIZE_T PagedUsed;
        ULONG NonPagedAllocs;
        ULONG NonPagedFrees;
        SIZE_T NonPagedUsed;
    } TagInfo[1];
} POOLTAGS;

/* Paged pool bytes the allocations tagged "Urdr" hold, or (SIZE_T)-1 when the tags cannot be read */
static SIZE_T
GetLayerTagBytes(void)
{
    ULONG Size = 0x40000, Length, i;
    POOLTAGS *Info;
    SIZE_T Bytes = (SIZE_T)-1;
    NTSTATUS Status;

    for (;;)
    {
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Info)
            return Bytes;
        Status = NtQuerySystemInformation(SystemPoolTagInformation, Info, Size, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Info);
        Size = Length + 0x10000;
    }
    if (NT_SUCCESS(Status))
    {
        Bytes = 0;
        for (i = 0; i < Info->Count; i++)
        {
            if (Info->TagInfo[i].Tag == LAYER_TAG)
                Bytes += Info->TagInfo[i].PagedUsed;
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Bytes;
}

static HWND
CreateLayered(void)
{
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, L"STATIC", L"layered", WS_POPUP,
                           0, 0, 8, 8, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static void
UpdateContent(HWND hWnd)
{
    POINT Pos = {0, 0}, Src = {0, 0};
    SIZE Size = {8, 8};
    BLENDFUNCTION Blend = {AC_SRC_OVER, 0, 255, 0};
    BITMAPINFO Bmi;
    HDC Dc;
    HBITMAP Bitmap;
    void *Bits = NULL;

    ZeroMemory(&Bmi, sizeof(Bmi));
    Bmi.bmiHeader.biSize = sizeof(Bmi.bmiHeader);
    Bmi.bmiHeader.biWidth = Size.cx;
    Bmi.bmiHeader.biHeight = -Size.cy;
    Bmi.bmiHeader.biPlanes = 1;
    Bmi.bmiHeader.biBitCount = 32;
    Dc = CreateCompatibleDC(NULL);
    Bitmap = CreateDIBSection(Dc, &Bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    SelectObject(Dc, Bitmap);
    ok(UpdateLayeredWindow(hWnd, NULL, &Pos, &Size, Dc, &Src, 0, &Blend, ULW_ALPHA),
       "UpdateLayeredWindow failed, error %lu\n", GetLastError());
    DeleteDC(Dc);
    DeleteObject(Bitmap);
}

START_TEST(LayeredPropLeak)
{
    SIZE_T Before, After;
    HWND hWnd;
    int i;

    Before = GetLayerTagBytes();
    if (Before == (SIZE_T)-1)
    {
        skip("the pool tags cannot be read\n");
        return;
    }

    for (i = 0; i < ROUNDS; i++)
    {
        hWnd = CreateLayered();
        if (!hWnd)
        {
            ok(0, "round %d: CreateWindowEx failed, error %lu\n", i, GetLastError());
            break;
        }
        if (i % 2)
            ok(SetLayeredWindowAttributes(hWnd, 0, 200, LWA_ALPHA), "SetLayeredWindowAttributes failed, error %lu\n",
               GetLastError());
        else
            UpdateContent(hWnd);
        DestroyWindow(hWnd);
    }

    After = GetLayerTagBytes();
    ok(After != (SIZE_T)-1, "the pool tags cannot be read\n");
    ok(After < Before + SLACK_BYTES,
       "%d layered windows left %Iu bytes of the layered data behind (before %Iu, after %Iu)\n",
       ROUNDS, After - Before, Before, After);
}

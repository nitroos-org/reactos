/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The size of a message box and its buttons follows its font, and a long text is wrapped
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static HHOOK s_hHook;
static RECT s_Window, s_Button, s_Text;
static SIZE s_Units;
static BOOL s_Seen;

static LRESULT CALLBACK CbtProc(int Code, WPARAM wParam, LPARAM lParam)
{
    HWND hWnd = (HWND)wParam;
    WCHAR Class[16];

    if (Code == HCBT_ACTIVATE && !s_Seen && GetClassNameW(hWnd, Class, _countof(Class)) && !wcscmp(Class, L"#32770"))
    {
        RECT Units = { 0, 0, 400, 800 };

        s_Seen = TRUE;
        GetWindowRect(hWnd, &s_Window);
        GetClientRect(GetDlgItem(hWnd, IDOK), &s_Button);
        GetClientRect(GetDlgItem(hWnd, 0xffff), &s_Text);
        MapDialogRect(hWnd, &Units);
        s_Units.cx = Units.right;
        s_Units.cy = Units.bottom;
        EndDialog(hWnd, IDOK);
    }
    return CallNextHookEx(s_hHook, Code, wParam, lParam);
}

static BOOL ShowBox(PCWSTR Text, UINT Type)
{
    s_Seen = FALSE;
    MessageBoxW(NULL, Text, L"Title", Type);
    ok(s_Seen, "No box\n");
    return s_Seen;
}

static void TestButton(PCSTR Name, int *ButtonHeight)
{
    if (!ShowBox(L"Text", MB_OK))
        return;

    trace("%s: units %ldx%ld, button %ldx%ld, text %ld high\n", Name, s_Units.cx / 100, s_Units.cy / 100,
          s_Button.right, s_Button.bottom, s_Text.bottom);

    /* A button has 50x14 dialog units; on Windows they are not exactly the ones of MapDialogRect */
    if (is_reactos())
    {
        ok(abs(s_Button.right - MulDiv(50, s_Units.cx, 400)) <= 2, "%s: the button is %ld wide, expected %d\n",
           Name, s_Button.right, MulDiv(50, s_Units.cx, 400));
        ok(abs(s_Button.bottom - MulDiv(14, s_Units.cy, 800)) <= 2, "%s: the button is %ld high, expected %d\n",
           Name, s_Button.bottom, MulDiv(14, s_Units.cy, 800));
    }
    *ButtonHeight = s_Button.bottom;
}

static void TestWidth(int Words, UINT Type)
{
    WCHAR Text[6400];
    RECT Work;
    int i, Width, Height, Narrow;

    for (i = 0; i < Words * 5; i++)
        Text[i] = L"word "[i % 5];
    Text[i] = UNICODE_NULL;
    if (!ShowBox(Text, Type))
        return;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    Width = s_Window.right - s_Window.left;
    Height = s_Window.bottom - s_Window.top;
    /* One unit more for the rounding of the template */
    Narrow = MulDiv(279, s_Units.cx, 400);
    trace("%d words, type %x: box %dx%d, text %ldx%ld\n", Words, Type, Width, Height, s_Text.right, s_Text.bottom);

    /* Only with the largest width a box may be too high */
    ok(Height <= Work.bottom - Work.top || Width > (Work.right - Work.left) * 3 / 4, "%d words, type %x: %d high, the working area has %ld\n", Words, Type, Height,
       Work.bottom - Work.top);
    if (Words <= 100)
    {
        ok(Width <= Narrow, "%d words, type %x: %d wide, expected at most %d\n", Words, Type, Width, Narrow);
        ok(Width > Narrow / 2, "%d words, type %x: only %d wide\n", Words, Type, Width);
    }
    else if (MulDiv(Words * 5, s_Units.cx, 100) / Narrow * (s_Units.cy / 100) > Work.bottom - Work.top)
    {
        /* Too high for the smallest width */
        ok(Width > Narrow, "%d words, type %x: %d wide, expected more than %d\n", Words, Type, Width, Narrow);
        ok(Width <= (Work.right - Work.left) * 7 / 8 + 4, "%d words, type %x: %d wide\n", Words, Type, Width);
    }
}

START_TEST(MessageBoxSize)
{
    NONCLIENTMETRICSW Old, New;
    int Height = 0, LargeHeight = 0;

    Old.cbSize = sizeof(Old);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Old), &Old, 0))
    {
        /* Without the padded border */
        Old.cbSize = FIELD_OFFSET(NONCLIENTMETRICSW, lfMessageFont) + sizeof(LOGFONTW);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, Old.cbSize, &Old, 0))
        {
            skip("No metrics\n");
            return;
        }
    }

    s_hHook = SetWindowsHookExW(WH_CBT, CbtProc, NULL, GetCurrentThreadId());
    ok(s_hHook != NULL, "No hook\n");
    if (!s_hHook)
        return;

    TestButton("as set", &Height);

    /* A long text is wrapped at a width that does not depend on the screen, as long as the box fits on it */
    TestWidth(100, MB_OK);
    TestWidth(100, MB_OK | MB_ICONINFORMATION);
    TestWidth(1200, MB_OK);
    TestWidth(1200, MB_OK | MB_ICONINFORMATION);

    /* Twice the size, for this session only */
    New = Old;
    New.lfMessageFont.lfHeight *= 2;
    if (SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, New.cbSize, &New, 0))
    {
        TestButton("large font", &LargeHeight);
        ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, Old.cbSize, &Old, 0), "The font is not restored\n");
        ok(LargeHeight > Height * 3 / 2, "The button is %d high, with the large font %d\n", Height, LargeHeight);
    }

    UnhookWindowsHookEx(s_hHook);
}

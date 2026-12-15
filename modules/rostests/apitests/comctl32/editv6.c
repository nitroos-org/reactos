/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     EM_GETLINE of the version 6 edit control: what is written into the caller's buffer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <commctrl.h>

/* Common Controls version 6 (the manifest of the test program): the edit control of comctl32 */

/*
 * Measured on Windows 10 (64 bit, buffer filled with 0xCC, the first WORD holds the room): the line is copied up to the room
 * (characters in the wide form, bytes in the ANSI form) and the result is the number copied. The wide form never writes a
 * NUL after the line. The ANSI form writes a NUL byte after the line when there is room for it, writes a NUL byte at the
 * start for an empty line or for a line that is not there, and does nothing at all when the room is below two bytes.
 */
#define BUFLEN 16

static void check(HWND ed, BOOL wide, const char *what, int line, int cap, const char *text, BOOL exists)
{
    WCHAR bw[BUFLEN], ew[BUFLEN];
    char ba[BUFLEN], ea[BUFLEN];
    int len = text ? (int)strlen(text) : 0, n, i;
    LRESULT ret, eret;

    if (wide)
    {
        for (i = 0; i < BUFLEN; i++) bw[i] = ew[i] = 0xCCCC;
        bw[0] = ew[0] = (WCHAR)cap;
        n = (!exists || cap > len) ? len : cap;
        if (!exists) n = 0;
        for (i = 0; i < n; i++) ew[i] = (WCHAR)text[i];
        eret = n;
        ret = SendMessageW(ed, EM_GETLINE, line, (LPARAM)bw);
        ok(ret == eret, "%s W line %d cap %d: returned %ld, expected %ld\n", what, line, cap, (long)ret, (long)eret);
        ok(!memcmp(bw, ew, sizeof(bw)), "%s W line %d cap %d: buffer %04x %04x %04x %04x %04x, expected %04x %04x %04x %04x %04x\n",
           what, line, cap, bw[0], bw[1], bw[2], bw[3], bw[4], ew[0], ew[1], ew[2], ew[3], ew[4]);
    }
    else
    {
        memset(ba, 0xCC, sizeof(ba));
        memset(ea, 0xCC, sizeof(ea));
        *(WORD *)ba = *(WORD *)ea = (WORD)cap;
        eret = 0;
        if (cap >= 2)
        {
            if (!exists) ea[0] = 0;
            else
            {
                n = cap < len ? cap : len;
                memcpy(ea, text, n);
                eret = n;
                if (cap > len) ea[n] = 0;
            }
        }
        ret = SendMessageA(ed, EM_GETLINE, line, (LPARAM)ba);
        ok(ret == eret, "%s A line %d cap %d: returned %ld, expected %ld\n", what, line, cap, (long)ret, (long)eret);
        ok(!memcmp(ba, ea, sizeof(ba)), "%s A line %d cap %d: buffer %02x %02x %02x %02x %02x, expected %02x %02x %02x %02x %02x\n",
           what, line, cap, (UCHAR)ba[0], (UCHAR)ba[1], (UCHAR)ba[2], (UCHAR)ba[3], (UCHAR)ba[4],
           (UCHAR)ea[0], (UCHAR)ea[1], (UCHAR)ea[2], (UCHAR)ea[3], (UCHAR)ea[4]);
    }
}

/*
 * The room the caller gives is the limit: not a byte (character in the wide form) beyond it may be touched, whatever the
 * window procedure of the control is made of and whatever the form of the message is. The buffer is filled with a pattern
 * and has 16 guard units after the room.
 */
static void check_guard(HWND ed, BOOL wideMsg, const char *what)
{
    static const int caps[] = { 2, 3, 5, 8, 26, 27, 40 };
    static const char text[] = "abcdefghijklmnopqrstuvwxyz";
    int c, i, n, len = (int)strlen(text);
    LRESULT ret;

    for (c = 0; c < (int)(sizeof(caps) / sizeof(caps[0])); c++)
    {
        int cap = caps[c];
        BOOL touched = FALSE;

        if (wideMsg)
        {
            WCHAR b[64];
            for (i = 0; i < 64; i++) b[i] = 0xCCCC;
            b[0] = (WCHAR)cap;
            ret = SendMessageW(ed, EM_GETLINE, 0, (LPARAM)b);
            for (i = cap; i < cap + 16; i++) if (b[i] != 0xCCCC) touched = TRUE;
            n = cap < len ? cap : len;
            ok(ret == n, "%s W room %d: returned %ld, expected %d\n", what, cap, (long)ret, n);
            ok(!touched, "%s W room %d: a character beyond the room was changed\n", what, cap);
            for (i = 0; i < n; i++) if (b[i] != (WCHAR)text[i]) break;
            ok(i == n, "%s W room %d: wrong text\n", what, cap);
        }
        else
        {
            char b[64];
            memset(b, 0xCC, sizeof(b));
            *(WORD *)b = (WORD)cap;
            ret = SendMessageA(ed, EM_GETLINE, 0, (LPARAM)b);
            for (i = cap; i < cap + 16; i++) if ((UCHAR)b[i] != 0xCC) touched = TRUE;
            n = cap < len ? cap : len;
            ok(ret == n, "%s A room %d: returned %ld, expected %d\n", what, cap, (long)ret, n);
            ok(!touched, "%s A room %d: a byte beyond the room was changed\n", what, cap);
            ok(!memcmp(b, text, n), "%s A room %d: wrong text\n", what, cap);
        }
    }
}

START_TEST(editv6)
{
    static const char *lines[4] = { "abc", "de", "", "last" };
    HWND parent, ed;
    int pass, l, cap, wide;

    LoadLibraryW(L"comctl32.dll"); /* same as statically linking to comctl32 and doing InitCommonControls */

    parent = CreateWindowExW(0, L"STATIC", L"p", WS_OVERLAPPEDWINDOW, 0, 0, 300, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(parent != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!parent) return;

    for (pass = 0; pass < 2; pass++)
    {
        ed = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | (pass ? 0 : ES_MULTILINE), 0, 0, 200, 200, parent, NULL,
                             GetModuleHandleW(NULL), NULL);
        ok(ed != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
        if (!ed) continue;
        SetWindowTextW(ed, pass ? L"abc" : L"abc\r\nde\r\n\r\nlast");
        for (l = 0; l < (pass ? 1 : 5); l++)
            for (wide = 0; wide < 2; wide++)
                for (cap = 0; cap <= 6; cap++)
                    check(ed, wide, pass ? "single" : "multi", l, cap, l < 4 ? lines[l] : NULL, l < 4);
        DestroyWindow(ed);
    }

    /* ANSI and wide messages, to a window created wide and to a window created ANSI */
    for (pass = 0; pass < 2; pass++)
    {
        ed = pass ? CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, parent, NULL, GetModuleHandleW(NULL), NULL)
                  : CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, parent, NULL, GetModuleHandleW(NULL), NULL);
        ok(ed != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
        if (!ed) continue;
        SetWindowTextA(ed, "abcdefghijklmnopqrstuvwxyz");
        check_guard(ed, FALSE, pass ? "created A" : "created W");
        check_guard(ed, TRUE, pass ? "created A" : "created W");
        DestroyWindow(ed);
    }
    DestroyWindow(parent);
}

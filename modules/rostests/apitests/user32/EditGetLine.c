/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     EM_GETLINE: what is written into the caller's buffer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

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

START_TEST(EditGetLine)
{
    static const char *lines[4] = { "abc", "de", "", "last" };
    HWND parent, ed;
    int pass, l, cap, wide;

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
    DestroyWindow(parent);
}

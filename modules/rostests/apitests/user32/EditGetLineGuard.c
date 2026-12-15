/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     EM_GETLINE with the classic (version 5) edit control: nothing is written beyond the room, ANSI and wide
 *              messages, to windows created ANSI and wide. This process has no Common Controls 6 manifest.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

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

START_TEST(EditGetLineGuard)
{
    HWND parent, ed;
    int pass;

    parent = CreateWindowExW(0, L"STATIC", L"p", WS_OVERLAPPEDWINDOW, 0, 0, 300, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(parent != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!parent) return;

    for (pass = 0; pass < 2; pass++)
    {
        ed = pass ? CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, parent, NULL, GetModuleHandleW(NULL), NULL)
                  : CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, parent, NULL, GetModuleHandleW(NULL), NULL);
        ok(ed != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
        if (!ed) continue;
        SetWindowTextA(ed, "abcdefghijklmnopqrstuvwxyz");
        check_guard(ed, FALSE, pass ? "v5 created A" : "v5 created W");
        check_guard(ed, TRUE, pass ? "v5 created A" : "v5 created W");
        DestroyWindow(ed);
    }
    DestroyWindow(parent);
}

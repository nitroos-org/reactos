/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtUserDefSetText with an ANSI length above the longest window text
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

/* The longest window text the default window procedure stores, in characters */
#define TEXT_MAX_CHARS 65535

#ifdef _WIN64
static const char Small[16] = "abcdefgh";

/* Sets the window text to "start", then calls NtUserDefSetText with an ANSI string of Length bytes whose buffer is
   the 16 readable bytes of Small. Returns the result; *Error is the last error after the call (set to a marker
   before it), Text gets the window text */
static BOOL
SetAnsi(HWND hWnd, ULONG Length, DWORD *Error, WCHAR *Text, int TextChars)
{
    LARGE_STRING String;
    BOOL Ret;

    SetWindowTextW(hWnd, L"start");
    String.Length = Length;
    String.MaximumLength = Length;
    String.bAnsi = TRUE;
    String.Buffer = (PVOID)Small;
    SetLastError(0x12345678);
    Ret = NtUserDefSetText(hWnd, &String);
    *Error = GetLastError();
    Text[0] = L'?';
    Text[1] = 0;
    GetWindowTextW(hWnd, Text, TextChars);
    return Ret;
}
#endif

START_TEST(NtUserDefSetText)
{
#ifdef _WIN64
    HWND hWnd;
    BOOL Ret;
    DWORD Error;
    WCHAR Text[32];

    hWnd = CreateWindowW(L"STATIC", L"start", WS_POPUP, 0, 0, 50, 50, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;

    /* Control: three bytes are stored */
    Ret = SetAnsi(hWnd, 3, &Error, Text, ARRAYSIZE(Text));
    ok(Ret == TRUE, "3 bytes: got %d, error %lu\n", Ret, Error);
    ok(wcscmp(Text, L"abc") == 0, "3 bytes: text '%S'\n", Text);

    /* One byte above twice the longest text: more than 65535 characters on every code page, refused without
       reading the buffer (16 bytes readable): FALSE, the last error unchanged, the window left without a text */
    Ret = SetAnsi(hWnd, TEXT_MAX_CHARS * 2 + 1, &Error, Text, ARRAYSIZE(Text));
    ok(Ret == FALSE, "2 x max + 1: got %d\n", Ret);
    ok(Error == 0x12345678, "2 x max + 1: last error %lu\n", Error);
    ok(Text[0] == 0, "2 x max + 1: text '%S'\n", Text);

    /* Above 2 GB, where twice the length does not fit a ULONG: FALSE, and the first bytes are not stored as a
       truncated text. Windows 10 (measured): the last error is ERROR_NOACCESS and the window keeps its text; ours
       refuses it as a text that is too long: the last error unchanged, the window left without a text */
    Ret = SetAnsi(hWnd, 0x80000002, &Error, Text, ARRAYSIZE(Text));
    ok(Ret == FALSE, "0x80000002: got %d\n", Ret);
    ok(wcsncmp(Text, L"ab", 2) != 0, "0x80000002: text '%S' stored truncated\n", Text);
    trace("0x80000002: last error %lu, text '%S'\n", Error, Text);

    DestroyWindow(hWnd);
#else
    /* A 32-bit program's direct call is not the same on Windows 10 (measured: the 3-byte control is refused there) */
    skip("64-bit only\n");
#endif
}

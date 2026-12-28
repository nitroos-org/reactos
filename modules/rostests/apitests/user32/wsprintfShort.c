/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the "h" size prefix of the wsprintf family
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winnls.h>

#include <stdarg.h>

typedef struct
{
    const char *Format;
    int Value;
    int Length;
    const char *Result;
} H_TEST;

/* Measured on Windows 10; the four functions agree on every line */
static const H_TEST g_Tests[] =
{
    { "[%hx]", 0x12345, 7, "[12345]" },
    { "[%hx]", -1, 10, "[ffffffff]" },
    { "[%hx]", 0x8000, 6, "[8000]" },
    { "[%hx]", 70000, 7, "[11170]" },
    { "[%hX]", 0x12345, 7, "[12345]" },
    { "[%hX]", -1, 10, "[FFFFFFFF]" },
    { "[%#hx]", 0x12345, 9, "[0x12345]" },
    { "[%#hx]", -1, 12, "[0xffffffff]" },
    { "[%08hx]", 0x12345, 10, "[00012345]" },
    { "[%08hx]", 70000, 10, "[00011170]" },
    { "[%hu]", 0x12345, 7, "[74565]" },
    { "[%hu]", -1, 12, "[4294967295]" },
    { "[%hu]", 70000, 7, "[70000]" },
    { "[%hd]", 0x12345, 6, "[9029]" },
    { "[%hd]", -1, 4, "[-1]" },
    { "[%hd]", 0x8000, 8, "[-32768]" },
    { "[%hi]", 70000, 6, "[4464]" },
    { "[%hc]", 0x12345, 3, "[E]" },
    { "[%hc]", 70000, 3, "[p]" },
};

static int
CallVPrintfA(char *Buffer, const char *Format, ...)
{
    va_list Args;
    int Ret;

    va_start(Args, Format);
    Ret = wvsprintfA(Buffer, Format, Args);
    va_end(Args);
    return Ret;
}

static int
CallVPrintfW(WCHAR *Buffer, const WCHAR *Format, ...)
{
    va_list Args;
    int Ret;

    va_start(Args, Format);
    Ret = wvsprintfW(Buffer, Format, Args);
    va_end(Args);
    return Ret;
}

START_TEST(wsprintfShort)
{
    char Buffer[64];
    WCHAR BufferW[64], FormatW[16], ResultW[16];
    const H_TEST *Test;
    ULONG i;
    int Ret;

    for (i = 0; i < _countof(g_Tests); i++)
    {
        Test = &g_Tests[i];
        MultiByteToWideChar(CP_ACP, 0, Test->Format, -1, FormatW, _countof(FormatW));
        MultiByteToWideChar(CP_ACP, 0, Test->Result, -1, ResultW, _countof(ResultW));

        Ret = wsprintfA(Buffer, Test->Format, Test->Value);
        ok(Ret == Test->Length && !strcmp(Buffer, Test->Result),
           "wsprintfA(%s, %d) = %d, %s\n", Test->Format, Test->Value, Ret, Buffer);
        Ret = CallVPrintfA(Buffer, Test->Format, Test->Value);
        ok(Ret == Test->Length && !strcmp(Buffer, Test->Result),
           "wvsprintfA(%s, %d) = %d, %s\n", Test->Format, Test->Value, Ret, Buffer);
        Ret = wsprintfW(BufferW, FormatW, Test->Value);
        ok(Ret == Test->Length && !wcscmp(BufferW, ResultW),
           "wsprintfW(%s, %d) = %d, %s\n", Test->Format, Test->Value, Ret, wine_dbgstr_w(BufferW));
        Ret = CallVPrintfW(BufferW, FormatW, Test->Value);
        ok(Ret == Test->Length && !wcscmp(BufferW, ResultW),
           "wvsprintfW(%s, %d) = %d, %s\n", Test->Format, Test->Value, Ret, wine_dbgstr_w(BufferW));
    }

    /* "h" means a narrow string in the A and in the W functions */
    Ret = wsprintfA(Buffer, "[%hs][%hS]", "abc", "de");
    ok(Ret == 9 && !strcmp(Buffer, "[abc][de]"), "Ret = %d, %s\n", Ret, Buffer);
    Ret = wsprintfW(BufferW, L"[%hs][%hS]", "abc", "de");
    ok(Ret == 9 && !wcscmp(BufferW, L"[abc][de]"), "Ret = %d, %s\n", Ret, wine_dbgstr_w(BufferW));
}

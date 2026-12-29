/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the arguments strcpy_s, wcscpy_s, strncpy_s, wcsncpy_s and _mbsnbcpy_s refuse
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * After the Microsoft documentation of the first four functions, and for _mbsnbcpy_s and _mbscpy_s after what
 * Windows does. A destination is never smaller than the size given.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <errno.h>
#include <string.h>

#ifndef _TRUNCATE
#define _TRUNCATE ((size_t)-1)
#endif
#ifndef STRUNCATE
#define STRUNCATE 80
#endif

typedef int (__cdecl *STRCPY_S)(char *, size_t, const char *);
typedef int (__cdecl *WCSCPY_S)(wchar_t *, size_t, const wchar_t *);
typedef int (__cdecl *STRNCPY_S)(char *, size_t, const char *, size_t);
typedef int (__cdecl *WCSNCPY_S)(wchar_t *, size_t, const wchar_t *, size_t);
typedef int (__cdecl *MBSNBCPY_S)(char *, size_t, const char *, size_t);
typedef int (__cdecl *MBSNBCPY_S_L)(char *, size_t, const char *, size_t, void *);
typedef void (__cdecl *HANDLER)(const wchar_t *, const wchar_t *, const wchar_t *, unsigned int, uintptr_t);
typedef HANDLER (__cdecl *SET_HANDLER)(HANDLER);

static int *(__cdecl *p_errno)(void);
static STRCPY_S p_strcpy_s;
static WCSCPY_S p_wcscpy_s;
static STRNCPY_S p_strncpy_s;
static WCSNCPY_S p_wcsncpy_s;
static MBSNBCPY_S p_mbsnbcpy_s;
static MBSNBCPY_S_L p_mbsnbcpy_s_l;
static STRCPY_S p_mbscpy_s;
static int g_Calls;
static BOOL g_HandlerSet;

static void __cdecl Handler(const wchar_t *Expression, const wchar_t *Function, const wchar_t *File,
                            unsigned int Line, uintptr_t Reserved)
{
    g_Calls++;
}

/*
 * The return value, errno, the first character of the destination and, where a handler can be set, the calls of
 * the invalid parameter handler. First is -1 when the destination has to be left as it was.
 */
#define CHECK(Call, Result, First) \
    do \
    { \
        int Got; \
        Dest[0] = 'x'; \
        WDest[0] = 'x'; \
        *p_errno() = 0; \
        g_Calls = 0; \
        Got = (Call); \
        ok(Got == (Result), "returned %d\n", Got); \
        if ((Result) == EINVAL || (Result) == ERANGE) \
        { \
            ok(*p_errno() == (Result), "errno %d\n", *p_errno()); \
            if (g_HandlerSet) \
                ok(g_Calls == 1, "%d handler calls\n", g_Calls); \
        } \
        else \
        { \
            ok(g_Calls == 0, "%d handler calls\n", g_Calls); \
        } \
        if ((First) == -1) \
            ok(Dest[0] == 'x' && WDest[0] == 'x', "destination changed\n"); \
        else \
            ok((Dest[0] == 'x' ? WDest[0] : (wchar_t)Dest[0]) == (First), "destination starts with %x, %x\n", \
               Dest[0], WDest[0]); \
    } while (0)

START_TEST(strcpy_s)
{
    HMODULE Module = GetModuleHandleA(TEST_DLL_NAME);
    SET_HANDLER p_set_handler;
    char Dest[8];
    wchar_t WDest[8];

    p_errno = (void *)GetProcAddress(Module, "_errno");
    p_strcpy_s = (STRCPY_S)GetProcAddress(Module, "strcpy_s");
    p_wcscpy_s = (WCSCPY_S)GetProcAddress(Module, "wcscpy_s");
    p_strncpy_s = (STRNCPY_S)GetProcAddress(Module, "strncpy_s");
    p_wcsncpy_s = (WCSNCPY_S)GetProcAddress(Module, "wcsncpy_s");
    if (!p_errno || !p_strcpy_s || !p_wcscpy_s || !p_strncpy_s || !p_wcsncpy_s)
    {
        skip("%s does not export these functions\n", TEST_DLL_NAME);
        return;
    }
    /* msvcrt.dll exports no way to set one, and its own handler returns */
    p_set_handler = (SET_HANDLER)GetProcAddress(Module, "_set_invalid_parameter_handler");
    if (p_set_handler)
    {
        p_set_handler(Handler);
        g_HandlerSet = TRUE;
    }

    CHECK(p_strcpy_s(Dest, 8, "abc"), 0, 'a');
    CHECK(p_strcpy_s(NULL, 8, "abc"), EINVAL, -1);
    CHECK(p_strcpy_s(Dest, 0, "abc"), EINVAL, -1);
    CHECK(p_strcpy_s(Dest, 8, NULL), EINVAL, 0);
    CHECK(p_strcpy_s(Dest, 4, "abcd"), ERANGE, 0);

    CHECK(p_wcscpy_s(WDest, 8, L"abc"), 0, 'a');
    CHECK(p_wcscpy_s(NULL, 8, L"abc"), EINVAL, -1);
    CHECK(p_wcscpy_s(WDest, 0, L"abc"), EINVAL, -1);
    CHECK(p_wcscpy_s(WDest, 8, NULL), EINVAL, 0);
    CHECK(p_wcscpy_s(WDest, 4, L"abcd"), ERANGE, 0);

    CHECK(p_strncpy_s(Dest, 8, "abc", 5), 0, 'a');
    CHECK(p_strncpy_s(Dest, 5, "abcdefg", _TRUNCATE), STRUNCATE, 'a');
    CHECK(p_strncpy_s(NULL, 0, NULL, 0), 0, -1);
    CHECK(p_strncpy_s(NULL, 8, "abc", 0), EINVAL, -1);
    CHECK(p_strncpy_s(Dest, 0, "abc", 0), EINVAL, -1);
    CHECK(p_strncpy_s(Dest, 8, NULL, 0), 0, 0);
    CHECK(p_strncpy_s(NULL, 8, "abc", 1), EINVAL, -1);
    CHECK(p_strncpy_s(Dest, 0, "abc", 1), EINVAL, -1);
    CHECK(p_strncpy_s(Dest, 6, NULL, 5), EINVAL, 0);
    CHECK(p_strncpy_s(Dest, 5, "abcdefg", 5), ERANGE, 0);

    CHECK(p_wcsncpy_s(WDest, 8, L"abc", 5), 0, 'a');
    CHECK(p_wcsncpy_s(WDest, 5, L"abcdefg", _TRUNCATE), STRUNCATE, 'a');
    CHECK(p_wcsncpy_s(NULL, 0, NULL, 0), 0, -1);
    CHECK(p_wcsncpy_s(NULL, 8, L"abc", 0), EINVAL, -1);
    CHECK(p_wcsncpy_s(WDest, 0, L"abc", 0), EINVAL, -1);
    CHECK(p_wcsncpy_s(WDest, 8, NULL, 0), 0, 0);
    CHECK(p_wcsncpy_s(NULL, 8, L"abc", 1), EINVAL, -1);
    CHECK(p_wcsncpy_s(WDest, 0, L"abc", 1), EINVAL, -1);
    CHECK(p_wcsncpy_s(WDest, 6, NULL, 5), EINVAL, 0);
    CHECK(p_wcsncpy_s(WDest, 5, L"abcdefg", 5), ERANGE, 0);

    p_mbsnbcpy_s = (MBSNBCPY_S)GetProcAddress(Module, "_mbsnbcpy_s");
    p_mbsnbcpy_s_l = (MBSNBCPY_S_L)GetProcAddress(Module, "_mbsnbcpy_s_l");
    p_mbscpy_s = (STRCPY_S)GetProcAddress(Module, "_mbscpy_s");
    if (!p_mbsnbcpy_s || !p_mbsnbcpy_s_l || !p_mbscpy_s)
    {
        skip("%s does not export the multibyte functions\n", TEST_DLL_NAME);
    }
    else
    {
        CHECK(p_mbsnbcpy_s(Dest, 8, "abc", 100), 0, 'a');
        CHECK(p_mbsnbcpy_s(Dest, 4, "abcdefg", 3), 0, 'a');
        CHECK(p_mbsnbcpy_s(NULL, 8, "abc", 3), EINVAL, -1);
        CHECK(p_mbsnbcpy_s(NULL, 8, "abc", 0), EINVAL, -1);
        CHECK(p_mbsnbcpy_s(NULL, 0, "abc", 0), 0, -1);
        CHECK(p_mbsnbcpy_s(NULL, 0, NULL, 0), 0, -1);
        CHECK(p_mbsnbcpy_s(Dest, 0, "abc", 3), EINVAL, -1);
        CHECK(p_mbsnbcpy_s(Dest, 0, "abc", 0), EINVAL, -1);
        CHECK(p_mbsnbcpy_s(Dest, 8, NULL, 3), EINVAL, 0);
        CHECK(p_mbsnbcpy_s(Dest, 8, NULL, 0), 0, 0);
        CHECK(p_mbsnbcpy_s(Dest, 8, "abc", 0), 0, 0);
        CHECK(p_mbsnbcpy_s(Dest, 3, "abc", 3), ERANGE, 0);
        CHECK(p_mbsnbcpy_s(Dest, 4, "abcdefg", 7), ERANGE, 0);
        CHECK(p_mbsnbcpy_s(Dest, 4, "abcdefg", 4), ERANGE, 0);
        CHECK(p_mbsnbcpy_s(Dest, 4, "abcdefg", _TRUNCATE), STRUNCATE, 'a');
        ok(!strcmp(Dest, "abc"), "got '%s'\n", Dest);

        CHECK(p_mbsnbcpy_s_l(Dest, 8, "abc", 0, NULL), 0, 0);
        CHECK(p_mbsnbcpy_s_l(NULL, 0, NULL, 0, NULL), 0, -1);
        CHECK(p_mbsnbcpy_s_l(Dest, 4, "abcdefg", _TRUNCATE, NULL), STRUNCATE, 'a');

        /* The copy without a count never cuts the string off */
        CHECK(p_mbscpy_s(Dest, 8, "abc"), 0, 'a');
        CHECK(p_mbscpy_s(NULL, 8, "abc"), EINVAL, -1);
        CHECK(p_mbscpy_s(Dest, 0, "abc"), EINVAL, -1);
        CHECK(p_mbscpy_s(Dest, 8, NULL), EINVAL, 0);
        CHECK(p_mbscpy_s(Dest, 4, "abcdefg"), ERANGE, 0);
    }

    if (p_set_handler)
        p_set_handler(NULL);
}

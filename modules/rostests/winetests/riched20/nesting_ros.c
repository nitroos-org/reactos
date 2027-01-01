/*
 * PROJECT:     ReactOS RichEdit tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the tables inside tables that a rich edit control reads from rtf
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdarg.h>
#include <stdio.h>
#include <windows.h>
#include <richedit.h>
#include <wine/test.h>

/* the error of the reader for a table that is nested too deep */
#define STREAM_TOO_DEEP ((DWORD)-14)

struct source
{
    const char *text;
    LONG size;
};

static DWORD CALLBACK read_source(DWORD_PTR cookie, BYTE *buffer, LONG size, LONG *read)
{
    struct source *source = (struct source *)cookie;

    *read = min(size, source->size);
    memcpy(buffer, source->text, *read);
    source->text += *read;
    source->size -= *read;
    return 0;
}

static void check_rtf(const WCHAR *class, const char *name, const char *rtf, BOOL refused, BOOL has_b)
{
    struct source source = { rtf, (LONG)strlen(rtf) };
    EDITSTREAM stream = { (DWORD_PTR)&source, 0, read_source };
    WCHAR text[512];
    DWORD start;
    HWND hwnd;

    hwnd = CreateWindowExW(0, class, L"", WS_POPUP | ES_MULTILINE, 0, 0, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "%ls: no window, error %lu\n", class, GetLastError());
    if (!hwnd)
        return;

    start = GetTickCount();
    SendMessageW(hwnd, EM_STREAMIN, SF_RTF, (LPARAM)&stream);
    ok(GetTickCount() - start < 5000, "%ls, %s: %lu ms\n", class, name, GetTickCount() - start);
    ok(stream.dwError == (refused ? STREAM_TOO_DEEP : 0), "%ls, %s: error %ld\n", class, name, stream.dwError);
    GetWindowTextW(hwnd, text, ARRAY_SIZE(text));
    if (refused)
        ok(!text[0], "%ls, %s: text %s\n", class, name, wine_dbgstr_w(text));
    else
    {
        ok(text[0] == 'a', "%ls, %s: text %s\n", class, name, wine_dbgstr_w(text));
        ok(!!wcschr(text, 'b') == has_b, "%ls, %s: text %s\n", class, name, wine_dbgstr_w(text));
    }

    /* the control still works */
    SendMessageW(hwnd, WM_SETTEXT, 0, (LPARAM)L"after");
    GetWindowTextW(hwnd, text, ARRAY_SIZE(text));
    ok(!wcscmp(text, L"after"), "%ls, %s: text after is %s\n", class, name, wine_dbgstr_w(text));
    DestroyWindow(hwnd);
}

/* every level is opened and closed */
static void test_complete(const WCHAR *class, int levels, BOOL refused)
{
    char rtf[8192], name[32], *p = rtf;
    int i;

    p += sprintf(p, "{\\rtf1\\ansi a\\par\\pard\\intbl");
    for (i = levels; i > 1; i--)
        p += sprintf(p, "\\itap%d b\\nestcell{\\*\\nesttableprops\\trowd\\cellx1000\\nestrow}\\pard\\intbl", i);
    sprintf(p, "\\itap1 d\\cell\\trowd\\cellx2000\\row\\pard c}");
    sprintf(name, "%d levels", levels);
    check_rtf(class, name, rtf, refused, levels > 1);
}

/* one cell on a level whose parents are not in the text */
static void test_cell(const WCHAR *class, const char *level, BOOL refused)
{
    char rtf[256], name[32];

    sprintf(rtf, "{\\rtf1\\ansi a\\par\\pard\\intbl\\itap%s b\\nestcell{\\*\\nesttableprops\\trowd\\cellx1000\\nestrow}"
                 "\\pard\\intbl\\itap1 d\\cell\\trowd\\cellx2000\\row\\pard c}", level);
    sprintf(name, "cell on level %s", level);
    check_rtf(class, name, rtf, refused, FALSE);
}

/* a paragraph on that level without a cell */
static void test_paragraph(const WCHAR *class, const char *level)
{
    char rtf[256], name[32];

    sprintf(rtf, "{\\rtf1\\ansi a\\par\\pard\\intbl\\itap%s b\\par\\pard c}", level);
    sprintf(name, "paragraph on level %s", level);
    check_rtf(class, name, rtf, FALSE, FALSE);
}

START_TEST(nesting_ros)
{
    HMODULE riched20 = LoadLibraryW(L"riched20.dll"), msftedit = LoadLibraryW(L"msftedit.dll");

    ok(riched20 != NULL, "no riched20.dll, error %lu\n", GetLastError());
    ok(msftedit != NULL, "no msftedit.dll, error %lu\n", GetLastError());

    test_complete(MSFTEDIT_CLASS, 1, FALSE);
    test_complete(MSFTEDIT_CLASS, 2, FALSE);
    test_complete(MSFTEDIT_CLASS, 15, FALSE);
    test_complete(MSFTEDIT_CLASS, 16, TRUE);
    test_complete(MSFTEDIT_CLASS, 20, TRUE);
    test_cell(MSFTEDIT_CLASS, "15", FALSE);
    test_cell(MSFTEDIT_CLASS, "16", TRUE);
    test_paragraph(MSFTEDIT_CLASS, "15");
    test_paragraph(MSFTEDIT_CLASS, "16");

    /* this control reads the text of all levels */
    test_complete(RICHEDIT_CLASS20W, 2, FALSE);
    test_complete(RICHEDIT_CLASS20W, 15, FALSE);
    test_complete(RICHEDIT_CLASS20W, 16, FALSE);
    test_complete(RICHEDIT_CLASS20W, 20, FALSE);

    /* larger numbers are like the first level that is too deep; only on the control of this system */
    if (is_reactos())
    {
        test_cell(MSFTEDIT_CLASS, "1000000000", TRUE);
        test_cell(MSFTEDIT_CLASS, "-1", TRUE);
        test_paragraph(MSFTEDIT_CLASS, "1000000000");
        test_paragraph(RICHEDIT_CLASS20W, "1000000000");
    }
}

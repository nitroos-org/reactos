/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The LOGFONT of WM_IME_CONTROL IMC_SETCOMPOSITIONFONT and IMC_GETCOMPOSITIONFONT between an ANSI
 *              sender and a wide window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <imm.h>

#ifndef IMC_GETCOMPOSITIONFONT
#define IMC_GETCOMPOSITIONFONT 0x0009
#define IMC_SETCOMPOSITIONFONT 0x000a
#endif

static const struct
{
    const char *face;
    const WCHAR *faceW;
    LONG height;
} g_fonts[] =
{
    { "Arial", L"Arial", -12 },
    { "A face name of thirty one chars", L"A face name of thirty one chars", 0x12345 },
};

static LOGFONTW g_seen, g_answer;
static BOOL g_fill;

static LRESULT CALLBACK WideProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_IME_CONTROL && wParam == IMC_SETCOMPOSITIONFONT)
    {
        g_seen = *(const LOGFONTW *)lParam;
        return 11;
    }
    if (msg == WM_IME_CONTROL && wParam == IMC_GETCOMPOSITIONFONT)
    {
        if (g_fill)
            *(LOGFONTW *)lParam = g_answer;
        return 12;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT Send(HWND hwnd, BOOL timeout, WPARAM command, LOGFONTA *font)
{
    DWORD_PTR result = 0;

    if (!timeout)
        return SendMessageA(hwnd, WM_IME_CONTROL, command, (LPARAM)font);

    if (!SendMessageTimeoutA(hwnd, WM_IME_CONTROL, command, (LPARAM)font, SMTO_NORMAL, 10000, &result))
        return -1;
    return result;
}

static void TestFont(HWND hwnd, BOOL timeout, const char *what, UINT i)
{
    LOGFONTA font, untouched;
    LRESULT ret;

    memset(&font, 0, sizeof(font));
    font.lfHeight = g_fonts[i].height;
    font.lfWeight = FW_BOLD;
    font.lfItalic = TRUE;
    font.lfCharSet = ANSI_CHARSET;
    font.lfPitchAndFamily = FF_SWISS;
    strcpy(font.lfFaceName, g_fonts[i].face);

    memset(&g_seen, 0xCC, sizeof(g_seen));
    ret = Send(hwnd, timeout, IMC_SETCOMPOSITIONFONT, &font);
    ok(ret == 11, "%s %u: set returned %ld\n", what, i, (long)ret);
    ok(g_seen.lfHeight == g_fonts[i].height && g_seen.lfWeight == FW_BOLD && g_seen.lfItalic == TRUE &&
       g_seen.lfCharSet == ANSI_CHARSET && g_seen.lfPitchAndFamily == FF_SWISS,
       "%s %u: the window got height %ld weight %ld italic %u charset %u pitch %u\n", what, i, g_seen.lfHeight,
       g_seen.lfWeight, g_seen.lfItalic, g_seen.lfCharSet, g_seen.lfPitchAndFamily);
    ok(!wcsncmp(g_seen.lfFaceName, g_fonts[i].faceW, LF_FACESIZE), "%s %u: the window got face %s\n", what, i,
       wine_dbgstr_wn(g_seen.lfFaceName, LF_FACESIZE));

    memset(&g_answer, 0, sizeof(g_answer));
    g_answer.lfHeight = g_fonts[i].height;
    g_answer.lfWidth = 7;
    g_answer.lfWeight = FW_LIGHT;
    g_answer.lfUnderline = TRUE;
    wcscpy(g_answer.lfFaceName, g_fonts[i].faceW);
    g_fill = TRUE;
    memset(&font, 0xCC, sizeof(font));
    ret = Send(hwnd, timeout, IMC_GETCOMPOSITIONFONT, &font);
    ok(ret == 12, "%s %u: get returned %ld\n", what, i, (long)ret);
    ok(font.lfHeight == g_fonts[i].height && font.lfWidth == 7 && font.lfWeight == FW_LIGHT && font.lfUnderline == TRUE,
       "%s %u: the sender got height %ld width %ld weight %ld underline %u\n", what, i, font.lfHeight, font.lfWidth,
       font.lfWeight, font.lfUnderline);
    ok(!strncmp(font.lfFaceName, g_fonts[i].face, LF_FACESIZE), "%s %u: the sender got face %s\n", what, i,
       wine_dbgstr_an(font.lfFaceName, LF_FACESIZE));

    /* a window that writes nothing leaves the sender's record alone */
    g_fill = FALSE;
    memset(&font, 0x41, sizeof(font));
    untouched = font;
    ret = Send(hwnd, timeout, IMC_GETCOMPOSITIONFONT, &font);
    ok(ret == 12, "%s %u: get returned %ld\n", what, i, (long)ret);
    ok(!memcmp(&font, &untouched, sizeof(font)), "%s %u: the record changed\n", what, i);
}

static void TestAll(HWND hwnd, const char *what)
{
    UINT i;

    for (i = 0; i < ARRAYSIZE(g_fonts); i++)
    {
        TestFont(hwnd, FALSE, what, i);
        TestFont(hwnd, TRUE, what, i);
    }
}

static DWORD WINAPI SenderThread(void *param)
{
    TestAll((HWND)param, "other thread");
    return 0;
}

START_TEST(ImeCompositionFont)
{
    WNDCLASSW wc = { 0 };
    HANDLE thread;
    HWND hwnd;
    DWORD tid;
    MSG msg;

    wc.lpfnWndProc = WideProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ImeCompositionFont";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, NULL, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance,
                           NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    TestAll(hwnd, "same thread");

    thread = CreateThread(NULL, 0, SenderThread, hwnd, 0, &tid);
    ok(thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (thread)
    {
        while (MsgWaitForMultipleObjects(1, &thread, FALSE, 30000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
        }
        CloseHandle(thread);
    }

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

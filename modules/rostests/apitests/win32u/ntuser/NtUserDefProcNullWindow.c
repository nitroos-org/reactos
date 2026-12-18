/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The default window procedure of win32k (NtUserMessageCall, FNID_DEFWINDOWPROC) for a NULL window, a
 *              window that is gone, and a NULL buffer parameter: result 0, as DefWindowProcW of a NULL window and a
 *              window procedure of win32k give on Windows 10
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

typedef struct
{
    UINT Msg;
    WPARAM wParam;
    const char *Name;
} NW_CASE;

static WCHAR g_Buffer[16];
static WINDOWPOS g_Pos;

static LPARAM CaseParam(UINT Msg)
{
    switch (Msg)
    {
    case WM_GETTEXT:
        return (LPARAM)g_Buffer;
    case WM_SETTEXT:
        return (LPARAM)L"text";
    case WM_WINDOWPOSCHANGING:
    case WM_WINDOWPOSCHANGED:
        return (LPARAM)&g_Pos;
    default:
        return 0;
    }
}

static const NW_CASE g_Cases[] =
{
    { WM_GETTEXT, sizeof(g_Buffer) / sizeof(g_Buffer[0]), "WM_GETTEXT" },
    { WM_GETTEXTLENGTH, 0, "WM_GETTEXTLENGTH" },
    { WM_SETTEXT, 0, "WM_SETTEXT" },
    { WM_WINDOWPOSCHANGING, 0, "WM_WINDOWPOSCHANGING" },
    { WM_WINDOWPOSCHANGED, 0, "WM_WINDOWPOSCHANGED" },
    { WM_NCCALCSIZE, 0, "WM_NCCALCSIZE" },
    { WM_DEVICECHANGE, 0, "WM_DEVICECHANGE" },
    { WM_NCHITTEST, 0, "WM_NCHITTEST" },
    { WM_MOUSEACTIVATE, 0, "WM_MOUSEACTIVATE" },
    { WM_GETHOTKEY, 0, "WM_GETHOTKEY" },
    { WM_GETICON, 0, "WM_GETICON" },
    { WM_CLOSE, 0, "WM_CLOSE" },
};

static void CheckNoWindow(HWND Window, const char *How)
{
    SIZE_T i;

    for (i = 0; i < ARRAYSIZE(g_Cases); i++)
    {
        LRESULT Result = 0xbad;
        BOOL Ret;
        DWORD Error;

        wcscpy(g_Buffer, L"untouched");
        SetLastError(0xbeef);
        Ret = NtUserMessageCall(Window, g_Cases[i].Msg, g_Cases[i].wParam, CaseParam(g_Cases[i].Msg),
                                (ULONG_PTR)&Result, FNID_DEFWINDOWPROC, FALSE);
        Error = GetLastError();
        ok(Ret == FALSE, "%s %s: NtUserMessageCall gave %d\n", How, g_Cases[i].Name, Ret);
        ok(Result == 0, "%s %s: result %Id\n", How, g_Cases[i].Name, Result);
        ok(Error == ERROR_INVALID_WINDOW_HANDLE, "%s %s: last error %lu\n", How, g_Cases[i].Name, Error);
        ok(!wcscmp(g_Buffer, L"untouched"), "%s %s: the buffer is '%ls'\n", How, g_Cases[i].Name, g_Buffer);
    }
}

/* A window whose procedure is the default one: the buffer messages without a buffer */
static void CheckNullBuffer(HWND Window)
{
    static const NW_CASE Cases[] =
    {
        { WM_GETTEXT, 10, "WM_GETTEXT" },
        { WM_WINDOWPOSCHANGING, 0, "WM_WINDOWPOSCHANGING" },
        { WM_WINDOWPOSCHANGED, 0, "WM_WINDOWPOSCHANGED" },
        { WM_NCCALCSIZE, 0, "WM_NCCALCSIZE/0" },
        { WM_NCCALCSIZE, 1, "WM_NCCALCSIZE/1" },
    };
    WCHAR Text[16];
    SIZE_T i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        LRESULT Result = 0xbad;
        BOOL Ret;

        Ret = NtUserMessageCall(Window, Cases[i].Msg, Cases[i].wParam, 0, (ULONG_PTR)&Result, FNID_DEFWINDOWPROC,
                                FALSE);
        ok(Ret != FALSE, "NULL buffer %s: NtUserMessageCall gave %d\n", Cases[i].Name, Ret);
        ok(Result == 0, "NULL buffer %s: result %Id\n", Cases[i].Name, Result);
    }
    Text[0] = 0;
    InternalGetWindowText(Window, Text, ARRAYSIZE(Text));
    ok(!wcscmp(Text, L"before"), "the window text is '%ls'\n", Text);
}

START_TEST(NtUserDefProcNullWindow)
{
    HWND Window;
    LRESULT Result = 0xbad;
    BOOL Ret;

    CheckNoWindow(NULL, "NULL window");

    Window = CreateWindowExW(0, L"BUTTON", L"before", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!Window)
        return;

    /* the default procedure of a window that is there */
    Ret = NtUserMessageCall(Window, WM_GETTEXTLENGTH, 0, 0, (ULONG_PTR)&Result, FNID_DEFWINDOWPROC, FALSE);
    ok(Ret != FALSE && Result == 6, "WM_GETTEXTLENGTH: NtUserMessageCall gave %d, result %Id\n", Ret, Result);
    CheckNullBuffer(Window);

    DestroyWindow(Window);
    CheckNoWindow(Window, "window that is gone");
}

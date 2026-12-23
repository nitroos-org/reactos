/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Rows for CreateWindowEx: the length of window and class names, the position that comes from
 *              the startup information of the process, for the first window and the ones after it
 */

#include "umrows.h"

/* Names around 64K characters. Windows 10: up to 65535 characters the window is made with all of the name; from 65536
   on no window is made and the last error is left alone; a class that does not exist is reported at every length */
static void
row_window_name_long(void)
{
    static const UINT lengths[] = { 10, 65535, 65536, 70000 };
    UINT i;

    for (i = 0; i < ARRAYSIZE(lengths); i++)
    {
        const UINT len = lengths[i];
        WCHAR *name = HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
        HWND hwnd;
        DWORD error;
        UINT k, got;

        ok(name != NULL, "alloc\n");
        if (!name)
            return;
        for (k = 0; k < len; k++)
            name[k] = L'n';
        name[len] = 0;

        SetLastError(0xdeadbeef);
        hwnd = CreateWindowExW(0, L"STATIC", name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
        error = GetLastError();
        got = hwnd ? GetWindowTextLengthW(hwnd) : 0;
        if (len <= 65535)
        {
            ok(hwnd != NULL, "len %u: no window, error %lu\n", len, error);
            ok(got == len, "len %u: text length %u\n", len, got);
        }
        else
        {
            /* The length is kept in 16 bits of bytes: a window with a wrapped name is made */
            todo_ros ok(hwnd == NULL, "len %u: a window, text length %u\n", len, got);
            if (!hwnd)
                ok(error == 0xdeadbeef, "len %u: error %lu\n", len, error);
        }
        if (hwnd)
            DestroyWindow(hwnd);

        SetLastError(0xdeadbeef);
        hwnd = CreateWindowExW(0, L"NoSuchCls", name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
        error = GetLastError();
        ok(hwnd == NULL, "len %u: window with a class that does not exist\n", len);
        ok(error == ERROR_CANNOT_FIND_WND_CLASS, "len %u: error %lu\n", len, error);
        if (hwnd)
            DestroyWindow(hwnd);
        HeapFree(GetProcessHeap(), 0, name);
    }
}

/* A class name of 65535 bytes at most is kept */
static void
row_class_name_long(void)
{
    const UINT len = 40000;
    WCHAR *name = HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
    HWND hwnd;

    ok(name != NULL, "alloc\n");
    if (!name)
        return;
    { UINT k; for (k = 0; k < len; k++) name[k] = L'c'; }
    name[len] = 0;
    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExW(0, name, L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd == NULL, "window with a class that does not exist\n");
    if (hwnd)
        DestroyWindow(hwnd);
    HeapFree(GetProcessHeap(), 0, name);
}

#define START_X 37
#define START_Y 41
#define START_CX 301
#define START_CY 203

/* The first window created with the default values takes the position and the size of the startup information. Where
   the ones after it go is only printed: Windows 10 gives the second one a place of the cascade and the default size */
static void
row_default_position_child(void)
{
    STARTUPINFOW si;
    HWND first, second;
    RECT rc;

    GetStartupInfoW(&si);
    if (!(si.dwFlags & STARTF_USEPOSITION))
        return; /* run on its own, not from default_position */

    first = CreateWindowExW(0, L"STATIC", L"x", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                            CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(first != NULL, "CreateWindowEx failed %lu\n", GetLastError());
    if (!first)
        return;
    GetWindowRect(first, &rc);
    ok(rc.left == START_X && rc.top == START_Y, "first at %ld,%ld\n", rc.left, rc.top);
    ok(rc.right - rc.left == START_CX && rc.bottom - rc.top == START_CY, "first size %ldx%ld\n",
       rc.right - rc.left, rc.bottom - rc.top);
    ShowWindow(first, SW_SHOWNORMAL);

    second = CreateWindowExW(0, L"STATIC", L"y", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(second != NULL, "CreateWindowEx failed %lu\n", GetLastError());
    if (second)
    {
        GetWindowRect(second, &rc);
        trace("second at %ld,%ld size %ldx%ld\n", rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
        DestroyWindow(second);
    }
    DestroyWindow(first);
}

/* The process is made with a startup position, size and show command: the child row checks the first window it creates */
static void
row_default_position(void)
{
    char **argv, cmd[MAX_PATH * 2];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD wait, code = 0xdead;

    winetest_get_mainargs(&argv);
    memset(&pi, 0, sizeof(pi));
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USEPOSITION | STARTF_USESIZE | STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_SHOWNORMAL;
    si.dwX = START_X;
    si.dwY = START_Y;
    si.dwXSize = START_CX;
    si.dwYSize = START_CY;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    sprintf(cmd, "\"%s\" NtUserUmWindow default_position_child", argv[0]);
    ok(CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi), "CreateProcess %lu\n", GetLastError());
    if (!pi.hProcess)
        return;
    wait = WaitForSingleObject(pi.hProcess, 20000);
    if (wait == WAIT_TIMEOUT)
        TerminateProcess(pi.hProcess, 0xdead);
    GetExitCodeProcess(pi.hProcess, &code);
    ok(wait == WAIT_OBJECT_0, "the child did not end\n");
    ok(code == 0, "the child exit code %#lx\n", code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static const UM_ROW rows[] =
{
    { "window_name_long", row_window_name_long },
    { "class_name_long", row_class_name_long },
    { "default_position", row_default_position },
    { "default_position_child", row_default_position_child },
};

START_TEST(NtUserUmWindow)
{
    um_run_rows("NtUserUmWindow", rows, ARRAYSIZE(rows));
}

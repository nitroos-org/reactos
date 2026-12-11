/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         A system-wide hook (WH_GETMESSAGE, WH_CALLWNDPROC, WH_CBT) is called in the other processes
 *                  of the desktop: its DLL is loaded there and the procedure runs, when the process that set the hook
 *                  is of the same or a higher integrity level than the process it would be loaded into. When it is
 *                  of a lower one the hook is set (no error) and never called there.
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winnt.h>

#define CHILD_CLASS L"GhCrossChild"

static const struct { int id; const char *name; const char *proc; } g_hooks[] =
{
    { WH_GETMESSAGE,  "WH_GETMESSAGE",  "GhGetMsgProc" },
    { WH_CALLWNDPROC, "WH_CALLWNDPROC", "GhCwpProc" },
    { WH_CBT,         "WH_CBT",         "GhCbtProc" },
    { 15,             "WinEvent",       "GhWinEventProc" },   /* SetWinEventHook, WINEVENT_INCONTEXT */
};

static void widen(const char *src, WCHAR *dst, int max)
{
    int i;

    for (i = 0; i < max - 1 && src[i]; i++)
        dst[i] = (WCHAR)(unsigned char)src[i];
    dst[i] = 0;
}

/* The target program tells which of the procedures of the DLL were called in it: the mask of the DLL after the title,
   behind a bar (a program of Low integrity could not write a log file). The DLL is let go of in the program when the
   hooks are gone, so the ids are kept here. */
static WCHAR g_childTitle[80];
static DWORD g_childSeen;   /* what was reported once stays: the DLL is released when the hooks are gone */

static void ReportSeen(HWND hwnd)
{
    HMODULE mod = GetModuleHandleW(L"user32_ghook.dll");
    DWORD (WINAPI *mask)(VOID) = mod ? (DWORD (WINAPI *)(VOID))GetProcAddress(mod, "GhSeenMask") : NULL;
    WCHAR text[120];

    if (mask)
        g_childSeen |= mask();
    wsprintfW(text, L"%s|%lx", g_childTitle, g_childSeen);
    SetWindowTextW(hwnd, text);
}

static LRESULT CALLBACK ChildProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_TIMER)
    {
        ReportSeen(hwnd);
        /* a window (WH_CBT) and a message to a window procedure (WH_CALLWNDPROC); WM_TIMER itself comes
           through GetMessage (WH_GETMESSAGE) */
        HWND w = CreateWindowExW(0, L"STATIC", L"gh", WS_POPUP, 0, 0, 5, 5, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (w)
            DestroyWindow(w);
        SendMessageW(hwnd, WM_NULL, 0, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* the program that gets hooked: it makes the hooked events by itself, 50 ms apart */
static void ChildProcess(const char *title)
{
    WNDCLASSW wc = { 0 };
    WCHAR wTitle[80];
    HWND hwnd;
    MSG msg;
    DWORD Start = GetTickCount();

    wc.lpfnWndProc = ChildProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHILD_CLASS;
    RegisterClassW(&wc);
    widen(title, wTitle, ARRAYSIZE(wTitle));
    lstrcpyW(g_childTitle, wTitle);
    hwnd = CreateWindowExW(0, CHILD_CLASS, wTitle, WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd)
        return;
    SetTimer(hwnd, 1, 50, NULL);
    while (GetTickCount() - Start < 60000 && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
}

static void Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
}

/* sets the hooks for ms milliseconds; the number of the ones that could not be set */
static int HookFor(DWORD ms)
{
    HMODULE mod = LoadLibraryW(L"user32_ghook.dll");
    HANDLE hook[4];
    int i, failed = 0;

    memset(hook, 0, sizeof(hook));

    if (!mod)
        return 100;
    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        FARPROC proc = GetProcAddress(mod, g_hooks[i].proc);

        if (!proc)
            hook[i] = NULL;
        else if (g_hooks[i].id == 15)
            hook[i] = (HANDLE)SetWinEventHook(EVENT_MIN, EVENT_MAX, mod, (WINEVENTPROC)proc, 0, 0, WINEVENT_INCONTEXT);
        else
            hook[i] = (HANDLE)SetWindowsHookExW(g_hooks[i].id, (HOOKPROC)proc, mod, 0);
        if (!hook[i])
            failed++;
    }
    Pump(ms);
    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        if (!hook[i])
            continue;
        if (g_hooks[i].id == 15)
            UnhookWinEvent((HWINEVENTHOOK)hook[i]);
        else
            UnhookWindowsHookEx((HHOOK)hook[i]);
    }
    return failed;
}

/* The window of the target program: the class and a title that starts with the one it was given */
static HWND FindChild(const WCHAR *title)
{
    HWND w = NULL;
    int n = lstrlenW(title);

    while ((w = FindWindowExW(NULL, w, CHILD_CLASS, NULL)) != NULL)
    {
        WCHAR text[120];

        if (GetWindowTextW(w, text, ARRAYSIZE(text)) >= n && !memcmp(text, title, n * sizeof(WCHAR)) &&
            (text[n] == 0 || text[n] == L'|'))
            return w;
    }
    return NULL;
}

/* TRUE when the target program was called with the procedure HookId of the DLL (its window text, see ReportSeen) */
static BOOL Seen(HWND child, int HookId)
{
    WCHAR text[120], *bar;

    Sleep(300);
    if (!GetWindowTextW(child, text, ARRAYSIZE(text)) || !(bar = wcschr(text, L'|')))
        return FALSE;
    return (wcstoul(bar + 1, NULL, 16) >> HookId) & 1;
}

/* a primary token of this process lowered to Low integrity */
static HANDLE LowToken(void)
{
    HANDLE tok, dup = NULL;
    SID_IDENTIFIER_AUTHORITY auth = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID sid = NULL;
    TOKEN_MANDATORY_LABEL tml;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &tok))
        return NULL;
    if (!DuplicateTokenEx(tok, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &dup))
        dup = NULL;
    CloseHandle(tok);
    if (!dup)
        return NULL;
    if (!AllocateAndInitializeSid(&auth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid))
    {
        CloseHandle(dup);
        return NULL;
    }
    tml.Label.Sid = sid;
    tml.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(dup, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(sid)))
    {
        FreeSid(sid);
        CloseHandle(dup);
        return NULL;
    }
    FreeSid(sid);
    return dup;
}

static BOOL StartChild(const char *title, PROCESS_INFORMATION *pi, HWND *child, HANDLE tok)
{
    CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 100];
    STARTUPINFOA si = { sizeof(si) };
    WCHAR wTitle[80];
    DWORD Start;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" GlobalHookCrossProcess child %s", Path, title);
    widen(title, wTitle, ARRAYSIZE(wTitle));
    *child = NULL;
    if (tok)
    {
        if (!CreateProcessAsUserA(tok, NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi))
            return FALSE;
    }
    else if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi))
        return FALSE;
    Start = GetTickCount();
    while (!*child && GetTickCount() - Start < 15000)
    {
        *child = FindChild(wTitle);
        if (!*child)
            Sleep(20);
    }
    return *child != NULL;
}

static void StopChild(PROCESS_INFORMATION *pi)
{
    TerminateProcess(pi->hProcess, 0);
    WaitForSingleObject(pi->hProcess, 10000);
    CloseHandle(pi->hThread);
    CloseHandle(pi->hProcess);
}

#define CELL_SAME       0   /* the hooks are set by this program, the target runs at its level */
#define CELL_LOW_SETS   1   /* the hooks are set by a program of Low integrity, the target runs at this level */
#define CELL_LOW_TARGET 2   /* the hooks are set by this program, the target runs at Low integrity */

static void run_cell(int cell)
{
    PROCESS_INFORMATION child, inst;
    char Title[64];
    HWND hwnd;
    int i;
    HANDLE tok = NULL;

    if (!GetModuleHandleW(L"user32_ghook.dll") && !LoadLibraryW(L"user32_ghook.dll"))
    {
        skip("user32_ghook.dll is not available (%lu)\n", GetLastError());
        return;
    }
    if (cell != CELL_SAME && !(tok = LowToken()))
    {
        skip("no token of Low integrity (%lu)\n", GetLastError());
        return;
    }
    sprintf(Title, "GhCrossChild_%lu_%d", GetCurrentProcessId(), cell);
    if (!StartChild(Title, &child, &hwnd, cell == CELL_LOW_TARGET ? tok : NULL))
    {
        skip("cannot start the target program (%lu)\n", GetLastError());
        if (tok)
            CloseHandle(tok);
        return;
    }

    if (cell == CELL_LOW_SETS)
    {
        CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 50];
        STARTUPINFOA si = { sizeof(si) };
        DWORD code = 0xdeadbeef;

        GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
        sprintf(CmdLine, "\"%s\" GlobalHookCrossProcess installer", Path);
        if (!CreateProcessAsUserA(tok, NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &inst))
        {
            skip("cannot start a program of Low integrity (%lu)\n", GetLastError());
            CloseHandle(tok);
            StopChild(&child);
            return;
        }
        ok(WaitForSingleObject(inst.hProcess, 30000) == WAIT_OBJECT_0, "the installer does not end\n");
        GetExitCodeProcess(inst.hProcess, &code);
        ok(code == 0, "the installer (Low integrity) could not set the hooks: %lu\n", code);
        CloseHandle(inst.hThread);
        CloseHandle(inst.hProcess);
    }
    else
    {
        ok(HookFor(2000) == 0, "the hooks could not be set\n");
    }
    if (tok)
        CloseHandle(tok);

    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        BOOL got = Seen(hwnd, g_hooks[i].id);

        if (cell == CELL_LOW_SETS)
            ok(!got, "%s of a program of Low integrity was called in a program of higher integrity\n", g_hooks[i].name);
        else
            ok(got, "%s of this program was not called in the other program%s\n", g_hooks[i].name,
               cell == CELL_LOW_TARGET ? " (of Low integrity)" : "");
    }
    StopChild(&child);
}

START_TEST(GlobalHookCrossProcess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "installer"))
    {
        ExitProcess(HookFor(4000));
    }

    run_cell(CELL_SAME);
    run_cell(CELL_LOW_SETS);
    run_cell(CELL_LOW_TARGET);
}

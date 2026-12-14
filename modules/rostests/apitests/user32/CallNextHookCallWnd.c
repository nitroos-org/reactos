/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CallNextHookEx from WH_CALLWNDPROC and WH_CALLWNDPROCRET hooks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define TEST_MSG (WM_USER + 7)
#define TEST_WPARAM 0x1234
#define TEST_LPARAM 0x3579ace

/*
 * A thread hook of each kind calls CallNextHookEx on the first message it sees (a message sent by its own thread). The
 * hook that is the last of its chain gets 0 back and leaves the last error as it was (measured on Windows 10, 32 and 64
 * bit). With two hooks of a kind the second one is called through the first and sees the same message.
 */
typedef struct
{
    int calls;
    LRESULT result;
    DWORD error;
    HWND hwnd;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    LRESULT lResult;
} SEEN;

static SEEN g_seen[2][2];   /* [kind: 0 CALLWNDPROC, 1 RET][hook: 0 first called, 1 the one after it] */
static HHOOK g_hook[2][2];
static int g_chain;         /* the number of hooks per kind in this round */

static LRESULT Hook(int kind, int idx, int code, WPARAM wParam, LPARAM lParam)
{
    SEEN *s = &g_seen[kind][idx];

    if (code == HC_ACTION && wParam)
    {
        if (kind == 0)
        {
            CWPSTRUCT *c = (CWPSTRUCT *)lParam;
            if (c->message != TEST_MSG) return CallNextHookEx(NULL, code, wParam, lParam);
            s->hwnd = c->hwnd; s->message = c->message; s->wParam = c->wParam; s->lParam = c->lParam;
        }
        else
        {
            CWPRETSTRUCT *c = (CWPRETSTRUCT *)lParam;
            if (c->message != TEST_MSG) return CallNextHookEx(NULL, code, wParam, lParam);
            s->hwnd = c->hwnd; s->message = c->message; s->wParam = c->wParam; s->lParam = c->lParam; s->lResult = c->lResult;
        }
        s->calls++;
        SetLastError(0xdeadbeef);
        s->result = CallNextHookEx(NULL, code, wParam, lParam);
        s->error = GetLastError();
        return s->result;
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static LRESULT CALLBACK Call0(int c, WPARAM w, LPARAM l) { return Hook(0, 0, c, w, l); }
static LRESULT CALLBACK Call1(int c, WPARAM w, LPARAM l) { return Hook(0, 1, c, w, l); }
static LRESULT CALLBACK Ret0(int c, WPARAM w, LPARAM l) { return Hook(1, 0, c, w, l); }
static LRESULT CALLBACK Ret1(int c, WPARAM w, LPARAM l) { return Hook(1, 1, c, w, l); }

static void Round(int chain)
{
    HOOKPROC procs[2][2] = { { Call0, Call1 }, { Ret0, Ret1 } };
    HWND hwnd;
    int kind, i;

    ZeroMemory(g_seen, sizeof(g_seen));
    hwnd = CreateWindowExW(0, L"STATIC", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hwnd) return;
    g_chain = chain;
    /* hooks are called newest first: install the one that is called last first */
    for (kind = 0; kind < 2; kind++)
    {
        for (i = chain - 1; i >= 0; i--)
        {
            g_hook[kind][i] = SetWindowsHookExW(kind ? WH_CALLWNDPROCRET : WH_CALLWNDPROC, procs[kind][i], NULL, GetCurrentThreadId());
            ok(g_hook[kind][i] != NULL, "SetWindowsHookEx(%d) failed: %lu\n", kind, GetLastError());
        }
    }
    SendMessageW(hwnd, TEST_MSG, TEST_WPARAM, TEST_LPARAM);
    for (kind = 0; kind < 2; kind++)
    {
        for (i = 0; i < chain; i++)
        {
            SEEN *s = &g_seen[kind][i];
            ok(s->calls == 1, "chain %d kind %d hook %d: called %d times\n", chain, kind, i, s->calls);
            if (s->calls != 1) continue;
            ok(s->hwnd == hwnd && s->message == TEST_MSG && s->wParam == TEST_WPARAM && s->lParam == TEST_LPARAM,
               "chain %d kind %d hook %d: saw %p %x %lx %lx\n", chain, kind, i, s->hwnd, s->message, (ULONG)s->wParam, (ULONG)s->lParam);
            if (i == chain - 1)
            {
                ok(s->result == 0, "chain %d kind %d: the last hook got %lx from CallNextHookEx\n", chain, kind, (ULONG)s->result);
                ok(s->error == 0xdeadbeef, "chain %d kind %d: the last hook left the last error %lu (%lx)\n", chain, kind, s->error, s->error);
            }
        }
    }
    for (kind = 0; kind < 2; kind++)
        for (i = 0; i < chain; i++)
            if (g_hook[kind][i]) { UnhookWindowsHookEx(g_hook[kind][i]); g_hook[kind][i] = NULL; }
    DestroyWindow(hwnd);
}

START_TEST(CallNextHookCallWnd)
{
    Round(1);
    Round(2);
}

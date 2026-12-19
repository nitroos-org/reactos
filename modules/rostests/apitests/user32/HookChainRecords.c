/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The records a hook reached through CallNextHookEx gets: a WH_DEBUG hook after another one, for the
 *              WH_CALLWNDPROC, WH_CALLWNDPROCRET and WH_CBT (HCBT_CREATEWND) calls it describes, also when the
 *              first one passes records of its own, and a WH_CBT hook after another one for HCBT_CREATEWND, whose
 *              changes of the CREATESTRUCT reach the first one and the window
 */

#include "precomp.h"

#define HC_CLASS   L"HookChainRecords"
#define HC_TEXT    L"text of the chained hooks"
#define HC_NAME    L"chained create"
#define HC_WPARAM  0x4321
#define HC_VALUE   0x5A5A1234
#define HC_MSG_VALUE (WM_APP + 5)   /* lParam is a value */
#define HC_MSG_OWN   (WM_APP + 6)   /* the outer debug hook passes a CWPSTRUCT of its own, whose lParam is HC_TEXT */

static HWND g_Window;
static DWORD g_Tid;
static BOOL g_On;

/* What the outer WH_DEBUG hook got (lParam of the CWPSTRUCT and CWPRETSTRUCT of WM_SETTEXT) and passed on */
static LPARAM g_OuterCwpLParam, g_OuterRetLParam;
static LONG g_OuterCalls;
/* The inner WH_DEBUG hook: calls by the hook described, and those whose record is not the expected one */
static LONG g_CwpCalls, g_CwpBad, g_RetCalls, g_RetBad, g_ValueCalls, g_ValueBad, g_OwnCalls, g_OwnBad;
static LONG g_CbtCalls, g_InfoBad;
/* The HCBT_CREATEWND debug calls of the created window before the outer WH_CBT hook and before the inner one;
   the others (for a global WH_CBT hook after the chain of this thread, ...) */
static LONG g_CbtBeforeOuter, g_CbtBeforeInner, g_CbtOther;
static HWND g_CbtWindow;
/* WH_CBT: the outer hook calls the inner one, which changes the width; what the outer one sees after it */
static LONG g_CbtOuter, g_CbtInner, g_CbtWidthAfter;

static LRESULT CALLBACK InnerDebug(int Code, WPARAM wParam, LPARAM lParam)
{
    DEBUGHOOKINFO *Info = (DEBUGHOOKINFO *)lParam;

    if (Code != HC_ACTION || !g_On || !Info)
        return CallNextHookEx(NULL, Code, wParam, lParam);

    if (wParam == WH_CALLWNDPROC && Info->lParam && !IsBadReadPtr((PVOID)Info->lParam, sizeof(CWPSTRUCT)))
    {
        const CWPSTRUCT *Cwp = (const CWPSTRUCT *)Info->lParam;

        if (Cwp->hwnd != g_Window)
            return CallNextHookEx(NULL, Code, wParam, lParam);
        if (Info->idThread != g_Tid || Info->code != HC_ACTION)
            g_InfoBad++;
        /* the lParam of the record goes on as the first debug hook passes it, a pointer as a value */
        if (Cwp->message == WM_SETTEXT)
        {
            g_CwpCalls++;
            if (Cwp->wParam != HC_WPARAM || Cwp->lParam != g_OuterCwpLParam)
                g_CwpBad++;
        }
        else if (Cwp->message == HC_MSG_VALUE)
        {
            g_ValueCalls++;
            if (Cwp->wParam != HC_WPARAM || Cwp->lParam != HC_VALUE)
                g_ValueBad++;
        }
        else if (Cwp->message == HC_MSG_OWN)
        {
            g_OwnCalls++;
            if (Cwp->wParam != HC_WPARAM || Cwp->lParam != (LPARAM)HC_TEXT)
                g_OwnBad++;
        }
    }
    else if (wParam == WH_CALLWNDPROCRET && Info->lParam && !IsBadReadPtr((PVOID)Info->lParam, sizeof(CWPRETSTRUCT)))
    {
        const CWPRETSTRUCT *Ret = (const CWPRETSTRUCT *)Info->lParam;

        if (Ret->hwnd == g_Window && Ret->message == WM_SETTEXT)
        {
            g_RetCalls++;
            if (Ret->wParam != HC_WPARAM || Ret->lResult != TRUE || Ret->lParam != g_OuterRetLParam)
                g_RetBad++;
            if (Info->idThread != g_Tid || Info->code != HC_ACTION)
                g_InfoBad++;
        }
    }
    else if (wParam == WH_CBT && Info->code == HCBT_CREATEWND)
    {
        /* a CBT_CREATEWND (Windows 10, measured: its lpcs is not one this process can read; 0 for a 32-bit one) */
        const CBT_CREATEWNDW *Cbt = (const CBT_CREATEWNDW *)Info->lParam;

        if (Cbt && !IsBadReadPtr(Cbt, sizeof(*Cbt)))
        {
            g_CbtCalls++;
            /* the first call names the window; a later one for another window is not about this chain */
            if (!g_CbtWindow)
                g_CbtWindow = (HWND)Info->wParam;
            if ((HWND)Info->wParam != g_CbtWindow)
                g_CbtOther++;
            else if (g_CbtOuter == 0 && g_CbtInner == 0)
                g_CbtBeforeOuter++;
            else if (g_CbtOuter == 1 && g_CbtInner == 0)
                g_CbtBeforeInner++;
            else
                g_CbtOther++;
        }
        if (Info->idThread != g_Tid)
            g_InfoBad++;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK OuterDebug(int Code, WPARAM wParam, LPARAM lParam)
{
    DEBUGHOOKINFO *Info = (DEBUGHOOKINFO *)lParam;

    if (Code != HC_ACTION || !g_On || !Info || !Info->lParam)
        return CallNextHookEx(NULL, Code, wParam, lParam);

    g_OuterCalls++;
    if (wParam == WH_CALLWNDPROC && !IsBadReadPtr((PVOID)Info->lParam, sizeof(CWPSTRUCT)))
    {
        const CWPSTRUCT *Cwp = (const CWPSTRUCT *)Info->lParam;

        if (Cwp->hwnd == g_Window && Cwp->message == WM_SETTEXT)
            g_OuterCwpLParam = Cwp->lParam;
        if (Cwp->hwnd == g_Window && Cwp->message == HC_MSG_OWN)
        {
            DEBUGHOOKINFO Own = *Info;
            CWPSTRUCT OwnCwp = *Cwp;

            OwnCwp.lParam = (LPARAM)HC_TEXT;
            Own.lParam = (LPARAM)&OwnCwp;
            return CallNextHookEx(NULL, Code, wParam, (LPARAM)&Own);
        }
    }
    else if (wParam == WH_CALLWNDPROCRET && !IsBadReadPtr((PVOID)Info->lParam, sizeof(CWPRETSTRUCT)))
    {
        const CWPRETSTRUCT *Ret = (const CWPRETSTRUCT *)Info->lParam;

        if (Ret->hwnd == g_Window && Ret->message == WM_SETTEXT)
            g_OuterRetLParam = Ret->lParam;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CwpHook(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CwpRetHook(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static BOOL IsOurCreate(int Code, LPARAM lParam)
{
    const CBT_CREATEWNDW *Cbt = (const CBT_CREATEWNDW *)lParam;

    return g_On && Code == HCBT_CREATEWND && Cbt && Cbt->lpcs && Cbt->lpcs->lpszName &&
           !IS_INTRESOURCE(Cbt->lpcs->lpszName) && !wcscmp(Cbt->lpcs->lpszName, HC_NAME);
}

static LRESULT CALLBACK InnerCbt(int Code, WPARAM wParam, LPARAM lParam)
{
    if (IsOurCreate(Code, lParam))
    {
        g_CbtInner++;
        ((CBT_CREATEWNDW *)lParam)->lpcs->cx = 250;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK OuterCbt(int Code, WPARAM wParam, LPARAM lParam)
{
    LRESULT Ret;

    if (!IsOurCreate(Code, lParam))
        return CallNextHookEx(NULL, Code, wParam, lParam);
    g_CbtOuter++;
    Ret = CallNextHookEx(NULL, Code, wParam, lParam);
    g_CbtWidthAfter = ((CBT_CREATEWNDW *)lParam)->lpcs->cx;
    return Ret;
}

START_TEST(HookChainRecords)
{
    WNDCLASSW Class = { 0 };
    HHOOK Hooks[8];
    int n = 0, i;
    HWND Created;
    LRESULT Result;
    RECT Rect;
    BOOL Wow64 = FALSE;

    if (!IsWow64Process(GetCurrentProcess(), &Wow64))
        Wow64 = FALSE;
    g_Tid = GetCurrentThreadId();
    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = HC_CLASS;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
    g_Window = CreateWindowExW(0, HC_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, Class.hInstance,
                               NULL);
    ok(g_Window != NULL, "no window, error %lu\n", GetLastError());
    if (!g_Window)
        return;

    /* the hooks installed last run first: the outer ones after the inner ones */
    Hooks[n++] = SetWindowsHookExW(WH_CALLWNDPROC, CwpHook, NULL, g_Tid);
    Hooks[n++] = SetWindowsHookExW(WH_CALLWNDPROCRET, CwpRetHook, NULL, g_Tid);
    Hooks[n++] = SetWindowsHookExW(WH_CBT, InnerCbt, NULL, g_Tid);
    Hooks[n++] = SetWindowsHookExW(WH_CBT, OuterCbt, NULL, g_Tid);
    Hooks[n++] = SetWindowsHookExW(WH_DEBUG, InnerDebug, NULL, g_Tid);
    Hooks[n++] = SetWindowsHookExW(WH_DEBUG, OuterDebug, NULL, g_Tid);
    for (i = 0; i < n; i++)
        ok(Hooks[i] != NULL, "hook %d not set, error %lu\n", i, GetLastError());

    /* WM_SETTEXT: the inner debug hook gets the CWPSTRUCT and CWPRETSTRUCT the outer one got */
    g_On = TRUE;
    g_OuterCwpLParam = g_OuterRetLParam = 0xbad;
    Result = SendMessageW(g_Window, WM_SETTEXT, HC_WPARAM, (LPARAM)HC_TEXT);
    ok(Result == TRUE, "WM_SETTEXT gave %Id\n", Result);
    ok(g_OuterCalls > 0, "the outer debug hook was not called\n");
    /* (a 32-bit program on WoW64: wow64win does not pass on the records of CallNextHookEx of a WH_DEBUG hook yet) */
    todo_ros_if(Wow64)
    {
        ok(g_CwpCalls == 1 && g_CwpBad == 0, "inner debug hook, WH_CALLWNDPROC: %ld calls, %ld with a wrong record\n",
           g_CwpCalls, g_CwpBad);
        ok(g_RetCalls == 1 && g_RetBad == 0, "inner debug hook, WH_CALLWNDPROCRET: %ld calls, %ld with a wrong record\n",
           g_RetCalls, g_RetBad);
    }
    trace("the first debug hook got the lParam %p of WM_SETTEXT (the text is %p)\n", (void *)g_OuterCwpLParam,
          HC_TEXT);

    /* a value lParam goes on as it is */
    SendMessageW(g_Window, HC_MSG_VALUE, HC_WPARAM, HC_VALUE);
    todo_ros_if(Wow64)
        ok(g_ValueCalls == 1 && g_ValueBad == 0, "inner debug hook, a value: %ld calls, %ld with a wrong record\n",
           g_ValueCalls, g_ValueBad);

    /* a CWPSTRUCT of the outer debug hook's own: the inner one gets its lParam as it is */
    SendMessageW(g_Window, HC_MSG_OWN, HC_WPARAM, 0);
    todo_ros_if(Wow64)
        ok(g_OwnCalls == 1 && g_OwnBad == 0, "inner debug hook, an own record: %ld calls, %ld with a wrong record\n",
           g_OwnCalls, g_OwnBad);

    /* HCBT_CREATEWND: the inner debug hook gets a CBT_CREATEWND (for both WH_CBT hooks), and the width the inner
       WH_CBT hook sets reaches the outer one and the window */
    Created = CreateWindowExW(0, HC_CLASS, HC_NAME, WS_OVERLAPPED, 31, 32, 300, 110, NULL, NULL, Class.hInstance,
                              NULL);
    g_On = FALSE;
    ok(Created != NULL, "chained create: no window, error %lu\n", GetLastError());
    ok(g_CbtOuter == 1 && g_CbtInner == 1, "WH_CBT hooks: outer %ld, inner %ld calls\n", g_CbtOuter, g_CbtInner);
    /* one call before each WH_CBT hook of this thread; a global WH_CBT hook (of another program) that runs after
       the chain gets one more, which is not counted */
    ok(Created == NULL || g_CbtWindow == NULL || g_CbtWindow == Created,
       "the first HCBT_CREATEWND debug call is for %p, the window is %p\n", g_CbtWindow, Created);
    todo_ros_if(Wow64)
        ok(g_CbtBeforeOuter == 1 && g_CbtBeforeInner == 1,
           "inner debug hook, HCBT_CREATEWND: %ld calls before the outer WH_CBT hook, %ld before the inner one\n",
           g_CbtBeforeOuter, g_CbtBeforeInner);
    if (g_CbtOther)
        trace("%ld more HCBT_CREATEWND debug calls (%ld in all)\n", g_CbtOther, g_CbtCalls);
    ok(g_CbtWidthAfter == 250, "the outer WH_CBT hook sees the width %ld after the inner one\n", g_CbtWidthAfter);
    if (Created)
    {
        GetWindowRect(Created, &Rect);
        ok(Rect.right - Rect.left == 250, "the window is %ld wide\n", Rect.right - Rect.left);
        DestroyWindow(Created);
    }
    ok(g_InfoBad == 0, "%ld DEBUGHOOKINFO with a wrong thread or code\n", g_InfoBad);

    for (i = 0; i < n; i++)
        if (Hooks[i])
            UnhookWindowsHookEx(Hooks[i]);
    DestroyWindow(g_Window);
    UnregisterClassW(HC_CLASS, Class.hInstance);
}

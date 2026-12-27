/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The class name that a creation hook gets: the whole name, terminated, in memory of the calling process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The class lookup of the kernel ends at the first terminator of the class name, so a class name of 64000 bytes whose first
 * characters name a registered class makes a window of that class, and the creation hook is given the whole block of 64000
 * bytes. The block must be readable to its end, end with a terminator, and be private memory of the calling process (not a
 * view of a section that other processes share), and it must be released when the hook has returned and when the thread
 * ends inside the hook. Checked for WH_CBT (HCBT_CREATEWND) and for WH_CALLWNDPROC / WH_CALLWNDPROCRET (WM_NCCREATE),
 * with a wide hook and an ANSI creator with an ANSI hook; and for the forms that differ (an ANSI hook with a wide creator and
 * the other way round), where the name has the form of the hook.
 */

#include "../win32nt.h"
#include <winuser.h>
#include <undocuser.h>

#define CLASS_BYTES 64000
#define CLASS_CHARS (CLASS_BYTES / 2)
#define HOOK_CLASS L"HcClsBig"

static PVOID g_Block;
static int g_Calls;
static BOOL g_Whole;
static BOOL g_Private;
static BOOL g_Ansi;          /* the form of the hook, and the form the class name must have */
static BOOL g_CreatorAnsi;   /* the window is made with the ANSI function */
static BOOL g_ExitInHook;

static void Inspect(const void *Class)
{
    MEMORY_BASIC_INFORMATION mbi;
    BOOL Whole = TRUE;
    ULONG i;

    if (IS_INTRESOURCE(Class))
        return;
    if (g_Ansi)
    {
        const UCHAR *s = Class;

        if (memcmp(s, "HcClsBig", 8))
            return;
        _SEH2_TRY
        {
            for (i = 9; i < CLASS_CHARS; i++)
                if (s[i] != 'x')
                    Whole = FALSE;
            if (s[CLASS_CHARS] != 0)
                Whole = FALSE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Whole = FALSE;
        }
        _SEH2_END;
    }
    else
    {
        const WCHAR *s = Class;

        if (memcmp(s, L"HcClsBig", 16))
            return;
        _SEH2_TRY
        {
            for (i = 9; i < CLASS_CHARS; i++)
                if (s[i] != L'x')
                    Whole = FALSE;
            if (s[CLASS_CHARS] != 0)
                Whole = FALSE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Whole = FALSE;
        }
        _SEH2_END;
    }
    g_Calls++;
    g_Whole = Whole;
    g_Block = (PVOID)Class;
    g_Private = VirtualQuery(Class, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE;
    if (g_ExitInHook)
        ExitThread(0);
}

static LRESULT CALLBACK CbtProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND)
        Inspect(((CBT_CREATEWNDW *)lParam)->lpcs->lpszClass);
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static LRESULT CALLBACK CwpProc(int code, WPARAM wParam, LPARAM lParam)
{
    CWPSTRUCT *p = (CWPSTRUCT *)lParam;

    if (code == HC_ACTION && p->message == WM_NCCREATE)
        Inspect(((CREATESTRUCTW *)p->lParam)->lpszClass);
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static LRESULT CALLBACK CwpRetProc(int code, WPARAM wParam, LPARAM lParam)
{
    CWPRETSTRUCT *p = (CWPRETSTRUCT *)lParam;

    if (code == HC_ACTION && p->message == WM_NCCREATE)
        Inspect(((CREATESTRUCTW *)p->lParam)->lpszClass);
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static const WCHAR g_NameBuf[8] = L"n";
static LARGE_STRING g_Name = { 2, 16, 0, (PVOID)g_NameBuf };
static LARGE_STRING g_Class;
static int g_Id;
static HOOKPROC g_Proc;

static DWORD WINAPI CreateThreadProc(LPVOID Param)
{
    HHOOK hook = g_Ansi ? SetWindowsHookExA(g_Id, g_Proc, NULL, GetCurrentThreadId())
                        : SetWindowsHookExW(g_Id, g_Proc, NULL, GetCurrentThreadId());
    HWND hwnd;

    hwnd = NtUserCreateWindowEx(g_CreatorAnsi ? WS_EX_SETANSICREATOR : 0, &g_Class, &g_Class, &g_Name, WS_POPUP, 0, 0, 10, 10,
                                NULL, NULL, GetModuleHandleW(NULL), 0, 0, NULL);
    if (hwnd)
        DestroyWindow(hwnd);
    if (hook)
        UnhookWindowsHookEx(hook);
    return hwnd != NULL;
}

static void Run(int Id, HOOKPROC Proc, const char *Label, BOOL Ansi, BOOL ExitInHook, BOOL CreatorAnsi)
{
    HANDLE Thread;
    MEMORY_BASIC_INFORMATION mbi;
    DWORD Exit = 0;

    g_Id = Id;
    g_Proc = Proc;
    g_Ansi = Ansi;
    g_CreatorAnsi = CreatorAnsi;
    g_ExitInHook = ExitInHook;
    g_Calls = 0;
    g_Whole = FALSE;
    g_Private = FALSE;
    g_Block = NULL;
    Thread = CreateThread(NULL, 0, CreateThreadProc, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;
    ok(WaitForSingleObject(Thread, 20000) == WAIT_OBJECT_0, "%s: the thread did not end\n", Label);
    GetExitCodeThread(Thread, &Exit);
    CloseHandle(Thread);
    ok(g_Calls == 1, "%s: the hook saw the window %d times\n", Label, g_Calls);
    if (g_Calls != 1)
        return;
    ok(g_Whole, "%s: the class name the hook got is not the whole terminated block\n", Label);
    ok(g_Private, "%s: the class name is not private memory of the process\n", Label);
    ZeroMemory(&mbi, sizeof(mbi));
    ok(!VirtualQuery(g_Block, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE,
       "%s: the block of the class name is still there after the hook %s\n", Label, ExitInHook ? "ended the thread" : "returned");
}

/* A chain of two creation hooks that both call CallNextHookEx: every hook gets the class name AND the window name in the form of its own
   SetWindowsHookEx call, whatever form the hook before it got and whoever made the window (Windows 10, measured; 64 and 32 bit alike) */
#define CHAIN_CLS L"HcChainCls"
#define CHAIN_WIN L"HcChainWin"

static struct { int Form; int Class; int Name; char ClassText[16]; char NameText[16]; int NameLen; } g_Seen[2][16];   /* per slot: the form of the hook, then of what it saw */
static int g_ChainMode;   /* what the hook that is called first (slot 1) does to the creation data before it calls the next one */
static const WCHAR g_SwapNameW[] = L"HcChainSwp", g_SwapClassW[] = L"HcChainCl2";
static const char g_SwapNameA[] = "HcChainSwp", g_SwapClassA[] = "HcChainCl2";
enum { MODE_NONE, MODE_NSWAP, MODE_CSWAP, MODE_NEDIT, MODE_CEDIT, MODE_NFAULT, MODE_CFAULT, MODE_NLONG, MODE_CLONG };
#define CHAIN_LONG 70000
static PVOID g_ChainBad;            /* an address that faults */
static WCHAR *g_ChainLongW;         /* "HcChainLng" and then CHAIN_LONG characters in all */
static char *g_ChainLongA;
static int g_SeenN[2];
static int g_ChainSlotForm[2];
static int g_ChainExitSlot = -1;   /* the hook of this slot ends the thread */
static const void *g_ChainBlock, *g_ChainBlockName;

static int ChainForm(const void *p)
{
    const WCHAR *w = p;
    const char *a = p;

    if (IS_INTRESOURCE(p))
        return 0;
    if (w[0] == L'H' && w[1] == L'c' && w[2] == L'C' && w[3] == L'h')
        return 1;   /* wide */
    if (a[0] == 'H' && a[1] == 'c' && a[2] == 'C' && a[3] == 'h' && a[4] == 'a')
        return 2;   /* ansi */
    return 0;
}

static void ChainText(const void *p, int form, char *out)
{
    int i;

    out[0] = 0;
    if (form == 1)
    {
        const WCHAR *w = p;

        for (i = 0; i < 15 && w[i]; i++)
            out[i] = w[i] < 128 ? (char)w[i] : '?';
        out[i] = 0;
    }
    else if (form == 2)
    {
        const char *a = p;

        for (i = 0; i < 15 && a[i]; i++)
            out[i] = a[i];
        out[i] = 0;
    }
}

/* what the hook that is called first does to its copy of the creation data, in the form of its own hook */
static void ChainChange(CREATESTRUCTW *cs, int form)
{
    const void *p;

    switch (g_ChainMode)
    {
        case MODE_NSWAP:
            cs->lpszName = form == 2 ? (LPCWSTR)g_SwapNameA : g_SwapNameW;
            break;
        case MODE_CSWAP:
            cs->lpszClass = form == 2 ? (LPCWSTR)g_SwapClassA : g_SwapClassW;
            break;
        case MODE_NFAULT:
            cs->lpszName = g_ChainBad;
            break;
        case MODE_CFAULT:
            cs->lpszClass = g_ChainBad;
            break;
        case MODE_NLONG:
            cs->lpszName = form == 2 ? (LPCWSTR)g_ChainLongA : g_ChainLongW;
            break;
        case MODE_CLONG:
            cs->lpszClass = form == 2 ? (LPCWSTR)g_ChainLongA : g_ChainLongW;
            break;
        case MODE_NEDIT:
        case MODE_CEDIT:
            p = g_ChainMode == MODE_NEDIT ? cs->lpszName : cs->lpszClass;
            if (ChainForm(p) == form)
            {
                if (form == 1)
                    ((WCHAR *)p)[7] = L'Z';
                else
                    ((char *)p)[7] = 'Z';
            }
            break;
    }
}

static void ChainRecord(int slot, CREATESTRUCTW *cs)
{
    int c, n;

    if (!cs)
        return;
    c = ChainForm(cs->lpszClass);
    n = ChainForm(cs->lpszName);
    if (!c && !n)
        return;
    if (g_SeenN[slot] >= 16)
        return;
    g_Seen[slot][g_SeenN[slot]].Form = g_ChainSlotForm[slot];
    g_Seen[slot][g_SeenN[slot]].Class = c;
    g_Seen[slot][g_SeenN[slot]].Name = n;
    ChainText(cs->lpszClass, c, g_Seen[slot][g_SeenN[slot]].ClassText);
    ChainText(cs->lpszName, n, g_Seen[slot][g_SeenN[slot]].NameText);
    g_Seen[slot][g_SeenN[slot]].NameLen = n == 1 ? (int)wcslen(cs->lpszName) : n == 2 ? (int)strlen((const char *)cs->lpszName) : 0;
    g_SeenN[slot]++;
    if (slot == 1 && g_ChainMode)
        ChainChange(cs, g_ChainSlotForm[1]);
    if (slot == g_ChainExitSlot)
    {
        g_ChainBlock = cs->lpszClass;
        g_ChainBlockName = cs->lpszName;
        ExitThread(0);
    }
}

#define CHAIN_PROCS(S) \
static LRESULT CALLBACK ChainCbt##S(int code, WPARAM w, LPARAM l) \
{ \
    if (code == HCBT_CREATEWND) ChainRecord(S, ((CBT_CREATEWNDW *)l)->lpcs); \
    return CallNextHookEx(NULL, code, w, l); \
} \
static LRESULT CALLBACK ChainCwp##S(int code, WPARAM w, LPARAM l) \
{ \
    CWPSTRUCT *p = (CWPSTRUCT *)l; \
    if (code == HC_ACTION && (p->message == WM_NCCREATE || p->message == WM_CREATE) && p->lParam) ChainRecord(S, (CREATESTRUCTW *)p->lParam); \
    return CallNextHookEx(NULL, code, w, l); \
} \
static LRESULT CALLBACK ChainRet##S(int code, WPARAM w, LPARAM l) \
{ \
    CWPRETSTRUCT *p = (CWPRETSTRUCT *)l; \
    if (code == HC_ACTION && (p->message == WM_NCCREATE || p->message == WM_CREATE) && p->lParam) ChainRecord(S, (CREATESTRUCTW *)p->lParam); \
    return CallNextHookEx(NULL, code, w, l); \
}
CHAIN_PROCS(0)
CHAIN_PROCS(1)

static DWORD WINAPI ChainExitThread(LPVOID Param)
{
    HHOOK hook[2];
    ULONG slot;

    /* slot 0 is installed first and called last: an ANSI hook, the second of the chain, behind a wide one that is called first */
    g_ChainSlotForm[0] = 2;
    g_ChainSlotForm[1] = 1;
    hook[0] = SetWindowsHookExA(WH_CBT, ChainCbt0, NULL, GetCurrentThreadId());
    hook[1] = SetWindowsHookExW(WH_CBT, ChainCbt1, NULL, GetCurrentThreadId());
    CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    for (slot = 0; slot < 2; slot++)
        if (hook[slot])
            UnhookWindowsHookEx(hook[slot]);
    return 1;   /* not reached: the second hook ended the thread */
}

/* the thread ends inside the second hook of a chain, the one that gets its own copy of the strings: nothing is left of the copy */
static void TestChainThreadEnds(void)
{
    WNDCLASSW wc;
    HANDLE Thread;
    DWORD Exit = 1;
    MEMORY_BASIC_INFORMATION mbi;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());
    g_SeenN[0] = g_SeenN[1] = 0;
    g_ChainBlock = g_ChainBlockName = NULL;
    g_ChainExitSlot = 0;
    Thread = CreateThread(NULL, 0, ChainExitThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, 20000) == WAIT_OBJECT_0, "the thread did not end\n");
        GetExitCodeThread(Thread, &Exit);
        CloseHandle(Thread);
    }
    g_ChainExitSlot = -1;
    ok(Exit == 0, "the thread did not end in the second hook (exit code %lu)\n", Exit);
    ok(g_SeenN[1] >= 1 && g_SeenN[0] == 1, "hooks saw %d and %d records\n", g_SeenN[1], g_SeenN[0]);
    ok(g_Seen[0][0].Class == 2 && g_Seen[0][0].Name == 2, "the second hook got the class name in form %d and the window name in form %d\n",
       g_Seen[0][0].Class, g_Seen[0][0].Name);
    if (g_ChainBlock && !IS_INTRESOURCE(g_ChainBlock))
    {
        ZeroMemory(&mbi, sizeof(mbi));
        ok(!VirtualQuery(g_ChainBlock, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE,
           "the class name block of the second hook is still there after the thread ended\n");
    }
    if (g_ChainBlockName)
    {
        ZeroMemory(&mbi, sizeof(mbi));
        ok(!VirtualQuery(g_ChainBlockName, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE,
           "the window name block of the second hook is still there after the thread ended\n");
    }
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
}

/* What the hook that is called first leaves in the creation data is what the next hook gets, in the form of the next hook: a name or a class
   name it points to another string, or a text it changes in place (Windows 10, measured for the wide creator, both forms of both hooks), and
   the window name a wide first hook changes in place is the name of the window (WH_CBT and WH_CALLWNDPROC; not WH_CALLWNDPROCRET) */
static void TestChainChanges(void)
{
    static const struct { int Id; HOOKPROC Proc[2]; const char *Name; BOOL WindowTakesEdit; } Kinds[] =
    {
        { WH_CBT, { ChainCbt0, ChainCbt1 }, "CBT", TRUE },
        { WH_CALLWNDPROC, { ChainCwp0, ChainCwp1 }, "CWP", TRUE },
        { WH_CALLWNDPROCRET, { ChainRet0, ChainRet1 }, "CWPRET", FALSE },
    };
    static const char *ModeNames[] = { "none", "name swapped", "class swapped", "name edited", "class edited", "name unreadable", "class unreadable", "name long", "class long" };
    WNDCLASSW wc;
    ULONG k, Forms, Mode, slot;
    int i;

    /* reserved and never committed: every read of it faults, and nothing else is given the address while the test runs */
    g_ChainBad = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    ok(g_ChainBad != NULL, "VirtualAlloc failed\n");
    g_ChainLongW = HeapAlloc(GetProcessHeap(), 0, (CHAIN_LONG + 1) * sizeof(WCHAR));
    g_ChainLongA = HeapAlloc(GetProcessHeap(), 0, CHAIN_LONG + 1);
    if (!g_ChainLongW || !g_ChainLongA)
    {
        skip("no memory for the long strings\n");
        return;
    }
    for (i = 0; i < CHAIN_LONG; i++)
    {
        const char *Head = "HcChainLng";

        g_ChainLongA[i] = i < 10 ? Head[i] : 'y';
        g_ChainLongW[i] = (WCHAR)(UCHAR)g_ChainLongA[i];
    }
    g_ChainLongA[CHAIN_LONG] = 0;
    g_ChainLongW[CHAIN_LONG] = 0;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());

    for (k = 0; k < ARRAYSIZE(Kinds); k++)
        for (Forms = 0; Forms < 4; Forms++)
            for (Mode = MODE_NSWAP; Mode <= MODE_CLONG; Mode++)
            {
                HHOOK hook[2];
                HWND hwnd;
                const char *WantName = "HcChainWin", *WantClass = "HcChainCls";
                WCHAR Text[32];
                BOOL EditShows;

                g_SeenN[0] = g_SeenN[1] = 0;
                g_ChainMode = Mode;
                g_ChainSlotForm[0] = (Forms & 1) ? 2 : 1;
                g_ChainSlotForm[1] = (Forms & 2) ? 2 : 1;
                for (slot = 0; slot < 2; slot++)
                    hook[slot] = g_ChainSlotForm[slot] == 2 ? SetWindowsHookExA(Kinds[k].Id, Kinds[k].Proc[slot], NULL, GetCurrentThreadId())
                                                            : SetWindowsHookExW(Kinds[k].Id, Kinds[k].Proc[slot], NULL, GetCurrentThreadId());
                hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
                ok(hwnd != NULL, "%s %lu %s: CreateWindowEx failed: %lu\n", Kinds[k].Name, Forms, ModeNames[Mode], GetLastError());
                Text[0] = 0;
                if (hwnd)
                {
                    GetWindowTextW(hwnd, Text, ARRAYSIZE(Text));
                    DestroyWindow(hwnd);
                }
                for (slot = 0; slot < 2; slot++)
                    if (hook[slot])
                        UnhookWindowsHookEx(hook[slot]);
                g_ChainMode = MODE_NONE;

                if (Mode == MODE_NSWAP) WantName = "HcChainSwp";
                if (Mode == MODE_CSWAP) WantClass = "HcChainCl2";
                if (Mode == MODE_NEDIT) WantName = "HcChainZin";
                if (Mode == MODE_CEDIT) WantClass = "HcChainZls";
                if (Mode == MODE_NLONG) WantName = "HcChainLngyyyyy";
                if (Mode == MODE_CLONG) WantClass = "HcChainLngyyyyy";
                if (Mode == MODE_NFAULT || Mode == MODE_CFAULT)
                {
                    /* a pointer that faults, left by the first hook: the next hook is not called (Windows 10, measured) */
                    ok(g_SeenN[0] == 0, "%s forms %lu %s: the second hook was called %d times\n", Kinds[k].Name, Forms, ModeNames[Mode], g_SeenN[0]);
                }
                else
                    ok(g_SeenN[0] >= 1, "%s forms %lu %s: the second hook saw no creation data\n", Kinds[k].Name, Forms, ModeNames[Mode]);
                if (g_SeenN[0] >= 1 && Mode != MODE_NFAULT && Mode != MODE_CFAULT)
                {
                    ok(!strcmp(g_Seen[0][0].NameText, WantName), "%s forms %lu %s: the second hook got the window name \"%s\", expected \"%s\"\n",
                       Kinds[k].Name, Forms, ModeNames[Mode], g_Seen[0][0].NameText, WantName);
                    ok(!strcmp(g_Seen[0][0].ClassText, WantClass), "%s forms %lu %s: the second hook got the class name \"%s\", expected \"%s\"\n",
                       Kinds[k].Name, Forms, ModeNames[Mode], g_Seen[0][0].ClassText, WantClass);
                    ok(g_Seen[0][0].Class == g_Seen[0][0].Form && g_Seen[0][0].Name == g_Seen[0][0].Form,
                       "%s forms %lu %s: the second hook got forms %d and %d, expected %d\n", Kinds[k].Name, Forms, ModeNames[Mode],
                       g_Seen[0][0].Class, g_Seen[0][0].Name, g_Seen[0][0].Form);
                    if (Mode == MODE_NLONG)
                        ok(g_Seen[0][0].NameLen == CHAIN_LONG, "%s forms %lu %s: the second hook got a name of %d characters\n",
                           Kinds[k].Name, Forms, ModeNames[Mode], g_Seen[0][0].NameLen);
                }
                /* the first hook is wide in Forms 0 and 1 (bit 1 clear) */
                EditShows = Mode == MODE_NEDIT && !(Forms & 2) && Kinds[k].WindowTakesEdit;
                ok(!wcscmp(Text, EditShows ? L"HcChainZin" : L"HcChainWin"), "%s forms %lu %s: the window is named \"%ls\"\n",
                   Kinds[k].Name, Forms, ModeNames[Mode], Text);
            }
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
    if (g_ChainBad)
        VirtualFree(g_ChainBad, 0, MEM_RELEASE);
    g_ChainBad = NULL;
    HeapFree(GetProcessHeap(), 0, g_ChainLongW);
    HeapFree(GetProcessHeap(), 0, g_ChainLongA);
    g_ChainLongW = NULL;
    g_ChainLongA = NULL;
}

/* The window handles of the system grow a generation with every window made in the slot: after enough of them the handle has bit 31 set. The chain
   of the creation data must be the same for a window with such a handle as for any other (the handle a hook is called with carries only 32 bits,
   whatever the width of the process). The windows are made and destroyed without hooks until a handle with the bit appears (bounded in time and
   in number: the row is skipped when it does not appear), then the second hook of a chain gets what the first one left, or is not called when it
   left a pointer that faults */
#define HIGH_HANDLE_TRIES 70000
#define HIGH_HANDLE_MS 40000

static void TestChainHighHandle(void)
{
    static const int Modes[] = { MODE_NSWAP, MODE_NFAULT };
    WNDCLASSW wc;
    HWND hwnd = NULL;
    ULONG i, m, slot, Start = GetTickCount();

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());
    g_ChainBad = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    ok(g_ChainBad != NULL, "VirtualAlloc failed\n");

    for (m = 0; m < ARRAYSIZE(Modes) && g_ChainBad; m++)
    {
        HHOOK hook[2];
        BOOL High, Found = FALSE;

        /* the hooks are set first: they take handles of their own, and the window made with them must be the next one in the slot that has been used
           many times. The windows made while looking for the slot go through the hooks, which change nothing in this mode */
        g_ChainMode = MODE_NONE;
        g_ChainSlotForm[0] = g_ChainSlotForm[1] = 1;
        for (slot = 0; slot < 2; slot++)
            hook[slot] = SetWindowsHookExW(WH_CBT, slot ? ChainCbt1 : ChainCbt0, NULL, GetCurrentThreadId());
        for (i = 0; i < HIGH_HANDLE_TRIES && GetTickCount() - Start < HIGH_HANDLE_MS; i++)
        {
            hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
            if (!hwnd)
                break;
            Found = ((ULONG_PTR)hwnd & 0x80000000) != 0;
            DestroyWindow(hwnd);
            if (Found)
                break;
        }
        if (!Found)
            skip("mode %d: no window handle with bit 31 set after %lu windows\n", Modes[m], i);
        g_SeenN[0] = g_SeenN[1] = 0;
        g_ChainMode = Modes[m];
        hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
        ok(hwnd != NULL, "mode %d: CreateWindowEx failed: %lu\n", Modes[m], GetLastError());
        High = Found && hwnd && ((ULONG_PTR)hwnd & 0x80000000);
        if (hwnd)
            DestroyWindow(hwnd);
        for (slot = 0; slot < 2; slot++)
            if (hook[slot])
                UnhookWindowsHookEx(hook[slot]);
        g_ChainMode = MODE_NONE;
        if (Found && !High)
            skip("mode %d: the window made with the hooks has no handle with bit 31 set\n", Modes[m]);
        if (Modes[m] == MODE_NFAULT)
            ok(g_SeenN[0] == 0, "high handle %d: the second hook was called %d times with a pointer that faults\n", High, g_SeenN[0]);
        else
        {
            ok(g_SeenN[0] >= 1, "high handle %d: the second hook saw no creation data\n", High);
            if (g_SeenN[0] >= 1)
                ok(!strcmp(g_Seen[0][0].NameText, "HcChainSwp"), "high handle %d: the second hook got the window name \"%s\"\n", High, g_Seen[0][0].NameText);
        }
    }
    if (g_ChainBad)
        VirtualFree(g_ChainBad, 0, MEM_RELEASE);
    g_ChainBad = NULL;
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
}

/* A hook that edits EVERY name it gets (not only the ones of this test) on a thread that makes its first top-level window: the window that the
   system makes itself on a GUI thread (the Default IME window, named by a constant of the system) must keep its name and class on the threads that
   come after, and the strings the creator passed in are never written by the system. The thread with the hook may see its own windows renamed. */
static LRESULT CALLBACK EditAllCbt(int code, WPARAM w, LPARAM l)
{
    if (code == HCBT_CREATEWND)
    {
        CREATESTRUCTW *cs = ((CBT_CREATEWNDW *)l)->lpcs;

        if (cs && cs->lpszName && !IS_INTRESOURCE(cs->lpszName) && !IsBadWritePtr((PVOID)cs->lpszName, sizeof(WCHAR)) && cs->lpszName[0])
            ((WCHAR *)cs->lpszName)[0] = L'Z';
    }
    return CallNextHookEx(NULL, code, w, l);
}

static LRESULT CALLBACK EditAllCwp(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *p = (CWPSTRUCT *)l;

    if (code == HC_ACTION && (p->message == WM_NCCREATE || p->message == WM_CREATE) && p->lParam)
    {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)p->lParam;

        if (cs->lpszName && !IS_INTRESOURCE(cs->lpszName) && !IsBadWritePtr((PVOID)cs->lpszName, sizeof(WCHAR)) && cs->lpszName[0])
            ((WCHAR *)cs->lpszName)[0] = L'Z';
    }
    return CallNextHookEx(NULL, code, w, l);
}

static WCHAR g_ImeText[64];
static WCHAR g_ImeClass[64];
static BOOL g_ImeFound;

static DWORD WINAPI ImeThread(LPVOID Param)
{
    HOOKPROC Proc = Param;
    HHOOK hook = NULL;
    HWND hwnd, ime;
    HMODULE imm = LoadLibraryW(L"imm32.dll");
    HWND (WINAPI *pGetDefaultIMEWnd)(HWND) = imm ? (PVOID)GetProcAddress(imm, "ImmGetDefaultIMEWnd") : NULL;

    g_ImeText[0] = g_ImeClass[0] = 0;
    g_ImeFound = FALSE;
    if (Proc)
        hook = SetWindowsHookExW(Proc == EditAllCbt ? WH_CBT : WH_CALLWNDPROC, Proc, NULL, GetCurrentThreadId());
    hwnd = CreateWindowExW(0, L"STATIC", L"HcEditAll", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ime = (hwnd && pGetDefaultIMEWnd) ? pGetDefaultIMEWnd(hwnd) : NULL;
    if (ime)
    {
        g_ImeFound = TRUE;
        GetWindowTextW(ime, g_ImeText, ARRAYSIZE(g_ImeText));
        GetClassNameW(ime, g_ImeClass, ARRAYSIZE(g_ImeClass));
    }
    if (hook)
        UnhookWindowsHookEx(hook);
    if (hwnd)
        DestroyWindow(hwnd);
    return hwnd != NULL;
}

static BOOL RunImeThread(HOOKPROC Proc)
{
    HANDLE Thread = CreateThread(NULL, 0, ImeThread, Proc, 0, NULL);
    DWORD Exit = 0;

    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return FALSE;
    ok(WaitForSingleObject(Thread, 20000) == WAIT_OBJECT_0, "the thread did not end\n");
    GetExitCodeThread(Thread, &Exit);
    CloseHandle(Thread);
    return Exit != 0;
}

static void TestSystemWindowNames(void)
{
    HOOKPROC Procs[2] = { EditAllCbt, EditAllCwp };
    const char *Names[2] = { "WH_CBT", "WH_CALLWNDPROC" };
    int i;

    for (i = 0; i < 2; i++)
    {
        BOOL Ok;

        RunImeThread(NULL);
        if (!g_ImeFound)
        {
            skip("no default IME window on a thread without a hook\n");
            continue;
        }
        ok(!wcscmp(g_ImeText, L"Default IME") && !wcscmp(g_ImeClass, L"IME"), "before: the IME window is named \"%ls\", class \"%ls\"\n", g_ImeText, g_ImeClass);
        Ok = RunImeThread(Procs[i]);
        ok(Ok, "%s: the thread made no window\n", Names[i]);
        /* a thread that has no hook, after the one that edited every name */
        RunImeThread(NULL);
        ok(g_ImeFound, "%s: no default IME window after the thread with the hook\n", Names[i]);
        ok(!wcscmp(g_ImeText, L"Default IME"), "%s: the IME window of the next thread is named \"%ls\"\n", Names[i], g_ImeText);
        ok(!wcscmp(g_ImeClass, L"IME"), "%s: the IME window of the next thread has the class \"%ls\"\n", Names[i], g_ImeClass);
    }
}

/* A WM_CREATE that a program sends to a window it has made does not rename the window, whatever a hook does to the name it gets */
static DWORD g_SentCreate;

static LRESULT CALLBACK EditOnSentCwp(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *p = (CWPSTRUCT *)l;

    if (g_SentCreate && code == HC_ACTION && p->message == WM_CREATE && p->lParam)
    {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)p->lParam;

        if (cs->lpszName && !IS_INTRESOURCE(cs->lpszName) && !IsBadWritePtr((PVOID)cs->lpszName, sizeof(WCHAR)))
            ((WCHAR *)cs->lpszName)[0] = L'Z';
    }
    return CallNextHookEx(NULL, code, w, l);
}

static void TestSentCreate(void)
{
    WNDCLASSW wc;
    HHOOK hook;
    HWND hwnd;
    CREATESTRUCTW cs;
    WCHAR Name[] = L"HcChainWin";
    WCHAR Text[32];

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());
    hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (hwnd)
    {
        hook = SetWindowsHookExW(WH_CALLWNDPROC, EditOnSentCwp, NULL, GetCurrentThreadId());
        ZeroMemory(&cs, sizeof(cs));
        cs.lpszName = Name;
        cs.lpszClass = CHAIN_CLS;
        cs.hInstance = GetModuleHandleW(NULL);
        g_SentCreate = 1;
        SendMessageW(hwnd, WM_CREATE, 0, (LPARAM)&cs);
        g_SentCreate = 0;
        if (hook)
            UnhookWindowsHookEx(hook);
        Text[0] = 0;
        GetWindowTextW(hwnd, Text, ARRAYSIZE(Text));
        ok(!wcscmp(Text, CHAIN_WIN), "a WM_CREATE sent to the window renamed it to \"%ls\"\n", Text);
        DestroyWindow(hwnd);
    }
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
}

/* A hook that calls CallNextHookEx twice: the hook after it gets the strings in its own form both times (a wide hook, then an ANSI hook) */
static LRESULT CALLBACK ChainTwiceCbt(int code, WPARAM w, LPARAM l)
{
    LRESULT r;

    if (code == HCBT_CREATEWND)
        ChainRecord(1, ((CBT_CREATEWNDW *)l)->lpcs);
    r = CallNextHookEx(NULL, code, w, l);
    return CallNextHookEx(NULL, code, w, l) | r;
}

static LRESULT CALLBACK ChainTwiceCwp(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *p = (CWPSTRUCT *)l;
    LRESULT r;

    if (code == HC_ACTION && p->message == WM_NCCREATE && p->lParam)
        ChainRecord(1, (CREATESTRUCTW *)p->lParam);
    r = CallNextHookEx(NULL, code, w, l);
    return CallNextHookEx(NULL, code, w, l) | r;
}

static void TestChainTwice(void)
{
    WNDCLASSW wc;
    HHOOK hook[2];
    HWND hwnd;
    int k, j;
    static const struct { int Id; HOOKPROC First, Second; const char *Name; } Kinds[] =
    {
        { WH_CBT, ChainTwiceCbt, ChainCbt0, "CBT" },
        { WH_CALLWNDPROC, ChainTwiceCwp, ChainCwp0, "CWP" },
    };

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());
    for (k = 0; k < 2; k++)
    {
        g_SeenN[0] = g_SeenN[1] = 0;
        g_ChainMode = MODE_NONE;
        g_ChainSlotForm[0] = 2;   /* the ANSI hook is called second */
        g_ChainSlotForm[1] = 1;   /* the wide hook is called first and calls the next one twice */
        hook[0] = SetWindowsHookExA(Kinds[k].Id, Kinds[k].Second, NULL, GetCurrentThreadId());
        hook[1] = SetWindowsHookExW(Kinds[k].Id, Kinds[k].First, NULL, GetCurrentThreadId());
        hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
        ok(hwnd != NULL, "%s: CreateWindowEx failed: %lu\n", Kinds[k].Name, GetLastError());
        if (hwnd)
            DestroyWindow(hwnd);
        if (hook[1]) UnhookWindowsHookEx(hook[1]);
        if (hook[0]) UnhookWindowsHookEx(hook[0]);
        ok(g_SeenN[0] >= 2, "%s: the second hook was called %d times\n", Kinds[k].Name, g_SeenN[0]);
        for (j = 0; j < g_SeenN[0]; j++)
            trace("%s: ANSI hook call %d: class form %d, name form %d, \"%s\"; first hook saw %d records\n", Kinds[k].Name, j, g_Seen[0][j].Class,
                  g_Seen[0][j].Name, g_Seen[0][j].NameText, g_SeenN[1]);
        for (j = 0; j < g_SeenN[0]; j++)
            ok(g_Seen[0][j].Class == 2 && g_Seen[0][j].Name == 2 && !strcmp(g_Seen[0][j].NameText, "HcChainWin"),
               "%s: call %d of the ANSI hook got the class name in form %d and the window name in form %d (\"%s\")\n", Kinds[k].Name, j,
               g_Seen[0][j].Class, g_Seen[0][j].Name, g_Seen[0][j].NameText);
    }
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
}

/* A long chain and a long name: what one creation may make win32k read under the lock of the USER is bounded, whatever the number of hooks.
   16 hooks of alternating forms; the first of them leaves a string in the creation data, and every hook that is called counts. Three cases:
   BUDGET_TERMINATED: a name of 500000 characters (the longest measured on Windows 10): the hooks after the first each need a copy in their form
   until the budget of the creation is used up; the hooks after that get the strings as the hook before left them. Every hook is called, as on
   Windows 10 (a long ended name, 8 hooks of 8 called). BUDGET_NOEND: a name of 8 million characters that has no terminator: the first hook of
   the other form reads what the budget allows, and then every hook gets the strings as the hook before left them and is called (Windows 10
   calls no hook after the first for such a name; this is a known difference). BUDGET_FAULT: a name that is readable for 3 million characters and
   then faults: no hook after the first is called and nothing is read for them, as on Windows 10. In all cases the window is made and the
   creation takes less than 5 seconds, alone and with two threads spinning */
#define BUDGET_HOOKS 16
#define BUDGET_CHARS 500000
#define BUDGET_LONG_CHARS 4200000
enum { BUDGET_TERMINATED, BUDGET_NOEND, BUDGET_FAULT, BUDGET_LONG };
static int g_BudgetCalled;   /* hooks after the first that were given the long name in their own form */
static int g_BudgetRan;      /* hooks that were called for the creation */
static volatile LONG g_BudgetSpin;
static WCHAR *g_BudgetNameW;
static char *g_BudgetNameA;
static int g_BudgetLeft;

static LRESULT BudgetHook(int code, WPARAM w, LPARAM l, BOOL Ansi)
{
    if (code == HCBT_CREATEWND)
    {
        CREATESTRUCTW *cs = ((CBT_CREATEWNDW *)l)->lpcs;
        const void *p = cs ? cs->lpszName : NULL;

        /* only the window of the test: the hooks are also called for the default IME window of the thread */
        if (cs && cs->lpCreateParams == &g_BudgetRan)
            g_BudgetRan++;
        if (p && !IS_INTRESOURCE(p))
        {
            if (Ansi ? !memcmp(p, "HcChainBud", 10) : !memcmp(p, L"HcChainBud", 20))
                g_BudgetCalled++;   /* the long name, in the form of this hook */
            else if (!g_BudgetLeft && (Ansi ? !memcmp(p, "HcChainWin", 11) : !memcmp(p, L"HcChainWin", 22)))
            {
                cs->lpszName = Ansi ? (LPCWSTR)g_BudgetNameA : g_BudgetNameW;
                g_BudgetLeft = 1;   /* the first hook leaves it */
            }
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

static LRESULT CALLBACK BudgetCbtW(int code, WPARAM w, LPARAM l) { return BudgetHook(code, w, l, FALSE); }
static LRESULT CALLBACK BudgetCbtA(int code, WPARAM w, LPARAM l) { return BudgetHook(code, w, l, TRUE); }

static DWORD WINAPI BudgetSpinner(LPVOID Param)
{
    while (g_BudgetSpin)
        ;
    return 0;
}

/* a string of Chars characters, not ended, that faults right after (a range that is reserved and not committed follows it) */
static void *BudgetRegion(ULONG Chars, BOOL Ansi)
{
    SIZE_T Bytes = (SIZE_T)Chars * (Ansi ? 1 : sizeof(WCHAR)), i;
    char *p = VirtualAlloc(NULL, Bytes + 0x10000, MEM_RESERVE, PAGE_NOACCESS);

    if (!p)
        return NULL;
    if (!VirtualAlloc(p, Bytes, MEM_COMMIT, PAGE_READWRITE))
    {
        VirtualFree(p, 0, MEM_RELEASE);
        return NULL;
    }
    for (i = 0; i < Chars; i++)
    {
        char c = i < 10 ? "HcChainBud"[i] : 'y';

        if (Ansi)
            p[i] = c;
        else
            ((WCHAR *)p)[i] = (WCHAR)(UCHAR)c;
    }
    return p;
}

/* milliseconds on the performance counter */
static ULONG BudgetNow(void)
{
    LARGE_INTEGER Freq, Count;

    QueryPerformanceFrequency(&Freq);
    QueryPerformanceCounter(&Count);
    return (ULONG)(Count.QuadPart * 1000 / Freq.QuadPart);
}

static void TestChainBudget(BOOL bLoad, int Case)
{
    static const char *CaseNames[] = { "ended, 500000 characters", "not ended, 8M characters", "faults after 3M characters", "ended, 4200000 characters" };
    WNDCLASSW wc;
    HHOOK hook[BUDGET_HOOKS];
    HANDLE spin[2] = { NULL, NULL };
    HWND hwnd;
    DWORD Start, Elapsed;
    int i, Given, Ran;

    if (Case == BUDGET_TERMINATED || Case == BUDGET_LONG)
    {
        ULONG Len = Case == BUDGET_LONG ? BUDGET_LONG_CHARS : BUDGET_CHARS;

        g_BudgetNameW = HeapAlloc(GetProcessHeap(), 0, (Len + 1) * sizeof(WCHAR));
        g_BudgetNameA = HeapAlloc(GetProcessHeap(), 0, Len + 1);
        if (!g_BudgetNameW || !g_BudgetNameA)
        {
            HeapFree(GetProcessHeap(), 0, g_BudgetNameW);
            HeapFree(GetProcessHeap(), 0, g_BudgetNameA);
            skip("no memory for the long name\n");
            return;
        }
        for (i = 0; i < (int)Len; i++)
        {
            g_BudgetNameA[i] = i < 10 ? "HcChainBud"[i] : 'y';
            g_BudgetNameW[i] = (WCHAR)(UCHAR)g_BudgetNameA[i];
        }
        g_BudgetNameA[Len] = 0;
        g_BudgetNameW[Len] = 0;
    }
    else
    {
        ULONG Chars = Case == BUDGET_NOEND ? 1953 * 4096 : 733 * 4096;   /* whole pages: no zero tail that would end the string */

        g_BudgetNameW = BudgetRegion(Chars, FALSE);
        g_BudgetNameA = BudgetRegion(Chars, TRUE);
        if (!g_BudgetNameW || !g_BudgetNameA)
        {
            if (g_BudgetNameW)
                VirtualFree(g_BudgetNameW, 0, MEM_RELEASE);
            if (g_BudgetNameA)
                VirtualFree(g_BudgetNameA, 0, MEM_RELEASE);
            skip("no memory for the long name\n");
            return;
        }
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    RegisterClassW(&wc);
    if (bLoad)
    {
        g_BudgetSpin = 1;
        for (i = 0; i < 2; i++)
            spin[i] = CreateThread(NULL, 0, BudgetSpinner, NULL, 0, NULL);
    }
    for (i = 0; i < BUDGET_HOOKS; i++)
        hook[i] = (i & 1) ? SetWindowsHookExA(WH_CBT, BudgetCbtA, NULL, GetCurrentThreadId())
                          : SetWindowsHookExW(WH_CBT, BudgetCbtW, NULL, GetCurrentThreadId());
    g_BudgetCalled = 0;
    g_BudgetRan = 0;
    g_BudgetLeft = 0;
    Start = BudgetNow();
    hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), &g_BudgetRan);
    Elapsed = BudgetNow() - Start;
    Given = g_BudgetCalled;   /* hooks after the first that were given the long name */
    Ran = g_BudgetRan;
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (hwnd)
        DestroyWindow(hwnd);
    for (i = 0; i < BUDGET_HOOKS; i++)
        if (hook[i])
            UnhookWindowsHookEx(hook[i]);
    if (bLoad)
    {
        g_BudgetSpin = 0;
        for (i = 0; i < 2; i++)
            if (spin[i])
            {
                WaitForSingleObject(spin[i], 5000);
                CloseHandle(spin[i]);
            }
    }
    trace("%s, %s: %d hooks, %d called, the first leaves the name: %d hooks after it were given it in their form, the creation took %lu ms\n",
          bLoad ? "under load" : "alone", CaseNames[Case], BUDGET_HOOKS, Ran, Given, Elapsed);
    if (Case == BUDGET_LONG)
    {
        /* a name longer than the budget of one creation: every hook is still called, the ones after the budget with the strings as they are */
        ok(Ran == BUDGET_HOOKS, "%d of %d hooks were called for the name of %d characters\n", Ran, BUDGET_HOOKS, BUDGET_LONG_CHARS);
    }
    else if (Case == BUDGET_TERMINATED)
    {
        ok(Ran == BUDGET_HOOKS, "%d of %d hooks were called\n", Ran, BUDGET_HOOKS);
        ok(Given >= 1 && Given < BUDGET_HOOKS - 1, "%d of %d hooks after the first were given the name\n", Given, BUDGET_HOOKS - 1);
    }
    else if (Case == BUDGET_NOEND)
    {
        ok(Ran == BUDGET_HOOKS, "%d of %d hooks were called for the name that has no end\n", Ran, BUDGET_HOOKS);
    }
    else
    {
        ok(Ran == 1, "%d of %d hooks were called for the name that faults, expected only the first\n", Ran, BUDGET_HOOKS);
        ok(Given == 0, "%d of %d hooks after the first were given the name that faults\n", Given, BUDGET_HOOKS - 1);
    }
    ok(Elapsed < 5000, "the creation with a long name and a long chain took %lu ms\n", Elapsed);
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
    if (Case == BUDGET_TERMINATED || Case == BUDGET_LONG)
    {
        HeapFree(GetProcessHeap(), 0, g_BudgetNameW);
        HeapFree(GetProcessHeap(), 0, g_BudgetNameA);
    }
    else
    {
        VirtualFree(g_BudgetNameW, 0, MEM_RELEASE);
        VirtualFree(g_BudgetNameA, 0, MEM_RELEASE);
    }
}

static void TestChain(void)
{
    static const struct { int Id; HOOKPROC Proc[2]; const char *Name; } Kinds[] =
    {
        { WH_CBT, { ChainCbt0, ChainCbt1 }, "CBT" },
        { WH_CALLWNDPROC, { ChainCwp0, ChainCwp1 }, "CWP" },
        { WH_CALLWNDPROCRET, { ChainRet0, ChainRet1 }, "CWPRET" },
    };
    WNDCLASSW wc;
    ULONG k, Forms, Creator, slot, j;
    int i;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHAIN_CLS;
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed: %lu\n", GetLastError());

    for (k = 0; k < ARRAYSIZE(Kinds); k++)
        for (Forms = 0; Forms < 4; Forms++)
            for (Creator = 0; Creator < 2; Creator++)
            {
                HHOOK hook[2];
                HWND hwnd;

                g_SeenN[0] = g_SeenN[1] = 0;
                /* slot 0 is installed first (called last), slot 1 second (called first); bit 0 of Forms: slot 0 is ANSI, bit 1: slot 1 is ANSI */
                g_ChainSlotForm[0] = (Forms & 1) ? 2 : 1;
                g_ChainSlotForm[1] = (Forms & 2) ? 2 : 1;
                for (slot = 0; slot < 2; slot++)
                    hook[slot] = g_ChainSlotForm[slot] == 2 ? SetWindowsHookExA(Kinds[k].Id, Kinds[k].Proc[slot], NULL, GetCurrentThreadId())
                                                            : SetWindowsHookExW(Kinds[k].Id, Kinds[k].Proc[slot], NULL, GetCurrentThreadId());
                if (Creator)
                    hwnd = CreateWindowExA(0, "HcChainCls", "HcChainWin", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
                else
                    hwnd = CreateWindowExW(0, CHAIN_CLS, CHAIN_WIN, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
                ok(hwnd != NULL, "%s %lu %lu: CreateWindowEx failed: %lu\n", Kinds[k].Name, Forms, Creator, GetLastError());
                if (hwnd)
                    DestroyWindow(hwnd);
                for (slot = 0; slot < 2; slot++)
                    if (hook[slot])
                        UnhookWindowsHookEx(hook[slot]);
                for (slot = 0; slot < 2; slot++)
                {
                    ok(g_SeenN[slot] >= 1, "%s forms %lu creator %lu: hook %lu saw no creation data\n", Kinds[k].Name, Forms, Creator, slot);
                    for (j = 0; j < (ULONG)g_SeenN[slot]; j++)
                    {
                        ok(g_Seen[slot][j].Class == g_Seen[slot][j].Form,
                           "%s forms %lu creator %lu: hook %lu (%s) got the class name in form %d\n", Kinds[k].Name, Forms, Creator, slot,
                           g_Seen[slot][j].Form == 2 ? "ANSI" : "wide", g_Seen[slot][j].Class);
                        ok(g_Seen[slot][j].Name == g_Seen[slot][j].Form,
                           "%s forms %lu creator %lu: hook %lu (%s) got the window name in form %d\n", Kinds[k].Name, Forms, Creator, slot,
                           g_Seen[slot][j].Form == 2 ? "ANSI" : "wide", g_Seen[slot][j].Name);
                    }
                }
            }
    UnregisterClassW(CHAIN_CLS, GetModuleHandleW(NULL));
    TestChainThreadEnds();
    TestChainChanges();
    TestChainHighHandle();
    TestChainTwice();
    for (i = 0; i < 4; i++)
    {
        TestChainBudget(FALSE, i);
        TestChainBudget(TRUE, i);
    }
    TestSentCreate();
    TestSystemWindowNames();
}

START_TEST(NtUserCreateWindowHookClass)
{
    static const struct { int Id; HOOKPROC Proc; const char *Label; } Kinds[] =
    {
        { WH_CBT, CbtProc, "CBT" },
        { WH_CALLWNDPROC, CwpProc, "CWP" },
        { WH_CALLWNDPROCRET, CwpRetProc, "CWPRET" },
    };
    static WCHAR Wide[CLASS_CHARS + 1];
    WNDCLASSEXW wc;
    ULONG i, Mode;

    GetDesktopWindow();
    wcscpy(Wide, HOOK_CLASS);
    for (i = 9; i < CLASS_CHARS; i++)
        Wide[i] = L'x';
    g_Class.Length = CLASS_BYTES;
    g_Class.MaximumLength = CLASS_BYTES + 2;
    g_Class.bAnsi = 0;
    g_Class.Buffer = Wide;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = HOOK_CLASS;
    ok(RegisterClassExW(&wc) != 0, "RegisterClassEx failed: %lu\n", GetLastError());

    for (Mode = 0; Mode < 2; Mode++)
        for (i = 0; i < ARRAYSIZE(Kinds); i++)
        {
            char Label[32];

            sprintf(Label, "%s %s", Kinds[i].Label, Mode ? "ANSI" : "wide");
            Run(Kinds[i].Id, Kinds[i].Proc, Label, Mode, FALSE, Mode);
        }
    /* the class name has the form of the hook, whoever made the window (Windows 10, measured): an ANSI hook gets an ANSI name from the wide creator,
       a wide hook a wide name from the ANSI creator */
    for (i = 0; i < ARRAYSIZE(Kinds); i++)
    {
        char Label[48];

        sprintf(Label, "%s ANSI hook, wide creator", Kinds[i].Label);
        Run(Kinds[i].Id, Kinds[i].Proc, Label, TRUE, FALSE, FALSE);
        sprintf(Label, "%s wide hook, ANSI creator", Kinds[i].Label);
        Run(Kinds[i].Id, Kinds[i].Proc, Label, FALSE, FALSE, TRUE);
    }
    /* the thread ends inside the hook: nothing of the copy is left in the process */
    Run(WH_CBT, CbtProc, "CBT wide, thread ends in the hook", FALSE, TRUE, FALSE);
    Run(WH_CALLWNDPROC, CwpProc, "CWP wide, thread ends in the hook", FALSE, TRUE, FALSE);
    UnregisterClassW(HOOK_CLASS, GetModuleHandleW(NULL));
    TestChain();
}

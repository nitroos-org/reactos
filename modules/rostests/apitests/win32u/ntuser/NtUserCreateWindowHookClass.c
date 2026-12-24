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
 * with a wide hook and an ANSI creator with an ANSI hook.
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
static BOOL g_Ansi;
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

    hwnd = NtUserCreateWindowEx(g_Ansi ? WS_EX_SETANSICREATOR : 0, &g_Class, &g_Class, &g_Name, WS_POPUP, 0, 0, 10, 10,
                                NULL, NULL, GetModuleHandleW(NULL), 0, 0, NULL);
    if (hwnd)
        DestroyWindow(hwnd);
    if (hook)
        UnhookWindowsHookEx(hook);
    return hwnd != NULL;
}

static void Run(int Id, HOOKPROC Proc, const char *Label, BOOL Ansi, BOOL ExitInHook)
{
    HANDLE Thread;
    MEMORY_BASIC_INFORMATION mbi;
    DWORD Exit = 0;

    g_Id = Id;
    g_Proc = Proc;
    g_Ansi = Ansi;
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
            Run(Kinds[i].Id, Kinds[i].Proc, Label, Mode, FALSE);
        }
    /* the thread ends inside the hook: nothing of the copy is left in the process */
    Run(WH_CBT, CbtProc, "CBT wide, thread ends in the hook", FALSE, TRUE);
    Run(WH_CALLWNDPROC, CwpProc, "CWP wide, thread ends in the hook", FALSE, TRUE);
    UnregisterClassW(HOOK_CLASS, GetModuleHandleW(NULL));
}

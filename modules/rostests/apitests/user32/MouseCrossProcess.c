/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Mouse button messages for a child window chain that crosses processes
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Process A has a top-level window (optionally owned by a disabled window) with a child window. Process B (this
 * program started again) puts a child window into A's child, either created with the foreign parent or moved there
 * with SetParent, and a grandchild into that. A real click (SendInput) is made in the middle of B's grandchild.
 * Every message of the mouse family that each window of both processes gets is recorded in a shared table.
 *
 * Which messages the windows get in each variant is the table printed with trace(). Only the cells whose result
 * is plain (the clicked window of an enabled chain gets the button down and up) are checked with ok(); the others
 * (disabled owner, no-activate child) are only printed. None of the cells has been measured on Windows yet.
 * Process B is idle (it waits for input) in most cells and polls its queue every 20 ms in the others: a thread that
 * sleeps in a wait for input must be woken by a click on its window, which the polling one does not need. Without
 * an argument the cells marked Quick are run, with the argument "full" all of them.
 */

#include "precomp.h"

enum { W_ATOP, W_ACHILD, W_BCHILD, W_BGRAND, W_AOWNER, W_CCHILD, W_CGRAND, W_COUNT };
static const char *const WName[W_COUNT] = { "A.top", "A.child", "B.child", "B.grand", "A.owner", "C.child", "C.grand" };

typedef struct _REC
{
    BYTE who;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
    LRESULT res;
} REC;

typedef struct _SHARED
{
    volatile LONG count;
    HWND achild;        /* the parent for B's window (written by A) */
    HWND bchild, bgrand; /* written by B */
    HWND bpopup;         /* the window of B before it is moved into A's child (three processes, early order) */
    HWND cchild, cgrand; /* written by C */
    DWORD btid, ctid;
    REC rec[512];
} SHARED;

static SHARED *g_sh;

static BOOL Interesting(UINT msg)
{
    switch (msg)
    {
        case WM_NCHITTEST: case WM_MOUSEACTIVATE: case WM_SETCURSOR: case WM_PARENTNOTIFY:
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        case WM_NCLBUTTONDOWN: case WM_NCLBUTTONUP: case WM_NCRBUTTONDOWN: case WM_NCRBUTTONUP:
        case WM_CONTEXTMENU: case WM_CAPTURECHANGED:
            return TRUE;
    }
    return FALSE;
}

static LRESULT CALLBACK LogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT res = DefWindowProcW(hwnd, msg, wp, lp);

    if (g_sh && Interesting(msg))
    {
        LONG i = InterlockedIncrement(&g_sh->count) - 1;

        if (i < ARRAYSIZE(g_sh->rec))
        {
            g_sh->rec[i].who = (BYTE)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
            g_sh->rec[i].msg = msg;
            g_sh->rec[i].wp = wp;
            g_sh->rec[i].lp = lp;
            g_sh->rec[i].res = res;
        }
    }
    return res;
}

static void Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

static void RegisterClasses(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = LogProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = L"MouseCrossProcessWnd";
    RegisterClassW(&wc);
}

static HWND Make(int who, DWORD ex, DWORD style, int x, int y, int w, int h, HWND parent, HWND owner)
{
    HWND hwnd = CreateWindowExW(ex, L"MouseCrossProcessWnd", L"", style, x, y, w, h, parent ? parent : owner, NULL,
                                GetModuleHandleW(NULL), NULL);

    if (hwnd)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, who);
    return hwnd;
}

/* ---- process B ---- */

/* role 0: process B; role 1: process C, which makes its window a child of B's window.
   three: 0 two processes; 1 three processes, C joins after B is in A's child; 2 three processes, C joins the window of B
   before B moves it into A's child */
static int ChildProcess(DWORD parentPid, int mode, int noactivate, DWORD poll, int role, int three)
{
    char Name[64];
    HANDLE Map, Quit;
    HWND bchild = NULL, bgrand;
    DWORD ex = noactivate ? WS_EX_NOACTIVATE : 0, Start;
    MSG Msg;
    RECT rc;

    sprintf(Name, "Local\\MouseCrossProcess%lu", parentPid);
    Map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, Name);
    if (!Map)
        return 2;
    g_sh = MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(*g_sh));
    sprintf(Name, "Local\\MouseCrossProcessQuit%lu", parentPid);
    Quit = OpenEventA(SYNCHRONIZE, FALSE, Name);
    if (!g_sh || !Quit)
        return 3;
    RegisterClasses();
    GetClientRect(g_sh->achild, &rc);
    if (role == 1)
    {
        HWND parent = three == 1 ? g_sh->bchild : g_sh->bpopup, cchild, cgrand;

        cchild = Make(W_CCHILD, 0, WS_CHILD | WS_VISIBLE, 0, 0, rc.right, rc.bottom, parent, NULL);
        if (!cchild)
            return 5;
        cgrand = Make(W_CGRAND, 0, WS_CHILD | WS_VISIBLE, 0, 0, rc.right, rc.bottom, cchild, NULL);
        g_sh->ctid = GetCurrentThreadId();
        g_sh->cgrand = cgrand;
        g_sh->cchild = cchild;
    }
    else if (three == 2)
    {
        bchild = Make(W_BCHILD, ex, WS_POPUP, 0, 0, rc.right, rc.bottom, NULL, NULL);
        if (!bchild)
            return 4;
        g_sh->bpopup = bchild;
        Start = GetTickCount();
        while (!g_sh->cchild && GetTickCount() - Start < 15000)
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
            Sleep(10);
        }
        SetWindowLongW(bchild, GWL_STYLE, (GetWindowLongW(bchild, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
        SetParent(bchild, g_sh->achild);
        ShowWindow(bchild, SW_SHOWNA);
        g_sh->btid = GetCurrentThreadId();
        g_sh->bchild = bchild;
    }
    else
    {
        if (mode == 0)
            bchild = Make(W_BCHILD, ex, WS_CHILD | WS_VISIBLE, 0, 0, rc.right, rc.bottom, g_sh->achild, NULL);
        else
        {
            bchild = Make(W_BCHILD, ex, WS_POPUP, 0, 0, rc.right, rc.bottom, NULL, NULL);
            if (bchild)
            {
                SetWindowLongW(bchild, GWL_STYLE, (GetWindowLongW(bchild, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
                SetParent(bchild, g_sh->achild);
                ShowWindow(bchild, SW_SHOWNA);
            }
        }
        if (!bchild)
            return 4;
        bgrand = three ? NULL : Make(W_BGRAND, 0, WS_CHILD | WS_VISIBLE, 0, 0, rc.right, rc.bottom, bchild, NULL);
        g_sh->btid = GetCurrentThreadId();
        g_sh->bgrand = bgrand;
        g_sh->bchild = bchild; /* last: A waits for it */
    }

    for (;;)
    {
        DWORD Wait = MsgWaitForMultipleObjects(1, &Quit, FALSE, poll ? poll : 60000, QS_ALLINPUT);

        if (Wait == WAIT_OBJECT_0 || Wait == WAIT_FAILED)
            break;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    return 0;
}

/* ---- process A ---- */

typedef struct _CPCELL
{
    const char *Name;
    int OwnerDisabled, AActive, NoActivate, Mode, Button, Double, Poll;
    int Three;   /* 0: A and B; 1: A, B and C (C joins after B); 2: A, B and C (C joins before B moves into A) */
    int Checked; /* the result is plain enough to be tested without a measurement */
    int Quick;   /* in the default run (the whole table is run with the argument "full") */
    int Job;     /* process A is put under the job handle limit before the click (it stays there: keep this cell last) */
} CPCELL;

static const CPCELL g_Variants[] =
{
    { "plain, left (B idle)", 0, 1, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "plain, SetParent, left (B idle)", 0, 1, 0, 1, 0, 0, 0, 0, 1, 1 },
    { "plain, right (B idle)", 0, 1, 0, 0, 1, 0, 0, 0, 1, 1 },
    { "plain, double click (B idle)", 0, 1, 0, 0, 0, 1, 0, 0, 1, 1 },
    { "plain, A not active (B idle)", 0, 0, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "plain, no-activate child (B idle)", 0, 1, 1, 0, 0, 0, 0, 0, 0, 0 },
    { "plain, A not active, no-activate child (B idle)", 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
    { "disabled owner, A active (B idle)", 1, 1, 0, 0, 0, 0, 0, 0, 0, 1 },
    { "disabled owner, SetParent (B idle)", 1, 1, 0, 1, 0, 0, 0, 0, 0, 1 },
    { "disabled owner, A not active (B idle)", 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { "disabled owner, no-activate child (B idle)", 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 },
    { "disabled owner, no-activate, A not active (B idle)", 1, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
    { "disabled owner, right (B idle)", 1, 1, 0, 0, 1, 0, 0, 0, 0, 1 },
    { "disabled owner, double click (B idle)", 1, 1, 0, 0, 0, 1, 0, 0, 0, 0 },
    { "plain, left (B polls)", 0, 1, 0, 0, 0, 0, 20, 0, 0, 0 },
    { "plain, SetParent, left (B polls)", 0, 1, 0, 1, 0, 0, 20, 0, 0, 0 },
    { "plain, right (B polls)", 0, 1, 0, 0, 1, 0, 20, 0, 0, 0 },
    { "plain, double click (B polls)", 0, 1, 0, 0, 0, 1, 20, 0, 0, 0 },
    { "plain, A not active (B polls)", 0, 0, 0, 0, 0, 0, 20, 0, 0, 0 },
    { "plain, no-activate child (B polls)", 0, 1, 1, 0, 0, 0, 20, 0, 0, 0 },
    { "plain, A not active, no-activate child (B polls)", 0, 0, 1, 0, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, A active (B polls)", 1, 1, 0, 0, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, SetParent (B polls)", 1, 1, 0, 1, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, A not active (B polls)", 1, 0, 0, 0, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, no-activate child (B polls)", 1, 1, 1, 0, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, no-activate, A not active (B polls)", 1, 0, 1, 0, 0, 0, 20, 0, 0, 0 },
    { "disabled owner, right (B polls)", 1, 1, 0, 0, 1, 0, 20, 0, 0, 0 },
    { "disabled owner, double click (B polls)", 1, 1, 0, 0, 0, 1, 20, 0, 0, 0 },
    { "three processes, C joins after B, left (idle)", 0, 1, 0, 0, 0, 0, 0, 1, 1, 1 },
    { "three processes, C joins before B moves in, left (idle)", 0, 1, 0, 0, 0, 0, 0, 2, 0, 1 },
    { "three processes, C joins after B, disabled owner (idle)", 1, 1, 0, 0, 0, 0, 0, 1, 0, 0 },
    { "three processes, C joins before B moves in, disabled owner (idle)", 1, 1, 0, 0, 0, 0, 0, 2, 0, 0 },
    { "three processes, C joins after B, left (polls)", 0, 1, 0, 0, 0, 0, 20, 1, 0, 0 },
    { "three processes, C joins before B moves in, left (polls)", 0, 1, 0, 0, 0, 0, 20, 2, 0, 0 },
    { "A under the job handle limit, left (B idle)", 0, 1, 0, 0, 0, 0, 0, 0, 1, 1, 1 },
};

static void Click(const CPCELL *v, int x, int y)
{
    INPUT in[2] = { { INPUT_MOUSE }, { INPUT_MOUSE } };
    int n = v->Double ? 2 : 1, i;

    SetCursorPos(x, y);
    Pump(150);
    in[0].mi.dwFlags = v->Button ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    in[1].mi.dwFlags = v->Button ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    for (i = 0; i < n; i++)
    {
        SendInput(2, in, sizeof(INPUT));
        Pump(100);
    }
}

static const char *MsgName(UINT m)
{
    switch (m)
    {
        case WM_NCHITTEST: return "NCHITTEST";
        case WM_MOUSEACTIVATE: return "MOUSEACTIVATE";
        case WM_SETCURSOR: return "SETCURSOR";
        case WM_PARENTNOTIFY: return "PARENTNOTIFY";
        case WM_LBUTTONDOWN: return "LBUTTONDOWN";
        case WM_LBUTTONUP: return "LBUTTONUP";
        case WM_LBUTTONDBLCLK: return "LBUTTONDBLCLK";
        case WM_RBUTTONDOWN: return "RBUTTONDOWN";
        case WM_RBUTTONUP: return "RBUTTONUP";
        case WM_RBUTTONDBLCLK: return "RBUTTONDBLCLK";
        case WM_NCLBUTTONDOWN: return "NCLBUTTONDOWN";
        case WM_NCLBUTTONUP: return "NCLBUTTONUP";
        case WM_NCRBUTTONDOWN: return "NCRBUTTONDOWN";
        case WM_NCRBUTTONUP: return "NCRBUTTONUP";
        case WM_CONTEXTMENU: return "CONTEXTMENU";
        case WM_CAPTURECHANGED: return "CAPTURECHANGED";
    }
    return "?";
}

static int Count(int who, UINT msg)
{
    int i, n = 0, total = min((int)g_sh->count, (int)ARRAYSIZE(g_sh->rec));

    for (i = 0; i < total; i++)
        if (g_sh->rec[i].who == who && g_sh->rec[i].msg == msg)
            n++;
    return n;
}

static void Describe(const char *Tag, DWORD atid, DWORD btid)
{
    GUITHREADINFO ga = { sizeof(ga) }, gb = { sizeof(gb) };

    GetGUIThreadInfo(atid, &ga);
    GetGUIThreadInfo(btid, &gb);
    trace("  %s: fg=%p | A active=%p focus=%p capture=%p | B active=%p focus=%p capture=%p\n", Tag,
          GetForegroundWindow(), ga.hwndActive, ga.hwndFocus, ga.hwndCapture, gb.hwndActive, gb.hwndFocus, gb.hwndCapture);
}

static void RunVariant(const CPCELL *v, UINT idx)
{
    char Name[64], Path[MAX_PATH], CmdLine[MAX_PATH + 80];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi, Pi2;
    HANDLE Map, Quit;
    HWND tgt;
    int who;
    BOOL haveC = FALSE;
    HWND owner = NULL, top, child, other = NULL;
    DWORD Start, atid = GetCurrentThreadId();
    UINT downMsg = v->Button ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, upMsg = v->Button ? WM_RBUTTONUP : WM_LBUTTONUP;
    RECT rc;
    int x, y, i, total;

    sprintf(Name, "Local\\MouseCrossProcess%lu", GetCurrentProcessId());
    Map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED), Name);
    g_sh = MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED));
    ok(g_sh != NULL, "no shared table\n");
    if (!g_sh)
        return;
    memset(g_sh, 0, sizeof(*g_sh));
    sprintf(Name, "Local\\MouseCrossProcessQuit%lu", GetCurrentProcessId());
    Quit = CreateEventA(NULL, TRUE, FALSE, Name);

    owner = Make(W_AOWNER, 0, WS_POPUP | WS_VISIBLE, 600, 300, 200, 150, NULL, NULL);
    top = Make(W_ATOP, 0, WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, NULL, owner);
    child = Make(W_ACHILD, 0, WS_CHILD | WS_VISIBLE, 0, 0, 300, 200, top, NULL);
    other = Make(W_AOWNER, 0, WS_POPUP | WS_VISIBLE, 600, 500, 100, 100, NULL, NULL);
    ok(top && child && owner && other, "windows not created\n");
    if (!(top && child && owner && other))
        goto Done;
    g_sh->achild = child;
    if (v->OwnerDisabled)
        EnableWindow(owner, FALSE);
    SetForegroundWindow(v->AActive ? top : other);
    Pump(300);

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" MouseCrossProcess child %lu %d %d %d 0 %d", Path, GetCurrentProcessId(), v->Mode, v->NoActivate, v->Poll, v->Three);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        goto Done;
    }
    Start = GetTickCount();
    while (!(v->Three == 2 ? g_sh->bpopup : g_sh->bchild) && GetTickCount() - Start < 15000)
        Pump(20);
    ok((v->Three == 2 ? g_sh->bpopup : g_sh->bchild) != NULL, "%s: process B made no window\n", v->Name);
    if (!(v->Three == 2 ? g_sh->bpopup : g_sh->bchild))
        goto Kill;
    if (v->Three)
    {
        sprintf(CmdLine, "\"%s\" MouseCrossProcess child %lu %d %d %d 1 %d", Path, GetCurrentProcessId(), v->Mode, v->NoActivate, v->Poll, v->Three);
        if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi2))
        {
            skip("CreateProcess failed with %lu\n", GetLastError());
            goto Kill;
        }
        haveC = TRUE;
        Start = GetTickCount();
        while (!(g_sh->cgrand && g_sh->bchild) && GetTickCount() - Start < 15000)
            Pump(20);
        ok(g_sh->cgrand != NULL && g_sh->bchild != NULL, "%s: process C made no window\n", v->Name);
        if (!g_sh->cgrand || !g_sh->bchild)
            goto Kill;
    }
    Pump(500);
    ok(GetParent(g_sh->bchild) == child, "%s: B's child has parent %p, expected %p\n", v->Name, GetParent(g_sh->bchild), child);
    tgt = v->Three ? g_sh->cgrand : g_sh->bgrand;
    who = v->Three ? W_CGRAND : W_BGRAND;
    if (v->Three)
        ok(GetParent(g_sh->cchild) == g_sh->bchild, "%s: C's child has parent %p, expected %p\n", v->Name, GetParent(g_sh->cchild), g_sh->bchild);

    GetWindowRect(tgt, &rc);
    x = (rc.left + rc.right) / 2;
    y = (rc.top + rc.bottom) / 2;
    if (!v->Job)
        ok(WindowFromPoint((POINT){ x, y }) == tgt, "%s: window at the point is %p, expected %p\n", v->Name,
           WindowFromPoint((POINT){ x, y }), tgt);
    else
    {
        JOBOBJECT_BASIC_UI_RESTRICTIONS Ui = { JOB_OBJECT_UILIMIT_HANDLES };
        HANDLE Job = CreateJobObjectA(NULL, NULL);
        BOOL res;

        res = Job && SetInformationJobObject(Job, JobObjectBasicUIRestrictions, &Ui, sizeof(Ui)) &&
              AssignProcessToJobObject(Job, GetCurrentProcess());
        ok(res, "%s: the job was not set up, error %lu\n", v->Name, GetLastError());
        if (!res)
            goto Kill;
        trace("%s: IsWindow of the window of the other process: %d\n", v->Name, IsWindow(tgt));
    }
    g_sh->count = 0;
    Describe("before", atid, g_sh->btid);
    Click(v, x, y);
    Pump(300);
    Describe("after ", atid, g_sh->btid);

    total = min((int)g_sh->count, (int)ARRAYSIZE(g_sh->rec));
    trace("variant %u [%s]: %d recorded\n", idx, v->Name, total);
    for (i = 0; i < total; i++)
        trace("    %-8s %-14s wp=%p lp=%p -> %p\n", WName[g_sh->rec[i].who], MsgName(g_sh->rec[i].msg),
              (void *)g_sh->rec[i].wp, (void *)g_sh->rec[i].lp, (void *)g_sh->rec[i].res);
    if (v->Checked)
    {
        ok(Count(who, downMsg) + Count(who, downMsg + (WM_LBUTTONDBLCLK - WM_LBUTTONDOWN)) >= 1,
           "%s: the clicked window did not get the button down\n", v->Name);
        ok(Count(who, upMsg) >= 1, "%s: the clicked window did not get the button up\n", v->Name);
    }

Kill:
    SetEvent(Quit);
    if (WaitForSingleObject(Pi.hProcess, 10000) != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    if (haveC)
    {
        if (WaitForSingleObject(Pi2.hProcess, 10000) != WAIT_OBJECT_0)
            TerminateProcess(Pi2.hProcess, 1);
        CloseHandle(Pi2.hThread);
        CloseHandle(Pi2.hProcess);
    }
Done:
    if (child) DestroyWindow(child);
    if (top) DestroyWindow(top);
    if (other) DestroyWindow(other);
    if (owner) DestroyWindow(owner);
    UnmapViewOfFile(g_sh);
    g_sh = NULL;
    CloseHandle(Map);
    CloseHandle(Quit);
}

START_TEST(MouseCrossProcess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    UINT i;

    if (argc >= 9 && !strcmp(argv[2], "child"))
        ExitProcess(ChildProcess(strtoul(argv[3], NULL, 10), atoi(argv[4]), atoi(argv[5]), atoi(argv[6]), atoi(argv[7]), atoi(argv[8])));

    RegisterClasses();
    for (i = 0; i < ARRAYSIZE(g_Variants); i++)
    {
        if (g_Variants[i].Quick || (argc >= 3 && !strcmp(argv[2], "full")))
            RunVariant(&g_Variants[i], i);
    }
}

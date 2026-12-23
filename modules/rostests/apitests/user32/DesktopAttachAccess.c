/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a thread can do on a desktop with the access of its desktop handle
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (19045, 64 and 32 bit, standard user and administrator):
 * - SetThreadDesktop accepts a handle of any access, also none;
 * - a window is made only with DESKTOP_CREATEWINDOW on the thread's desktop handle (else ERROR_ACCESS_DENIED):
 *   a top-level window, a child of the desktop window, a child of another thread's window and a message-only
 *   window alike; a WS_CHILD window without a parent gets ERROR_ACCESS_DENIED without it, ERROR_TLW_WITH_WSCHILD
 *   with it;
 * - another thread of the process cannot close a thread's desktop handle (CloseDesktop: ERROR_BUSY, CloseHandle:
 *   ERROR_INVALID_HANDLE), and the thread still makes its window through it; after the thread has ended,
 *   CloseDesktop closes the handle and CloseHandle still fails with ERROR_INVALID_HANDLE; DuplicateHandle with
 *   DUPLICATE_CLOSE_SOURCE of the handle makes a copy and leaves the source open;
 * - CreateDesktop of an existing desktop gives exactly the access asked for, also where OpenDesktop is refused;
 * - EnumDesktopWindows with a desktop handle needs DESKTOP_READOBJECTS (else ERROR_ACCESS_DENIED), and lists the
 *   windows with it;
 * - EnumDesktops needs WINSTA_ENUMDESKTOPS on the window station handle (else ERROR_ACCESS_DENIED);
 * - a process starts on the desktop STARTUPINFO names only with DESKTOP_READOBJECTS and DESKTOP_WRITEOBJECTS there;
 *   DESKTOP_CREATEWINDOW is needed for its window only (TestStartAccess).
 * Only desktops of this test are used, and they are closed at the end.
 */

#include "precomp.h"
#include <sddl.h>
#include <aclapi.h>
#include <ndk/obfuncs.h>

#define DESKTOP_FULL (STANDARD_RIGHTS_REQUIRED | DESKTOP_ALL_ACCESS)

static char g_UserSid[200];
static int g_Seq;

static DWORD Granted(HANDLE h)
{
    OBJECT_BASIC_INFORMATION Info;

    if (!h || !NT_SUCCESS(NtQueryObject(h, ObjectBasicInformation, &Info, sizeof(Info), NULL)))
        return 0xffffffff;
    return Info.GrantedAccess;
}

static BOOL GetUserSid(void)
{
    HANDLE Token;
    BYTE Buf[256];
    DWORD Len;
    LPSTR Str = NULL;
    BOOL Ok = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (GetTokenInformation(Token, TokenUser, Buf, sizeof(Buf), &Len) &&
        ConvertSidToStringSidA(((TOKEN_USER *)Buf)->User.Sid, &Str))
    {
        lstrcpynA(g_UserSid, Str, sizeof(g_UserSid));
        LocalFree(Str);
        Ok = TRUE;
    }
    CloseHandle(Token);
    return Ok;
}

/* A desktop of this test whose DACL gives the user exactly Mask (the owner READ_CONTROL); the handle grants all */
static HDESK NewDesktop(DWORD Mask, char *Name)
{
    char Sddl[400];
    PSECURITY_DESCRIPTOR Sd = NULL;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    HDESK h;

    sprintf(Name, "DesktopAttachAccess-%lu-%d", GetCurrentProcessId(), ++g_Seq);
    sprintf(Sddl, "D:(A;;0x%lx;;;%s)(A;;0x20000;;;S-1-3-4)", Mask, g_UserSid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Sd, NULL))
        return NULL;
    Sa.lpSecurityDescriptor = Sd;
    h = CreateDesktopA(Name, NULL, NULL, 0, DESKTOP_FULL, &Sa);
    LocalFree(Sd);
    return h;
}

static HDESK Narrow(HDESK h, DWORD Access)
{
    HANDLE Out = NULL;

    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &Out, Access, FALSE, 0))
        return NULL;
    return (HDESK)Out;
}

typedef struct
{
    HDESK h;
    BOOL Set;
    BOOL OnIt;
    BOOL Window;
    DWORD Error;
} SET_ARGS;

static DWORD WINAPI SetThread(LPVOID p)
{
    SET_ARGS *a = p;
    HWND hwnd;

    a->Set = SetThreadDesktop(a->h);
    a->OnIt = (GetThreadDesktop(GetCurrentThreadId()) == a->h);
    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    a->Error = GetLastError();
    a->Window = (hwnd != NULL);
    if (hwnd)
        DestroyWindow(hwnd);
    return 0;
}

/* A thread on a desktop of this test through a narrowed handle: it gets there, and makes a top-level window only
   with DESKTOP_CREATEWINDOW */
static void TestCreateWindow(void)
{
    static const DWORD Masks[] =
    {
        0, DESKTOP_ENUMERATE, DESKTOP_READOBJECTS, DESKTOP_CREATEWINDOW, DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS,
        DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW, DESKTOP_FULL & ~DESKTOP_HOOKCONTROL,
        DESKTOP_FULL,
    };
    char Name[64];
    HDESK h = NewDesktop(DESKTOP_FULL, Name);
    unsigned i;

    ok(h != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (!h)
        return;

    for (i = 0; i < _countof(Masks); i++)
    {
        SET_ARGS a = { 0 };
        BOOL Want = (Masks[i] & DESKTOP_CREATEWINDOW) != 0;
        HANDLE t;

        a.h = Narrow(h, Masks[i]);
        ok(a.h != NULL, "access 0x%lx: DuplicateHandle failed (%lu)\n", Masks[i], GetLastError());
        if (!a.h)
            continue;
        ok(Granted(a.h) == Masks[i], "access 0x%lx: granted 0x%lx\n", Masks[i], Granted(a.h));
        t = CreateThread(NULL, 0, SetThread, &a, 0, NULL);
        ok(t != NULL, "CreateThread failed (%lu)\n", GetLastError());
        if (t)
        {
            ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "access 0x%lx: the thread did not end\n", Masks[i]);
            CloseHandle(t);
            ok(a.Set && a.OnIt, "access 0x%lx: SetThreadDesktop %d, on it %d\n", Masks[i], a.Set, a.OnIt);
            ok(a.Window == Want, "access 0x%lx: CreateWindowEx made a window: %d\n", Masks[i], a.Window);
            if (!Want)
                ok(a.Error == ERROR_ACCESS_DENIED, "access 0x%lx: error %lu\n", Masks[i], a.Error);
        }
        CloseDesktop(a.h);
    }
    CloseDesktop(h);
}

/* A thread that sits on a desktop through a given handle and makes one kind of window per request */
enum { OP_CHILD_OF_DESKTOP = 1, OP_CHILD_OF_ARG, OP_MESSAGE_ONLY, OP_TOP_LEVEL, OP_CHILD_NO_PARENT, OP_END };

typedef struct
{
    HDESK h;
    HANDLE Go;
    HANDLE Done;
    int Op;
    HWND Arg;
    BOOL Set;
    BOOL Window;
    BOOL ParentIsDesktop;
    DWORD Error;
} WORKER;

static DWORD WINAPI WorkerThread(LPVOID p)
{
    WORKER *w = p;
    HWND hwnd;

    w->Set = SetThreadDesktop(w->h);
    SetEvent(w->Done);
    for (;;)
    {
        if (WaitForSingleObject(w->Go, 10000) != WAIT_OBJECT_0 || w->Op == OP_END)
            break;
        SetLastError(0xdeadbeef);
        if (w->Op == OP_CHILD_OF_DESKTOP)
            hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_CHILD, 0, 0, 10, 10, GetDesktopWindow(),
                                   NULL, NULL, NULL);
        else if (w->Op == OP_CHILD_OF_ARG)
            hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_CHILD, 0, 0, 10, 10, w->Arg, NULL, NULL,
                                   NULL);
        else if (w->Op == OP_MESSAGE_ONLY)
            hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
        else if (w->Op == OP_CHILD_NO_PARENT)
            hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_CHILD, 0, 0, 10, 10, NULL, NULL, NULL,
                                   NULL);
        else
            hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL,
                                   NULL);
        w->Error = hwnd ? 0 : GetLastError();
        w->Window = (hwnd != NULL);
        w->ParentIsDesktop = hwnd && GetAncestor(hwnd, GA_PARENT) == GetDesktopWindow();
        if (hwnd)
            DestroyWindow(hwnd);
        SetEvent(w->Done);
    }
    return 0;
}

static HANDLE StartWorker(WORKER *w, HDESK h)
{
    HANDLE t;

    ZeroMemory(w, sizeof(*w));
    w->h = h;
    w->Go = CreateEventA(NULL, FALSE, FALSE, NULL);
    w->Done = CreateEventA(NULL, FALSE, FALSE, NULL);
    t = CreateThread(NULL, 0, WorkerThread, w, 0, NULL);
    ok(t != NULL, "CreateThread failed (%lu)\n", GetLastError());
    if (t)
        ok(WaitForSingleObject(w->Done, 10000) == WAIT_OBJECT_0, "the thread did not start\n");
    return t;
}

static BOOL Run(WORKER *w, int Op, HWND Arg)
{
    w->Op = Op;
    w->Arg = Arg;
    w->Window = FALSE;
    w->Error = 0;
    SetEvent(w->Go);
    return WaitForSingleObject(w->Done, 10000) == WAIT_OBJECT_0;
}

static void EndWorker(WORKER *w, HANDLE t)
{
    if (t)
    {
        w->Op = OP_END;
        SetEvent(w->Go);
        ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "the thread did not end\n");
        CloseHandle(t);
    }
    CloseHandle(w->Go);
    CloseHandle(w->Done);
}

typedef struct
{
    HDESK h;
    HWND hwnd;
    HANDLE Ready;
} PARENT_ARGS;

/* Another thread of the process on the same desktop, which owns the parent window of a child */
static DWORD WINAPI ParentThread(LPVOID p)
{
    PARENT_ARGS *a = p;
    MSG msg;

    if (SetThreadDesktop(a->h))
        a->hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess parent", WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                                  NULL, NULL);
    SetEvent(a->Ready);
    if (!a->hwnd)
        return 0;
    while (GetMessageA(&msg, NULL, 0, 0) > 0)
        DispatchMessageA(&msg);
    DestroyWindow(a->hwnd);
    return 0;
}

/* Every kind of window needs DESKTOP_CREATEWINDOW on the thread's desktop handle. Measured: with no access a child
   of the desktop window, a child of another thread's window, a message-only and a top-level window are refused with
   ERROR_ACCESS_DENIED; with DESKTOP_CREATEWINDOW alone and with all access they are made, the child of the desktop
   window with the desktop window as its parent. A WS_CHILD window without a parent is never made: the access is
   checked first (no access: ERROR_ACCESS_DENIED), then the style (ERROR_TLW_WITH_WSCHILD) */
static void TestWindowKinds(void)
{
    static const DWORD Masks[] = { 0, DESKTOP_CREATEWINDOW, DESKTOP_FULL };
    static const struct { int Op; const char *Name; } Kinds[] =
    {
        { OP_CHILD_OF_DESKTOP, "child of the desktop window" },
        { OP_CHILD_OF_ARG, "child of another thread's window" },
        { OP_MESSAGE_ONLY, "message-only window" },
        { OP_TOP_LEVEL, "top-level window" },
        { OP_CHILD_NO_PARENT, "WS_CHILD window without a parent" },
    };
    char Name[64];
    HDESK h = NewDesktop(DESKTOP_FULL, Name);
    PARENT_ARGS P = { 0 };
    HANDLE pt = NULL;
    DWORD ptid = 0;
    unsigned i, k;

    ok(h != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (!h)
        return;
    P.h = Narrow(h, DESKTOP_FULL);
    P.Ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (P.h && P.Ready)
        pt = CreateThread(NULL, 0, ParentThread, &P, 0, &ptid);
    ok(pt != NULL && WaitForSingleObject(P.Ready, 10000) == WAIT_OBJECT_0 && P.hwnd != NULL,
       "the parent window was not made (%lu)\n", GetLastError());

    for (i = 0; i < _countof(Masks); i++)
    {
        WORKER w;
        HDESK n = Narrow(h, Masks[i]);
        HANDLE t;
        BOOL Want = (Masks[i] & DESKTOP_CREATEWINDOW) != 0;

        ok(n != NULL, "access 0x%lx: DuplicateHandle failed (%lu)\n", Masks[i], GetLastError());
        if (!n)
            continue;
        t = StartWorker(&w, n);
        ok(w.Set, "access 0x%lx: SetThreadDesktop failed\n", Masks[i]);
        for (k = 0; t && w.Set && k < _countof(Kinds); k++)
        {
            if (Kinds[k].Op == OP_CHILD_OF_ARG && !P.hwnd)
                continue;
            if (!Run(&w, Kinds[k].Op, P.hwnd))
            {
                ok(0, "access 0x%lx, %s: no answer\n", Masks[i], Kinds[k].Name);
                break;
            }
            if (Kinds[k].Op == OP_CHILD_NO_PARENT)
            {
                ok(!w.Window, "access 0x%lx, %s: made\n", Masks[i], Kinds[k].Name);
                ok(w.Error == (Want ? ERROR_TLW_WITH_WSCHILD : ERROR_ACCESS_DENIED), "access 0x%lx, %s: error %lu\n",
                   Masks[i], Kinds[k].Name, w.Error);
                continue;
            }
            ok(w.Window == Want, "access 0x%lx, %s: made %d, error %lu\n", Masks[i], Kinds[k].Name, w.Window,
               w.Error);
            if (!Want)
                ok(w.Error == ERROR_ACCESS_DENIED, "access 0x%lx, %s: error %lu\n", Masks[i], Kinds[k].Name, w.Error);
            if (Want && Kinds[k].Op == OP_CHILD_OF_DESKTOP)
                ok(w.ParentIsDesktop, "access 0x%lx: the parent is not the desktop window\n", Masks[i]);
        }
        EndWorker(&w, t);
        CloseDesktop(n);
    }

    if (pt)
    {
        PostThreadMessageA(ptid, WM_QUIT, 0, 0);
        ok(WaitForSingleObject(pt, 10000) == WAIT_OBJECT_0, "the parent thread did not end\n");
        CloseHandle(pt);
    }
    if (P.Ready) CloseHandle(P.Ready);
    if (P.h) CloseDesktop(P.h);
    CloseDesktop(h);
}

/* A WS_CHILD window without a parent is refused. Another thread of the process cannot close a thread's desktop
   handle: measured, CloseDesktop fails with ERROR_BUSY and CloseHandle with ERROR_INVALID_HANDLE, and the thread
   then makes its window through the handle. After the thread has ended, CloseDesktop closes the handle, while
   CloseHandle of a handle that was a thread's desktop still fails with ERROR_INVALID_HANDLE. DuplicateHandle with
   DUPLICATE_CLOSE_SOURCE of a thread's desktop handle succeeds and makes a copy, the source stays open and the
   thread still makes its window */
static void TestCloseThreadDesktop(void)
{
    char Name[64];
    HDESK x = NewDesktop(DESKTOP_FULL, Name), hA = NULL, hB = NULL, hC = NULL;
    HANDLE Copy = NULL;
    WORKER w;
    HANDLE t;
    HWND hwnd;
    BOOL r;
    DWORD e;

    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_CHILD, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd == NULL, "a WS_CHILD window without a parent was made\n");
    if (hwnd)
        DestroyWindow(hwnd);

    ok(x != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (!x)
        return;
    hA = Narrow(x, DESKTOP_CREATEWINDOW);
    ok(hA != NULL, "DuplicateHandle failed (%lu)\n", GetLastError());
    if (!hA)
        goto done;
    t = StartWorker(&w, hA);
    ok(w.Set, "SetThreadDesktop failed\n");

    SetLastError(0xdeadbeef);
    r = CloseDesktop(hA);
    e = GetLastError();
    ok(!r && e == ERROR_BUSY, "CloseDesktop from another thread returned %d, error %lu\n", r, e);
    if (r)
        hA = NULL;
    else
    {
        SetLastError(0xdeadbeef);
        r = CloseHandle(hA);
        e = GetLastError();
        ok(!r && e == ERROR_INVALID_HANDLE, "CloseHandle from another thread returned %d, error %lu\n", r, e);
        if (r)
            hA = NULL;
    }

    if (t && w.Set)
    {
        ok(Run(&w, OP_TOP_LEVEL, NULL), "no answer\n");
        ok(w.Window, "no window after the close (error %lu)\n", w.Error);
    }
    EndWorker(&w, t);

    if (hA)
    {
        r = CloseDesktop(hA);
        ok(r, "CloseDesktop after the thread ended failed (%lu)\n", GetLastError());
    }

    /* CloseHandle of a handle that was the desktop of a thread that has ended */
    hB = Narrow(x, DESKTOP_CREATEWINDOW);
    ok(hB != NULL, "DuplicateHandle failed (%lu)\n", GetLastError());
    if (hB)
    {
        t = StartWorker(&w, hB);
        ok(w.Set, "SetThreadDesktop failed\n");
        EndWorker(&w, t);
        SetLastError(0xdeadbeef);
        r = CloseHandle(hB);
        e = GetLastError();
        ok(!r && e == ERROR_INVALID_HANDLE, "CloseHandle after the thread ended returned %d, error %lu\n", r, e);
        if (!r)
        {
            /* Windows: not measured */
            r = CloseDesktop(hB);
            trace("CloseDesktop after the refused CloseHandle: %d (%lu)\n", r, r ? 0 : GetLastError());
        }
    }

    /* DuplicateHandle with DUPLICATE_CLOSE_SOURCE of a live thread's desktop handle */
    hC = Narrow(x, DESKTOP_CREATEWINDOW);
    ok(hC != NULL, "DuplicateHandle failed (%lu)\n", GetLastError());
    if (hC)
    {
        t = StartWorker(&w, hC);
        ok(w.Set, "SetThreadDesktop failed\n");
        SetLastError(0xdeadbeef);
        r = DuplicateHandle(GetCurrentProcess(), hC, GetCurrentProcess(), &Copy, 0, FALSE,
                            DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
        e = GetLastError();
        ok(r, "DuplicateHandle with DUPLICATE_CLOSE_SOURCE failed (%lu)\n", e);
        ok(Copy != NULL && Copy != (HANDLE)hC, "copy %p, source %p\n", Copy, hC);
        ok(Granted(hC) == DESKTOP_CREATEWINDOW, "the source is not open any more (0x%lx)\n", Granted(hC));
        if (t && w.Set)
        {
            ok(Run(&w, OP_TOP_LEVEL, NULL), "no answer\n");
            ok(w.Window, "no window after the duplication (error %lu)\n", w.Error);
        }
        EndWorker(&w, t);
        if (Copy && Copy != (HANDLE)hC)
            CloseDesktop(hC);
        if (Copy)
            CloseDesktop((HDESK)Copy);
    }
done:
    CloseDesktop(x);
}

/* Many handles that were the desktop of a thread that has ended: each one still closes, through CloseHandle or,
   where that is refused, through CloseDesktop. How many of them refuse CloseHandle is not measured on Windows
   (it is 1 and 2 in the cells); ours keeps at most 64 refused, the rest close with CloseHandle. Traced only */
static void TestManyEndedThreads(void)
{
    char Name[64];
    HDESK x = NewDesktop(DESKTOP_FULL, Name), h[80];
    WORKER w;
    HANDLE t;
    int i, n, Refused = 0, Closed = 0;
    BOOL r;
    DWORD e;

    ok(x != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (!x)
        return;
    for (i = 0; i < (int)ARRAYSIZE(h); i++)
    {
        h[i] = Narrow(x, DESKTOP_CREATEWINDOW);
        if (!h[i])
            break;
        t = StartWorker(&w, h[i]);
        if (!t || !w.Set)
        {
            EndWorker(&w, t);
            CloseDesktop(h[i]);
            break;
        }
        EndWorker(&w, t);
    }
    ok(i == (int)ARRAYSIZE(h), "only %d of %d handles given to a thread\n", i, (int)ARRAYSIZE(h));

    n = i;
    while (i-- > 0)
    {
        SetLastError(0xdeadbeef);
        r = CloseHandle(h[i]);
        e = GetLastError();
        if (r)
        {
            Closed++;
            continue;
        }
        ok(e == ERROR_INVALID_HANDLE, "CloseHandle failed with %lu\n", e);
        Refused++;
        r = CloseDesktop(h[i]);
        ok(r, "CloseDesktop of a handle CloseHandle refused failed (%lu)\n", GetLastError());
        if (r)
            Closed++;
    }
    ok(Closed == n, "%d of %d handles closed\n", Closed, n);
    trace("handles of ended threads: %d refused CloseHandle (Windows: not measured), %d closed\n", Refused, Closed);
    CloseDesktop(x);
}

static void TestCreateExisting(void)
{
    char Name[64];
    HDESK h, o, c;
    DWORD e;

    /* OpenDesktop adds DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS; CreateDesktop of the existing desktop does not */
    h = NewDesktop(DESKTOP_FULL, Name);
    ok(h != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (h)
    {
        o = OpenDesktopA(Name, 0, FALSE, DESKTOP_ENUMERATE);
        c = CreateDesktopA(Name, NULL, NULL, 0, DESKTOP_ENUMERATE, NULL);
        ok(o != NULL && c != NULL, "open %p create %p (%lu)\n", o, c, GetLastError());
        ok(Granted(o) == (DESKTOP_ENUMERATE | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS), "open granted 0x%lx\n",
           Granted(o));
        ok(Granted(c) == DESKTOP_ENUMERATE, "create of the existing desktop granted 0x%lx\n", Granted(c));
        if (o) CloseDesktop(o);
        if (c) CloseDesktop(c);
        CloseDesktop(h);
    }

    /* The user may only enumerate it: OpenDesktop is refused, CreateDesktop of it gives what was asked */
    h = NewDesktop(DESKTOP_ENUMERATE, Name);
    ok(h != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (h)
    {
        SetLastError(0xdeadbeef);
        o = OpenDesktopA(Name, 0, FALSE, DESKTOP_ENUMERATE);
        e = GetLastError();
        ok(o == NULL && e == ERROR_ACCESS_DENIED, "open %p error %lu\n", o, e);
        c = CreateDesktopA(Name, NULL, NULL, 0, DESKTOP_ENUMERATE, NULL);
        ok(c != NULL && Granted(c) == DESKTOP_ENUMERATE, "create of the existing desktop %p granted 0x%lx (%lu)\n",
           c, Granted(c), GetLastError());
        if (o) CloseDesktop(o);
        if (c) CloseDesktop(c);
        CloseDesktop(h);
    }
}

static BOOL CALLBACK CountWindow(HWND hwnd, LPARAM lParam)
{
    (*(int *)lParam)++;
    return TRUE;
}

/* EnumDesktopWindows of the thread's own desktop through narrowed handles: it needs DESKTOP_READOBJECTS. Measured:
   ERROR_ACCESS_DENIED without it; the windows listed with DESKTOP_READOBJECTS alone, with DESKTOP_READOBJECTS |
   DESKTOP_ENUMERATE and with DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW */
static void TestEnumDesktopWindows(void)
{
    static const struct { DWORD Access; BOOL Ok; } Cases[] =
    {
        { 0, FALSE },
        { DESKTOP_ENUMERATE, FALSE },
        { DESKTOP_CREATEWINDOW, FALSE },
        { DESKTOP_READOBJECTS, TRUE },
        { DESKTOP_READOBJECTS | DESKTOP_ENUMERATE, TRUE },
        { DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW, TRUE },
    };
    HDESK Own = GetThreadDesktop(GetCurrentThreadId()), h;
    HWND hwnd;
    unsigned i;
    BOOL r;
    DWORD e;
    int n;

    /* one window of ours, so that the desktop has a window to list */
    hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    for (i = 0; i < _countof(Cases); i++)
    {
        h = Narrow(Own, Cases[i].Access);
        ok(h != NULL, "access 0x%lx: DuplicateHandle failed (%lu)\n", Cases[i].Access, GetLastError());
        if (!h)
            continue;
        n = 0;
        SetLastError(0xdeadbeef);
        r = EnumDesktopWindows(h, CountWindow, (LPARAM)&n);
        e = GetLastError();
        if (!Cases[i].Ok)
            ok(!r && n == 0 && e == ERROR_ACCESS_DENIED, "access 0x%lx: EnumDesktopWindows returned %d, %d windows, "
               "error %lu\n", Cases[i].Access, r, n, e);
        else
            ok(r && n > 0, "access 0x%lx: EnumDesktopWindows returned %d (%lu), %d windows\n", Cases[i].Access, r, e,
               n);
        CloseDesktop(h);
    }
    if (hwnd)
        DestroyWindow(hwnd);
}

static BOOL CALLBACK CountDesktop(LPSTR Name, LPARAM lParam)
{
    (*(int *)lParam)++;
    return TRUE;
}

/* EnumDesktops through duplicates of the process window station: it needs WINSTA_ENUMDESKTOPS */
static void TestEnumDesktops(void)
{
    static const struct { DWORD Access; BOOL Ok; } Cases[] =
    {
        { 0, FALSE },
        { READ_CONTROL, FALSE },
        { WINSTA_ENUMDESKTOPS, TRUE },
    };
    HWINSTA Station = GetProcessWindowStation();
    HANDLE h;
    unsigned i;
    BOOL r;
    DWORD e;
    int n;

    for (i = 0; i < _countof(Cases); i++)
    {
        h = NULL;
        ok(DuplicateHandle(GetCurrentProcess(), Station, GetCurrentProcess(), &h, Cases[i].Access, FALSE, 0),
           "access 0x%lx: DuplicateHandle failed (%lu)\n", Cases[i].Access, GetLastError());
        if (!h)
            continue;
        n = 0;
        SetLastError(0xdeadbeef);
        r = EnumDesktopsA((HWINSTA)h, CountDesktop, (LPARAM)&n);
        e = GetLastError();
        ok(r == Cases[i].Ok, "access 0x%lx: EnumDesktops returned %d (%lu), %d desktops\n", Cases[i].Access, r, e, n);
        if (Cases[i].Ok)
            ok(n > 0, "access 0x%lx: no desktop listed\n", Cases[i].Access);
        else
            ok(n == 0 && e == ERROR_ACCESS_DENIED, "access 0x%lx: %d desktops, error %lu\n", Cases[i].Access, n, e);
        CloseWindowStation((HWINSTA)h);
    }
}

/* ---- the access a process needs on its desktop to start there ---- */

/* the child: a top-level window on its own desktop */
static int StartChild(void)
{
    HWND h = CreateWindowExA(0, "STATIC", "DesktopAttachAccess child", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);

    if (h)
        DestroyWindow(h);
    return h ? 0 : 2;
}

static HANDLE LowToken(void)
{
    HANDLE Tok = NULL, Dup = NULL;
    PSID Low = NULL;
    TOKEN_MANDATORY_LABEL Tml;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY |
                          TOKEN_ADJUST_DEFAULT, &Tok))
        return NULL;
    if (DuplicateTokenEx(Tok, 0, NULL, SecurityImpersonation, TokenPrimary, &Dup) &&
        ConvertStringSidToSidA("S-1-16-4096", &Low))
    {
        Tml.Label.Attributes = SE_GROUP_INTEGRITY;
        Tml.Label.Sid = Low;
        if (!SetTokenInformation(Dup, TokenIntegrityLevel, &Tml, sizeof(Tml) + GetLengthSid(Low)))
        {
            CloseHandle(Dup);
            Dup = NULL;
        }
    }
    if (Low)
        LocalFree(Low);
    CloseHandle(Tok);
    return Dup;
}

/* the exit code of a child started on the desktop Name with Token (NULL: this process's), 0xdead if it hung */
static DWORD RunChild(const char *Name, HANDLE Token)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char Self[MAX_PATH], Cmd[MAX_PATH + 64], Desk[128];
    DWORD Code = 0xffffffff;
    BOOL r;

    GetModuleFileNameA(NULL, Self, MAX_PATH);
    sprintf(Cmd, "\"%s\" DesktopAttachAccess startchild", Self);
    sprintf(Desk, "WinSta0\\%s", Name);
    si.lpDesktop = Desk;
    if (Token)
        r = CreateProcessAsUserA(Token, NULL, Cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    else
        r = CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    if (!r)
    {
        ok(0, "%s: the child was not created (%lu)\n", Name, GetLastError());
        return Code;
    }
    if (WaitForSingleObject(pi.hProcess, 20000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 0xdead);
    WaitForSingleObject(pi.hProcess, 5000);
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return Code;
}

/* Measured on Windows (10.0.19045, x64 and x86, admin and standard user): a process starts on a desktop named in
 * STARTUPINFO only when it gets DESKTOP_READOBJECTS and DESKTOP_WRITEOBJECTS there; otherwise it ends with
 * STATUS_DLL_INIT_FAILED (admin). DESKTOP_CREATEWINDOW is needed only for its window: with 0x81 it starts and its
 * window is refused (the child's exit code 2). A Low process gets no write access to a desktop without a Low label.
 * The child of this process's own token is called "own" below (the cell's Medium child ran the same way).
 * For a standard user Windows shows the error of a refused child in a box and the child waits on it, so on Windows
 * the refused cases run only elevated; here a refused child ends with the status for every account. */
#define START_REFUSED 0xC0000142 /* STATUS_DLL_INIT_FAILED */
#define START_NO_WINDOW 2        /* started, CreateWindow refused (StartChild) */
static BOOL IsElevated(void)
{
    TOKEN_ELEVATION Elevation = { 0 };
    HANDLE Token;
    DWORD Size;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (!GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size))
        Elevation.TokenIsElevated = 0;
    CloseHandle(Token);
    return Elevation.TokenIsElevated != 0;
}

static void TestStartAccess(void)
{
    static const struct
    {
        DWORD Mask;
        BOOL LowLabel;
        DWORD LowCode;
        DWORD OwnCode;
    } Cases[] =
    {
        { 0x0,      FALSE, START_REFUSED,   START_REFUSED   },
        { 0x3,      FALSE, START_REFUSED,   START_REFUSED   },
        { 0x43,     FALSE, START_REFUSED,   START_REFUSED   },
        { 0x81,     FALSE, START_REFUSED,   START_NO_WINDOW },
        { 0x82,     FALSE, START_REFUSED,   START_REFUSED   },
        { 0x83,     FALSE, START_REFUSED,   0               },
        { 0xf01ff,  FALSE, START_REFUSED,   0               },
        { 0x3,      TRUE,  START_REFUSED,   START_REFUSED   },
        { 0x43,     TRUE,  START_REFUSED,   START_REFUSED   },
        { 0x81,     TRUE,  START_NO_WINDOW, START_NO_WINDOW },
        { 0x83,     TRUE,  0,               0               },
        { 0xf01ff,  TRUE,  0,               0               },
    };
    HANDLE Low = LowToken();
    UINT OldMode;
    unsigned i;
    BOOL RunRefused = is_reactos() || IsElevated();
    DWORD Start = GetTickCount();

    if (!Low)
    {
        skip("no Low token (%lu)\n", GetLastError());
        return;
    }
    if (!RunRefused)
        skip("not elevated on Windows: the refused children would wait on an error box\n");
    /* the children inherit it: a child that cannot start must not wait on an error box */
    OldMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        char Name[64], Sddl[400];
        PSECURITY_DESCRIPTOR Sd = NULL;
        SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
        HDESK h;
        DWORD Code;

        sprintf(Name, "DesktopAttachAccess-%lu-%d", GetCurrentProcessId(), ++g_Seq);
        if (Cases[i].Mask)
            sprintf(Sddl, "D:(A;;0x%lx;;;%s)(A;;0x%lx;;;SY)%s", Cases[i].Mask, g_UserSid, (DWORD)DESKTOP_FULL,
                    Cases[i].LowLabel ? "S:(ML;;NW;;;LW)" : "");
        else
            sprintf(Sddl, "D:(A;;0x%lx;;;SY)%s", (DWORD)DESKTOP_FULL, Cases[i].LowLabel ? "S:(ML;;NW;;;LW)" : "");
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Sd, NULL))
        {
            ok(0, "mask 0x%lx: no security descriptor (%lu)\n", Cases[i].Mask, GetLastError());
            continue;
        }
        Sa.lpSecurityDescriptor = Sd;
        h = CreateDesktopA(Name, NULL, NULL, 0, DESKTOP_FULL, &Sa);
        LocalFree(Sd);
        ok(h != NULL, "mask 0x%lx label %d: CreateDesktop failed (%lu)\n", Cases[i].Mask, Cases[i].LowLabel,
           GetLastError());
        if (!h)
            continue;

        if (RunRefused || Cases[i].LowCode != START_REFUSED)
        {
            Code = RunChild(Name, Low);
            ok(Code == Cases[i].LowCode, "mask 0x%lx label %d: Low child exit 0x%lx, expected 0x%lx\n", Cases[i].Mask,
               Cases[i].LowLabel, Code, Cases[i].LowCode);
        }
        if (RunRefused || Cases[i].OwnCode != START_REFUSED)
        {
            Code = RunChild(Name, NULL);
            ok(Code == Cases[i].OwnCode, "mask 0x%lx label %d: own child exit 0x%lx, expected 0x%lx\n", Cases[i].Mask,
               Cases[i].LowLabel, Code, Cases[i].OwnCode);
        }
        CloseDesktop(h);
    }
    SetErrorMode(OldMode);
    CloseHandle(Low);
    trace("start access cases: %lu ms\n", GetTickCount() - Start);
}

START_TEST(DesktopAttachAccess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 3 && !strcmp(argv[2], "startchild"))
        ExitProcess(StartChild());

    if (!GetUserSid())
    {
        skip("no user SID (%lu)\n", GetLastError());
        return;
    }
    TestCreateWindow();
    TestWindowKinds();
    TestCloseThreadDesktop();
    TestManyEndedThreads();
    TestCreateExisting();
    TestEnumDesktopWindows();
    TestEnumDesktops();
    TestStartAccess();
}

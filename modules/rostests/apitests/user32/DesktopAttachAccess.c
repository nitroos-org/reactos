/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a thread can do on a desktop with the access of its desktop handle
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (19045, 64 and 32 bit, standard user and administrator):
 * - SetThreadDesktop accepts a handle of any access, also none;
 * - a top-level window is made only with DESKTOP_CREATEWINDOW on the thread's desktop handle (else
 *   ERROR_ACCESS_DENIED);
 * - CreateDesktop of an existing desktop gives exactly the access asked for, also where OpenDesktop is refused;
 * - EnumDesktopWindows with a desktop handle needs DESKTOP_READOBJECTS (else ERROR_ACCESS_DENIED);
 * - EnumDesktops needs WINSTA_ENUMDESKTOPS on the window station handle (else ERROR_ACCESS_DENIED).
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

typedef struct
{
    HDESK h;
    HANDLE Go;
    HANDLE Ready;
    BOOL Set;
    BOOL Window;
    DWORD Error;
    BOOL Hook;
    DWORD HookError;
} REUSE_ARGS;

static LRESULT CALLBACK GetMsgHook(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static DWORD WINAPI ReuseThread(LPVOID p)
{
    REUSE_ARGS *a = p;
    HWND hwnd;
    HHOOK hook;

    a->Set = SetThreadDesktop(a->h);
    SetEvent(a->Ready);
    if (WaitForSingleObject(a->Go, 10000) != WAIT_OBJECT_0)
        return 0;
    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    a->Error = GetLastError();
    a->Window = (hwnd != NULL);
    if (hwnd)
        DestroyWindow(hwnd);
    SetLastError(0xdeadbeef);
    hook = SetWindowsHookExA(WH_GETMESSAGE, GetMsgHook, NULL, GetCurrentThreadId());
    a->HookError = GetLastError();
    a->Hook = (hook != NULL);
    if (hook)
        UnhookWindowsHookEx(hook);
    return 0;
}

/* A WS_CHILD window without a parent is refused, with any access; and a thread whose desktop handle (without
   DESKTOP_CREATEWINDOW) was closed by another thread, the handle value now naming another desktop with full access,
   does not get a top-level window or a hook through it (Windows: not measured) */
static void TestReusedHandle(void)
{
    char NameX[64], NameY[64];
    HDESK x = NewDesktop(DESKTOP_FULL, NameX), y = NewDesktop(DESKTOP_FULL, NameY), y2 = NULL;
    REUSE_ARGS a = { 0 };
    HANDLE t;
    HWND hwnd;
    BOOL Closed = FALSE;

    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExA(0, "STATIC", "DesktopAttachAccess", WS_CHILD, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd == NULL, "a WS_CHILD window without a parent was made\n");
    if (hwnd)
        DestroyWindow(hwnd);

    ok(x != NULL && y != NULL, "CreateDesktop failed (%lu)\n", GetLastError());
    if (!x || !y)
        goto done;
    a.h = Narrow(x, 0);
    a.Go = CreateEventA(NULL, TRUE, FALSE, NULL);
    a.Ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    t = CreateThread(NULL, 0, ReuseThread, &a, 0, NULL);
    ok(a.h && t, "setup failed (%lu)\n", GetLastError());
    if (!t)
        goto done;
    ok(WaitForSingleObject(a.Ready, 10000) == WAIT_OBJECT_0 && a.Set, "the thread did not get its desktop\n");
    Closed = CloseHandle(a.h);
    if (Closed)
        y2 = Narrow(y, DESKTOP_FULL);
    else
        trace("another thread cannot close the thread's desktop handle (%lu)\n", GetLastError());
    SetEvent(a.Go);
    ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "the thread did not end\n");
    CloseHandle(t);
    if (!Closed || y2 != a.h)
    {
        skip("the handle value was not reused (%p, %p)\n", y2, a.h);
    }
    else
    {
        ok(!a.Window, "a window was made through a handle that names another desktop\n");
        ok(a.Error == ERROR_ACCESS_DENIED, "error %lu\n", a.Error);
        ok(!a.Hook, "a hook was set through a handle that names another desktop\n");
        ok(a.HookError == ERROR_ACCESS_DENIED, "hook error %lu\n", a.HookError);
    }
done:
    if (a.h && !Closed) CloseDesktop(a.h);
    if (a.Go) CloseHandle(a.Go);
    if (a.Ready) CloseHandle(a.Ready);
    if (y2) CloseDesktop(y2);
    if (y) CloseDesktop(y);
    if (x) CloseDesktop(x);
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
   ERROR_ACCESS_DENIED without it; with DESKTOP_READOBJECTS alone no error (on an empty desktop); the windows listed
   with DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW. Ok: 0 refused, 1 not refused, 2 lists */
static void TestEnumDesktopWindows(void)
{
    static const struct { DWORD Access; int Ok; } Cases[] =
    {
        { 0, 0 },
        { DESKTOP_ENUMERATE, 0 },
        { DESKTOP_CREATEWINDOW, 0 },
        { DESKTOP_READOBJECTS, 1 },
        { DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW, 2 },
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
        if (Cases[i].Ok == 0)
            ok(!r && n == 0 && e == ERROR_ACCESS_DENIED, "access 0x%lx: EnumDesktopWindows returned %d, %d windows, "
               "error %lu\n", Cases[i].Access, r, n, e);
        else if (Cases[i].Ok == 1)
            ok(r || e != ERROR_ACCESS_DENIED, "access 0x%lx: refused\n", Cases[i].Access);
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

START_TEST(DesktopAttachAccess)
{
    if (!GetUserSid())
    {
        skip("no user SID (%lu)\n", GetLastError());
        return;
    }
    TestCreateWindow();
    TestReusedHandle();
    TestCreateExisting();
    TestEnumDesktopWindows();
    TestEnumDesktops();
}

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The logon process of the session is registered and unregistered only by the callers that may;
 *              the thread-handle request of NtUserCallTwoParam does nothing
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "../win32nt.h"

#include <tlhelp32.h>

static DWORD
FindProcess(PCWSTR Name)
{
    PROCESSENTRY32W Entry;
    HANDLE Snapshot;
    DWORD Pid = 0;

    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return 0;
    Entry.dwSize = sizeof(Entry);
    if (Process32FirstW(Snapshot, &Entry))
    {
        do
        {
            if (!_wcsicmp(Entry.szExeFile, Name))
            {
                Pid = Entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(Snapshot, &Entry));
    }
    CloseHandle(Snapshot);
    return Pid;
}

/* One request: refused, with ERROR_ACCESS_DENIED when Denied is set */
static void
ExpectRefused_(int Line, DWORD Pid, BOOL Register, BOOL Denied)
{
    DWORD_PTR Ret;
    DWORD Error;

    SetLastError(0xdeadbeef);
    Ret = NtUserCallTwoParam(Pid, Register, TWOPARAM_ROUTINE_REGISTERLOGONPROCESS);
    Error = GetLastError();
    ok_(__FILE__, Line)(Ret == 0, "pid %lu register %d: returned %Iu\n", Pid, Register, Ret);
    if (Denied)
        ok_(__FILE__, Line)(Error == ERROR_ACCESS_DENIED, "pid %lu register %d: error %lu\n", Pid, Register, Error);
}
#define ExpectRefused(Pid, Register, Denied) ExpectRefused_(__LINE__, Pid, Register, Denied)

static void
TestRegistration(void)
{
    HANDLE Token = NULL, Restricted = NULL, Impersonation = NULL;
    DWORD Self = GetCurrentProcessId();
    DWORD Logon = FindProcess(L"winlogon.exe");

    ok(Logon != 0, "No logon process found\n");

    /* This process, as it is. It is not the logon process and the session has one: every request fails. */
    ExpectRefused(Self, TRUE, FALSE);
    ExpectRefused(Self, FALSE, FALSE);
    if (Logon)
    {
        ExpectRefused(Logon, FALSE, FALSE);
        ExpectRefused(Logon, TRUE, FALSE);
    }

    /* The same without any privilege: refused as a caller */
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token) ||
        !CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &Restricted) ||
        !DuplicateToken(Restricted, SecurityImpersonation, &Impersonation) ||
        !SetThreadToken(NULL, Impersonation))
    {
        skip("No token without privileges (%lu)\n", GetLastError());
    }
    else
    {
        ExpectRefused(Self, TRUE, TRUE);
        ExpectRefused(Self, FALSE, TRUE);
        if (Logon)
        {
            ExpectRefused(Logon, FALSE, TRUE);
            ExpectRefused(Logon, TRUE, TRUE);
        }
        ok(RevertToSelf(), "RevertToSelf failed (%lu)\n", GetLastError());
    }
    if (Impersonation)
        CloseHandle(Impersonation);
    if (Restricted)
        CloseHandle(Restricted);
    if (Token)
        CloseHandle(Token);

    /* A process id that names no process */
    ExpectRefused(0xFFFFFFF0, TRUE, FALSE);
    ExpectRefused(0xFFFFFFF0, FALSE, FALSE);
}

static void
TestThreadHandleRequest(void)
{
    HWND Window, Desktop = GetDesktopWindow();
    HWND Focus, Active;
    DWORD_PTR Ret;
    ULONG Type;

    Window = CreateWindowExW(0, L"STATIC", L"NtUserLogonProcess", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
    if (!Window)
        return;

    Focus = GetFocus();
    Active = GetActiveWindow();
    ok(GetCapture() == NULL, "A window has the capture\n");

    for (Type = MSQ_STATE_CAPTURE; Type <= MSQ_STATE_CARET; Type++)
    {
        Ret = NtUserCallTwoParam(Type, (DWORD_PTR)Window, TWOPARAM_ROUTINE_SETGUITHRDHANDLE);
        ok(Ret == 0, "type %lu, own window: returned %Iu\n", Type, Ret);
        Ret = NtUserCallTwoParam(Type, (DWORD_PTR)Desktop, TWOPARAM_ROUTINE_SETGUITHRDHANDLE);
        ok(Ret == 0, "type %lu, desktop window: returned %Iu\n", Type, Ret);
    }

    ok(GetCapture() == NULL, "The capture is %p\n", GetCapture());
    ok(GetFocus() == Focus, "The focus is %p, was %p\n", GetFocus(), Focus);
    ok(GetActiveWindow() == Active, "The active window is %p, was %p\n", GetActiveWindow(), Active);

    /* The calls that are meant to set them still do */
    ok(SetCapture(Window) == NULL, "SetCapture returned a window\n");
    ok(GetCapture() == Window, "The capture is %p\n", GetCapture());
    ok(ReleaseCapture(), "ReleaseCapture failed\n");
    ok(GetCapture() == NULL, "The capture is %p\n", GetCapture());

    DestroyWindow(Window);
}

/* The request by which a thread of the subsystem process becomes a system thread of the session: a thread of
   any other process is refused and comes back at once */
static void
TestSystemThreadRequest(void)
{
    DWORD_PTR Ret;
    DWORD Error, Start = GetTickCount();
    ULONG i;

    for (i = 0; i < 2; i++)
    {
        SetLastError(0xdeadbeef);
        Ret = NtUserCallOneParam(i, ONEPARAM_ROUTINE_CREATESYSTEMTHREADS);
        Error = GetLastError();
        ok(Ret == 0, "parameter %lu: returned %Iu\n", i, Ret);
        ok(Error == ERROR_ACCESS_DENIED, "parameter %lu: error %lu\n", i, Error);
    }
    ok(GetTickCount() - Start < 5000, "The requests took %lu ms\n", GetTickCount() - Start);

    /* Still an ordinary thread of this process: it makes a window and gets its messages */
    {
        HWND Window = CreateWindowExW(0, L"STATIC", L"NtUserLogonProcess", WS_POPUP, 0, 0, 10, 10,
                                      NULL, NULL, NULL, NULL);
        ok(Window != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
        if (Window)
        {
            ok(SendMessageW(Window, WM_GETTEXTLENGTH, 0, 0) == 18, "The window does not answer\n");
            DestroyWindow(Window);
        }
    }
}

START_TEST(NtUserLogonProcess)
{
    TestRegistration();
    TestThreadHandleRequest();
    TestSystemThreadRequest();
}

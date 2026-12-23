/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A child started with a desktop named in STARTUPINFO.lpDesktop connects only where an open is allowed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The Winlogon desktop gives the administrators nothing that OpenDesktop would accept, so a process whose
 * startup information names it ends with STATUS_DLL_INIT_FAILED while it loads user32. The same holds for a
 * desktop or station name that does not exist. These cases are measured on Windows; the last one (a desktop with the rights
 * winlogon gives interactive users on its screen saver desktop) checks that our grant there meets the measured start rule.
 */

#include "precomp.h"

#include <ndk/obfuncs.h>

static void test_Start(_In_opt_ PCWSTR Desktop, _In_ DWORD Expected, _In_ PCSTR Label, _In_ PCWSTR Module)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR CmdLine[MAX_PATH + 32], Name[128];
    DWORD Code = 0x12345678;

    wsprintfW(CmdLine, L"\"%s\" StartupDesktopAccess child", Module);
    if (Desktop)
    {
        lstrcpynW(Name, Desktop, _countof(Name));
        StartupInfo.lpDesktop = Name;
    }
    if (!CreateProcessW(NULL, CmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "%s: CreateProcessW failed, error %lu\n", Label, GetLastError());
        return;
    }
    ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "%s: the child did not end\n", Label);
    GetExitCodeProcess(ProcessInfo.hProcess, &Code);
    ok(Code == Expected, "%s: the child ended with 0x%lx, expected 0x%lx\n", Label, Code, Expected);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

/* A desktop whose DACL gives the caller exactly the rights that winlogon gives interactive users on its screen saver desktop
   (READ_CONTROL, enumerate, read objects, create window, write objects) must still take a child of the caller. Without
   write objects it would not: measured on Windows, a process starts on a desktop named in STARTUPINFO only with read and
   write objects (DesktopAttachAccess) */
static void test_InteractiveLimitedGrant(_In_ PCWSTR Module)
{
    BYTE UserBuf[256];
    PTOKEN_USER User = (PTOKEN_USER)UserBuf;
    HANDLE Token;
    DWORD Len;
    BYTE AclBuf[256];
    PACL Acl = (PACL)AclBuf;
    SECURITY_DESCRIPTOR Sd;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), &Sd, FALSE };
    WCHAR Name[64], Station[64], Path[160];
    HDESK Desktop;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token) ||
        !GetTokenInformation(Token, TokenUser, UserBuf, sizeof(UserBuf), &Len))
    {
        skip("no token user, error %lu\n", GetLastError());
        return;
    }
    CloseHandle(Token);
    if (!InitializeAcl(Acl, sizeof(AclBuf), ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION,
                             READ_CONTROL | DESKTOP_ENUMERATE | DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW |
                             DESKTOP_WRITEOBJECTS,
                             User->User.Sid) ||
        !InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Sd, TRUE, Acl, FALSE))
    {
        skip("no descriptor, error %lu\n", GetLastError());
        return;
    }
    wsprintfW(Name, L"IntLimited_%lu", GetCurrentProcessId());
    Desktop = CreateDesktopW(Name, NULL, NULL, 0, GENERIC_ALL, &Sa);
    if (!Desktop)
    {
        ok(0, "CreateDesktopW failed, error %lu\n", GetLastError());
        return;
    }
    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, Station, sizeof(Station), &Len))
        lstrcpyW(Station, L"WinSta0");
    wsprintfW(Path, L"%s\\%s", Station, Name);
    test_Start(Path, 0, "read and write objects, create window, enumerate", Module);
    CloseDesktop(Desktop);
}

/* A process that is refused its startup desktop and survives (it loads user32 itself) can try again: the refused
   attempts must not leave handles in it. The helper loads user32 20 times on a desktop whose DACL gives the caller
   only READ_CONTROL and enumeration, and ends with the growth of its handle count. Our contract, not a Windows
   measurement */
static void test_RefusedRetry(_In_ PCWSTR Module)
{
    BYTE UserBuf[256];
    PTOKEN_USER User = (PTOKEN_USER)UserBuf;
    HANDLE Token;
    DWORD Len, Code = 0x12345678;
    BYTE AclBuf[256];
    PACL Acl = (PACL)AclBuf;
    SECURITY_DESCRIPTOR Sd;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), &Sd, FALSE };
    WCHAR Name[64], Station[64], Path[160], Helper[MAX_PATH], CmdLine[MAX_PATH + 32];
    PWSTR Slash;
    HDESK Desktop;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;

    lstrcpynW(Helper, Module, _countof(Helper));
    Slash = wcsrchr(Helper, L'\\');
    if (!Slash || (Slash - Helper) + 32 >= _countof(Helper))
    {
        skip("no helper path\n");
        return;
    }
    lstrcpyW(Slash + 1, L"user32_apitest_connect.exe");
    if (GetFileAttributesW(Helper) == INVALID_FILE_ATTRIBUTES)
    {
        skip("no helper user32_apitest_connect.exe\n");
        return;
    }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token) ||
        !GetTokenInformation(Token, TokenUser, UserBuf, sizeof(UserBuf), &Len))
    {
        skip("no token user, error %lu\n", GetLastError());
        return;
    }
    CloseHandle(Token);
    if (!InitializeAcl(Acl, sizeof(AclBuf), ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, READ_CONTROL | DESKTOP_ENUMERATE, User->User.Sid) ||
        !InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Sd, TRUE, Acl, FALSE))
    {
        skip("no descriptor, error %lu\n", GetLastError());
        return;
    }
    wsprintfW(Name, L"Refused_%lu", GetCurrentProcessId());
    Desktop = CreateDesktopW(Name, NULL, NULL, 0, GENERIC_ALL, &Sa);
    if (!Desktop)
    {
        ok(0, "CreateDesktopW failed, error %lu\n", GetLastError());
        return;
    }
    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, Station, sizeof(Station), &Len))
        lstrcpyW(Station, L"WinSta0");
    wsprintfW(Path, L"%s\\%s", Station, Name);
    StartupInfo.lpDesktop = Path;
    wsprintfW(CmdLine, L"\"%s\" loadloop 20", Helper);
    if (CreateProcessW(NULL, CmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "the helper did not end\n");
        GetExitCodeProcess(ProcessInfo.hProcess, &Code);
        ok(Code == 0, "refused starts: the helper ended with 0x%lx (handles left in it, 0x10000 = user32 loaded)\n",
           Code);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
    else
    {
        ok(0, "CreateProcessW failed, error %lu\n", GetLastError());
    }
    CloseDesktop(Desktop);
}

static BOOL IsLocalSystem(void)
{
    BYTE Buf[256];
    HANDLE Token;
    DWORD Len;
    BOOL System = FALSE;
    SID_IDENTIFIER_AUTHORITY NtAuth = { SECURITY_NT_AUTHORITY };
    PSID SystemSid = NULL;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenUser, Buf, sizeof(Buf), &Len) &&
            AllocateAndInitializeSid(&NtAuth, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &SystemSid))
        {
            System = EqualSid(((PTOKEN_USER)Buf)->User.Sid, SystemSid);
            FreeSid(SystemSid);
        }
        CloseHandle(Token);
    }
    return System;
}

START_TEST(StartupDesktopAccess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    WCHAR Module[MAX_PATH];
    UINT OldMode;

    /* The child is this program: it links user32, so it connects to its desktop while it starts */
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(0);

    OldMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    GetModuleFileNameW(NULL, Module, _countof(Module));

    test_Start(NULL, 0, "no desktop named", Module);
    test_Start(L"Default", 0, "Default", Module);
    test_Start(L"WinSta0\\Default", 0, "WinSta0\\Default", Module);
    /* LocalSystem has full access to the Winlogon desktop */
    if (!IsLocalSystem())
    {
        test_Start(L"Winlogon", STATUS_DLL_INIT_FAILED, "Winlogon", Module);
        test_Start(L"WinSta0\\Winlogon", STATUS_DLL_INIT_FAILED, "WinSta0\\Winlogon", Module);
    }
    else
    {
        skip("LocalSystem may start on the Winlogon desktop\n");
    }
    test_Start(L"WinSta0\\", STATUS_DLL_INIT_FAILED, "station only", Module);
    test_Start(L"NoSuchDesktop", STATUS_DLL_INIT_FAILED, "missing desktop", Module);
    test_InteractiveLimitedGrant(Module);
    test_RefusedRetry(Module);
    /* a normal start still works after the refused ones */
    test_Start(NULL, 0, "no desktop named, after refused starts", Module);
    SetErrorMode(OldMode);
}

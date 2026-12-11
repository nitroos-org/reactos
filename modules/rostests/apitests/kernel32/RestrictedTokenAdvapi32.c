/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process whose token is restricted to RESTRICTED starts and loads advapi32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#ifndef STATUS_DLL_INIT_FAILED
#define STATUS_DLL_INIT_FAILED ((DWORD)0xC0000142L)
#endif

/*
 * The token: the caller's own, no deny-only group, RESTRICTED (S-1-5-12) as the only restricting SID, at Medium or
 * Low integrity. Windows 10 (19045, measured, session 0 and 1): a 64-bit program with that token loads advapi32
 * (and msvcrt with it); a 32-bit program under WoW64 does not start (0xC0000022). The child is
 * advapi32_modules_child.exe (it imports advapi32: advapi32 -> rpcrt4 -> msvcrt, whose C locale needs code page 20127);
 * it is started detached, a console would need the window station.
 */
static HANDLE MakeToken(DWORD IntegrityRid)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY }, LabelAuthority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    SID_AND_ATTRIBUTES Restricting;
    TOKEN_MANDATORY_LABEL Label;
    PSID Restricted = NULL, Integrity = NULL;
    HANDLE Self = NULL, Token = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self))
        return NULL;
    if (AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted) &&
        AllocateAndInitializeSid(&LabelAuthority, 1, IntegrityRid, 0, 0, 0, 0, 0, 0, 0, &Integrity))
    {
        Restricting.Sid = Restricted;
        Restricting.Attributes = 0;
        if (CreateRestrictedToken(Self, 0, 0, NULL, 0, NULL, 1, &Restricting, &Token))
        {
            Label.Label.Sid = Integrity;
            Label.Label.Attributes = SE_GROUP_INTEGRITY;
            if (!SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label)))
            {
                CloseHandle(Token);
                Token = NULL;
            }
        }
    }
    if (Integrity) FreeSid(Integrity);
    if (Restricted) FreeSid(Restricted);
    CloseHandle(Self);
    return Token;
}

static BOOL RunChild(HANDLE Token, DWORD *ExitCode)
{
    WCHAR FileName[MAX_PATH], *Slash;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;

    *ExitCode = 0xdeadbeef;
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    Slash = wcsrchr(FileName, L'\\');
    if (!Slash || FAILED(StringCbCopyW(Slash + 1, sizeof(FileName) - (Slash + 1 - FileName) * sizeof(WCHAR), L"advapi32_modules_child.exe")))
        return FALSE;
    if (!CreateProcessAsUserW(Token, FileName, NULL, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &StartupInfo, &ProcessInfo))
        return FALSE;
    if (WaitForSingleObject(ProcessInfo.hProcess, 60000) != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 0xdead);
        WaitForSingleObject(ProcessInfo.hProcess, 5000);
    }
    GetExitCodeProcess(ProcessInfo.hProcess, ExitCode);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return TRUE;
}

START_TEST(RestrictedTokenAdvapi32)
{
    static const struct { DWORD Rid; const char *Name; } Levels[] =
    {
        { SECURITY_MANDATORY_MEDIUM_RID, "Medium" },
        { SECURITY_MANDATORY_LOW_RID, "Low" },
    };
    BOOL Wow64 = FALSE;
    DWORD ExitCode;
    HANDLE Token;
    ULONG i;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    for (i = 0; i < _countof(Levels); i++)
    {
        Token = MakeToken(Levels[i].Rid);
        if (!Token)
        {
            skip("%s: no restricted token (error %lu)\n", Levels[i].Name, GetLastError());
            continue;
        }
        if (!RunChild(Token, &ExitCode))
        {
            skip("%s: advapi32_modules_child.exe could not be started (error %lu)\n", Levels[i].Name, GetLastError());
            CloseHandle(Token);
            continue;
        }
        CloseHandle(Token);
        if (Wow64)
        {
            /* A 32-bit program under WoW64 does not start with this token on Windows either */
            ok(ExitCode >= 0xC0000000, "%s, WoW64: the child ran, exit code 0x%lx\n", Levels[i].Name, ExitCode);
            continue;
        }
        ok(ExitCode != STATUS_DLL_INIT_FAILED, "%s: a DLL of the child failed to initialize\n", Levels[i].Name);
        ok(ExitCode < 0x100, "%s: exit code 0x%lx, the child did not run with advapi32 loaded\n", Levels[i].Name, ExitCode);
    }
}

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UnhookWindowsHook (by procedure) called by a Low process for a WH_GETMESSAGE hook that this process
 *              set on the Low process's thread: fails with ERROR_HOOK_NOT_INSTALLED and the hook stays (this process
 *              removes it afterwards). Measured on Windows 10, UAC on and off.
 */

#include "precomp.h"

typedef struct { PROCESS_INFORMATION pi; HANDLE In, Out; BOOL Ok; } BP_CHILD;

static DWORD ProcessLevel(HANDLE Process)
{
    HANDLE Tok;
    BYTE Buf[64];
    DWORD Len, Level = 0;
    TOKEN_MANDATORY_LABEL *Label = (TOKEN_MANDATORY_LABEL *)Buf;

    if (!OpenProcessToken(Process, TOKEN_QUERY, &Tok))
        return 0;
    if (GetTokenInformation(Tok, TokenIntegrityLevel, Buf, sizeof(Buf), &Len))
        Level = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
    CloseHandle(Tok);
    return Level;
}

/* a primary token of this process at the integrity level Rid */
static HANDLE LevelToken(DWORD Rid)
{
    HANDLE tok, dup = NULL;
    SID_IDENTIFIER_AUTHORITY auth = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID sid = NULL;
    TOKEN_MANDATORY_LABEL tml;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &tok))
        return NULL;
    if (!DuplicateTokenEx(tok, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &dup))
        dup = NULL;
    CloseHandle(tok);
    if (!dup)
        return NULL;
    if (!AllocateAndInitializeSid(&auth, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &sid))
    {
        CloseHandle(dup);
        return NULL;
    }
    tml.Label.Sid = sid;
    tml.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(dup, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(sid)))
    {
        FreeSid(sid);
        CloseHandle(dup);
        return NULL;
    }
    FreeSid(sid);
    return dup;
}

/* one line from a handle, without the line end; "" at its end */
static void ReadLineFrom(HANDLE h, char *Buf, DWORD Size)
{
    DWORD n, Total = 0;

    while (Total < Size - 1 && ReadFile(h, Buf + Total, 1, &n, NULL) && n)
    {
        if (Buf[Total] == '\n')
            break;
        if (Buf[Total] != '\r')
            Total++;
    }
    Buf[Total] = 0;
}

static void WriteLineTo(HANDLE h, const char *Text)
{
    DWORD n;
    WriteFile(h, Text, lstrlenA(Text), &n, NULL);
}

/* The child: a thread with a message queue. Writes "TID <id>", then for each line "P" calls UnhookWindowsHook
   (WH_GETMESSAGE, the procedure of user32_ghook.dll as loaded here) and writes "R <return> <error>"; "Q" ends it. */
static void Target(void)
{
    HANDLE In = GetStdHandle(STD_INPUT_HANDLE), Out = GetStdHandle(STD_OUTPUT_HANDLE);
    HOOKPROC Proc = (HOOKPROC)GetProcAddress(LoadLibraryW(L"user32_ghook.dll"), "GhGetMsgProc");
    char Buf[64];
    MSG msg;
    BOOL r;

    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    sprintf(Buf, "TID %lu\n", GetCurrentThreadId());
    WriteLineTo(Out, Buf);
    for (;;)
    {
        ReadLineFrom(In, Buf, sizeof(Buf));
        if (Buf[0] != 'P')
            break;
        SetLastError(0xdeadbeef);
        r = Proc ? UnhookWindowsHook(WH_GETMESSAGE, Proc) : 2;
        sprintf(Buf, "R %d %lu\n", r, GetLastError());
        WriteLineTo(Out, Buf);
    }
    ExitProcess(0);
}

static BP_CHILD StartTarget(HANDLE Tok)
{
    BP_CHILD C;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE InR, InW, OutR, OutW;
    STARTUPINFOA si = { sizeof(si) };
    CHAR Path[MAX_PATH], CmdLine[MAX_PATH + 100];

    ZeroMemory(&C, sizeof(C));
    if (!CreatePipe(&InR, &InW, &sa, 0))
        return C;
    if (!CreatePipe(&OutR, &OutW, &sa, 0))
    {
        CloseHandle(InR);
        CloseHandle(InW);
        return C;
    }
    SetHandleInformation(InW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(OutR, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = InR;
    si.hStdOutput = OutW;
    si.hStdError = OutW;
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" HookUnhookByProcedure target", Path);
    C.Ok = CreateProcessAsUserA(Tok, NULL, CmdLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &C.pi);
    CloseHandle(InR);
    CloseHandle(OutW);
    C.In = InW;
    C.Out = OutR;
    if (!C.Ok)
    {
        CloseHandle(InW);
        CloseHandle(OutR);
    }
    return C;
}

static void EndTarget(BP_CHILD *C)
{
    WriteLineTo(C->In, "Q\n");
    CloseHandle(C->In);
    if (WaitForSingleObject(C->pi.hProcess, 10000) != WAIT_OBJECT_0)
    {
        ok(0, "the child did not end\n");
        TerminateProcess(C->pi.hProcess, 99);
        WaitForSingleObject(C->pi.hProcess, 10000);
    }
    CloseHandle(C->Out);
    CloseHandle(C->pi.hProcess);
    CloseHandle(C->pi.hThread);
}

START_TEST(HookUnhookByProcedure)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE Low;
    HMODULE Dll;
    HOOKPROC Proc;
    BP_CHILD C;
    char Buf[128];
    DWORD Tid = 0, e;
    int r1 = -2;
    unsigned long e1 = 0;
    HHOOK h;
    BOOL r;

    if (argc >= 3 && !lstrcmpA(argv[2], "target"))
        Target();

    if (ProcessLevel(GetCurrentProcess()) <= SECURITY_MANDATORY_LOW_RID)
    {
        skip("this process is not above Low\n");
        return;
    }
    Dll = LoadLibraryW(L"user32_ghook.dll");
    Proc = Dll ? (HOOKPROC)GetProcAddress(Dll, "GhGetMsgProc") : NULL;
    if (!Proc)
    {
        skip("user32_ghook.dll is not available (%lu)\n", GetLastError());
        return;
    }
    Low = LevelToken(SECURITY_MANDATORY_LOW_RID);
    ok(Low != NULL, "no Low token (%lu)\n", GetLastError());
    if (!Low)
        return;
    C = StartTarget(Low);
    CloseHandle(Low);
    ok(C.Ok, "the child was not started (%lu)\n", GetLastError());
    if (!C.Ok)
        return;
    ReadLineFrom(C.Out, Buf, sizeof(Buf));
    ok(sscanf(Buf, "TID %lu", &Tid) == 1, "no thread id from the child: '%s'\n", Buf);
    ok(ProcessLevel(C.pi.hProcess) < ProcessLevel(GetCurrentProcess()), "the child is not of a lower level\n");

    SetLastError(0xdeadbeef);
    h = Tid ? SetWindowsHookExW(WH_GETMESSAGE, Proc, Dll, Tid) : NULL;
    e = GetLastError();
    if (!h && e == ERROR_CALL_NOT_IMPLEMENTED)
    {
        skip("a hook of another process's thread cannot be set from this process (%lu)\n", e);
        EndTarget(&C);
        return;
    }
    ok(h != NULL, "the hook was not set (%lu)\n", e);
    if (h)
    {
        WriteLineTo(C.In, "P\n");
        ReadLineFrom(C.Out, Buf, sizeof(Buf));
        ok(sscanf(Buf, "R %d %lu", &r1, &e1) == 2, "no answer from the child: '%s'\n", Buf);
        ok(r1 == 0 && e1 == ERROR_HOOK_NOT_INSTALLED, "the child's UnhookWindowsHook gave %d %lu\n", r1, e1);

        SetLastError(0xdeadbeef);
        r = UnhookWindowsHookEx(h);
        e = GetLastError();
        ok(r, "the hook was not there any more for this process (%lu)\n", e);
    }
    EndTarget(&C);
}

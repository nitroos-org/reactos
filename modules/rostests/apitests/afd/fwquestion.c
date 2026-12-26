/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firewall's question about a program that listens: the program has its inbound block rules while it
 *              is asked, also after it has stopped listening, and it is not asked twice; Allow access turns them
 *              into allow rules, Cancel keeps them, and so does the end of the session with the question open. The
 *              rules are named after the program's FileDescription, or else its file name without the extension in
 *              lower case; the description is the same text and the group is empty. Rules of a question that was
 *              still open when the service ended are deleted when it starts again. Five programs that listen one
 *              after the other are all asked at the same time, each with its own block rules. The program's file can be
 *              renamed and deleted while its question is open, and its rules keep the name they had at ask time; the
 *              question shows the name it is started with. A Low listener is not asked and gets its block rules at once;
 *              a listener with a restricted token, in an AppContainer or with a token the service cannot read is not
 *              asked and gets no rule.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The tests start copies of this program that listen on all interfaces, so the machine asks about each. Every rule
 * they cause is removed again, and a question a failing case leaves open is closed. Run them on a machine with no
 * network, or one where a listener does not matter.
 */

#define COBJMACROS
#include <apitest.h>
#include <winsock2.h>
#include <objbase.h>
#include <oleauto.h>
#include <netfw.h>
#include <sddl.h>
#include <stdio.h>

#define ALLOW_BUTTON 1013   /* the control id of "Allow access" in fwalert.exe */
#define NAME_TEXT 1004      /* the control id of the program name in fwalert.exe */
#define PATH_TEXT 1008      /* the control id of the program path in fwalert.exe */
#define FIRST_PORT 47961
#define ASK_MS 10000        /* the service looks once a second and leaves 2 s between two questions */
#define FWALERT_BLOCK 0x2F7A0200    /* the dialog's exit code for Cancel */
#define FWALERT_ENDED 0x2F7A0300    /* the dialog's exit code when the session ends with the question open */
#define DESC_NAME L"Fwquestion Described Listener"     /* the FileDescription of fwquestion_desc.exe */
#define BAR_NAME L"Fwquestion Action=Allow Listener"   /* fwquestion_bar.exe's, with its '|' as blanks */
#define NOTERM_NAME L"Fwquestion Unterminated"  /* fwquestion_noterm.exe's, up to the end of its node */
#define RULES_KEY L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules"
#define OPEN_KEY L"SYSTEM\\CurrentControlSet\\Services\\mpssvc\\Parameters\\OpenQuestionRules"
#ifndef WRITE_RESTRICTED
#define WRITE_RESTRICTED 0x8        /* CreateRestrictedToken: the restricting SIDs are checked for write access only */
#endif

/* ok(), and the case ends (goto done) if the check failed: a failing run stays short */
#define CHECK(Condition, ...) do { BOOL Passed_ = !!(Condition); ok(Passed_, __VA_ARGS__); if (!Passed_) goto done; } while (0)

typedef struct
{
    PCWSTR Name;    /* the file name of the listener the question must be about */
    HWND Window;
    DWORD ProcessId;
    int Count;      /* questions about it on screen */
} ALERT;

typedef struct
{
    int Total, Block, Allow, In, Enabled, Tcp, Udp;
    LONG Profiles;  /* all profiles of the rules, together */
    WCHAR Name[MAX_PATH];   /* the name of the first rule */
    int SameName, DescIsName, NoGroup;  /* rules with that name, with the description = their name, with no group */
} RULES;

static BOOL (WINAPI *pQueryFullProcessImageNameW)(HANDLE, DWORD, LPWSTR, PDWORD);

static BOOL
IsAlertHandle(HANDLE Process)
{
    WCHAR Path[MAX_PATH], *Name;
    DWORD Length = ARRAYSIZE(Path);

    if (!pQueryFullProcessImageNameW(Process, 0, Path, &Length))
        return FALSE;
    Name = wcsrchr(Path, L'\\');
    return Name && !_wcsicmp(Name + 1, L"fwalert.exe");
}

static BOOL
IsAlertProcess(DWORD ProcessId)
{
    HANDLE Process;
    BOOL Result;

    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return FALSE;
    Result = IsAlertHandle(Process);
    CloseHandle(Process);
    return Result;
}

/* The questions about Alert->Name (by the program path the question shows); a question about another program is
   never this test's */
static BOOL CALLBACK
FindAlertProc(HWND hwnd, LPARAM lParam)
{
    ALERT *Alert = (ALERT *)lParam;
    DWORD ProcessId = 0;
    WCHAR Path[MAX_PATH], *Name;

    GetWindowThreadProcessId(hwnd, &ProcessId);
    if (!IsWindowVisible(hwnd) || !GetDlgItem(hwnd, ALLOW_BUTTON) || !IsAlertProcess(ProcessId))
        return TRUE;
    if (!GetDlgItemTextW(hwnd, PATH_TEXT, Path, ARRAYSIZE(Path)))
        return TRUE;
    Name = wcsrchr(Path, L'\\');
    if (_wcsicmp(Name ? Name + 1 : Path, Alert->Name))
        return TRUE;
    if (!Alert->Window)
    {
        Alert->Window = hwnd;
        Alert->ProcessId = ProcessId;
    }
    Alert->Count++;
    return TRUE;
}

static void
FindAlert(PCWSTR Copy, ALERT *Alert)
{
    ZeroMemory(Alert, sizeof(*Alert));
    Alert->Name = wcsrchr(Copy, L'\\') ? wcsrchr(Copy, L'\\') + 1 : Copy;
    EnumWindows(FindAlertProc, (LPARAM)Alert);
}

static void
Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - Start < Milliseconds);
}

static BOOL
SetPrivilege(PCWSTR Name, BOOL Enable)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE Token;
    BOOL Result;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = Enable ? SE_PRIVILEGE_ENABLED : 0;
    Result = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
             AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Result;
}

/* Reads the rules that name Program into *pRules; Remove: and removes them. Returns how many there were */
static int
ReadRules(INetFwPolicy2 *Policy, PCWSTR Program, RULES *pRules, BOOL Remove)
{
    INetFwRules *Rules = NULL;
    IUnknown *Unknown = NULL;
    IEnumVARIANT *Enum = NULL;
    INetFwRule *Mine[8];
    VARIANT Value;
    int Count = 0, i;

    ZeroMemory(pRules, sizeof(*pRules));
    if (FAILED(INetFwPolicy2_get_Rules(Policy, &Rules)) ||
        FAILED(INetFwRules_get__NewEnum(Rules, &Unknown)) ||
        FAILED(IUnknown_QueryInterface(Unknown, &IID_IEnumVARIANT, (void **)&Enum)))
    {
        ok(0, "Cannot read the firewall rules\n");
        goto done;
    }
    VariantInit(&Value);
    while (Count < ARRAYSIZE(Mine) && IEnumVARIANT_Next(Enum, 1, &Value, NULL) == S_OK)
    {
        INetFwRule *Rule = NULL;
        BSTR Application = NULL;

        if (V_VT(&Value) == VT_DISPATCH &&
            SUCCEEDED(IDispatch_QueryInterface(V_DISPATCH(&Value), &IID_INetFwRule, (void **)&Rule)))
        {
            INetFwRule_get_ApplicationName(Rule, &Application);
            if (Application && !_wcsicmp(Application, Program))
                Mine[Count++] = Rule;
            else
                INetFwRule_Release(Rule);
            SysFreeString(Application);
        }
        VariantClear(&Value);
    }
    for (i = 0; i < Count; i++)
    {
        NET_FW_ACTION Action = NET_FW_ACTION_BLOCK;
        NET_FW_RULE_DIRECTION Direction = NET_FW_RULE_DIR_OUT;
        VARIANT_BOOL Enabled = VARIANT_FALSE;
        LONG Protocol = 0, Profiles = 0;
        BSTR RuleName = NULL, Description = NULL, Group = NULL;

        INetFwRule_get_Name(Mine[i], &RuleName);
        INetFwRule_get_Description(Mine[i], &Description);
        INetFwRule_get_Grouping(Mine[i], &Group);
        if (!i && RuleName)
            lstrcpynW(pRules->Name, RuleName, ARRAYSIZE(pRules->Name));
        if (RuleName && !wcscmp(RuleName, pRules->Name)) pRules->SameName++;
        if (RuleName && Description && !wcscmp(RuleName, Description)) pRules->DescIsName++;
        if (!Group || !Group[0]) pRules->NoGroup++;
        SysFreeString(RuleName);
        SysFreeString(Description);
        SysFreeString(Group);
        INetFwRule_get_Action(Mine[i], &Action);
        INetFwRule_get_Direction(Mine[i], &Direction);
        INetFwRule_get_Enabled(Mine[i], &Enabled);
        INetFwRule_get_Protocol(Mine[i], &Protocol);
        INetFwRule_get_Profiles(Mine[i], &Profiles);
        pRules->Total++;
        if (Action == NET_FW_ACTION_ALLOW) pRules->Allow++; else pRules->Block++;
        if (Direction == NET_FW_RULE_DIR_IN) pRules->In++;
        if (Enabled) pRules->Enabled++;
        if (Protocol == 6) pRules->Tcp++;
        if (Protocol == 17) pRules->Udp++;
        pRules->Profiles |= Profiles;
        if (Remove)
        {
            WCHAR Unique[64];
            BSTR Name;

            /* Remove() goes by name: give the rule one of its own first */
            wsprintfW(Unique, L"fwquestion-remove-%lu-%lu-%d", GetCurrentProcessId(), GetTickCount(), i);
            Name = SysAllocString(Unique);
            ok(SUCCEEDED(INetFwRule_put_Name(Mine[i], Name)) && SUCCEEDED(INetFwRules_Remove(Rules, Name)),
               "Could not remove a rule of %s\n", wine_dbgstr_w(Program));
            SysFreeString(Name);
        }
        INetFwRule_Release(Mine[i]);
    }
done:
    if (Enum) IEnumVARIANT_Release(Enum);
    if (Unknown) IUnknown_Release(Unknown);
    if (Rules) INetFwRules_Release(Rules);
    return Count;
}

/* the two block rules of a program that is asked: in, TCP and UDP, enabled, for profiles that are in force */
static BOOL
AreBlockRules(const RULES *r, LONG Current)
{
    return r->Total == 2 && r->Block == 2 && r->In == 2 && r->Enabled == 2 && r->Tcp == 1 && r->Udp == 1 &&
           r->Profiles && !(r->Profiles & ~Current);
}

/* every rule is named Name, has Name as its description and no group */
static BOOL
NamedAs(const RULES *r, PCWSTR Name)
{
    return r->Total && r->SameName == r->Total && r->DescIsName == r->Total && r->NoGroup == r->Total &&
           !wcscmp(r->Name, Name);
}

static void
CheckNames(const RULES *r, PCWSTR Name, const char *What)
{
    ok(NamedAs(r, Name), "%s: rules named %s (%d of %d; description = name %d, no group %d), expected %s\n", What,
       wine_dbgstr_w(r->Name), r->SameName, r->Total, r->DescIsName, r->NoGroup, wine_dbgstr_w(Name));
}

/* Waits up to Milliseconds for the rules of Program to be Allow allow rules and Block block rules (nothing else) */
static BOOL
WaitRules(INetFwPolicy2 *Policy, PCWSTR Program, int Allow, int Block, DWORD Milliseconds, RULES *pRules)
{
    DWORD Start = GetTickCount();

    for (;;)
    {
        ReadRules(Policy, Program, pRules, FALSE);
        if (pRules->Allow == Allow && pRules->Block == Block && pRules->Total == Allow + Block)
            return TRUE;
        if (GetTickCount() - Start >= Milliseconds)
            return FALSE;
        Pump(100);
    }
}

static void
StopListener(PROCESS_INFORMATION *pi)
{
    if (!pi->hProcess)
        return;
    TerminateProcess(pi->hProcess, 0);
    WaitForSingleObject(pi->hProcess, 5000);
    CloseHandle(pi->hProcess);
    CloseHandle(pi->hThread);
    ZeroMemory(pi, sizeof(*pi));
}

static BOOL
StartListener(PCWSTR Copy, PCWSTR Folder, int Port, const char *What, PROCESS_INFORMATION *pi)
{
    WCHAR Command[MAX_PATH + 40];
    STARTUPINFOW si = { sizeof(si) };

    wsprintfW(Command, L"\"%s\" fwasktime listen %d", Copy, Port);
    if (!CreateProcessW(Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, pi))
    {
        ok(0, "%s: cannot start the listener: %lu\n", What, GetLastError());
        ZeroMemory(pi, sizeof(*pi));
        return FALSE;
    }
    return TRUE;
}

/* Waits up to Milliseconds for a question about Copy. FALSE: none came */
static BOOL
WaitQuestion(PCWSTR Copy, DWORD Milliseconds, ALERT *Alert)
{
    DWORD Start;

    for (Start = GetTickCount();; )
    {
        FindAlert(Copy, Alert);
        if (Alert->Window || GetTickCount() - Start >= Milliseconds)
            break;
        Pump(50);
    }
    return Alert->Window != NULL;
}

/* Ends a question about Copy that is still open: Cancel, or, if it stays, end it without an answer. Then removes the
   rules of Copy */
static void
CloseOwnQuestion(INetFwPolicy2 *Policy, PCWSTR Copy)
{
    ALERT Alert;
    HANDLE Process;
    DWORD Owner = 0;
    RULES Rules;

    FindAlert(Copy, &Alert);
    if (Alert.Window)
    {
        /* One handle, held from here on, for the wait and the end: once it is open and still the question's process
           (fwalert.exe, owner of the window), no other process can be ended through a reused id */
        SetPrivilege(L"SeDebugPrivilege", TRUE);
        Process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                              Alert.ProcessId);
        SetPrivilege(L"SeDebugPrivilege", FALSE);
        GetWindowThreadProcessId(Alert.Window, &Owner);
        if (Process && (Owner != Alert.ProcessId || !IsAlertHandle(Process)))
        {
            CloseHandle(Process);
            Process = NULL;
        }
        PostMessageW(Alert.Window, WM_CLOSE, 0, 0);
        if (Process)
        {
            if (WaitForSingleObject(Process, 3000) != WAIT_OBJECT_0)
                TerminateProcess(Process, 0);
            CloseHandle(Process);
        }
        Pump(1000);
    }
    ReadRules(Policy, Copy, &Rules, TRUE);
}

/* Ends the question with Cancel (WM_CLOSE) or Allow access; TRUE if the dialog ended */
static BOOL
Answer(const ALERT *Alert, BOOL Allow, DWORD *pExitCode)
{
    HANDLE Process;
    BOOL Ended;

    *pExitCode = 0;
    Process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Alert->ProcessId);
    if (Allow)
        SendMessageW(GetDlgItem(Alert->Window, ALLOW_BUTTON), BM_CLICK, 0, 0);
    else
        PostMessageW(Alert->Window, WM_CLOSE, 0, 0);
    if (!Process)
        return FALSE;
    Ended = WaitForSingleObject(Process, 3000) == WAIT_OBJECT_0;
    GetExitCodeProcess(Process, pExitCode);
    CloseHandle(Process);
    /* the service writes the answer's rules after the dialog has ended (for Cancel the same rules as before) */
    if (Ended)
        Pump(1000);
    return Ended;
}

/* A copy of this program, or (Source) of the program of that name next to it, named fwquestion-PID-Tag.exe */
static BOOL
MakeCopyOf(PCWSTR Source, PCWSTR Folder, PCWSTR Tag, PWSTR Copy)
{
    WCHAR Self[MAX_PATH], *Name;

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    if (Source && (Name = wcsrchr(Self, L'\\')) != NULL)
        lstrcpynW(Name + 1, Source, (int)(ARRAYSIZE(Self) - (Name + 1 - Self)));
    wsprintfW(Copy, L"%s\\fwquestion-%lu-%s.exe", Folder, GetCurrentProcessId(), Tag);
    if (!CopyFileW(Self, Copy, FALSE))
    {
        ok(0, "cannot copy the listener %s: %lu\n", wine_dbgstr_w(Tag), GetLastError());
        return FALSE;
    }
    return TRUE;
}

static BOOL
MakeCopy(PCWSTR Folder, PCWSTR Tag, PWSTR Copy)
{
    return MakeCopyOf(NULL, Folder, Tag, Copy);
}

static void
Clean(INetFwPolicy2 *Policy, PCWSTR Copy, const char *What)
{
    RULES Rules;

    CloseOwnQuestion(Policy, Copy);
    Pump(200);
    ok(!ReadRules(Policy, Copy, &Rules, TRUE), "%s: rules were left\n", What);
    DeleteFileW(Copy);
    Pump(2000);         /* the gap before the next question */
}

/*
 * The program is asked: its two block rules are there while the question is open, named after the file name without
 * the extension in lower case. It stops listening: the rules and the question stay. It listens again: no second
 * question. Cancel: the same block rules stay.
 */
static void
RunWhileAsked(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current)
{
    const char *What = "while asked";
    WCHAR Copy[MAX_PATH], Expected[64];
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert, Again;
    HANDLE Question = NULL;
    RULES Rules;
    DWORD ExitCode;

    if (!MakeCopy(Folder, L"Asked", Copy))
        return;
    wsprintfW(Expected, L"fwquestion-%lu-asked", GetCurrentProcessId());
    CHECK(StartListener(Copy, Folder, FIRST_PORT, What, &pi), "%s: no listener\n", What);
    CHECK(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
    Question = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Alert.ProcessId);

    ReadRules(Policy, Copy, &Rules, FALSE);
    ok(AreBlockRules(&Rules, Current),
       "%s: rules %d (block %d, in %d, enabled %d, tcp %d, udp %d, profiles 0x%lx of 0x%lx in force)\n", What,
       Rules.Total, Rules.Block, Rules.In, Rules.Enabled, Rules.Tcp, Rules.Udp, Rules.Profiles, Current);
    CheckNames(&Rules, Expected, What);

    /* the program stops listening: the rules and the question stay */
    StopListener(&pi);
    Pump(1500);
    ReadRules(Policy, Copy, &Rules, FALSE);
    ok(AreBlockRules(&Rules, Current),
       "after the listener ended: rules %d (block %d, in %d, enabled %d, tcp %d, udp %d, profiles 0x%lx of 0x%lx)\n",
       Rules.Total, Rules.Block, Rules.In, Rules.Enabled, Rules.Tcp, Rules.Udp, Rules.Profiles, Current);
    ok(IsWindow(Alert.Window) && IsWindowVisible(Alert.Window), "after the listener ended: the question is gone\n");
    ok(Question && WaitForSingleObject(Question, 0) == WAIT_TIMEOUT,
       "after the listener ended: the question's process has ended\n");

    /* it listens again: no second question about it */
    CHECK(StartListener(Copy, Folder, FIRST_PORT + 1, What, &pi), "%s: no second listener\n", What);
    Pump(ASK_MS);
    FindAlert(Copy, &Again);
    ok(Again.Count == 1, "listening again while asked: %d questions about the program\n", Again.Count);
    StopListener(&pi);

    /* Cancel: the block rules stay */
    CHECK(IsWindow(Alert.Window), "%s: the question is gone before Cancel\n", What);
    CHECK(Answer(&Alert, FALSE, &ExitCode), "%s: the question stayed after Cancel\n", What);
    ok(ExitCode == FWALERT_BLOCK, "%s: the answer is 0x%lx\n", What, ExitCode);
    ok(WaitRules(Policy, Copy, 0, 2, 3000, &Rules) && AreBlockRules(&Rules, Current),
       "after Cancel: rules %d (allow %d, block %d, tcp %d, udp %d, profiles 0x%lx)\n",
       Rules.Total, Rules.Allow, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);

done:
    StopListener(&pi);
    if (Question)
        CloseHandle(Question);
    Clean(Policy, Copy, What);
}

/* Allow access: the block rules the program had while asked become its two allow rules, no block rule is left */
static void
RunAllowReplaces(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current)
{
    const char *What = "allow";
    WCHAR Copy[MAX_PATH];
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert;
    RULES Rules;
    DWORD ExitCode;

    if (!MakeCopy(Folder, L"allow", Copy))
        return;
    CHECK(StartListener(Copy, Folder, FIRST_PORT + 2, What, &pi), "%s: no listener\n", What);
    CHECK(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
    ReadRules(Policy, Copy, &Rules, FALSE);
    ok(AreBlockRules(&Rules, Current), "%s: while asked, rules %d (block %d, tcp %d, udp %d, profiles 0x%lx)\n",
       What, Rules.Total, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);
    CHECK(Answer(&Alert, TRUE, &ExitCode), "%s: the question stayed after Allow access\n", What);
    ok(WaitRules(Policy, Copy, 2, 0, 3000, &Rules) && Rules.Tcp == 1 && Rules.Udp == 1 && Rules.In == 2,
       "after Allow access: rules %d (allow %d, block %d, tcp %d, udp %d, in %d), answer 0x%lx\n",
       Rules.Total, Rules.Allow, Rules.Block, Rules.Tcp, Rules.Udp, Rules.In, ExitCode);

done:
    StopListener(&pi);
    Clean(Policy, Copy, What);
}

/*
 * The session ends while the question is open (the dialog gets WM_ENDSESSION, as at a sign-out): the dialog ends and
 * the program keeps its two block rules, unchanged; listening again gives no question
 */
static void
RunSessionEnd(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current)
{
    const char *What = "session end";
    WCHAR Copy[MAX_PATH], Expected[64];
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert, Again;
    HANDLE Process = NULL;
    RULES Rules;
    DWORD ExitCode = 0;
    DWORD_PTR Result;

    if (!MakeCopy(Folder, L"Ended", Copy))
        return;
    wsprintfW(Expected, L"fwquestion-%lu-ended", GetCurrentProcessId());
    CHECK(StartListener(Copy, Folder, FIRST_PORT + 3, What, &pi), "%s: no listener\n", What);
    CHECK(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
    ReadRules(Policy, Copy, &Rules, FALSE);
    ok(AreBlockRules(&Rules, Current), "%s: while asked, rules %d (block %d, tcp %d, udp %d, profiles 0x%lx)\n",
       What, Rules.Total, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);

    Process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Alert.ProcessId);
    CHECK(Process != NULL, "%s: cannot open the question's process: %lu\n", What, GetLastError());
    SendMessageTimeoutW(Alert.Window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 3000, &Result);
    SendMessageTimeoutW(Alert.Window, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 3000, &Result);
    CHECK(WaitForSingleObject(Process, 3000) == WAIT_OBJECT_0, "%s: the question stayed after the session end\n", What);
    GetExitCodeProcess(Process, &ExitCode);
    ok(ExitCode == FWALERT_ENDED, "%s: the dialog ended with 0x%lx\n", What, ExitCode);
    Pump(1000);
    ok(WaitRules(Policy, Copy, 0, 2, 3000, &Rules) && AreBlockRules(&Rules, Current),
       "after the session end: rules %d (allow %d, block %d, tcp %d, udp %d, profiles 0x%lx)\n",
       Rules.Total, Rules.Allow, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);
    CheckNames(&Rules, Expected, "after the session end");

    /* it listens again: blocked by its rules, no new question */
    StopListener(&pi);
    CHECK(StartListener(Copy, Folder, FIRST_PORT + 4, What, &pi), "%s: no second listener\n", What);
    Pump(ASK_MS);
    FindAlert(Copy, &Again);
    ok(Again.Count == 0, "listening again after the session end: %d questions about the program\n", Again.Count);

done:
    StopListener(&pi);
    if (Process)
        CloseHandle(Process);
    Clean(Policy, Copy, What);
}

/*
 * A program with a FileDescription: its rules are named after it, and the description is the same text. A '|' in it
 * (the separator of the stored rule text) becomes a blank and adds nothing to the rule: the rules stay block rules
 */
static void
RunDescribed(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current, PCWSTR Source, PCWSTR Tag, PCWSTR Expected,
             int Port, const char *What)
{
    WCHAR Copy[MAX_PATH], Command[MAX_PATH + 40];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert;
    RULES Rules;

    if (!MakeCopyOf(Source, Folder, Tag, Copy))
        return;
    wsprintfW(Command, L"\"%s\" listen %d", Copy, Port);
    if (!CreateProcessW(Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, &pi))
    {
        ok(0, "%s: cannot start the listener: %lu\n", What, GetLastError());
        ZeroMemory(&pi, sizeof(pi));
        goto done;
    }
    CHECK(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
    ReadRules(Policy, Copy, &Rules, FALSE);
    ok(AreBlockRules(&Rules, Current), "%s: while asked, rules %d (block %d, allow %d, tcp %d, udp %d, profiles 0x%lx)\n",
       What, Rules.Total, Rules.Block, Rules.Allow, Rules.Tcp, Rules.Udp, Rules.Profiles);
    CheckNames(&Rules, Expected, What);

done:
    StopListener(&pi);
    Clean(Policy, Copy, What);
}

/*
 * The program's file is free while its question is open: once the program has ended, its file can be renamed and
 * deleted and its folder removed (an update or an uninstall does not wait for the answer). The question still shows
 * the name and the path it was asked with, and after Cancel the block rules keep the name they had at ask time
 */
static void
RunFileFree(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current)
{
    const char *What = "file free";
    WCHAR Own[MAX_PATH], Copy[MAX_PATH], Moved[MAX_PATH + 4], Command[MAX_PATH + 40], Text[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert;
    RULES Rules;
    DWORD ExitCode;
    BOOL Made = FALSE, Gone = FALSE, Removed = FALSE;

    Copy[0] = Moved[0] = 0;
    wsprintfW(Own, L"%s\\held", Folder);
    CHECK(CreateDirectoryW(Own, NULL), "%s: cannot create the program's folder: %lu\n", What, GetLastError());
    CHECK(Made = MakeCopyOf(L"fwquestion_desc.exe", Own, L"Held", Copy), "%s: no copy\n", What);
    /* the working directory is the parent: only the program file itself is in its folder */
    wsprintfW(Command, L"\"%s\" listen %d", Copy, FIRST_PORT + 20);
    CHECK(CreateProcessW(Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, &pi),
          "%s: cannot start the listener: %lu\n", What, GetLastError());
    CHECK(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
    StopListener(&pi);
    Pump(1500);

    wsprintfW(Moved, L"%s.old", Copy);
    ok(MoveFileW(Copy, Moved), "%s: the program cannot be renamed while it is asked about: %lu\n", What,
       GetLastError());
    Gone = DeleteFileW(Moved);
    ok(Gone, "%s: the renamed program cannot be deleted while it is asked about: %lu\n", What, GetLastError());
    Removed = RemoveDirectoryW(Own);
    ok(Removed, "%s: the program's folder cannot be removed while it is asked about: %lu\n", What, GetLastError());

    CHECK(IsWindow(Alert.Window) && IsWindowVisible(Alert.Window), "%s: the question went with the file\n", What);
    /* WM_GETTEXT: the name may be an edit control, whose text is not its window name */
    Text[0] = 0;
    SendDlgItemMessageW(Alert.Window, NAME_TEXT, WM_GETTEXT, ARRAYSIZE(Text), (LPARAM)Text);
    ok(!wcscmp(Text, DESC_NAME), "%s: the question shows the name %s\n", What, wine_dbgstr_w(Text));
    Text[0] = 0;
    GetDlgItemTextW(Alert.Window, PATH_TEXT, Text, ARRAYSIZE(Text));
    ok(!_wcsicmp(Text, Copy), "%s: the question shows the path %s\n", What, wine_dbgstr_w(Text));

    CHECK(Answer(&Alert, FALSE, &ExitCode), "%s: the question stayed after Cancel\n", What);
    ok(ExitCode == FWALERT_BLOCK, "%s: the answer is 0x%lx\n", What, ExitCode);
    ok(WaitRules(Policy, Copy, 0, 2, 3000, &Rules) && AreBlockRules(&Rules, Current),
       "%s, after Cancel: rules %d (allow %d, block %d, tcp %d, udp %d, profiles 0x%lx)\n", What,
       Rules.Total, Rules.Allow, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);
    CheckNames(&Rules, DESC_NAME, "file free, after Cancel");

done:
    StopListener(&pi);
    if (Made)
    {
        Clean(Policy, Copy, What);
        if (!Gone)
            DeleteFileW(Moved);
    }
    if (!Removed)
        RemoveDirectoryW(Own);
}

/*
 * The question shows the name it is started with (the service passes the one its rules get), not the program's own
 * FileDescription read again; an empty name: the file name without its extension. The dialog is started here directly,
 * for a copy of fwquestion_desc.exe, and ended with Cancel
 */
static void
RunGivenName(PCWSTR Folder)
{
    static const struct { PCWSTR Argument, Shown; } Cases[] =
    {
        { L"\"Name \\\"Given\\\" By The Service\"", L"Name \"Given\" By The Service" },
        { L"\"\"", NULL },
    };
    const char *What = "given name";
    WCHAR Exe[MAX_PATH], Copy[MAX_PATH], Command[3 * MAX_PATH], Text[MAX_PATH], Base[MAX_PATH], *Dot;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    ALERT Alert;
    DWORD ExitCode;
    BOOL Made = FALSE;
    int i;

    GetSystemDirectoryW(Exe, MAX_PATH);
    lstrcatW(Exe, L"\\fwalert.exe");
    CHECK(Made = MakeCopyOf(L"fwquestion_desc.exe", Folder, L"Given", Copy), "%s: no copy\n", What);
    lstrcpyW(Base, wcsrchr(Copy, L'\\') + 1);
    if ((Dot = wcsrchr(Base, L'.')) != NULL)
        *Dot = 0;
    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        wsprintfW(Command, L"\"%s\" /prompt 2 \"%s\" %s", Exe, Copy, Cases[i].Argument);
        if (!CreateProcessW(Exe, Command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        {
            ok(0, "%s %d: cannot start the dialog: %lu\n", What, i, GetLastError());
            continue;
        }
        CloseHandle(pi.hThread);
        if (WaitQuestion(Copy, 10000, &Alert))
        {
            Text[0] = 0;
            SendDlgItemMessageW(Alert.Window, NAME_TEXT, WM_GETTEXT, ARRAYSIZE(Text), (LPARAM)Text);
            ok(!wcscmp(Text, Cases[i].Shown ? Cases[i].Shown : Base), "%s %d: the question shows the name %s\n", What,
               i, wine_dbgstr_w(Text));
            ok(Answer(&Alert, FALSE, &ExitCode) && ExitCode == FWALERT_BLOCK, "%s %d: the answer is 0x%lx\n", What, i,
               ExitCode);
        }
        else
            ok(0, "%s %d: no dialog\n", What, i);
        /* the dialog this test started, and no other process, does not stay on the desktop */
        if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0)
        {
            TerminateProcess(pi.hProcess, 0);
            WaitForSingleObject(pi.hProcess, 3000);
        }
        CloseHandle(pi.hProcess);
    }

done:
    if (Made)
        DeleteFileW(Copy);
}

#define MANY 5          /* programs that listen one after the other */
#define MANY_GAP_MS 2000

/*
 * Five programs start to listen 2 s apart and nobody answers: 10 s after the last start each has its own question on
 * screen, all five at the same time, and each has its two block rules. Cancel on one leaves its block rules
 */
static void
RunManyPrograms(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current)
{
    WCHAR Copy[MANY][MAX_PATH], Tag[16];
    PROCESS_INFORMATION pi[MANY];
    ALERT Alert;
    RULES Rules;
    DWORD Start, ExitCode;
    int i, Made = 0, Asked = 0;

    ZeroMemory(pi, sizeof(pi));
    for (Made = 0; Made < MANY; Made++)
    {
        wsprintfW(Tag, L"many%d", Made + 1);
        if (!MakeCopy(Folder, Tag, Copy[Made]))
            goto done;
    }
    Start = GetTickCount();
    for (i = 0; i < MANY; i++)
    {
        while (GetTickCount() - Start < (DWORD)i * MANY_GAP_MS)
            Pump(50);
        CHECK(StartListener(Copy[i], Folder, FIRST_PORT + 10 + i, "many", &pi[i]), "many: no listener %d\n", i + 1);
    }
    while (GetTickCount() - Start < (MANY - 1) * MANY_GAP_MS + 10000)
        Pump(50);

    for (i = 0; i < MANY; i++)
    {
        FindAlert(Copy[i], &Alert);
        ok(Alert.Count == 1, "many: %d questions about program %d, 10 s after the last start\n", Alert.Count, i + 1);
        if (Alert.Count)
            Asked++;
        ReadRules(Policy, Copy[i], &Rules, FALSE);
        ok(AreBlockRules(&Rules, Current), "many: program %d, rules %d (block %d, tcp %d, udp %d, profiles 0x%lx)\n",
           i + 1, Rules.Total, Rules.Block, Rules.Tcp, Rules.Udp, Rules.Profiles);
    }
    ok(Asked == MANY, "many: %d of %d programs asked at the same time\n", Asked, MANY);

    /* Cancel on the first: its own block rules */
    FindAlert(Copy[0], &Alert);
    CHECK(Alert.Window, "many: no question to cancel\n");
    ok(Answer(&Alert, FALSE, &ExitCode) && ExitCode == FWALERT_BLOCK, "many: Cancel gave 0x%lx\n", ExitCode);
    ok(WaitRules(Policy, Copy[0], 0, 2, 3000, &Rules) && AreBlockRules(&Rules, Current),
       "many, after Cancel: rules %d (allow %d, block %d)\n", Rules.Total, Rules.Allow, Rules.Block);

done:
    for (i = 0; i < MANY; i++)
        StopListener(&pi[i]);
    for (i = Made; i-- > 0; )
        Clean(Policy, Copy[i], "many");
}

/* The listener's own token gets a security descriptor that lets only its user open it: the firewall service (SYSTEM)
   cannot read it. Its process stays as it was */
static BOOL
ListenPrivate(void)
{
    BYTE UserBuf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    ULONG AclBuf[64];
    SECURITY_DESCRIPTOR Sd;
    HANDLE Token;
    DWORD Length;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | WRITE_DAC, &Token))
        return FALSE;
    Ret = GetTokenInformation(Token, TokenUser, UserBuf, sizeof(UserBuf), &Length) &&
          InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION) &&
          InitializeAcl((PACL)AclBuf, sizeof(AclBuf), ACL_REVISION) &&
          AddAccessAllowedAce((PACL)AclBuf, ACL_REVISION, TOKEN_ALL_ACCESS, ((TOKEN_USER *)UserBuf)->User.Sid) &&
          SetSecurityDescriptorDacl(&Sd, TRUE, (PACL)AclBuf, FALSE) &&
          SetKernelObjectSecurity(Token, DACL_SECURITY_INFORMATION, &Sd);
    CloseHandle(Token);
    return Ret;
}

static int
Listen(int Port)
{
    struct sockaddr_in Address;
    WSADATA Data;
    SOCKET Socket;

    int Error;

    /* the exit code names the step that failed (1 WSAStartup, 2 socket, 3 bind, 4 listen; 5 the private token) and
       its error */
    Error = WSAStartup(MAKEWORD(2, 2), &Data);
    if (Error)
        return 0x10000 | Error;
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Socket == INVALID_SOCKET)
        return 0x20000 | WSAGetLastError();
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_port = htons((u_short)Port);
    if (bind(Socket, (struct sockaddr *)&Address, sizeof(Address)))
        return 0x30000 | WSAGetLastError();
    if (listen(Socket, 1))
        return 0x40000 | WSAGetLastError();
    Sleep(30000);
    return 0;
}

/* The policy, the profiles in force and an empty folder of this process for the listener copies; FALSE (skipped) if
   the firewall would not ask here */
static BOOL
Prepare(INetFwPolicy2 **pPolicy, LONG *pCurrent, PWSTR Folder)
{
    static const NET_FW_PROFILE_TYPE2 Profiles[] = { NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC };
    WCHAR System[MAX_PATH], Temp[MAX_PATH];
    int i;

    *pPolicy = NULL;
    *pCurrent = 0;
    pQueryFullProcessImageNameW = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    GetSystemDirectoryW(System, ARRAYSIZE(System));
    wcscat(System, L"\\fwalert.exe");
    if (!pQueryFullProcessImageNameW || GetFileAttributesW(System) == INVALID_FILE_ATTRIBUTES)
    {
        skip("Not a system with this firewall prompt\n");
        return FALSE;
    }
    if (FAILED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)pPolicy)))
    {
        skip("No firewall policy\n");
        *pPolicy = NULL;
        return FALSE;
    }
    INetFwPolicy2_get_CurrentProfileTypes(*pPolicy, pCurrent);
    for (i = 0; i < ARRAYSIZE(Profiles); i++)
    {
        VARIANT_BOOL Enabled = VARIANT_FALSE, Quiet = VARIANT_TRUE;

        if (!(*pCurrent & Profiles[i]))
            continue;
        INetFwPolicy2_get_FirewallEnabled(*pPolicy, Profiles[i], &Enabled);
        INetFwPolicy2_get_NotificationsDisabled(*pPolicy, Profiles[i], &Quiet);
        if (Enabled && !Quiet)
            break;
    }
    if (i == ARRAYSIZE(Profiles))
    {
        skip("The firewall would not ask (off, or notifications off)\n");
        return FALSE;
    }
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    GetLongPathNameW(Temp, Temp, ARRAYSIZE(Temp));
    wsprintfW(Folder, L"%sfwquestion-%lu", Temp, GetCurrentProcessId());
    CreateDirectoryW(Folder, NULL);
    return TRUE;
}

static void
Finish(INetFwPolicy2 *Policy, PCWSTR Folder)
{
    if (Folder[0])
        RemoveDirectoryW(Folder);
    if (Policy)
        INetFwPolicy2_Release(Policy);
    CoUninitialize();
}

START_TEST(fwasktime)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "listen"))
    {
        if (argc >= 5 && !strcmp(argv[4], "private") && !ListenPrivate())
            exit(0x50000 | (GetLastError() & 0xffff));
        exit(Listen(atoi(argv[3])));
    }

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
    {
        RunWhileAsked(Policy, Folder, Current);
        RunAllowReplaces(Policy, Folder, Current);
    }
    Finish(Policy, Folder);
}

START_TEST(fwsessionend)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
        RunSessionEnd(Policy, Folder, Current);
    Finish(Policy, Folder);
}

/*
 * Besides the two above: a FileDescription without a terminator, whose stated length runs past its node, gives a name
 * cut at the end of the node; one whose node states a length far larger than the resource gives the file name form.
 * Both programs are still asked, with their block rules
 */
START_TEST(fwnames)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"", LongName[64];
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
    {
        RunDescribed(Policy, Folder, Current, L"fwquestion_desc.exe", L"Desc", DESC_NAME, FIRST_PORT + 5, "described");
        RunDescribed(Policy, Folder, Current, L"fwquestion_bar.exe", L"Bar", BAR_NAME, FIRST_PORT + 6, "with a '|'");
        RunDescribed(Policy, Folder, Current, L"fwquestion_noterm.exe", L"Noterm", NOTERM_NAME, FIRST_PORT + 7,
                     "no terminator");
        wsprintfW(LongName, L"fwquestion-%lu-long", GetCurrentProcessId());
        RunDescribed(Policy, Folder, Current, L"fwquestion_long.exe", L"Long", LongName, FIRST_PORT + 8,
                     "stated length past the resource");
    }
    Finish(Policy, Folder);
}

static BOOL
HasValue(PCWSTR Key, PCWSTR Name)
{
    HKEY hk;
    BOOL Found;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &hk))
        return FALSE;
    Found = !RegQueryValueExW(hk, Name, NULL, NULL, NULL, NULL);
    RegCloseKey(hk);
    return Found;
}

/*
 * Stops and starts mpssvc; TRUE once it runs again, else *Step says what failed. Administrators may not stop the
 * firewall service (its descriptor gives that to SYSTEM only, as on Windows), but they may change its descriptor: the
 * test adds stop for administrators for the restart and puts the saved descriptor back afterwards. Whatever failed,
 * a service that does not run at the end is started again (the later rows need it) before the descriptor goes back.
 * NoStart: the restart starts nothing itself, as if the start had failed (to check that the service runs afterwards)
 */
static BOOL
RestartFirewall(BOOL NoStart, const char **Step, DWORD *Error)
{
    SC_HANDLE Manager, Guard = NULL, Service = NULL;
    PSECURITY_DESCRIPTOR Saved = NULL, Granted = NULL;
    PWSTR Text = NULL, Grant = NULL;
    SERVICE_STATUS Status = { 0 };
    DWORD Needed = 0;
    BOOL Running = FALSE;
    int i;

    *Step = "open the service manager";
    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        goto out;
    *Step = "open the service for its descriptor";
    Guard = OpenServiceW(Manager, L"mpssvc", READ_CONTROL | WRITE_DAC);
    if (!Guard)
        goto out;
    *Step = "read the descriptor";
    QueryServiceObjectSecurity(Guard, DACL_SECURITY_INFORMATION, NULL, 0, &Needed);
    Saved = Needed ? HeapAlloc(GetProcessHeap(), 0, Needed) : NULL;
    if (!Saved || !QueryServiceObjectSecurity(Guard, DACL_SECURITY_INFORMATION, Saved, Needed, &Needed) ||
        !ConvertSecurityDescriptorToStringSecurityDescriptorW(Saved, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &Text,
                                                              NULL))
        goto out;
    *Step = "grant stop for the restart";
    Grant = HeapAlloc(GetProcessHeap(), 0, (wcslen(Text) + 32) * sizeof(WCHAR));
    if (!Grant)
        goto out;
    wcscpy(Grant, Text);
    wcscat(Grant, L"(A;;WP;;;BA)");
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Grant, SDDL_REVISION_1, &Granted, NULL) ||
        !SetServiceObjectSecurity(Guard, DACL_SECURITY_INFORMATION, Granted))
        goto out;
    *Step = "open the service to restart it";
    Service = OpenServiceW(Manager, L"mpssvc", SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!Service)
        goto out;
    *Step = "stop the service";
    if (!ControlService(Service, SERVICE_CONTROL_STOP, &Status))
        goto out;
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_STOPPED; i++)
        Sleep(100);
    *Step = "start the service";
    if (NoStart)
    {
        SetLastError(ERROR_SERVICE_NOT_ACTIVE);
        goto out;
    }
    if (!StartServiceW(Service, 0, NULL))
        goto out;
    for (i = 0; i < 100 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_RUNNING; i++)
        Sleep(100);
    Running = Status.dwCurrentState == SERVICE_RUNNING;

out:
    *Error = GetLastError();
    if (Service && !Running)
    {
        /* the service must run for the rows after this one: let a stop end, then start it */
        for (i = 0; i < 200 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOP_PENDING; i++)
            Sleep(100);
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED)
            StartServiceW(Service, 0, NULL);
        for (i = 0; i < 200 && QueryServiceStatus(Service, &Status) && Status.dwCurrentState != SERVICE_RUNNING; i++)
            Sleep(100);
        ok(Status.dwCurrentState == SERVICE_RUNNING, "the firewall service does not run after the failed restart "
           "(state %lu)\n", Status.dwCurrentState);
    }
    if (Granted)
    {
        /* the service's own descriptor again */
        if (!SetServiceObjectSecurity(Guard, DACL_SECURITY_INFORMATION, Saved))
        {
            ok(0, "cannot put the firewall service's descriptor back: %lu\n", GetLastError());
            Running = FALSE;
        }
        LocalFree(Granted);
    }
    if (Service)
        CloseServiceHandle(Service);
    if (Guard)
        CloseServiceHandle(Guard);
    if (Manager)
        CloseServiceHandle(Manager);
    if (Text)
        LocalFree(Text);
    if (Grant)
        HeapFree(GetProcessHeap(), 0, Grant);
    if (Saved)
        HeapFree(GetProcessHeap(), 0, Saved);
    return Running;
}

/*
 * The service ended while a question was open, so the question's rule is still noted as its own: when the service
 * starts again it deletes that rule and the note. A noted rule that is not of a question's form (its description
 * differs from its name) stays, only its note goes; a rule without a note stays. The rules are disabled and for a
 * program that does not exist. Run it last of the firewall question rows: it restarts the service.
 * "fwleftover nostart": the restart starts nothing itself; the row fails, and the service must run afterwards
 */
START_TEST(fwleftover)
{
    static const WCHAR Rule[] = L"v2.30|Action=Block|Active=FALSE|Dir=In|Protocol=6|App=C:\\fwquestion-leftover.exe|"
                                L"Name=fwquestion leftover|Desc=fwquestion leftover|";
    static const WCHAR NotOwn[] = L"v2.30|Action=Block|Active=FALSE|Dir=In|Protocol=6|App=C:\\fwquestion-leftover.exe|"
                                  L"Name=fwquestion leftover|Desc=an administrator's rule|";
    WCHAR System[MAX_PATH], Noted[48], Other[48], Kept[48];
    HKEY Rules = NULL, Open = NULL;
    const char *Step = "";
    DWORD Error = 0;
    BOOL Planted, NoStart;
    char **argv;
    int argc, i;

    argc = winetest_get_mainargs(&argv);
    NoStart = argc >= 3 && !strcmp(argv[2], "nostart");

    GetSystemDirectoryW(System, ARRAYSIZE(System));
    wcscat(System, L"\\fwalert.exe");
    if (GetFileAttributesW(System) == INVALID_FILE_ATTRIBUTES)
    {
        skip("Not a system with this firewall prompt\n");
        return;
    }
    wsprintfW(Noted, L"{FC0E57A1-0000-4000-8000-%012lX}", GetCurrentProcessId());
    wsprintfW(Other, L"{FC0E57A2-0000-4000-8000-%012lX}", GetCurrentProcessId());
    wsprintfW(Kept, L"{FC0E57A3-0000-4000-8000-%012lX}", GetCurrentProcessId());
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RULES_KEY, 0, KEY_SET_VALUE, &Rules) ||
        RegCreateKeyExW(HKEY_LOCAL_MACHINE, OPEN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Open, NULL))
    {
        skip("The firewall rules cannot be written here (not an administrator)\n");
        goto done;
    }
    Planted = !RegSetValueExW(Rules, Noted, 0, REG_SZ, (const BYTE *)Rule, sizeof(Rule)) &&
              !RegSetValueExW(Rules, Other, 0, REG_SZ, (const BYTE *)Rule, sizeof(Rule)) &&
              !RegSetValueExW(Rules, Kept, 0, REG_SZ, (const BYTE *)NotOwn, sizeof(NotOwn)) &&
              !RegSetValueExW(Open, Noted, 0, REG_NONE, NULL, 0) &&
              !RegSetValueExW(Open, Kept, 0, REG_NONE, NULL, 0);
    CHECK(Planted, "cannot write the rules and the notes\n");
    CHECK(RestartFirewall(NoStart, &Step, &Error), "the firewall service does not run again: cannot %s (%lu)\n",
          Step, Error);
    /* the clean-up runs once the service is running */
    for (i = 0; i < 50 && (HasValue(RULES_KEY, Noted) || HasValue(OPEN_KEY, Noted) || HasValue(OPEN_KEY, Kept)); i++)
        Sleep(100);
    ok(!HasValue(RULES_KEY, Noted), "the open question's rule is still there\n");
    ok(!HasValue(OPEN_KEY, Noted), "the open question's note is still there\n");
    ok(HasValue(RULES_KEY, Kept), "a noted rule that is not of a question's form was deleted\n");
    ok(!HasValue(OPEN_KEY, Kept), "the note of a rule that is not of a question's form is still there\n");
    ok(HasValue(RULES_KEY, Other), "the rule without a note was deleted\n");

done:
    if (Rules)
    {
        RegDeleteValueW(Rules, Noted);
        RegDeleteValueW(Rules, Other);
        RegDeleteValueW(Rules, Kept);
        RegCloseKey(Rules);
    }
    if (Open)
    {
        RegDeleteValueW(Open, Noted);
        RegDeleteValueW(Open, Kept);
        RegCloseKey(Open);
    }
}

START_TEST(fwprogramfile)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
    {
        RunFileFree(Policy, Folder, Current);
        RunGivenName(Folder);
    }
    Finish(Policy, Folder);
}

START_TEST(fwmanyquestions)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
        RunManyPrograms(Policy, Folder, Current);
    Finish(Policy, Folder);
}

typedef LONG (NTAPI *PFN_CREATELOWBOX)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PSID_AND_ATTRIBUTES, ULONG,
                                       HANDLE *);

/* A primary token for a listener: L a Low copy of this process's token; T an Untrusted copy; R a restricted copy
   (Administrators deny-only, no privileges but SeChangeNotify, restricting SIDs the user, Everyone, Users, RESTRICTED
   and the logon SID); W the same, write-restricted; X that write-restricted token at Low; A an AppContainer token
   without capabilities; U a copy of this process's token (the listener then makes its own token unreadable to anybody
   but its user: ListenPrivate). NULL if it cannot be made here */
static HANDLE
ListenerToken(char Kind)
{
    static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY }, World = { SECURITY_WORLD_SID_AUTHORITY };
    static SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    BYTE UserBuf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], GroupBuf[4096];
    TOKEN_MANDATORY_LABEL Low;
    SID_AND_ATTRIBUTES Deny[1], Restrict[5];
    PSID Admins = NULL, Everyone = NULL, Users = NULL, Restricted = NULL, LowSid = NULL, Package = NULL;
    TOKEN_GROUPS *Groups = (TOKEN_GROUPS *)GroupBuf;
    HANDLE Self = NULL, Token = NULL, Primary = NULL;
    PFN_CREATELOWBOX pNtCreateLowBoxToken;
    DWORD Length, i, Count = 0;
    LONG Status;

    /* a restricted copy is opened with this handle's access: TOKEN_ADJUST_DEFAULT lets X set its integrity level */
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT,
                          &Self))
        return NULL;
    switch (Kind)
    {
    case 'L':
    case 'T':
        if (!DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Token))
            Token = NULL;
        break;
    case 'R':
    case 'W':
    case 'X':
        if (!GetTokenInformation(Self, TokenUser, UserBuf, sizeof(UserBuf), &Length) ||
            !GetTokenInformation(Self, TokenGroups, GroupBuf, sizeof(GroupBuf), &Length) ||
            !AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                      &Admins) ||
            !AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone) ||
            !AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0,
                                      &Users) ||
            !AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted))
            break;
        Deny[0].Sid = Admins;
        Deny[0].Attributes = 0;
        Restrict[Count++].Sid = ((TOKEN_USER *)UserBuf)->User.Sid;
        Restrict[Count++].Sid = Everyone;
        Restrict[Count++].Sid = Users;
        Restrict[Count++].Sid = Restricted;
        for (i = 0; i < Groups->GroupCount; i++)
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            {
                Restrict[Count++].Sid = Groups->Groups[i].Sid;
                break;
            }
        for (i = 0; i < Count; i++)
            Restrict[i].Attributes = 0;
        if (!CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE | (Kind != 'R' ? WRITE_RESTRICTED : 0), 1, Deny, 0, NULL,
                                   Count, Restrict, &Token))
            Token = NULL;
        break;
    case 'A':
        pNtCreateLowBoxToken = (PFN_CREATELOWBOX)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
        if (!pNtCreateLowBoxToken ||
            !ConvertStringSidToSidW(L"S-1-15-2-1-2-3-4-5-6-7", &Package) ||
            !DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
            break;
        Status = pNtCreateLowBoxToken(&Token, Primary, TOKEN_ALL_ACCESS, NULL, Package, 0, NULL, 0, NULL);
        if (Status < 0)
        {
            Token = NULL;
            SetLastError(ERROR_ACCESS_DENIED);
            trace("NtCreateLowBoxToken: status 0x%lx\n", Status);
        }
        break;
    case 'U':
        if (!DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Token))
            Token = NULL;
        break;
    }
    if (Token && (Kind == 'L' || Kind == 'T' || Kind == 'X'))
    {
        if (AllocateAndInitializeSid(&Label, 1, Kind == 'T' ? SECURITY_MANDATORY_UNTRUSTED_RID : SECURITY_MANDATORY_LOW_RID,
                                     0, 0, 0, 0, 0, 0, 0, &LowSid))
        {
            Low.Label.Sid = LowSid;
            Low.Label.Attributes = SE_GROUP_INTEGRITY;
        }
        if (!LowSid || !SetTokenInformation(Token, TokenIntegrityLevel, &Low, sizeof(Low)))
        {
            CloseHandle(Token);
            Token = NULL;
        }
    }
    if (Primary) CloseHandle(Primary);
    if (Package) LocalFree(Package);
    if (LowSid) FreeSid(LowSid);
    if (Admins) FreeSid(Admins);
    if (Everyone) FreeSid(Everyone);
    if (Users) FreeSid(Users);
    if (Restricted) FreeSid(Restricted);
    CloseHandle(Self);
    return Token;
}

/*
 * A listener with Kind's token (ListenerToken): no question about it within the time a question takes. A Low listener
 * gets the two block rules at once, named as an asked program's; a restricted one, one in an AppContainer and one
 * whose token the firewall service cannot read get no rule. A write-restricted listener (at Medium or at Low) and an
 * Untrusted one are asked, as an unrestricted one is. A token that cannot be made here, or an AppContainer or Untrusted
 * listener that cannot start or listen, is skipped
 */
static void
RunListenerToken(INetFwPolicy2 *Policy, PCWSTR Folder, LONG Current, char Kind, PCWSTR Tag, int Port, const char *What)
{
    WCHAR Copy[MAX_PATH], Command[MAX_PATH + 40], Expected[64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    PSECURITY_DESCRIPTOR Sd = NULL;
    HANDLE Token;
    ALERT Alert;
    RULES Rules;
    DWORD Error;

    Token = ListenerToken(Kind);
    if (!Token)
    {
        skip("%s: no such token here (%lu)\n", What, GetLastError());
        return;
    }
    if (!MakeCopy(Folder, Tag, Copy))
    {
        CloseHandle(Token);
        return;
    }
    /* the copy can be read and run by a program in an AppContainer as well */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)(A;;0x1200a9;;;AC)", SDDL_REVISION_1, &Sd,
                                                             NULL))
    {
        SetFileSecurityW(Copy, DACL_SECURITY_INFORMATION, Sd);
        LocalFree(Sd);
    }
    wsprintfW(Expected, L"fwquestion-%lu-%s", GetCurrentProcessId(), Tag);
    CharLowerW(Expected);
    wsprintfW(Command, L"\"%s\" fwasktime listen %d%s", Copy, Port, Kind == 'U' ? L" private" : L"");
    if (!CreateProcessAsUserW(Token, Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, &pi))
    {
        Error = GetLastError();
        ZeroMemory(&pi, sizeof(pi));
        if (Kind == 'A' || Kind == 'T' || Error == ERROR_PRIVILEGE_NOT_HELD)
            skip("%s: the listener cannot start: %lu\n", What, Error);
        else
            ok(0, "%s: the listener cannot start: %lu\n", What, Error);
        goto done;
    }
    /* a listener that could not bind its port ends at once */
    if (WaitForSingleObject(pi.hProcess, 1500) != WAIT_TIMEOUT)
    {
        Error = 0;
        GetExitCodeProcess(pi.hProcess, &Error);
        if (Kind == 'A' || Kind == 'T')
            skip("%s: the listener does not listen (exit 0x%lx)\n", What, Error);
        else
            ok(0, "%s: the listener does not listen (exit 0x%lx)\n", What, Error);
        goto done;
    }
    if (Kind == 'W' || Kind == 'X' || Kind == 'T')
    {
        /* asked as an unrestricted listener is: its two block rules are there while the question is open */
        ok(WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall did not ask\n", What);
        ReadRules(Policy, Copy, &Rules, FALSE);
        ok(AreBlockRules(&Rules, Current),
           "%s: rules %d while asked (block %d, in %d, enabled %d, tcp %d, udp %d, profiles 0x%lx of 0x%lx)\n", What,
           Rules.Total, Rules.Block, Rules.In, Rules.Enabled, Rules.Tcp, Rules.Udp, Rules.Profiles, Current);
        CheckNames(&Rules, Expected, What);
        goto done;
    }
    ok(!WaitQuestion(Copy, ASK_MS, &Alert), "%s: the firewall asked about it\n", What);
    if (Kind == 'L')
    {
        ok(WaitRules(Policy, Copy, 0, 2, 3000, &Rules) && AreBlockRules(&Rules, Current),
           "%s: rules %d (block %d, in %d, enabled %d, tcp %d, udp %d, profiles 0x%lx of 0x%lx)\n", What, Rules.Total,
           Rules.Block, Rules.In, Rules.Enabled, Rules.Tcp, Rules.Udp, Rules.Profiles, Current);
        CheckNames(&Rules, Expected, What);
    }
    else
    {
        ReadRules(Policy, Copy, &Rules, FALSE);
        ok(Rules.Total == 0, "%s: %d rules for it\n", What, Rules.Total);
    }

done:
    StopListener(&pi);
    CloseHandle(Token);
    Clean(Policy, Copy, What);
}

/*
 * Who is asked follows the listener's own token: a Low listener is not asked and gets its block rules at once; a
 * listener with a restricted token, in an AppContainer, or with a token the service cannot read, is not asked and gets
 * no rule. The listeners that are asked are in fwlistenerasked
 */
START_TEST(fwlistenertoken)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
    {
        RunListenerToken(Policy, Folder, Current, 'L', L"Low", FIRST_PORT + 30, "low listener");
        RunListenerToken(Policy, Folder, Current, 'R', L"Restricted", FIRST_PORT + 31, "restricted listener");
        RunListenerToken(Policy, Folder, Current, 'A', L"Container", FIRST_PORT + 32, "appcontainer listener");
        RunListenerToken(Policy, Folder, Current, 'U', L"Unreadable", FIRST_PORT + 33, "unreadable token listener");
    }
    Finish(Policy, Folder);
}

/*
 * Listeners whose token is not plain Medium and that are asked all the same: a write-restricted one, a write-restricted
 * one at Low, and an Untrusted one
 */
START_TEST(fwlistenerasked)
{
    INetFwPolicy2 *Policy;
    WCHAR Folder[MAX_PATH] = L"";
    LONG Current;

    CoInitialize(NULL);
    if (Prepare(&Policy, &Current, Folder))
    {
        RunListenerToken(Policy, Folder, Current, 'W', L"WriteRestricted", FIRST_PORT + 34, "write-restricted listener");
        RunListenerToken(Policy, Folder, Current, 'X', L"WriteRestrictedLow", FIRST_PORT + 35,
                         "write-restricted low listener");
        RunListenerToken(Policy, Folder, Current, 'T', L"Untrusted", FIRST_PORT + 36, "untrusted listener");
    }
    Finish(Policy, Folder);
}

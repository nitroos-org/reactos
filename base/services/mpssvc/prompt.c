/*
 * PROJECT:     NitroOS basic firewall
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The block prompt: "NitroOS Firewall has blocked some features of this app".
 *
 * How it works. The kernel filter reports the local endpoints that accept traffic (IOCTL_NITROFW_GET_LISTENERS: TCP
 * listeners, UDP sockets bound to an explicit port, with the creator's process id). Once a second, while the filter
 * enforces, mpssvc looks at the endpoints it has not handled yet and for each one decides, in user mode where the
 * rules and settings are:
 *   - the program (full image path of the process) is shown to the user once per profile: the first time it listens
 *     while no inbound rule of that profile (allow or block, for the program or for the port) covers it;
 *   - only profiles that are active, enabled, have notifications on (DisableNotifications = 0, the setting
 *     firewall.cpl writes), have no "block all incoming" and whose default inbound action is block are asked about;
 *   - loopback-only listeners are not asked about (loopback always passes the filter), nor are services (a
 *     service has nobody to answer);
 *   - the listener's own token decides as well: a program in an AppContainer or with a restricted token is not asked
 *     and gets no rule (the default inbound action blocks it); a write-restricted token counts as unrestricted; a
 *     program below Medium integrity (Low) is not asked either, and gets the two block rules described below at once,
 *     as Windows does, when the user of its session is one who would be asked (an administrator).
 * The dialog (fwalert.exe) is started by mpssvc in the SESSION OF THE LISTENING PROCESS, with that session's user
 * token: WTSQueryUserToken when it returns a real user token, otherwise the token of the shell (explorer.exe) of
 * that session. Nothing here assumes session 0: when the interactive desktop moves to session 1 the listener's
 * session id is 1, the shell is looked up there, and the dialog appears on that desktop (winsta0\default).
 * Each question has a dialog and a worker thread of its own: a second program is asked while the first question is
 * still open, as on Windows (one question per program, at most PROMPT_MAX_OPEN at the same time, PROMPT_MIN_GAP_MS
 * between two new dialogs).
 * When the program is asked, mpssvc first writes two inbound block rules for it (TCP and UDP, program = the
 * listener's path, the profiles asked), as Windows does: while the question is open the program is blocked by its own
 * rules, also after it has stopped listening, and it is not asked again. The dialog only returns an answer (its exit
 * code); mpssvc validates it and rewrites those two rules itself:
 *   Allow access -> allow rules, for the checked profiles (as the Windows prompt does);
 *   Cancel / closed -> they stay block rules, so the question is not asked again;
 *   the session ends while the question is open (FWALERT_ENDED, the dialog's answer to WM_ENDSESSION) -> they stay
 *     block rules, as Windows keeps them after a sign-out with the question open.
 * The rules are named as Windows names them: the program's FileDescription, or else its file name without the
 * extension in lower case; the description is the same text, the group is empty. The FileDescription comes from a
 * file the listener chose: mpssvc copies the raw version resource and walks it itself, every length checked against
 * the copy, and takes the file name form when anything does not fit.
 * The ids of an open question's own rules are kept under the service's Parameters key until the question has ended
 * and its rules are final. When the service starts, the rules of questions that never ended (the service was ended
 * meanwhile) are deleted, so such a program is asked again instead of staying blocked by rules nobody answered. Only a
 * noted rule that still has the form of a question's rule (a program, inbound, block or allow, named with its own
 * description) is deleted; another rule under a noted id stays and only the note goes. The notes of a question that is
 * still open in this process (its dialog outlived the last stop) stay until that question ends.
 * Only these exact answers count (FWALERT_ALLOW with at least one checked profile, FWALERT_BLOCK, FWALERT_ENDED; all
 * carry a marker that no NTSTATUS, Win32 error or STILL_ACTIVE has). Any other end of the dialog (another exit code, a
 * dialog that could not start, a failed wait, the service stopping) deletes the two rules again: the listener stays
 * blocked by the default inbound action, and the program is asked again the next time it starts to listen; after
 * PROMPT_MAX_MISSES such ends in a row for one program it is not asked again until the rules change or the service
 * restarts. The open questions' own rules are not a change of the rules for this.
 * The answer is the dialog's exit code. The process and its first thread get a security descriptor of their own
 * (owner and group SYSTEM; SYSTEM all access; the user only SYNCHRONIZE and the limited query right, which is what the
 * shell and Task Manager use to show it and wait for it), so processes of the user without the debug privilege
 * (restricted, sandboxed or Low ones) cannot end the dialog, write into it or start a thread in it. An unrestricted
 * process of the user can enable SeDebugPrivilege and open it fully; such a process can change the rules directly.
 * Threads the dialog starts later get the default DACL of the user's token, not this descriptor.
 * Only administrators are asked (there is no elevation prompt here): a standard user's listener stays blocked.
 */
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <winuser.h>
#include <winsvc.h>
#include <winver.h>
#include <winioctl.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <pseh/pseh2.h>
#include <reactos/nitrofw.h>
#include <fwstore.h>

/* the ids of the open questions' own rules (value names), until each question has ended */
#define PROMPT_OPEN_KEY      L"SYSTEM\\CurrentControlSet\\Services\\mpssvc\\Parameters\\OpenQuestionRules"
#define VER_MAX_SIZE         0x10000   /* a version resource's lengths are 16-bit */

#define PROMPT_POLL_MS       1000
#define PROMPT_RETRY_MS      5000      /* no shell to show the dialog on yet */
#define PROMPT_MIN_GAP_MS    2000      /* between two new dialogs */
/* Questions open at the same time, each about another program. Windows had five on screen at once with no sign of a
   limit; each question is a process and a few windows on the user's desktop, so a flood of listeners stops at this
   many (the others stay blocked by the default inbound action and are asked when a question ends) */
#define PROMPT_MAX_OPEN      8
#define PROMPT_MAX_MISSES    3         /* questions in a row without an answer before a program is no longer asked */
/* The dialog's exit codes (fwalert.c has the same values). The marker has the customer bit (0x20000000) of an NTSTATUS
   set, so no status the system ends a process with, no Win32 error code and no STILL_ACTIVE can be taken for an answer */
#define FWALERT_MARKER       0x2F7A0000
#define FWALERT_ALLOW        (FWALERT_MARKER | 0x100)  /* exit code: FWALERT_ALLOW | the checked profiles */
#define FWALERT_BLOCK        (FWALERT_MARKER | 0x200)  /* exit code: Cancel, or the dialog was closed */
#define FWALERT_ENDED        (FWALERT_MARKER | 0x300)  /* exit code: the session ended with the question open */

#define MAX_SEEN     512
#define MAX_HANDLED  1024
#define MAX_MISSES   64

typedef struct { WCHAR Path[MAX_PATH]; ULONG Bit; BOOL Answered; } SEEN;   /* Answered: the answer is stored as rules */
typedef struct { ULONG Pid; LONGLONG Created; USHORT Port; UCHAR Proto; } HANDLED;
typedef struct { WCHAR Path[MAX_PATH]; ULONG Count; } MISSES;   /* questions in a row that ended without an answer */

typedef struct _REQ
{
    WCHAR Path[MAX_PATH];
    ULONG Session;
    ULONG Bits;         /* profiles this prompt stands for (marked seen) */
    ULONG Preselect;    /* checkboxes that start checked */
    NITROFW_LISTENER Key;   /* the endpoint that caused it (forgotten again if the question could not be asked) */
    PWSTR Ids[2];       /* the ids of the question's own rules (TCP, UDP), NULL if none could be made */
    ULONG Slot;         /* its entry in g_Open */
} REQ;

/* An open question: Req is set while its worker runs (under g_Lock), Thread until PromptPoll or PromptStop closes it.
   The slot is free again only when both are NULL */
typedef struct { HANDLE Thread; REQ *Req; } OPENQ;

static CRITICAL_SECTION g_Lock;         /* made once per load of the DLL, never deleted: a worker can outlive PromptStop */
static BOOL g_LockMade;
static BOOL g_Init;
static SEEN g_Seen[MAX_SEEN];
static ULONG g_NSeen, g_SeenRing;
static HANDLED g_Handled[MAX_HANDLED];
static ULONG g_HandledNext;
static MISSES g_Misses[MAX_MISSES];
static ULONG g_NMisses, g_MissesRing;
static HANDLE g_hStop;
static OPENQ g_Open[PROMPT_MAX_OPEN];   /* the open questions (their rules are their own until they end) */
static ULONGLONG g_RulesSig;            /* signature of the rules other than the open questions' own */
static BOOL g_HaveSig;
static DWORD g_NextTry, g_LastDialog;   /* GetTickCount values; 0 = unset */

static ULONGLONG RulesSignature(const FW_RULESET *rs);

/* add: the ids of a question's own rules are noted before the rules are written (TRUE: both noted); else the note
   goes, once the question's rules are final */
static BOOL OpenRulesNote(PWSTR const *ids, BOOL add)
{
    HKEY hk; ULONG k; BOOL ok = TRUE;
    if (add ? RegCreateKeyExW(HKEY_LOCAL_MACHINE, PROMPT_OPEN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL)
            : RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROMPT_OPEN_KEY, 0, KEY_SET_VALUE, &hk))
        return FALSE;
    for (k = 0; k < 2; k++)
    {
        if (!ids[k]) continue;
        if (add) ok &= !RegSetValueExW(hk, ids[k], 0, REG_NONE, NULL, 0);
        else RegDeleteValueW(hk, ids[k]);
    }
    RegCloseKey(hk);
    return ok;
}

static BOOL IsOwnRuleId(PCWSTR id);

/* a rule of the form a question writes for itself: for a program, inbound, named with its own description */
static BOOL IsQuestionRule(const FW_RULESET *rs, PCWSTR id)
{
    ULONG i;
    for (i = 0; i < rs->N; i++)
    {
        const FW_RULE *r = &rs->R[i];
        if (!r->Id || _wcsicmp(r->Id, id)) continue;
        return r->App && *r->App && r->Name && r->Desc && !wcscmp(r->Name, r->Desc) && r->Dir == 1 &&
               (r->Action == 0 || r->Action == 1);
    }
    return FALSE;
}

/* The service starts: the rules of questions that were still open when it ended are deleted, and so are the notes.
   A noted rule that does not have a question's form stays (its note goes); the rules of a question that is still
   open in this process (its worker outlived the last stop) stay with their notes until that question ends */
static VOID OpenRulesCleanup(VOID)
{
    HKEY hk; WCHAR name[64]; DWORD cch, i = 0, err; FW_RULESET rs; BOOL haveRules;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROMPT_OPEN_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hk)) return;
    haveRules = !FwStoreLoad(&rs);
    if (!haveRules) { RegCloseKey(hk); return; }   /* the notes stay for the next start */
    for (;;)
    {
        cch = ARRAYSIZE(name);
        err = RegEnumValueW(hk, i, name, &cch, NULL, NULL, NULL, NULL);
        if (err == ERROR_NO_MORE_ITEMS) break;
        if (err || IsOwnRuleId(name)) { i++; continue; }   /* no id of ours (too long), or a question still open */
        if (IsQuestionRule(&rs, name)) FwStoreDelete(name);
        if (RegDeleteValueW(hk, name)) i++;
    }
    FwRuleSetFree(&rs);
    RegCloseKey(hk);
}

VOID PromptInit(HANDLE hStop)
{
    HANDLE tok; ULONG i;
    static const WCHAR *privs[] = { L"SeAssignPrimaryTokenPrivilege", L"SeIncreaseQuotaPrivilege", L"SeTcbPrivilege" };
    /* once per load: a worker of an earlier start of the service (the DLL then stayed loaded) may still use it */
    if (!g_LockMade) { InitializeCriticalSection(&g_Lock); g_LockMade = TRUE; }
    g_hStop = hStop; g_Init = TRUE;
    OpenRulesCleanup();
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
    {
        for (i = 0; i < ARRAYSIZE(privs); i++)
        {
            TOKEN_PRIVILEGES tp;
            tp.PrivilegeCount = 1; tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            if (LookupPrivilegeValueW(NULL, privs[i], &tp.Privileges[0].Luid))
                AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        }
        CloseHandle(tok);
    }
    /* the rules as they are now: the first change after this releases the programs no longer asked */
    {
        FW_RULESET rs;
        if (!FwStoreLoad(&rs))
        {
            g_RulesSig = RulesSignature(&rs); g_HaveSig = TRUE;
            FwRuleSetFree(&rs);
        }
    }
}

VOID PromptStop(VOID)
{
    HANDLE hs[PROMPT_MAX_OPEN]; ULONG i, n = 0;
    if (!g_Init) return;
    for (i = 0; i < PROMPT_MAX_OPEN; i++)
        if (g_Open[i].Thread) hs[n++] = g_Open[i].Thread;
    /* g_hStop is set by the caller: the workers' waits return */
    if (n && WaitForMultipleObjects(n, hs, TRUE, 5000) >= WAIT_OBJECT_0 + n)
    {
        /* one still runs (held up before its wait): svchost unloads this DLL on stop, so keep it loaded for the life
           of the process; the worker ends with g_Lock, which is never deleted, and keeps its slot until then */
        HMODULE self;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&g_Lock, &self);
    }
    for (i = 0; i < PROMPT_MAX_OPEN; i++)
        if (g_Open[i].Thread) { CloseHandle(g_Open[i].Thread); g_Open[i].Thread = NULL; }
    g_Init = FALSE;
}

/* ---- seen set and handled-endpoint cache (under g_Lock) ---- */

static BOOL SeenHas(PCWSTR path, ULONG bit)
{
    ULONG i; BOOL f = FALSE;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < g_NSeen; i++)
        if (g_Seen[i].Bit == bit && !_wcsicmp(g_Seen[i].Path, path)) { f = TRUE; break; }
    LeaveCriticalSection(&g_Lock);
    return f;
}

static VOID SeenAdd(PCWSTR path, ULONG bit)
{
    EnterCriticalSection(&g_Lock);
    {
        /* full: the oldest entry goes (a program asked about long ago may be asked again; never a repeated prompt for a recent one) */
        SEEN *e = (g_NSeen < MAX_SEEN) ? &g_Seen[g_NSeen++] : &g_Seen[g_SeenRing++ % MAX_SEEN];
        lstrcpynW(e->Path, path, MAX_PATH);
        e->Bit = bit;
        e->Answered = FALSE;
    }
    LeaveCriticalSection(&g_Lock);
}

/* the answer for (path, profile) is stored as rules: deleting those rules makes the program ask again */
static VOID SeenAnswered(PCWSTR path, ULONG bit)
{
    ULONG i;
    if (!SeenHas(path, bit)) SeenAdd(path, bit);
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < g_NSeen; i++)
        if (g_Seen[i].Bit == bit && !_wcsicmp(g_Seen[i].Path, path)) { g_Seen[i].Answered = TRUE; break; }
    LeaveCriticalSection(&g_Lock);
}

static VOID SeenRemove(PCWSTR path, ULONG bit)
{
    ULONG i;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < g_NSeen; i++)
        if (g_Seen[i].Bit == bit && !_wcsicmp(g_Seen[i].Path, path)) { g_Seen[i] = g_Seen[--g_NSeen]; break; }
    LeaveCriticalSection(&g_Lock);
}

static BOOL SameKey(const HANDLED *h, const NITROFW_LISTENER *l)
{
    return h->Pid == l->ProcessId && h->Created == l->CreationTime && h->Port == l->Port && h->Proto == l->Protocol;
}

static BOOL HandledHas(const NITROFW_LISTENER *l)
{
    ULONG i; BOOL f = FALSE;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < MAX_HANDLED; i++)
        if (g_Handled[i].Pid && SameKey(&g_Handled[i], l)) { f = TRUE; break; }
    LeaveCriticalSection(&g_Lock);
    return f;
}

static VOID HandledAdd(const NITROFW_LISTENER *l)
{
    HANDLED *h;
    EnterCriticalSection(&g_Lock);
    h = &g_Handled[g_HandledNext++ % MAX_HANDLED];
    h->Pid = l->ProcessId; h->Created = l->CreationTime; h->Port = l->Port; h->Proto = l->Protocol;
    LeaveCriticalSection(&g_Lock);
}

static VOID HandledRemove(const NITROFW_LISTENER *l)
{
    ULONG i;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < MAX_HANDLED; i++)
        if (g_Handled[i].Pid && SameKey(&g_Handled[i], l)) g_Handled[i].Pid = 0;
    LeaveCriticalSection(&g_Lock);
}

/* one more question of the program ended without an answer: returns how many in a row */
static ULONG MissesAdd(PCWSTR path)
{
    ULONG i, n;
    MISSES *e = NULL;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < g_NMisses && !e; i++)
        if (!_wcsicmp(g_Misses[i].Path, path)) e = &g_Misses[i];
    if (!e)
    {
        /* full: the oldest entry goes (that program starts counting again) */
        e = (g_NMisses < MAX_MISSES) ? &g_Misses[g_NMisses++] : &g_Misses[g_MissesRing++ % MAX_MISSES];
        lstrcpynW(e->Path, path, MAX_PATH);
        e->Count = 0;
    }
    n = ++e->Count;
    LeaveCriticalSection(&g_Lock);
    return n;
}

/* the program answered: its count starts again */
static VOID MissesClear(PCWSTR path)
{
    ULONG i;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < g_NMisses; i++)
        if (!_wcsicmp(g_Misses[i].Path, path)) { g_Misses[i] = g_Misses[--g_NMisses]; break; }
    LeaveCriticalSection(&g_Lock);
}

/* ---- the process behind a listener ---- */

typedef BOOL (WINAPI *PFN_QFPIN)(HANDLE, DWORD, LPWSTR, PDWORD);

static BOOL ProcessPath(ULONG pid, PWSTR path, DWORD cch)
{
    HANDLE h; BOOL ok = FALSE; PFN_QFPIN fn;
    fn = (PFN_QFPIN)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    if (!fn) return FALSE;
    h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!h) return FALSE;
    ok = fn(h, 0, path, &cch);
    CloseHandle(h);
    return ok;
}

static PCWSTR BaseName(PCWSTR p) { PCWSTR b = wcsrchr(p, L'\\'); return b ? b + 1 : p; }

/* a process running as LocalSystem, LocalService or NetworkService is not a user's program (installers, setup steps,
   services): nobody to ask, and Windows never asks about them either */
static BOOL IsSystemIdentity(ULONG pid)
{
    HANDLE hp, tok; BYTE buf[256]; DWORD cb; BOOL r = FALSE; ULONG i;
    static const WELL_KNOWN_SID_TYPE types[] = { WinLocalSystemSid, WinLocalServiceSid, WinNetworkServiceSid };
    hp = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) return FALSE;
    if (OpenProcessToken(hp, TOKEN_QUERY, &tok))
    {
        if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &cb))
            for (i = 0; i < ARRAYSIZE(types) && !r; i++)
            {
                BYTE sid[SECURITY_MAX_SID_SIZE]; DWORD sz = sizeof(sid);
                if (CreateWellKnownSid(types[i], NULL, sid, &sz) && EqualSid(((TOKEN_USER *)buf)->User.Sid, sid)) r = TRUE;
            }
        CloseHandle(tok);
    }
    CloseHandle(hp);
    return r;
}

/* services have nobody to answer: skip the service control manager's children and the usual system processes */
static BOOL IsServiceProcess(ULONG pid, PCWSTR path)
{
    if (IsSystemIdentity(pid)) return TRUE;

    static const WCHAR *sys[] = { L"services.exe", L"lsass.exe", L"svchost.exe", L"smss.exe", L"csrss.exe", L"wininit.exe", L"winlogon.exe" };
    PROCESSENTRY32W pe; HANDLE snap; ULONG i, parent = 0; BOOL svc = FALSE;
    PCWSTR base = BaseName(path);
    for (i = 0; i < ARRAYSIZE(sys); i++)
        if (!_wcsicmp(base, sys[i])) return TRUE;
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe))
        do { if (pe.th32ProcessID == pid) { parent = pe.th32ParentProcessID; break; } } while (Process32NextW(snap, &pe));
    if (parent && Process32FirstW(snap, &pe))
        do { if (pe.th32ProcessID == parent) { svc = !_wcsicmp(pe.szExeFile, L"services.exe"); break; } } while (Process32NextW(snap, &pe));
    CloseHandle(snap);
    return svc;
}

/* What the listener's own token allows: a program in an AppContainer or with a restricted token is not asked and gets
   no rule; one at Low integrity (at or above Low, below Medium) is not asked and gets the block rules; any other is
   asked, Untrusted (below Low) too. A write-restricted token (its restricting SIDs limit only what it may write) is
   asked at every integrity level, Low too. A token of which any of these cannot be read (the process, its token, the
   AppContainer flag, the restricting SIDs, whether they restrict only writes, the integrity label) is treated like a
   restricted one */
typedef enum { LISTENER_ASK, LISTENER_BLOCK, LISTENER_NONE } LISTENER_KIND;

/* The head of TOKEN_ACCESS_INFORMATION (TokenAccessInformation) up to its Flags, and the flag of a write-restricted
   token in them: the user-mode headers do not declare them */
typedef struct
{
    PVOID SidHash, RestrictedSidHash, Privileges;
    LUID AuthenticationId;
    TOKEN_TYPE TokenType;
    SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;
    ULONG MandatoryPolicy;
    ULONG Flags;
} TOKEN_ACCESS_HEAD;
#define TOKEN_ACCESS_WRITE_RESTRICTED 0x0008

/* TRUE: the token's restricting SIDs restrict only writes; FALSE also when that cannot be read */
static BOOL TokenWriteRestricted(HANDLE tok)
{
    DWORD cb = 0; TOKEN_ACCESS_HEAD *ai; BOOL r = FALSE;
    if (GetTokenInformation(tok, TokenAccessInformation, NULL, 0, &cb) || GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
        cb < sizeof(*ai))
        return FALSE;
    ai = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!ai) return FALSE;
    if (GetTokenInformation(tok, TokenAccessInformation, ai, cb, &cb))
        r = (ai->Flags & TOKEN_ACCESS_WRITE_RESTRICTED) != 0;
    HeapFree(GetProcessHeap(), 0, ai);
    return r;
}

/* 1: the token has restricting SIDs, 0: none, -1: they cannot be read */
static int RestrictingSids(HANDLE tok)
{
    TOKEN_GROUPS rs;   /* room for no restricting SID: a token that has any does not fit */
    DWORD cb;
    if (GetTokenInformation(tok, TokenRestrictedSids, &rs, sizeof(rs), &cb))
        return rs.GroupCount != 0;
    return GetLastError() == ERROR_INSUFFICIENT_BUFFER ? 1 : -1;
}

static LISTENER_KIND ListenerKind(ULONG pid)
{
    union { TOKEN_MANDATORY_LABEL Label; BYTE Bytes[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]; } il;
    HANDLE hp, tok; DWORD cb, ac = 0;
    LISTENER_KIND kind = LISTENER_NONE;
    int sids;
    hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return LISTENER_NONE;
    if (OpenProcessToken(hp, TOKEN_QUERY, &tok))
    {
        if (!GetTokenInformation(tok, TokenIsAppContainer, &ac, sizeof(ac), &cb) || ac)
            kind = LISTENER_NONE;
        else if ((sids = RestrictingSids(tok)) < 0 || (sids && !TokenWriteRestricted(tok)))
            kind = LISTENER_NONE;
        else if (!GetTokenInformation(tok, TokenIntegrityLevel, &il, sizeof(il), &cb))
            kind = LISTENER_NONE;
        else
        {
            PSID label = il.Label.Label.Sid;
            UCHAR n = *GetSidSubAuthorityCount(label);
            DWORD rid = n ? *GetSidSubAuthority(label, n - 1) : SECURITY_MANDATORY_MEDIUM_RID;
            kind = (!sids && rid >= SECURITY_MANDATORY_LOW_RID && rid < SECURITY_MANDATORY_MEDIUM_RID) ? LISTENER_BLOCK : LISTENER_ASK;
        }
        CloseHandle(tok);
    }
    CloseHandle(hp);
    return kind;
}

/* ---- the user's token in a session ---- */

typedef BOOL (WINAPI *PFN_WTSQUT)(ULONG, PHANDLE);

static BOOL TokenIsSystem(HANDLE tok)
{
    BYTE buf[256]; DWORD cb; BYTE sid[SECURITY_MAX_SID_SIZE]; DWORD sz = sizeof(sid); BOOL r = FALSE;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &cb) && CreateWellKnownSid(WinLocalSystemSid, NULL, sid, &sz))
        r = EqualSid(((TOKEN_USER *)buf)->User.Sid, sid);
    return r;
}

/* primary token of the logged-on user of a session, or NULL (nobody logged on there yet) */
static HANDLE SessionUserToken(ULONG session)
{
    HANDLE tok = NULL, snap, dup = NULL;
    HMODULE wts = LoadLibraryW(L"wtsapi32.dll");
    PFN_WTSQUT q = wts ? (PFN_WTSQUT)GetProcAddress(wts, "WTSQueryUserToken") : NULL;
    PROCESSENTRY32W pe;

    /* the real thing; ReactOS's wtsapi32 may still return the caller's own (SYSTEM) token: not a user */
    if (q && q(session, &tok) && tok)
    {
        if (!TokenIsSystem(tok))
        {
            if (DuplicateTokenEx(tok, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &dup)) { CloseHandle(tok); FreeLibrary(wts); return dup; }
        }
        CloseHandle(tok); tok = NULL;
    }
    if (wts) FreeLibrary(wts);

    /* the shell of that session */
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return NULL;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            DWORD sid = 0; HANDLE hp;
            if (_wcsicmp(pe.szExeFile, L"explorer.exe") || !ProcessIdToSessionId(pe.th32ProcessID, &sid) || sid != session)
                continue;
            hp = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hp) continue;
            if (OpenProcessToken(hp, TOKEN_DUPLICATE | TOKEN_QUERY, &tok))
            {
                if (!TokenIsSystem(tok) &&
                    DuplicateTokenEx(tok, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &dup))
                { CloseHandle(tok); CloseHandle(hp); break; }
                CloseHandle(tok); tok = NULL;
            }
            CloseHandle(hp);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return dup;
}

static BOOL TokenIsAdmin(HANDLE primary)
{
    HANDLE imp = NULL; PSID admins = NULL; BOOL member = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    if (!DuplicateTokenEx(primary, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &imp)) return FALSE;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins))
    {
        if (!CheckTokenMembership(imp, admins, &member)) member = FALSE;
        FreeSid(admins);
    }
    CloseHandle(imp);
    return member;
}

/* ---- rules ---- */

/* A node of a version resource (VS_VERSIONINFO, StringFileInfo, a string table, a string, VarFileInfo, Var), as
   offsets into the copy: the node lies in [Off, End), its key ends with a terminator inside it, the value takes
   ValueLen bytes from Value (cut at End), the children start at Children (End if there is no room for them) */
typedef struct { ULONG Off, End, Value, ValueLen, Children; WORD Type; PCWSTR Key; } VERNODE;

static ULONG Align4(ULONG n) { return (n + 3) & ~3UL; }

/* the node at Off, which must lie in [Off, Limit) of the copy; FALSE if it does not */
static BOOL VerNode(const BYTE *data, ULONG off, ULONG limit, VERNODE *n)
{
    ULONG len, vlen, k, stated;
    if (off >= limit || limit - off < 6 || (off & 1)) return FALSE;
    len = *(const WORD *)(data + off);
    vlen = *(const WORD *)(data + off + 2);
    n->Type = *(const WORD *)(data + off + 4);
    if (len < 6 || len > limit - off) return FALSE;
    n->Off = off; n->End = off + len;
    n->Key = (PCWSTR)(data + off + 6);
    for (k = off + 6; k + 2 <= n->End && *(const WCHAR *)(data + k); k += 2) ;
    if (k + 2 > n->End) return FALSE;
    n->Value = min(off + Align4(k + 2 - off), n->End);
    stated = vlen * (n->Type ? sizeof(WCHAR) : 1);
    n->ValueLen = min(stated, n->End - n->Value);
    n->Children = min(n->Value + Align4(stated), n->End);
    return TRUE;
}

/* the child of Parent whose key is Key (any case), as the version functions look it up */
static BOOL VerChild(const BYTE *data, const VERNODE *parent, PCWSTR key, VERNODE *child)
{
    ULONG off = parent->Children;
    while (off < parent->End && VerNode(data, off, parent->End, child))
    {
        if (!_wcsicmp(child->Key, key)) return TRUE;
        off += Align4(child->End - child->Off);
    }
    return FALSE;
}

/* A copy of the program's version resource (HeapFree it), *pSize its size, or NULL. The loader's resource lookup
   guards its own reads; the copy is guarded here, as the size the file states may run past what is mapped */
static BYTE *VerCopy(PCWSTR path, ULONG *pSize)
{
    HMODULE mod; HRSRC rs; HGLOBAL res; const BYTE *src; BYTE *copy = NULL; DWORD size = 0; volatile BOOL ok = FALSE;
    mod = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!mod) return NULL;
    rs = FindResourceExW(mod, MAKEINTRESOURCEW(16) /* RT_VERSION */, MAKEINTRESOURCEW(VS_VERSION_INFO),
                         MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT));
    if (!rs) rs = FindResourceW(mod, MAKEINTRESOURCEW(VS_VERSION_INFO), MAKEINTRESOURCEW(16));
    if (rs && (size = SizeofResource(mod, rs)) >= 6 && (res = LoadResource(mod, rs)) && (src = LockResource(res)))
    {
        if (size > VER_MAX_SIZE) size = VER_MAX_SIZE;
        copy = HeapAlloc(GetProcessHeap(), 0, size);
        if (copy)
        {
            _SEH2_TRY { memcpy(copy, src, size); ok = TRUE; }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { ok = FALSE; }
            _SEH2_END;
            if (!ok) { HeapFree(GetProcessHeap(), 0, copy); copy = NULL; }
        }
    }
    FreeLibrary(mod);
    *pSize = size;
    return copy;
}

/* The name of the program's rules, as Windows writes it: the FileDescription of its version resource (first
   translation; leading blanks skipped, a description of only blanks does not count), or else the file name without the
   extension in lower case. The resource is the listener's own data: it is walked here on a copy, every node, key and
   value checked against the copy and the node around it, and the text is cut at its first terminator, at the length
   it states or at the end of its node, whichever comes first. The store keeps a rule as "Key=Value|" text, so '|' and
   control characters in a description become blanks: the program's own resource must not add keys to its rule.
   TRUE: the name is the description */
static BOOL RuleName(PCWSTR path, PWSTR out, ULONG cch)
{
    ULONG size = 0, i, n; BYTE *data; VERNODE root, sfi, vfi, var, table, str; PWSTR dot, p;
    out[0] = UNICODE_NULL;
    data = VerCopy(path, &size);
    if (data)
    {
        if (VerNode(data, 0, size, &root) && VerChild(data, &root, L"VarFileInfo", &vfi) &&
            VerChild(data, &vfi, L"Translation", &var) && var.ValueLen >= 4 &&
            VerChild(data, &root, L"StringFileInfo", &sfi))
        {
            WCHAR key[16];
            _snwprintf(key, ARRAYSIZE(key), L"%04x%04x", *(const WORD *)(data + var.Value),
                       *(const WORD *)(data + var.Value + 2));
            key[ARRAYSIZE(key) - 1] = UNICODE_NULL;
            if (VerChild(data, &sfi, key, &table) && VerChild(data, &table, L"FileDescription", &str))
            {
                const WCHAR *s = (const WCHAR *)(data + str.Value);
                n = str.ValueLen / sizeof(WCHAR);
                for (i = 0; i < n && (s[i] == L' ' || s[i] == L'\t'); i++) ;
                for (p = out; i < n && s[i] && p < out + cch - 1; i++) *p++ = s[i];
                *p = UNICODE_NULL;
            }
        }
        HeapFree(GetProcessHeap(), 0, data);
    }
    if (out[0])
    {
        for (p = out; *p; p++) if (*p == L'|' || *p < L' ') *p = L' ';
        return TRUE;
    }
    lstrcpynW(out, BaseName(path), cch);
    dot = wcsrchr(out, L'.');
    if (dot && dot != out) *dot = 0;
    LCMapStringW(LOCALE_INVARIANT, LCMAP_LOWERCASE, out, -1, out, cch);
    return FALSE;
}

/* s as one argument of a command line, in quotes, as CommandLineToArgvW reads it back: a quote in s is preceded by a
   backslash, and backslashes before a quote (also the closing one) are doubled. FALSE: it does not fit in cch */
static BOOL QuoteArgument(PCWSTR s, PWSTR out, ULONG cch)
{
    ULONG o = 0, slashes, k;
    if (cch < 3) return FALSE;
    out[o++] = L'"';
    for (;; s++)
    {
        for (slashes = 0; *s == L'\\'; s++) slashes++;
        if (!*s || *s == L'"') slashes *= 2;
        if (o + slashes + 4 > cch) return FALSE;
        for (k = 0; k < slashes; k++) out[o++] = L'\\';
        if (!*s) break;
        if (*s == L'"') out[o++] = L'\\';
        out[o++] = *s;
    }
    out[o++] = L'"';
    out[o] = UNICODE_NULL;
    return TRUE;
}

static BOOL PortListHas(PCWSTR s, ULONG port)
{
    ULONG n = 0; PCWSTR p = s;
    if (!s || !*s || !wcscmp(s, L"*")) return TRUE;
    while (*p)
    {
        ULONG lo, hi; WCHAR *e;
        while (*p == L',' || *p == L' ') p++;
        if (!*p) break;
        if (*p >= L'0' && *p <= L'9')
        {
            lo = hi = wcstoul(p, &e, 10);
            if (*e == L'-') hi = wcstoul(e + 1, &e, 10);
            n++;
            if (port >= lo && port <= hi) return TRUE;
            p = e;
        }
        else if (!_wcsnicmp(p, L"RPC-EPMap", 9)) { n++; if (port == 135) return TRUE; p += 9; }
        else if (!_wcsnicmp(p, L"RPC", 3)) { n++; if (port >= 49152) return TRUE; p += 3; }
        else { while (*p && *p != L',') p++; }   /* other keywords: the kernel filter cannot resolve them either */
    }
    return n == 0;   /* nothing the filter understands: it treats the rule as "any port" */
}

/* an inbound rule (allow or block) of the profile that speaks to this program/protocol/port: asking would be pointless */
static BOOL RuleCovers(const FW_RULE *r, PCWSTR path, ULONG proto, ULONG port, ULONG bit)
{
    if (!r->Enabled || r->Dir != 1) return FALSE;
    if (r->Profiles != FWP_ANY_COM && !(r->Profiles & bit)) return FALSE;
    if (r->Protocol != 256 && (ULONG)r->Protocol != proto) return FALSE;
    if (r->App && *r->App && wcscmp(r->App, L"*"))
    {
        WCHAR exp[MAX_PATH];
        DWORD n = ExpandEnvironmentStringsW(r->App, exp, MAX_PATH);
        if (!n || n > MAX_PATH || _wcsicmp(exp, path)) return FALSE;
    }
    return PortListHas(r->LPorts, port);
}

/* an inbound rule of the profile that names this program (the rules the prompt wrote, or the user's own) */
static BOOL RuleNamesProgram(const FW_RULE *r, PCWSTR path, ULONG bit)
{
    WCHAR exp[MAX_PATH]; DWORD n;
    if (r->Dir != 1 || !r->App || !*r->App || !wcscmp(r->App, L"*")) return FALSE;
    if (r->Profiles != FWP_ANY_COM && !(r->Profiles & bit)) return FALSE;
    n = ExpandEnvironmentStringsW(r->App, exp, MAX_PATH);
    return n && n <= MAX_PATH && !_wcsicmp(exp, path);
}

static BOOL AnyRuleCovers(const FW_RULESET *rs, PCWSTR path, ULONG proto, ULONG port, ULONG bit)
{
    ULONG i;
    for (i = 0; i < rs->N; i++)
        if (RuleCovers(&rs->R[i], path, proto, port, bit)) return TRUE;
    return FALSE;
}

/* a rule an open question wrote for itself (it becomes an ordinary rule when the question ends with an answer) */
static BOOL IsOwnRuleId(PCWSTR id)
{
    BOOL f = FALSE; ULONG i, k;
    if (!id) return FALSE;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < PROMPT_MAX_OPEN && !f; i++)
        for (k = 0; k < 2 && g_Open[i].Req && !f; k++)
            f = g_Open[i].Req->Ids[k] && !_wcsicmp(g_Open[i].Req->Ids[k], id);
    LeaveCriticalSection(&g_Lock);
    return f;
}

static ULONGLONG Fnv(ULONGLONG h, PCWSTR s)
{
    for (; s && *s; s++) { h ^= *s; h *= 1099511628211ULL; }
    return h;
}

/* The rule set without the open questions' own rules: id and stored text of each rule, in any order */
static ULONGLONG RulesSignature(const FW_RULESET *rs)
{
    ULONGLONG sig = rs->N; ULONG i;
    for (i = 0; i < rs->N; i++)
    {
        PWSTR text;
        ULONGLONG h = 14695981039346656037ULL;
        if (IsOwnRuleId(rs->R[i].Id)) { sig--; continue; }
        h = Fnv(h, rs->R[i].Id);
        h = Fnv(h, L"|");
        text = FwrFormat(&rs->R[i].Raw);
        h = Fnv(h, text);
        if (text) FwFree(text);
        sig += h;
    }
    return sig;
}

/* The rules changed (called by the service after the store was written): a program whose answer was stored as rules
 * and that has none left for a profile is asked again the next time it listens, as if it was new. The open
 * questions' own rules (written when they were asked, deleted again if they end without an answer) are no change */
VOID PromptRulesChanged(VOID)
{
    FW_RULESET rs; ULONG i, j; BOOL loaded, changed;
    if (!g_Init) return;
    loaded = !FwStoreLoad(&rs);
    EnterCriticalSection(&g_Lock);
    changed = TRUE;
    if (loaded)
    {
        ULONGLONG sig = RulesSignature(&rs);
        changed = !g_HaveSig || sig != g_RulesSig;
        g_RulesSig = sig; g_HaveSig = TRUE;
    }
    if (changed)
    {
        /* a program no longer asked after PROMPT_MAX_MISSES questions without an answer is asked again */
        for (i = 0; i < g_NMisses; i++)
        {
            if (g_Misses[i].Count < PROMPT_MAX_MISSES) continue;
            for (j = 0; j < g_NSeen; )
            {
                if (!g_Seen[j].Answered && !_wcsicmp(g_Seen[j].Path, g_Misses[i].Path)) g_Seen[j] = g_Seen[--g_NSeen]; else j++;
            }
        }
        g_NMisses = 0;
    }
    if (!loaded) { LeaveCriticalSection(&g_Lock); return; }
    for (i = 0; i < g_NSeen; )
    {
        BOOL named = FALSE;
        if (g_Seen[i].Answered)
            for (j = 0; j < rs.N && !named; j++)
                named = RuleNamesProgram(&rs.R[j], g_Seen[i].Path, g_Seen[i].Bit);
        if (g_Seen[i].Answered && !named) g_Seen[i] = g_Seen[--g_NSeen]; else i++;
    }
    LeaveCriticalSection(&g_Lock);
    FwRuleSetFree(&rs);
}

/* the TCP and the UDP rule for the program, named nm (RuleName); ids: write (or rewrite) these two rules, NULL: new
   ones */
static DWORD AddProgramRules(PCWSTR path, PCWSTR nm, ULONG mask, BOOL allow, PWSTR const *ids)
{
    static const ULONG protos[2] = { 6, 17 };
    DWORD err = 0; ULONG i;
    for (i = 0; i < 2 && !err; i++)
    {
        FW_RULE r;
        FwRuleInit(&r);
        if (ids && ids[i] && !FwRuleSetStr(&r.Id, ids[i])) { FwRuleFree(&r); return ERROR_NOT_ENOUGH_MEMORY; }
        FwRuleSetStr(&r.Name, nm);
        FwRuleSetStr(&r.Desc, nm);
        FwRuleSetStr(&r.App, path);
        r.Enabled = TRUE; r.Dir = 1; r.Action = allow ? 1 : 0; r.Protocol = protos[i];
        r.Profiles = (mask == FWP_ALL) ? FWP_ANY_COM : (LONG)mask;
        err = FwStoreAdd(&r);
        FwRuleFree(&r);
    }
    return err;
}

/* ---- the dialog ---- */

/*
 * The security descriptor of the dialog's process or thread: owner and group SYSTEM (so the user has no owner's
 * WRITE_DAC), SYSTEM all access, and for the user only the rights in UserRights: no terminate, no memory write, no new
 * thread, no context or suspend. LocalFree it.
 */
static PSECURITY_DESCRIPTOR DialogSecurity(HANDLE tok, ACCESS_MASK UserRights)
{
    BYTE buf[256]; DWORD cb; PWSTR sid = NULL; WCHAR sddl[256]; PSECURITY_DESCRIPTOR sd = NULL;
    if (!GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &cb) || !ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &sid))
        return NULL;
    _snwprintf(sddl, ARRAYSIZE(sddl), L"O:SYG:SYD:P(A;;GA;;;SY)(A;;0x%lx;;;%s)", UserRights, sid);
    sddl[ARRAYSIZE(sddl) - 1] = UNICODE_NULL;
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
        return NULL;
    return sd;
}

/* The question ended without an answer: its rules are deleted again, and the program is asked again the next time it
   starts to listen (the endpoint that caused this question stays handled, so it is not asked about again while it
   lasts). After PROMPT_MAX_MISSES of these in a row the marks stay: the program is not asked again until the rules
   change (PromptRulesChanged) or the service restarts, so a program whose question keeps failing gets no endless
   questions */
static VOID Unanswered(const REQ *rq)
{
    ULONG b;
    for (b = 0; b < 2; b++) if (rq->Ids[b]) FwStoreDelete(rq->Ids[b]);
    if (MissesAdd(rq->Path) >= PROMPT_MAX_MISSES) return;
    for (b = 1; b <= 4; b <<= 1) if (rq->Bits & b) SeenRemove(rq->Path, b);
}

static DWORD WINAPI Worker(LPVOID param)
{
    REQ *rq = param; HANDLE tok, hs[2]; STARTUPINFOW si; PROCESS_INFORMATION pi;
    WCHAR sys[MAX_PATH], exe[MAX_PATH], cmd[4 * MAX_PATH + 64], desk[] = L"winsta0\\default", nm[MAX_PATH];
    WCHAR shown[2 * MAX_PATH + 8];   /* nm quoted: at most two characters for each of it, the quotes and the end */
    SECURITY_ATTRIBUTES psa, tsa; PSECURITY_DESCRIPTOR psd, tsd;
    DWORD code = 0, wait; BOOL started = FALSE; ULONG b, mask; PWSTR ids[2];

    tok = SessionUserToken(rq->Session);
    if (!tok)
    {
        /* nobody to ask yet: forget the marks, ask again later */
        for (b = 1; b <= 4; b <<= 1) if (rq->Bits & b) SeenRemove(rq->Path, b);
        HandledRemove(&rq->Key);
        g_NextTry = GetTickCount() + PROMPT_RETRY_MS;
        goto out;
    }
    if (!TokenIsAdmin(tok)) goto closetok;      /* no elevation prompt here: a standard user cannot change the firewall */

    GetSystemDirectoryW(sys, MAX_PATH);
    _snwprintf(exe, MAX_PATH, L"%s\\fwalert.exe", sys);
    memset(&si, 0, sizeof(si)); si.cb = sizeof(si); si.lpDesktop = desk;
    /* The rules' name is read from the program once, when it is asked: the answer's rules keep it even if the file
       is renamed, replaced or deleted while the question is open. The dialog shows the same description (an empty
       argument when the program has none: the dialog then names it by its file name) and does not read the file
       for it */
    if (!RuleName(rq->Path, nm, MAX_PATH) || !QuoteArgument(nm, shown, ARRAYSIZE(shown)))
        wcscpy(shown, L"\"\"");
    _snwprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" /prompt %lu \"%s\" %s", exe, rq->Preselect, rq->Path, shown);
    cmd[ARRAYSIZE(cmd) - 1] = UNICODE_NULL;
    /* The program's block rules, before it is asked (Windows has them while the question is open). The ids are the
       question's own before the rules exist, so writing them (and deleting them after no answer) is not taken for a
       change of the rules. Without ids there are no such rules, and an answer writes new ones. The ids are noted
       first, so a service that ends before the question does deletes these rules when it starts again */
    ids[0] = ids[1] = NULL;
    if (FwNewId(&ids[0])) ids[0] = NULL;
    else if (FwNewId(&ids[1])) { FwFree(ids[0]); ids[0] = ids[1] = NULL; }
    /* the ids are the open question's before the note: a start of the service meanwhile (this worker outlived a
       stop) leaves the note alone */
    EnterCriticalSection(&g_Lock);
    rq->Ids[0] = ids[0]; rq->Ids[1] = ids[1];
    LeaveCriticalSection(&g_Lock);
    if (ids[0] && !OpenRulesNote(ids, TRUE))
    {
        OpenRulesNote(ids, FALSE);
        EnterCriticalSection(&g_Lock);
        rq->Ids[0] = rq->Ids[1] = NULL;
        LeaveCriticalSection(&g_Lock);
        FwFree(ids[0]); FwFree(ids[1]);
    }
    if (rq->Ids[0]) AddProgramRules(rq->Path, nm, rq->Bits, FALSE, rq->Ids);
    /* The shell and Task Manager show the dialog's window and wait for it with these rights; a process of the user
       without the debug privilege (restricted, sandboxed or Low) cannot end it (its exit code is the answer), write
       into it or start a thread in it. No security, no dialog. */
    psd = DialogSecurity(tok, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION);
    tsd = DialogSecurity(tok, SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION);
    if (psd && tsd)
    {
        psa.nLength = sizeof(psa); psa.lpSecurityDescriptor = psd; psa.bInheritHandle = FALSE;
        tsa.nLength = sizeof(tsa); tsa.lpSecurityDescriptor = tsd; tsa.bInheritHandle = FALSE;
        started = CreateProcessAsUserW(tok, exe, cmd, &psa, &tsa, FALSE, 0, NULL, sys, &si, &pi);
    }
    if (psd) LocalFree(psd);
    if (tsd) LocalFree(tsd);
    if (!started)
    {
        Unanswered(rq);
        goto closetok;
    }
    CloseHandle(pi.hThread);
    hs[0] = pi.hProcess; hs[1] = g_hStop;
    wait = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
    if (wait != WAIT_OBJECT_0)
    {
        /* the service stops (or the wait failed): end the dialog, no answer */
        TerminateProcess(pi.hProcess, 0);
        code = 0;
    }
    else if (!GetExitCodeProcess(pi.hProcess, &code))
        code = 0;
    /* allow for the checked profiles: the block rules become allow rules */
    mask = code & FWP_ALL;
    if ((code & ~FWP_ALL) == FWALERT_ALLOW && mask)
    {
        MissesClear(rq->Path);
        if (!AddProgramRules(rq->Path, nm, mask, TRUE, rq->Ids[0] ? rq->Ids : NULL))
            for (b = 1; b <= 4; b <<= 1) if (mask & b) SeenAnswered(rq->Path, b);
    }
    else if (code == FWALERT_BLOCK || code == FWALERT_ENDED)
    {
        /* Cancel or closed, or the session ended with the question open: the block rules stay, as Windows does
           (written again, in case they were deleted meanwhile) */
        MissesClear(rq->Path);
        if (!AddProgramRules(rq->Path, nm, rq->Bits, FALSE, rq->Ids[0] ? rq->Ids : NULL))
            for (b = 1; b <= 4; b <<= 1) if (rq->Bits & b) SeenAnswered(rq->Path, b);
    }
    else
    {
        /* anything else is no answer: the dialog could not show itself, crashed or was ended */
        Unanswered(rq);
    }
    CloseHandle(pi.hProcess);
closetok:
    CloseHandle(tok);
out:
    g_LastDialog = GetTickCount();
    /* the rules (if any are left) are ordinary rules from here on: their note goes */
    if (rq->Ids[0]) OpenRulesNote(rq->Ids, FALSE);
    EnterCriticalSection(&g_Lock);
    g_Open[rq->Slot].Req = NULL;    /* the slot is free once PromptPoll has closed the thread handle */
    LeaveCriticalSection(&g_Lock);
    FwFree(rq->Ids[0]); FwFree(rq->Ids[1]);
    HeapFree(GetProcessHeap(), 0, rq);
    return 0;
}

/* ---- the poll ---- */

VOID PromptPoll(VOID)
{
    HANDLE h; NITROFW_STATUS st; DWORD ret; BYTE *buf; NITROFW_LISTENERS *hdr; NITROFW_LISTENER *l;
    ULONG active, cand = 0, i, b, slot = PROMPT_MAX_OPEN; FW_RULESET rs; BOOL haveRules = FALSE, started = FALSE;
    DWORD now = GetTickCount();

    if (!g_Init) return;
    /* the questions that have ended free their slots; with PROMPT_MAX_OPEN open nobody else is asked meanwhile (the
       endpoints stay unhandled, so a listener that is still there is asked when a slot is free) */
    for (i = PROMPT_MAX_OPEN; i-- > 0; )
    {
        BOOL ended;
        EnterCriticalSection(&g_Lock);
        ended = !g_Open[i].Req;
        LeaveCriticalSection(&g_Lock);
        if (!ended) continue;           /* also a worker that outlived PromptStop (its handle closed) keeps its slot */
        if (g_Open[i].Thread) { CloseHandle(g_Open[i].Thread); g_Open[i].Thread = NULL; }
        slot = i;
    }
    if (slot == PROMPT_MAX_OPEN || (g_NextTry && (LONG)(now - g_NextTry) < 0) || (g_LastDialog && now - g_LastDialog < PROMPT_MIN_GAP_MS)) return;
    h = CreateFileW(NITROFW_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    memset(&st, 0, sizeof(st));
    if (!DeviceIoControl(h, IOCTL_NITROFW_GET_STATUS, NULL, 0, &st, sizeof(st), &ret, NULL) || !(st.KernelState & NITROFW_KSTATE_ENFORCING))
        goto done;
    active = FwCurrentProfiles();
    for (b = 1; b <= 4; b <<= 1)
    {
        FW_PROFILE p;
        if (!(active & b) || FwProfileLoad(b, &p)) continue;
        if (p.Enable && !p.DoNotAllowExceptions && !p.DisableNotifications && p.DefaultInbound) cand |= b;
    }
    if (!cand) goto done;

    buf = HeapAlloc(GetProcessHeap(), 0, sizeof(*hdr) + NITROFW_MAX_LISTENERS * sizeof(*l));
    if (!buf) goto done;
    hdr = (NITROFW_LISTENERS *)buf; l = (NITROFW_LISTENER *)(hdr + 1);
    if (!DeviceIoControl(h, IOCTL_NITROFW_GET_LISTENERS, NULL, 0, buf, sizeof(*hdr) + NITROFW_MAX_LISTENERS * sizeof(*l), &ret, NULL))
    { HeapFree(GetProcessHeap(), 0, buf); goto done; }

    /* one new question per pass: PROMPT_MIN_GAP_MS lies between two new dialogs */
    for (i = 0; i < hdr->Count && !started; i++)
    {
        WCHAR path[MAX_PATH]; DWORD sess = 0; ULONG need = 0; REQ *rq; LISTENER_KIND kind;
        if (HandledHas(&l[i])) continue;
        if ((l[i].Flags & NITROFW_LISTENER_LOOP) || (l[i].Addr >> 24) == 127) { HandledAdd(&l[i]); continue; }   /* loopback only: never filtered */
        if (!ProcessPath(l[i].ProcessId, path, MAX_PATH) || !ProcessIdToSessionId(l[i].ProcessId, &sess))
        { HandledAdd(&l[i]); continue; }                                     /* gone, or not ours to look at */
        if (IsServiceProcess(l[i].ProcessId, path)) { HandledAdd(&l[i]); continue; }
        kind = ListenerKind(l[i].ProcessId);
        if (kind == LISTENER_NONE) { HandledAdd(&l[i]); continue; }  /* AppContainer or restricted: nothing is done */
        if (!haveRules) { if (FwStoreLoad(&rs)) break; haveRules = TRUE; }
        for (b = 1; b <= 4; b <<= 1)
            if ((cand & b) && !SeenHas(path, b) && !AnyRuleCovers(&rs, path, l[i].Protocol, l[i].Port, b)) need |= b;
        if (!need)
        {
            /* covered by a rule, or already asked: remember the endpoint, and the program for the profiles it was covered in */
            HandledAdd(&l[i]);
            continue;
        }
        if (kind == LISTENER_BLOCK)
        {
            /* below Medium integrity: nobody is asked, the program gets its block rules for those profiles at once, if the
               user of its session is one who would be asked (an administrator); for any other nothing is done, as for
               the question. Nobody logged on there yet: looked at again later */
            WCHAR nm[MAX_PATH];
            HANDLE su = SessionUserToken(sess);
            BOOL admin = su && TokenIsAdmin(su);
            if (su) CloseHandle(su);
            if (!su) { g_NextTry = GetTickCount() + PROMPT_RETRY_MS; continue; }
            HandledAdd(&l[i]);
            if (!admin)
            {
                for (b = 1; b <= 4; b <<= 1) if (need & b) SeenAdd(path, b);
                continue;
            }
            RuleName(path, nm, MAX_PATH);
            if (!AddProgramRules(path, nm, need, FALSE, NULL))
                for (b = 1; b <= 4; b <<= 1) if (need & b) SeenAnswered(path, b);
            continue;
        }
        rq = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*rq));
        if (!rq) break;
        lstrcpynW(rq->Path, path, MAX_PATH);
        rq->Key = l[i]; rq->Session = sess; rq->Bits = need; rq->Preselect = active & FWP_ALL;
        for (b = 1; b <= 4; b <<= 1) if (need & b) SeenAdd(path, b);
        HandledAdd(&l[i]);
        rq->Slot = slot;
        EnterCriticalSection(&g_Lock);
        g_Open[slot].Req = rq;
        LeaveCriticalSection(&g_Lock);
        g_Open[slot].Thread = CreateThread(NULL, 0, Worker, rq, 0, NULL);
        if (!g_Open[slot].Thread)
        {
            EnterCriticalSection(&g_Lock);
            g_Open[slot].Req = NULL;
            LeaveCriticalSection(&g_Lock);
            for (b = 1; b <= 4; b <<= 1) if (need & b) SeenRemove(path, b);
            HandledRemove(&l[i]);
            HeapFree(GetProcessHeap(), 0, rq);
        }
        else
        {
            g_LastDialog = GetTickCount();
            started = TRUE;
        }
    }
    if (haveRules) FwRuleSetFree(&rs);
    HeapFree(GetProcessHeap(), 0, buf);
done:
    CloseHandle(h);
}

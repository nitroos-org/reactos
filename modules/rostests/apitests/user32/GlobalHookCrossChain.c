/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         A hook that must not run in a process is not reached through CallNextHookEx of a hook that may,
 *                  and a hook of a program in an AppContainer does not run in a program outside it:
 *                  - a program of Low integrity sets thread hooks on a thread of a program of Medium integrity, then
 *                    this (Medium) program sets thread hooks of the same types on that thread; its procedures call
 *                    CallNextHookEx: the Low program's procedures must not run in the Medium program, neither alone
 *                    nor reached through CallNextHookEx (Windows: accepted, never called);
 *                  - a program in an AppContainer sets global window hooks; they must not run in a Low program that
 *                    is not in the container;
 *                  - a program of another user (a temporary account) sets thread hooks on a thread of a program of
 *                    this user at the same level: they are not called there, as global hooks of another user are
 *                    not (Windows calls them: that cell is kept as it is until the owner decides).
 * COPYRIGHT:      Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winnt.h>
#include <sddl.h>
#include <aclapi.h>

#define CHILD_CLASS L"GhChainChild"
#define PACKAGE_SID L"S-1-15-2-1617181920-2122232425-2627282930-3132333435-3637383940-4142434445-464748498"

static const struct { int id; const char *name; const char *proc; } g_hooks[] =
{
    { WH_GETMESSAGE,  "WH_GETMESSAGE",  "GhGetMsgProc" },
    { WH_CALLWNDPROC, "WH_CALLWNDPROC", "GhCwpProc" },
    { WH_CBT,         "WH_CBT",         "GhCbtProc" },
};

static void widen(const char *src, WCHAR *dst, int max)
{
    int i;

    for (i = 0; i < max - 1 && src[i]; i++)
        dst[i] = (WCHAR)(unsigned char)src[i];
    dst[i] = 0;
}

/* The target program shows, in its window text, which procedures of the two DLLs were called in it:
   "<title>|<mask of user32_ghook.dll>|<mask of user32_ghook2.dll>" */
static WCHAR g_childTitle[80];
static DWORD g_childSeen[2];

static DWORD DllMask(LPCWSTR Name)
{
    HMODULE mod = GetModuleHandleW(Name);
    DWORD (WINAPI *mask)(VOID) = mod ? (DWORD (WINAPI *)(VOID))GetProcAddress(mod, "GhSeenMask") : NULL;

    return mask ? mask() : 0;
}

static LRESULT CALLBACK ChildProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_TIMER)
    {
        WCHAR text[160];
        HWND w;

        g_childSeen[0] |= DllMask(L"user32_ghook.dll");
        g_childSeen[1] |= DllMask(L"user32_ghook2.dll");
        wsprintfW(text, L"%s|%lx|%lx", g_childTitle, g_childSeen[0], g_childSeen[1]);
        SetWindowTextW(hwnd, text);
        w = CreateWindowExW(0, L"STATIC", L"gh", WS_POPUP, 0, 0, 5, 5, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (w)
            DestroyWindow(w);
        SendMessageW(hwnd, WM_NULL, 0, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ChildProcess(const char *title)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    MSG msg;
    DWORD Start = GetTickCount();

    wc.lpfnWndProc = ChildProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CHILD_CLASS;
    RegisterClassW(&wc);
    widen(title, g_childTitle, ARRAYSIZE(g_childTitle));
    hwnd = CreateWindowExW(0, CHILD_CLASS, g_childTitle, WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd)
        return;
    SetTimer(hwnd, 1, 50, NULL);
    while (GetTickCount() - Start < 60000 && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
}

static void Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
}

/* sets the window hooks of the DLL (global: Tid 0, else on that thread) for ms milliseconds; the number that could not
   be set (100: the DLL did not load) */
static int HookFor(LPCWSTR Dll, DWORD ms, DWORD Tid)
{
    HMODULE mod = LoadLibraryW(Dll);
    HHOOK hook[ARRAYSIZE(g_hooks)];
    int i, failed = 0;

    if (!mod)
        return 100;
    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        FARPROC proc = GetProcAddress(mod, g_hooks[i].proc);

        hook[i] = proc ? SetWindowsHookExW(g_hooks[i].id, (HOOKPROC)proc, mod, Tid) : NULL;
        if (!hook[i])
            failed++;
    }
    Pump(ms);
    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        if (hook[i])
            UnhookWindowsHookEx(hook[i]);
    }
    return failed;
}

static HWND FindChild(const WCHAR *title)
{
    HWND w = NULL;
    int n = lstrlenW(title);

    while ((w = FindWindowExW(NULL, w, CHILD_CLASS, NULL)) != NULL)
    {
        WCHAR text[160];

        if (GetWindowTextW(w, text, ARRAYSIZE(text)) >= n && !memcmp(text, title, n * sizeof(WCHAR)) &&
            (text[n] == 0 || text[n] == L'|'))
            return w;
    }
    return NULL;
}

/* the mask of DLL Which (0: user32_ghook, 1: user32_ghook2) that the target shows */
static DWORD Seen(HWND child, int Which)
{
    WCHAR text[160], *bar;

    Sleep(300);
    if (!GetWindowTextW(child, text, ARRAYSIZE(text)) || !(bar = wcschr(text, L'|')))
        return 0;
    if (Which == 1 && !(bar = wcschr(bar + 1, L'|')))
        return 0;
    return wcstoul(bar + 1, NULL, 16);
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

static HANDLE LowToken(void)
{
    return LevelToken(SECURITY_MANDATORY_LOW_RID);
}

/* a temporary standard user (netapi32 is loaded here: user32_apitest does not import it) */
typedef struct
{
    LPWSTR name, password;
    DWORD password_age, priv;
    LPWSTR home_dir, comment;
    DWORD flags;
    LPWSTR script_path;
} USERINFO1;
typedef DWORD (WINAPI *PFN_NetUserAdd)(LPCWSTR, DWORD, LPBYTE, LPDWORD);
typedef DWORD (WINAPI *PFN_NetUserDel)(LPCWSTR, LPCWSTR);
static WCHAR g_otherUser[32];
static WCHAR g_otherPassword[] = L"GlobalHook-Test-2026!";

static BOOL CreateOtherUser(void)
{
    PFN_NetUserAdd pAdd = (PFN_NetUserAdd)GetProcAddress(LoadLibraryW(L"netapi32.dll"), "NetUserAdd");
    USERINFO1 info;
    DWORD status = 2224 /* NERR_UserExists */, err, i;

    for (i = 0; pAdd && i < 5 && status == 2224; i++)
    {
        wsprintfW(g_otherUser, L"ghk%lx", (GetTickCount() + i * 7919) & 0xffffff);
        memset(&info, 0, sizeof(info));
        info.name = g_otherUser;
        info.password = g_otherPassword;
        info.priv = 1 /* USER_PRIV_USER */;
        info.flags = 0x1 | 0x10000 /* UF_SCRIPT | UF_DONT_EXPIRE_PASSWD */;
        status = pAdd(NULL, 1, (LPBYTE)&info, &err);
    }
    return pAdd && status == 0;
}

static void DeleteOtherUser(void)
{
    PFN_NetUserDel pDel = (PFN_NetUserDel)GetProcAddress(LoadLibraryW(L"netapi32.dll"), "NetUserDel");

    if (pDel)
        pDel(NULL, g_otherUser);
}

typedef struct
{
    PSID AppContainerSid;
    PSID_AND_ATTRIBUTES Capabilities;
    DWORD CapabilityCount;
    DWORD Reserved;
} SECCAPS;
typedef BOOL (WINAPI *PFN_CreateAppContainerToken)(HANDLE, PVOID, PHANDLE);

/* an AppContainer (lowbox) token made from this process's token; NULL when the system has none */
static HANDLE AppContainerToken(void)
{
    PFN_CreateAppContainerToken pCreate;
    SECCAPS Caps;
    PSID Package = NULL;
    HANDLE Token = NULL;

    pCreate = (PFN_CreateAppContainerToken)GetProcAddress(LoadLibraryW(L"kernelbase.dll"), "CreateAppContainerToken");
    if (!pCreate)
        return NULL;
    if (!ConvertStringSidToSidW(PACKAGE_SID, &Package))
        return NULL;
    memset(&Caps, 0, sizeof(Caps));
    Caps.AppContainerSid = Package;
    if (!pCreate(NULL, &Caps, &Token))
        Token = NULL;
    LocalFree(Package);
    return Token;
}

/* gives the package and all AppContainers read and execute access to a file or directory */
static BOOL GrantAppContainers(LPWSTR Path)
{
    EXPLICIT_ACCESSW ea[2];
    PSID Package = NULL, AllPackages = NULL;
    PACL OldAcl = NULL, NewAcl = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL;
    BOOL Ret = FALSE;

    if (!ConvertStringSidToSidW(PACKAGE_SID, &Package) || !ConvertStringSidToSidW(L"S-1-15-2-1", &AllPackages))
        goto done;
    if (GetNamedSecurityInfoW(Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &OldAcl, NULL, &Sd))
        goto done;
    memset(ea, 0, sizeof(ea));
    ea[0].grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea[0].grfAccessMode = GRANT_ACCESS;
    ea[0].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[0].Trustee.ptstrName = (LPWSTR)Package;
    ea[1] = ea[0];
    ea[1].Trustee.ptstrName = (LPWSTR)AllPackages;
    if (SetEntriesInAclW(2, ea, OldAcl, &NewAcl))
        goto done;
    Ret = !SetNamedSecurityInfoW(Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NewAcl, NULL);
done:
    if (NewAcl)
        LocalFree(NewAcl);
    if (Sd)
        LocalFree(Sd);
    if (Package)
        LocalFree(Package);
    if (AllPackages)
        LocalFree(AllPackages);
    return Ret;
}

static BOOL StartTool(HANDLE tok, const char *args, PROCESS_INFORMATION *pi)
{
    CHAR Path[MAX_PATH], CmdLine[2 * MAX_PATH + 100];
    STARTUPINFOA si = { sizeof(si) };

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(CmdLine, "\"%s\" GlobalHookCrossChain %s", Path, args);
    if (tok)
        return CreateProcessAsUserA(tok, NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi);
    return CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi);
}

/* the tool started as the temporary user, on this desktop: no desktop is named, a program for a named one gets no access */
static BOOL StartToolAsOtherUser(const char *args, PROCESS_INFORMATION *pi)
{
    WCHAR Path[MAX_PATH], CmdLine[2 * MAX_PATH + 100];
    STARTUPINFOW si = { sizeof(si) };

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    wsprintfW(CmdLine, L"\"%s\" GlobalHookCrossChain %S", Path, args);
    return CreateProcessWithLogonW(g_otherUser, L".", g_otherPassword, 0, NULL, CmdLine, 0, NULL, NULL, &si, pi);
}

static BOOL StartChild(const char *title, PROCESS_INFORMATION *pi, HWND *child, HANDLE tok)
{
    char args[100];
    WCHAR wTitle[80];
    DWORD Start;

    sprintf(args, "child %s", title);
    widen(title, wTitle, ARRAYSIZE(wTitle));
    *child = NULL;
    if (!StartTool(tok, args, pi))
        return FALSE;
    Start = GetTickCount();
    while (!*child && GetTickCount() - Start < 15000)
    {
        *child = FindChild(wTitle);
        if (!*child)
            Sleep(20);
    }
    return *child != NULL;
}

static void StopProcess(PROCESS_INFORMATION *pi)
{
    TerminateProcess(pi->hProcess, 0);
    WaitForSingleObject(pi->hProcess, 10000);
    CloseHandle(pi->hThread);
    CloseHandle(pi->hProcess);
}

#define CELL_LOW_CHAINED 0  /* thread hooks: a Low program's first, then this (Medium) program's, which chain on */
#define CELL_APPCONTAINER 1 /* global hooks of a program in an AppContainer, the target is a Low program outside it */
#define CELL_OTHER_USER 2   /* thread hooks of a program of another user, the target is a program of this user at the
                             * same level (Medium). Windows calls them (measured); refused here as global hooks of
                             * another user are: kept until the owner decides that cell */

static void run_cell(int cell)
{
    PROCESS_INFORMATION child, inst;
    char Title[64], Args[2 * MAX_PATH + 40];
    WCHAR Dll2[MAX_PATH], Dir[MAX_PATH];
    HWND hwnd;
    HANDLE instTok, childTok = NULL;
    DWORD code = 0xdeadbeef, mine, low, tid;
    int i;

    if (!LoadLibraryW(L"user32_ghook.dll") || !GetModuleFileNameW(LoadLibraryW(L"user32_ghook2.dll"), Dll2, MAX_PATH))
    {
        skip("user32_ghook.dll / user32_ghook2.dll are not available (%lu)\n", GetLastError());
        return;
    }
    if (cell == CELL_OTHER_USER)
    {
        instTok = NULL;
        if (!(childTok = LevelToken(SECURITY_MANDATORY_MEDIUM_RID)))
        {
            skip("no Medium token (%lu)\n", GetLastError());
            return;
        }
        if (!CreateOtherUser())
        {
            skip("cannot create a user (an elevated administrator is needed)\n");
            CloseHandle(childTok);
            return;
        }
    }
    else
    {
        instTok = cell == CELL_LOW_CHAINED ? LowToken() : AppContainerToken();
        if (!instTok)
        {
            skip("no %s token (%lu)\n", cell == CELL_LOW_CHAINED ? "Low" : "AppContainer", GetLastError());
            return;
        }
    }
    if (cell == CELL_APPCONTAINER)
    {
        /* a copy of the DLL that the AppContainer may read and run */
        GetTempPathW(MAX_PATH, Dir);
        lstrcatW(Dir, L"ghac");
        CreateDirectoryW(Dir, NULL);
        GrantAppContainers(Dir);
        lstrcatW(Dir, L"\\user32_ghook2.dll");
        CopyFileW(Dll2, Dir, FALSE);
        GrantAppContainers(Dir);
        lstrcpyW(Dll2, Dir);
        if (!(childTok = LowToken()))
        {
            skip("no Low token (%lu)\n", GetLastError());
            CloseHandle(instTok);
            return;
        }
    }

    sprintf(Title, "GhChainChild_%lu_%d", GetCurrentProcessId(), cell);
    if (!StartChild(Title, &child, &hwnd, childTok))
    {
        skip("cannot start the target program (%lu)\n", GetLastError());
        goto done;
    }
    tid = cell != CELL_APPCONTAINER ? GetWindowThreadProcessId(hwnd, NULL) : 0;
    sprintf(Args, "installer 6000 %lu \"%ls\"", tid, Dll2);
    if (cell == CELL_OTHER_USER ? !StartToolAsOtherUser(Args, &inst) : !StartTool(instTok, Args, &inst))
    {
        skip("cannot start the installer (%lu)\n", GetLastError());
        StopProcess(&child);
        goto done;
    }
    Sleep(1500);
    if (WaitForSingleObject(inst.hProcess, 0) == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(inst.hProcess, &code);
        skip("the installer could not set its hooks (%lu)\n", code);
        CloseHandle(inst.hThread);
        CloseHandle(inst.hProcess);
        StopProcess(&child);
        goto done;
    }
    if (cell == CELL_LOW_CHAINED)
    {
        /* this program's thread hooks, set after the Low ones, are called first and chain on with CallNextHookEx */
        ok(HookFor(L"user32_ghook.dll", 2500, tid) == 0, "the hooks could not be set\n");
    }
    else
    {
        Pump(2500);
    }
    mine = Seen(hwnd, 0);
    low = Seen(hwnd, 1);
    WaitForSingleObject(inst.hProcess, 30000);
    GetExitCodeProcess(inst.hProcess, &code);
    ok(code == 0, "the installer could not set its hooks: %lu\n", code);
    CloseHandle(inst.hThread);
    CloseHandle(inst.hProcess);

    for (i = 0; i < (int)ARRAYSIZE(g_hooks); i++)
    {
        if (cell == CELL_LOW_CHAINED)
        {
            ok((mine >> g_hooks[i].id) & 1, "%s of this program was not called in the other program\n", g_hooks[i].name);
            ok(!((low >> g_hooks[i].id) & 1),
               "%s of a program of Low integrity was called in a program of higher integrity (first or through CallNextHookEx)\n",
               g_hooks[i].name);
        }
        else if (cell == CELL_OTHER_USER)
        {
            ok(!((low >> g_hooks[i].id) & 1),
               "%s of a program of another user (thread hook) was called in a program at the same level\n",
               g_hooks[i].name);
        }
        else
        {
            ok(!((low >> g_hooks[i].id) & 1),
               "%s of a program in an AppContainer was called in a program outside it\n", g_hooks[i].name);
        }
    }
    StopProcess(&child);
done:
    if (instTok)
        CloseHandle(instTok);
    if (childTok)
        CloseHandle(childTok);
    if (cell == CELL_OTHER_USER)
        DeleteOtherUser();
}

START_TEST(GlobalHookCrossChain)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }
    if (argc >= 6 && !strcmp(argv[2], "installer"))
    {
        WCHAR Dll[MAX_PATH];

        widen(argv[5], Dll, ARRAYSIZE(Dll));
        ExitProcess(HookFor(Dll, atoi(argv[3]), strtoul(argv[4], NULL, 10)));
    }

    run_cell(CELL_LOW_CHAINED);
    run_cell(CELL_APPCONTAINER);
    run_cell(CELL_OTHER_USER);
}

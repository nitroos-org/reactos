/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Checks that a standard user (no Administrators membership) has a working desktop session
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This is not a unit test of one API: it is run by the logon of an account that is a member of Users only
 * (autologon, so that the program runs in that user's explorer session), and it checks what that user can do:
 *   desktop    the shell's taskbar and desktop window exist and belong to explorer
 *   program    a program started through the shell shows a window
 *   saver      the screen saver starts on its own desktop, stays up, and ends on input
 * Every step prints one line "STDUSER <step> ok" or "STDUSER <step> FAIL <why>", the last line is
 * "STDUSER-RESULT PASS" or "STDUSER-RESULT FAIL". The exit code is 0 for PASS.
 *
 * Usage: stduser_test.exe [/allowadmin]
 *   /allowadmin  do not fail when the account is an administrator (a developer running it by hand)
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#define SAVER_NAME  L"logon.scr"

static int g_Failed;
static BOOL g_AllowAdmin;

static void
Report(const char *Step, const char *Fmt, ...)
{
    char Why[256];
    va_list Args;

    va_start(Args, Fmt);
    _vsnprintf(Why, sizeof(Why) - 1, Fmt, Args);
    Why[sizeof(Why) - 1] = 0;
    va_end(Args);
    printf("STDUSER %s FAIL %s\n", Step, Why);
    g_Failed++;
    fflush(stdout);
}

static void
ReportOk(const char *Step, const char *Fmt, ...)
{
    char Info[256];
    va_list Args;

    va_start(Args, Fmt);
    _vsnprintf(Info, sizeof(Info) - 1, Fmt, Args);
    Info[sizeof(Info) - 1] = 0;
    va_end(Args);
    printf("STDUSER %s ok%s%s\n", Step, Info[0] ? " " : "", Info);
    fflush(stdout);
}

static BOOL
IsInGroup(DWORD Rid)
{
    SID_IDENTIFIER_AUTHORITY NtAuth = { SECURITY_NT_AUTHORITY };
    PSID Sid = NULL;
    BOOL Member = FALSE;

    if (!AllocateAndInitializeSid(&NtAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, Rid, 0, 0, 0, 0, 0, 0, &Sid))
        return FALSE;
    if (!CheckTokenMembership(NULL, Sid, &Member))
        Member = FALSE;
    FreeSid(Sid);
    return Member;
}

static void
CheckIdentity(void)
{
    WCHAR Name[256];
    DWORD Size = RTL_NUMBER_OF(Name);
    BOOL Admin, User;
    char NameA[256];

    if (!GetUserNameW(Name, &Size))
        wcscpy(Name, L"?");
    _snprintf(NameA, sizeof(NameA) - 1, "%ls", Name);
    NameA[sizeof(NameA) - 1] = 0;

    Admin = IsInGroup(DOMAIN_ALIAS_RID_ADMINS);
    User = IsInGroup(DOMAIN_ALIAS_RID_USERS);

    if (!_wcsicmp(Name, L"SYSTEM") || !_wcsicmp(Name, L"Administrator"))
        Report("identity", "account %s is not a standard user", NameA);
    else if (Admin && !g_AllowAdmin)
        Report("identity", "account %s is a member of Administrators", NameA);
    else if (!User)
        Report("identity", "account %s is not a member of Users", NameA);
    else
        ReportOk("identity", "user=%s", NameA);
}

static BOOL
ProcessImageIs(DWORD Pid, PCWSTR Image)
{
    HANDLE Snap;
    PROCESSENTRY32W Entry;
    BOOL Found = FALSE;

    Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snap == INVALID_HANDLE_VALUE)
        return FALSE;
    Entry.dwSize = sizeof(Entry);
    if (Process32FirstW(Snap, &Entry))
    {
        do
        {
            if (Entry.th32ProcessID == Pid)
            {
                Found = !_wcsicmp(Entry.szExeFile, Image);
                break;
            }
        } while (Process32NextW(Snap, &Entry));
    }
    CloseHandle(Snap);
    return Found;
}

static BOOL
ImageRunning(PCWSTR Image)
{
    HANDLE Snap;
    PROCESSENTRY32W Entry;
    BOOL Found = FALSE;

    Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snap == INVALID_HANDLE_VALUE)
        return FALSE;
    Entry.dwSize = sizeof(Entry);
    if (Process32FirstW(Snap, &Entry))
    {
        do
        {
            if (!_wcsicmp(Entry.szExeFile, Image))
            {
                Found = TRUE;
                break;
            }
        } while (Process32NextW(Snap, &Entry));
    }
    CloseHandle(Snap);
    return Found;
}

static BOOL
WindowVisibleOnScreen(HWND Wnd)
{
    RECT Rect;

    return IsWindow(Wnd) && IsWindowVisible(Wnd) && GetWindowRect(Wnd, &Rect) &&
           Rect.right > Rect.left && Rect.bottom > Rect.top;
}

static void
CheckDesktop(void)
{
    DWORD Start = GetTickCount(), Pid;
    HWND Tray = NULL, Progman = NULL;
    BOOL TrayOk = FALSE, ProgmanOk = FALSE;

    /* explorer may still be starting: the program is run from the logon, not after the shell is idle */
    while (GetTickCount() - Start < 60000)
    {
        Tray = FindWindowW(L"Shell_TrayWnd", NULL);
        Progman = FindWindowW(L"Progman", NULL);
        TrayOk = Tray && WindowVisibleOnScreen(Tray);
        ProgmanOk = Progman && WindowVisibleOnScreen(Progman);
        if (TrayOk && ProgmanOk)
            break;
        Sleep(500);
    }

    if (!TrayOk)
    {
        Report("desktop", "no visible taskbar window (Shell_TrayWnd) within 60 s");
        return;
    }
    if (!ProgmanOk)
    {
        Report("desktop", "no visible desktop window (Progman) within 60 s");
        return;
    }
    GetWindowThreadProcessId(Tray, &Pid);
    if (!ProcessImageIs(Pid, L"explorer.exe"))
    {
        Report("desktop", "the taskbar window belongs to process %lu, which is not explorer.exe", Pid);
        return;
    }
    ReportOk("desktop", "taskbar after %lu ms", GetTickCount() - Start);
}

typedef struct
{
    DWORD Pid;
    HWND Wnd;
} FINDWND;

static BOOL CALLBACK
FindWndProc(HWND Wnd, LPARAM Param)
{
    FINDWND *Find = (FINDWND *)Param;
    DWORD Pid;

    GetWindowThreadProcessId(Wnd, &Pid);
    if (Pid == Find->Pid && WindowVisibleOnScreen(Wnd))
    {
        Find->Wnd = Wnd;
        return FALSE;
    }
    return TRUE;
}

static void
CheckProgram(void)
{
    SHELLEXECUTEINFOW Info;
    FINDWND Find;
    DWORD Start;

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = SEE_MASK_NOCLOSEPROCESS;
    Info.lpVerb = L"open";
    Info.lpFile = L"notepad.exe";
    Info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&Info) || !Info.hProcess)
    {
        Report("program", "ShellExecuteEx(notepad.exe) failed, error %lu", GetLastError());
        return;
    }

    Find.Pid = GetProcessId(Info.hProcess);
    Find.Wnd = NULL;
    Start = GetTickCount();
    while (GetTickCount() - Start < 20000)
    {
        EnumWindows(FindWndProc, (LPARAM)&Find);
        if (Find.Wnd)
            break;
        if (WaitForSingleObject(Info.hProcess, 0) == WAIT_OBJECT_0)
        {
            DWORD Code = 0;
            GetExitCodeProcess(Info.hProcess, &Code);
            Report("program", "notepad.exe ended with 0x%08lX before it showed a window", Code);
            CloseHandle(Info.hProcess);
            return;
        }
        Sleep(200);
    }

    if (!Find.Wnd)
        Report("program", "notepad.exe shows no window within 20 s");
    else
        ReportOk("program", "window after %lu ms", GetTickCount() - Start);

    if (Find.Wnd)
        PostMessageW(Find.Wnd, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(Info.hProcess, 5000) != WAIT_OBJECT_0)
        TerminateProcess(Info.hProcess, 0);
    CloseHandle(Info.hProcess);
}

static BOOL
ScreenSaverRunning(void)
{
    BOOL Running = FALSE;

    if (!SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &Running, 0))
        return FALSE;
    return Running;
}

/* a marker line on COM2 for the host that runs the machine (harness guests have it; elsewhere this does nothing) */
static void
SerialMark(const char *Text)
{
    HANDLE Port;
    char Line[80];
    DWORD Written;

    Port = CreateFileA("\\\\.\\COM2", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Port == INVALID_HANDLE_VALUE)
        return;
    _snprintf(Line, sizeof(Line) - 1, "%s\r\n", Text);
    Line[sizeof(Line) - 1] = 0;
    WriteFile(Port, Line, (DWORD)strlen(Line), &Written, NULL);
    CloseHandle(Port);
}

static void
SetSaverFile(void)
{
    HKEY Key;
    WCHAR Path[MAX_PATH];

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
        return;
    GetSystemDirectoryW(Path, RTL_NUMBER_OF(Path));
    wcscat(Path, L"\\" SAVER_NAME);
    RegSetValueExW(Key, L"SCRNSAVE.EXE", 0, REG_SZ, (const BYTE *)Path, (DWORD)((wcslen(Path) + 1) * sizeof(WCHAR)));
    RegSetValueExW(Key, L"ScreenSaverIsSecure", 0, REG_SZ, (const BYTE *)L"0", 2 * sizeof(WCHAR));
    RegCloseKey(Key);
}

static void
CheckScreenSaver(void)
{
    HWND Wnd;
    DWORD Start, Seen, Alive;
    BOOL Started = FALSE;
    WCHAR Path[MAX_PATH];

    GetSystemDirectoryW(Path, RTL_NUMBER_OF(Path));
    wcscat(Path, L"\\" SAVER_NAME);
    if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
    {
        Report("saver", "the screen saver file %ls is not installed", Path);
        return;
    }
    SetSaverFile();

    if (ImageRunning(SAVER_NAME) || ScreenSaverRunning())
    {
        Report("saver", "a screen saver already runs before the test starts it");
        return;
    }

    /* what the idle timeout does: the system command that the window procedure of any window gets */
    Wnd = CreateWindowExW(0, L"STATIC", L"stduser", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Wnd)
    {
        Report("saver", "cannot create a window, error %lu", GetLastError());
        return;
    }
    SendMessageW(Wnd, WM_SYSCOMMAND, SC_SCREENSAVE, 0);

    /* start: the saver process exists */
    Start = GetTickCount();
    while (GetTickCount() - Start < 15000)
    {
        if (ImageRunning(SAVER_NAME))
        {
            Started = TRUE;
            break;
        }
        Sleep(50);
    }
    if (!Started)
    {
        DestroyWindow(Wnd);
        Report("saver", "the screen saver did not start within 15 s");
        return;
    }
    Seen = GetTickCount();

    /* stays up: a saver that is refused at its start (the loader stops it) is gone within moments */
    Alive = 0;
    while (GetTickCount() - Seen < 2000)
    {
        if (!ImageRunning(SAVER_NAME))
            break;
        Sleep(50);
    }
    Alive = GetTickCount() - Seen;
    if (Alive < 2000)
    {
        DestroyWindow(Wnd);
        Report("saver", "the screen saver ended by itself after %lu ms", Alive);
        return;
    }
    if (!ScreenSaverRunning())
    {
        DestroyWindow(Wnd);
        Report("saver", "the saver process runs but the window station does not report a running saver");
        return;
    }
    ReportOk("saver-start", "");

    /* end: input ends the saver. Input from this process cannot reach the saver's desktop (it is not the input desktop), so the
     * program says on the second serial port that the saver is up and the host sends keyboard and mouse input to the machine. A
     * program started by hand has no one to do that: it also tries synthetic input */
    SerialMark("STDUSER-SAVER-UP");
    Start = GetTickCount();
    for (;;)
    {
        mouse_event(MOUSEEVENTF_MOVE, 7, 3, 0, 0);
        Sleep(300);
        mouse_event(MOUSEEVENTF_MOVE, (DWORD)-7, (DWORD)-3, 0, 0);
        Sleep(300);
        if (!ImageRunning(SAVER_NAME) && !ScreenSaverRunning())
            break;
        if (GetTickCount() - Start > 20000)
            break;
    }
    DestroyWindow(Wnd);
    if (ImageRunning(SAVER_NAME) || ScreenSaverRunning())
        Report("saver", "the screen saver did not end within 20 s of input");
    else
        ReportOk("saver-end", "after %lu ms", GetTickCount() - Start);
}

int
main(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++)
        if (!_stricmp(argv[i], "/allowadmin"))
            g_AllowAdmin = TRUE;

    CheckIdentity();
    CheckDesktop();
    CheckProgram();
    CheckScreenSaver();

    printf("STDUSER-RESULT %s\n", g_Failed ? "FAIL" : "PASS");
    fflush(stdout);
    return g_Failed ? 1 : 0;
}

/*
 * PROJECT:     ReactOS System Control Panel Applet
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote tab: switch for the optional Remote Desktop server
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is an optional feature (package "nitro-rdp", installed through Features). This tab changes nothing by itself:
 * every change is made by running the package's own control tool, %ProgramFiles%\NitroRdp\nrdpctl.exe, with the same
 * arguments a user would type ("status", "on", "off", "shadow on", "shadow off"). The tab has no second set of checks:
 * what the tool refuses, the tab shows. The tool needs an Administrator; the tab does not try to elevate.
 * The state is read with "nrdpctl status" because part of it (the firewall rule) can only be read through the tool.
 * The tab never handles a password.
 */

#include "precomp.h"

#include <winnls.h>
#include <commctrl.h>
#include <prsht.h>

#include "remotelogic.h"

#define TOOL_SUBPATH L"\\NitroRdp\\nrdpctl.exe"
#define TOOL_WAIT_MS 60000

typedef struct _REMOTE_PAGE_DATA
{
    WCHAR ToolPath[MAX_PATH + 32];
    BOOL ToolPresent;
    REMOTE_STATUS Status;
    REMOTE_PAGE Page;
} REMOTE_PAGE_DATA, *PREMOTE_PAGE_DATA;

static BOOL
FindTool(PWCHAR Path, SIZE_T cch)
{
    WCHAR pf[MAX_PATH];

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, pf)))
        return FALSE;
    if (FAILED(StringCchPrintfW(Path, cch, L"%s%s", pf, TOOL_SUBPATH)))
        return FALSE;
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

/* Runs "<tool> <Args>" without a window; Out gets what it wrote (stdout and stderr), Exit its exit code. */
static BOOL
RunTool(PCWSTR ToolPath, PCWSTR Args, PSTR Out, DWORD OutCch, PDWORD Exit)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hRead = NULL, hWrite = NULL, hNul;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR cmd[MAX_PATH + 64];
    DWORD got, used = 0;
    BOOL ok;
    char tmp[512];

    Out[0] = '\0';
    *Exit = (DWORD)-1;

    if (FAILED(StringCchPrintfW(cmd, _countof(cmd), L"\"%s\" %s", ToolPath, Args)))
        return FALSE;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hNul != INVALID_HANDLE_VALUE ? hNul : NULL;
    si.hStdOutput = si.hStdError = hWrite;

    ok = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE)
        CloseHandle(hNul);
    if (!ok)
    {
        CloseHandle(hRead);
        return FALSE;
    }

    while (ReadFile(hRead, tmp, sizeof(tmp), &got, NULL) && got)
    {
        if (used + got < OutCch)
        {
            CopyMemory(Out + used, tmp, got);
            used += got;
        }
    }
    Out[used] = '\0';

    WaitForSingleObject(pi.hProcess, TOOL_WAIT_MS);
    GetExitCodeProcess(pi.hProcess, Exit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    return TRUE;
}

static VOID
ShowGroup(HWND hwnd, const UINT *Ids, UINT Count, BOOL Show)
{
    UINT i;

    for (i = 0; i < Count; i++)
        ShowWindow(GetDlgItem(hwnd, Ids[i]), Show ? SW_SHOWNA : SW_HIDE);
}

static VOID
UpdatePage(HWND hwnd, PREMOTE_PAGE_DATA Data)
{
    static const UINT NotInstalledIds[] = { IDC_REMOTE_NOT_INSTALLED, IDC_REMOTE_FEATURES };
    static const UINT UnavailableIds[] = { IDC_REMOTE_UNAVAILABLE };
    static const UINT UnknownIds[] = { IDC_REMOTE_UNKNOWN, IDC_REMOTE_REFRESH };
    static const UINT InstalledIds[] =
    {
        IDC_REMOTE_FRAME_TALL, IDC_REMOTE_ALLOW, IDC_REMOTE_DENY, IDC_REMOTE_SHADOW, IDC_REMOTE_NOTE,
        IDC_REMOTE_FRAME_CONNECT, IDC_REMOTE_NAME_LABEL, IDC_REMOTE_NAME, IDC_REMOTE_PORT_LABEL, IDC_REMOTE_PORT,
        IDC_REMOTE_WHO, IDC_REMOTE_CERT_LABEL, IDC_REMOTE_CERT
    };
    REMOTE_PAGE page = Data->Page;
    BOOL installed = (page == REMOTE_PAGE_ON || page == REMOTE_PAGE_OFF || page == REMOTE_PAGE_MIXED);
#ifdef _M_IX86
    BOOL unavailable = (page == REMOTE_PAGE_NOT_INSTALLED);
#else
    BOOL unavailable = FALSE;
#endif
    WCHAR buf[MAX_PATH];
    DWORD cch;

    ShowWindow(GetDlgItem(hwnd, IDC_REMOTE_FRAME_SHORT), installed ? SW_HIDE : SW_SHOWNA);
    ShowGroup(hwnd, NotInstalledIds, _countof(NotInstalledIds), page == REMOTE_PAGE_NOT_INSTALLED && !unavailable);
    ShowGroup(hwnd, UnavailableIds, _countof(UnavailableIds), unavailable);
    ShowGroup(hwnd, UnknownIds, _countof(UnknownIds), page == REMOTE_PAGE_UNKNOWN);
    ShowGroup(hwnd, InstalledIds, _countof(InstalledIds), installed);
    ShowWindow(GetDlgItem(hwnd, IDC_REMOTE_STATE_ON), page == REMOTE_PAGE_ON ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_REMOTE_STATE_OFF), page == REMOTE_PAGE_OFF ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_REMOTE_STATE_MIXED), page == REMOTE_PAGE_MIXED ? SW_SHOWNA : SW_HIDE);

    if (!installed)
        return;

    SendDlgItemMessageW(hwnd, IDC_REMOTE_ALLOW, BM_SETCHECK, page == REMOTE_PAGE_ON ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(hwnd, IDC_REMOTE_DENY, BM_SETCHECK, page == REMOTE_PAGE_OFF ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(hwnd, IDC_REMOTE_SHADOW, BM_SETCHECK, Data->Status.Shadow ? BST_CHECKED : BST_UNCHECKED, 0);

    cch = _countof(buf);
    if (!GetComputerNameExW(ComputerNameDnsHostname, buf, &cch) || !buf[0])
    {
        cch = _countof(buf);
        if (!GetComputerNameW(buf, &cch))
            buf[0] = L'\0';
    }
    SetDlgItemTextW(hwnd, IDC_REMOTE_NAME, buf);
    SetDlgItemInt(hwnd, IDC_REMOTE_PORT, Data->Status.Port, FALSE);

    buf[0] = L'\0';
    {
        UINT i;
        for (i = 0; Data->Status.Fingerprint[i] && i < _countof(buf) - 1; i++)
            buf[i] = (WCHAR)Data->Status.Fingerprint[i];
        buf[i] = L'\0';
    }
    SetDlgItemTextW(hwnd, IDC_REMOTE_CERT, buf);
}

/* Reads the state through "nrdpctl status" and shows it. AfterChange: the service may have only just started. */
static VOID
RefreshPage(HWND hwnd, PREMOTE_PAGE_DATA Data, BOOL AfterChange)
{
    char out[4096];
    DWORD exitCode;
    HCURSOR hOld = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    UINT tries;

    Data->ToolPresent = FindTool(Data->ToolPath, _countof(Data->ToolPath));
    ZeroMemory(&Data->Status, sizeof(Data->Status));
    for (tries = 0; Data->ToolPresent && tries < 6; tries++)
    {
        if (!RunTool(Data->ToolPath, L"status", out, sizeof(out), &exitCode) || exitCode != 0 ||
            !RemoteParseStatus(out, &Data->Status))
        {
            ZeroMemory(&Data->Status, sizeof(Data->Status));
            break;
        }
        /* the certificate fingerprint is read from the service's log: a service that has only just started has not written it
         * yet (an account that may not read the log never sees it: no waiting for that) */
        if (!AfterChange || Data->Status.Service != REMOTE_SERVICE_RUNNING || Data->Status.Fingerprint[0])
            break;
        Sleep(500);
    }
    Data->Page = RemoteChoosePage(Data->ToolPresent, &Data->Status);
    UpdatePage(hwnd, Data);
    SetCursor(hOld);
}

/* LoadString that falls back to the English text when the UI language has none (this tab is not translated yet). */
static UINT
LoadRemoteString(UINT Id, PWCHAR Buf, UINT Cch)
{
    UINT n = LoadStringW(hApplet, Id, Buf, Cch);
    HRSRC hRes;
    HGLOBAL hMem;
    const WCHAR *p;
    UINT i;

    if (n)
        return n;
    hRes = FindResourceExW(hApplet, (LPCWSTR)RT_STRING, MAKEINTRESOURCEW(Id / 16 + 1),
                           MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    if (!hRes || !(hMem = LoadResource(hApplet, hRes)) || !(p = LockResource(hMem)))
        return 0;
    for (i = 0; i < (Id & 15); i++)
        p += 1 + *p;
    n = *p;
    if (n >= Cch)
        n = Cch - 1;
    CopyMemory(Buf, p + 1, n * sizeof(WCHAR));
    Buf[n] = L'\0';
    return n;
}

static VOID
ShowRefusal(HWND hwnd, PCSTR ToolOutput)
{
    WCHAR fmt[256], title[64], msg[1536], text[1024];
    PCSTR p = ToolOutput;
    size_t len;
    int n = 0;

    /* the tool's own words, as they are (OEM or ANSI text of one or two lines) */
    while (*p == ' ' || *p == '\r' || *p == '\n')
        p++;
    len = strlen(p);
    if (len > _countof(text) - 1)
        len = _countof(text) - 1; /* a long message is cut, not dropped */
    n = len ? MultiByteToWideChar(CP_ACP, 0, p, (int)len, text, _countof(text) - 1) : 0;
    text[n > 0 ? n : 0] = L'\0';
    len = wcslen(text);
    while (len && (text[len - 1] == L'\r' || text[len - 1] == L'\n' || text[len - 1] == L' '))
        text[--len] = L'\0';
    if (!text[0])
        LoadRemoteString(IDS_REMOTE_NO_MESSAGE, text, _countof(text));

    LoadRemoteString(IDS_REMOTE_FAILED, fmt, _countof(fmt));
    LoadRemoteString(IDS_REMOTE_TITLE, title, _countof(title));
    StringCchPrintfW(msg, _countof(msg), fmt, text);
    MessageBoxW(hwnd, msg, title, MB_OK | MB_ICONERROR);
}

/* One call of the tool; on failure the tool's message is shown. */
static BOOL
RunChange(HWND hwnd, PREMOTE_PAGE_DATA Data, PCWSTR Args)
{
    char out[4096];
    DWORD exitCode;

    if (!RunTool(Data->ToolPath, Args, out, sizeof(out), &exitCode))
    {
        out[0] = '\0';
        exitCode = (DWORD)-1;
    }
    if (exitCode != 0)
    {
        ShowRefusal(hwnd, out);
        return FALSE;
    }
    return TRUE;
}

static BOOL
OnApply(HWND hwnd, PREMOTE_PAGE_DATA Data)
{
    int wantAllow = -1;
    BOOL wantShadow = (SendDlgItemMessageW(hwnd, IDC_REMOTE_SHADOW, BM_GETCHECK, 0, 0) == BST_CHECKED);
    UINT plan;
    BOOL ok = TRUE;

    if (SendDlgItemMessageW(hwnd, IDC_REMOTE_ALLOW, BM_GETCHECK, 0, 0) == BST_CHECKED)
        wantAllow = 1;
    else if (SendDlgItemMessageW(hwnd, IDC_REMOTE_DENY, BM_GETCHECK, 0, 0) == BST_CHECKED)
        wantAllow = 0;

    plan = RemoteApplyPlan(Data->Page, &Data->Status, wantAllow, wantShadow);
    if (!plan)
        return TRUE;

    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    if (plan & REMOTE_DO_ON)
        ok = RunChange(hwnd, Data, L"on");
    else if (plan & REMOTE_DO_OFF)
        ok = RunChange(hwnd, Data, L"off");
    if (ok && (plan & REMOTE_DO_SHADOW_ON))
        ok = RunChange(hwnd, Data, L"shadow on");
    else if (ok && (plan & REMOTE_DO_SHADOW_OFF))
        ok = RunChange(hwnd, Data, L"shadow off");

    /* show what the tool now says, whether or not the change worked */
    RefreshPage(hwnd, Data, TRUE);
    return ok;
}

INT_PTR CALLBACK
RemotePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PREMOTE_PAGE_DATA data = (PREMOTE_PAGE_DATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*data));
            if (!data)
                return FALSE;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)data);
            RefreshPage(hwndDlg, data, FALSE);
            return TRUE;

        case WM_DESTROY:
            if (data)
            {
                HeapFree(GetProcessHeap(), 0, data);
                SetWindowLongPtrW(hwndDlg, DWLP_USER, 0);
            }
            break;

        case WM_COMMAND:
            if (!data)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_REMOTE_FEATURES:
                    if (HIWORD(wParam) == BN_CLICKED)
                    {
                        /* the classic list of Features, with the entry selected */
                        ShellExecuteW(hwndDlg, L"open", L"optfeatures.exe", L"/select:nitro-rdp", NULL, SW_SHOWNORMAL);
                    }
                    break;

                case IDC_REMOTE_REFRESH:
                    if (HIWORD(wParam) == BN_CLICKED)
                        RefreshPage(hwndDlg, data, FALSE);
                    break;

                case IDC_REMOTE_ALLOW:
                case IDC_REMOTE_DENY:
                case IDC_REMOTE_SHADOW:
                    if (HIWORD(wParam) == BN_CLICKED)
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
        {
            LPNMHDR nm = (LPNMHDR)lParam;

            if (data && nm->code == PSN_APPLY)
            {
                if (OnApply(hwndDlg, data))
                {
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                }
                else
                {
                    /* the sheet stays open so that the message is not lost behind a closing dialog */
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                }
                return TRUE;
            }
            break;
        }
    }

    return FALSE;
}

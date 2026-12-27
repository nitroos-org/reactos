/*
 * PROJECT:     ReactOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The screen that lists the programs that hold up a logoff or shutdown
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * It is shown on the Winlogon desktop, where no program of the user can read it, press its buttons
 * or cover it. The titles in it are chosen by those programs: they are only ever shown as text, cut
 * to a limit, and next to the name of the program file.
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <psapi.h>
#include <imm.h>
#include <immdev.h>
#include <imm32_undoc.h>
#include <ntusrtyp.h>
#include <ntuser.h>
#include <subsys/csr/csr.h>
#include <subsys/win/winmsg.h>

/* GLOBALS ******************************************************************/

/* How long the user has for the answer, in milliseconds */
#define HOLDUP_TIME         60000

/* Longer titles are cut, and more programs are not listed */
#define HOLDUP_MAX_TITLE    80
#define HOLDUP_MAX_LINES    100
#define HOLDUP_MAX_REFUSED  64

/* What the screen takes from its message queue: the input of the user, not what a program has posted */
#define HOLDUP_QUEUES   (PM_QS_INPUT | PM_QS_PAINT | PM_QS_SENDMESSAGE)

typedef struct _HOLDUP_WINDOW
{
    DWORD ProcessId;
    WCHAR Title[HOLDUP_MAX_TITLE + 1];
} HOLDUP_WINDOW, *PHOLDUP_WINDOW;

typedef struct _HOLDUP_SCREEN
{
    DWORD wlxAction;
    HDESK hDesktop;         /* of the user's programs */
    DWORD dwStart;
    DWORD dwShown;          /* The seconds left that the screen shows */
    INT Answer;             /* HOLDUP_NONE until there is one */
    HFONT hTitleFont;

    ULONG RefusedCount;
    DWORD Refused[HOLDUP_MAX_REFUSED];
    BOOL Listed[HOLDUP_MAX_REFUSED];

    /* The windows of the programs that refused, then the others */
    HOLDUP_WINDOW Windows[HOLDUP_MAX_LINES];
    ULONG WindowCount, RefusedWindowCount;
    BOOL bRefusedNow;       /* which of them are looked for */

    HWND hwndList;
    ULONG Lines;
    INT Extent;
} HOLDUP_SCREEN, *PHOLDUP_SCREEN;

/* FUNCTIONS ****************************************************************/

static
VOID
GetRefusedProcesses(
    _Inout_ PHOLDUP_SCREEN Screen)
{
    USER_API_MESSAGE Message;
    PUSER_GET_REFUSED_PROCESS Request = &Message.Data.GetRefusedProcessRequest;

    for (Screen->RefusedCount = 0; Screen->RefusedCount < HOLDUP_MAX_REFUSED; Screen->RefusedCount++)
    {
        Request->Index = Screen->RefusedCount;
        CsrClientCallServer((PCSR_API_MESSAGE)&Message,
                            NULL,
                            CSR_CREATE_API_NUMBER(USERSRV_SERVERDLL_INDEX, UserpGetRefusedProcess),
                            sizeof(*Request));
        if (!NT_SUCCESS(Message.Status))
            break;
        Screen->Refused[Screen->RefusedCount] = Request->ProcessId;
    }
}

static
VOID
GetProgramName(
    _In_ DWORD ProcessId,
    _Out_writes_(cchName) PWSTR Name,
    _In_ DWORD cchName)
{
    WCHAR Path[MAX_PATH];
    PWSTR File = NULL;
    HANDLE hProcess;

    hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, ProcessId);
    if (hProcess)
    {
        if (GetProcessImageFileNameW(hProcess, Path, ARRAYSIZE(Path)))
        {
            File = wcsrchr(Path, L'\\');
            File = File ? File + 1 : Path;
        }
        CloseHandle(hProcess);
    }

    if (File)
        StringCchCopyW(Name, cchName, File);
    else
        StringCchPrintfW(Name, cchName, L"%lu", ProcessId);
}

/* Characters that would break the line, or change the order in which it is read */
static
VOID
CleanTitle(
    _Inout_ PWSTR Title)
{
    for (; *Title; Title++)
    {
        if (*Title < L' ' || (*Title >= 0x7F && *Title <= 0x9F) || *Title == 0x061C ||
            (*Title >= 0x200E && *Title <= 0x200F) || (*Title >= 0x2028 && *Title <= 0x202E) ||
            (*Title >= 0x2066 && *Title <= 0x2069))
        {
            *Title = L' ';
        }
    }
}

static
VOID
AddProgram(
    _Inout_ PHOLDUP_SCREEN Screen,
    _In_ DWORD ProcessId,
    _In_opt_ PCWSTR Title,
    _In_ BOOL bRefused)
{
    WCHAR Name[MAX_PATH], State[80], Line[HOLDUP_MAX_TITLE + MAX_PATH + 90];
    HFONT hOldFont;
    SIZE Size;
    HDC hDC;

    if (Screen->Lines == HOLDUP_MAX_LINES)
        return;

    GetProgramName(ProcessId, Name, ARRAYSIZE(Name));
    CleanTitle(Name);
    LoadStringW(hAppInstance, bRefused ? IDS_HOLDUP_REFUSED : IDS_HOLDUP_OPEN, State, ARRAYSIZE(State));
    /* The file comes first: a title could look like a whole line */
    if (Title)
        StringCchPrintfW(Line, ARRAYSIZE(Line), L"%s: %s: %s", Name, Title, State);
    else
        StringCchPrintfW(Line, ARRAYSIZE(Line), L"%s: %s", Name, State);
    SendMessageW(Screen->hwndList, LB_ADDSTRING, 0, (LPARAM)Line);
    Screen->Lines++;

    hDC = GetDC(Screen->hwndList);
    if (hDC)
    {
        hOldFont = SelectObject(hDC, (HFONT)SendMessageW(Screen->hwndList, WM_GETFONT, 0, 0));
        if (GetTextExtentPoint32W(hDC, Line, (INT)wcslen(Line), &Size))
            Screen->Extent = max(Screen->Extent, Size.cx + 8);
        SelectObject(hDC, hOldFont);
        ReleaseDC(Screen->hwndList, hDC);
    }
}

static
BOOL
CALLBACK
AddWindow(
    _In_ HWND hWnd,
    _In_ LPARAM lParam)
{
    PHOLDUP_SCREEN Screen = (PHOLDUP_SCREEN)lParam;
    PHOLDUP_WINDOW Window = &Screen->Windows[Screen->WindowCount];
    ULONG i;

    if (Screen->WindowCount == HOLDUP_MAX_LINES)
        return FALSE;

    /* The windows a user knows as programs: those the task bar shows. IsWindowVisible finds none of them
       visible, because the desktop itself is hidden while the Winlogon desktop is shown */
    if (!(GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_VISIBLE) || GetWindow(hWnd, GW_OWNER) ||
        (GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
    {
        return TRUE;
    }

    /* Not with WM_GETTEXT, which a program that hangs does not answer */
    if (!InternalGetWindowText(hWnd, Window->Title, ARRAYSIZE(Window->Title)) || !Window->Title[0])
        return TRUE;
    CleanTitle(Window->Title);

    Window->ProcessId = 0;
    GetWindowThreadProcessId(hWnd, &Window->ProcessId);
    /* Such as the countdown of InitiateSystemShutdownEx */
    if (Window->ProcessId == GetCurrentProcessId())
        return TRUE;

    for (i = 0; i < Screen->RefusedCount; i++)
    {
        if (Screen->Refused[i] == Window->ProcessId)
            break;
    }
    if (Screen->bRefusedNow == (i < Screen->RefusedCount))
    {
        Screen->WindowCount++;
        if (Screen->bRefusedNow)
            Screen->Listed[i] = TRUE;
    }
    return TRUE;
}

/*
 * Runs in a thread of its own: only a thread on the desktop of the programs can look at their windows.
 * Nothing here waits for a program.
 */
static
DWORD
WINAPI
FindWindowsThread(
    _In_ PVOID Parameter)
{
    PHOLDUP_SCREEN Screen = Parameter;

    if (!SetThreadDesktop(Screen->hDesktop))
    {
        ERR("No access to the desktop of the programs, error %lu\n", GetLastError());
        return 0;
    }
    Screen->bRefusedNow = TRUE;
    EnumDesktopWindows(Screen->hDesktop, AddWindow, (LPARAM)Screen);
    Screen->RefusedWindowCount = Screen->WindowCount;
    Screen->bRefusedNow = FALSE;
    EnumDesktopWindows(Screen->hDesktop, AddWindow, (LPARAM)Screen);
    return 0;
}

static
VOID
FillList(
    _Inout_ PHOLDUP_SCREEN Screen)
{
    ULONG i;

    for (i = 0; i < Screen->RefusedWindowCount; i++)
        AddProgram(Screen, Screen->Windows[i].ProcessId, Screen->Windows[i].Title, TRUE);

    /* A program can refuse with a window that nobody sees */
    for (i = 0; i < Screen->RefusedCount; i++)
    {
        if (!Screen->Listed[i])
            AddProgram(Screen, Screen->Refused[i], NULL, TRUE);
    }

    for (i = Screen->RefusedWindowCount; i < Screen->WindowCount; i++)
        AddProgram(Screen, Screen->Windows[i].ProcessId, Screen->Windows[i].Title, FALSE);

    SendMessageW(Screen->hwndList, LB_SETHORIZONTALEXTENT, Screen->Extent, 0);
}

static
VOID
ShowTimeLeft(
    _In_ HWND hwndDlg,
    _Inout_ PHOLDUP_SCREEN Screen)
{
    WCHAR Format[160], Text[200];
    DWORD dwPassed = GetTickCount() - Screen->dwStart, dwSeconds;

    if (dwPassed >= HOLDUP_TIME)
    {
        if (Screen->Answer == HOLDUP_NONE)
            Screen->Answer = HOLDUP_TIMEOUT;
        dwPassed = HOLDUP_TIME;
    }
    dwSeconds = (HOLDUP_TIME - dwPassed + 999) / 1000;
    if (dwSeconds == Screen->dwShown)
        return;
    Screen->dwShown = dwSeconds;
    LoadStringW(hAppInstance, IDS_HOLDUP_TIMELEFT, Format, ARRAYSIZE(Format));
    StringCchPrintfW(Text, ARRAYSIZE(Text), Format, dwSeconds);
    SetDlgItemTextW(hwndDlg, IDC_HOLDUP_TIMELEFT, Text);
}

static
INT_PTR
CALLBACK
HoldUpDlgProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PHOLDUP_SCREEN Screen = (PHOLDUP_SCREEN)GetWindowLongPtrW(hwndDlg, DWLP_USER);
    WCHAR Text[200];
    LOGFONTW LogFont;
    UINT Offset;

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            Screen = (PHOLDUP_SCREEN)lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, lParam);

            /* The texts of the logoff are followed by those of the restart and of the shutdown */
            if (Screen->wlxAction == WLX_SAS_ACTION_SHUTDOWN_REBOOT)
                Offset = 1;
            else if (WLX_SHUTTINGDOWN(Screen->wlxAction))
                Offset = 2;
            else
                Offset = 0;
            LoadStringW(hAppInstance, IDS_HOLDUP_LOGOFF + Offset, Text, ARRAYSIZE(Text));
            SetDlgItemTextW(hwndDlg, IDC_HOLDUP_TITLE, Text);
            LoadStringW(hAppInstance, IDS_HOLDUP_END_LOGOFF + Offset, Text, ARRAYSIZE(Text));
            SetDlgItemTextW(hwndDlg, IDC_HOLDUP_END, Text);

            if (GetObjectW((HFONT)SendMessageW(hwndDlg, WM_GETFONT, 0, 0), sizeof(LogFont), &LogFont))
            {
                LogFont.lfWeight = FW_BOLD;
                Screen->hTitleFont = CreateFontIndirectW(&LogFont);
                if (Screen->hTitleFont)
                    SendDlgItemMessageW(hwndDlg, IDC_HOLDUP_TITLE, WM_SETFONT, (WPARAM)Screen->hTitleFont, FALSE);
            }

            Screen->hwndList = GetDlgItem(hwndDlg, IDC_HOLDUP_LIST);
            FillList(Screen);

            Screen->dwStart = GetTickCount();
            ShowTimeLeft(hwndDlg, Screen);

            /* The button that ends nothing has the focus: a key that was meant for a program does no harm */
            SetFocus(GetDlgItem(hwndDlg, IDCANCEL));
            return FALSE;
        }

        case WM_COMMAND:
            /* A click or a key of the user gets here while nobody else is sending something */
            if (Screen && Screen->Answer == HOLDUP_NONE && InSendMessageEx(NULL) == ISMEX_NOSEND)
            {
                if (LOWORD(wParam) == IDCANCEL)
                    Screen->Answer = HOLDUP_CANCEL;
                else if (LOWORD(wParam) == IDC_HOLDUP_END && HIWORD(wParam) == BN_CLICKED)
                    Screen->Answer = HOLDUP_END;
            }
            return TRUE;

        case WM_DESTROY:
            if (Screen && Screen->hTitleFont)
                DeleteObject(Screen->hTitleFont);
            return TRUE;
    }
    return FALSE;
}

/*
 * Lists the programs and waits for the answer of the user. The Winlogon desktop is the input desktop
 * by then. Only the messages of the screen are dispatched here: all others stay in the queue, and
 * IsInterrupted tells after each wait whether one of them ends the screen.
 */
INT
AskAboutHoldUp(
    _In_ PWLSESSION Session,
    _In_ DWORD wlxAction,
    _In_ PHOLDUP_INTERRUPTED IsInterrupted,
    _Inout_ PVOID Context)
{
    PHOLDUP_SCREEN Screen;
    HANDLE hThread;
    HWND hwndDlg;
    INT Answer;
    MSG Msg, Letter;

    Screen = LocalAlloc(LPTR, sizeof(*Screen));
    if (!Screen)
        return HOLDUP_CANCEL;
    Screen->wlxAction = wlxAction;
    Screen->hDesktop = Session->ApplicationDesktop;
    Screen->Answer = HOLDUP_NONE;
    GetRefusedProcesses(Screen);

    hThread = CreateThread(NULL, 0, FindWindowsThread, Screen, 0, NULL);
    if (hThread)
    {
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
    }

    hwndDlg = CreateDialogParamW(hAppInstance,
                                 MAKEINTRESOURCEW(IDD_HOLDUP),
                                 NULL,
                                 HoldUpDlgProc,
                                 (LPARAM)Screen);
    if (!hwndDlg)
    {
        ERR("Unable to show the programs, error %lu\n", GetLastError());
        LocalFree(Screen);
        return HOLDUP_CANCEL;
    }
    ShowWindow(hwndDlg, SW_SHOWNORMAL);
    SetForegroundWindow(hwndDlg);

    for (;;)
    {
        if (IsInterrupted(Session, Context))
        {
            Answer = HOLDUP_INTERRUPTED;
            break;
        }
        /*
         * A key is not for a window yet when it is in the queue, so that the first call does not find it.
         * Posted messages are left out: any program could post a click or a key.
         */
        while (Screen->Answer == HOLDUP_NONE &&
               (PeekMessageW(&Msg, hwndDlg, 0, 0, PM_REMOVE | HOLDUP_QUEUES) ||
                PeekMessageW(&Msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE | PM_QS_INPUT)))
        {
            /* The letter of a button with Alt: TranslateMessage would post it, and posted messages do not count */
            if (Msg.message == WM_SYSKEYDOWN)
            {
                Letter = Msg;
                Letter.message = WM_SYSCHAR;
                Letter.wParam = LOWORD(MapVirtualKeyW((UINT)Msg.wParam, MAPVK_VK_TO_CHAR));
                if (Letter.wParam && IsDialogMessageW(hwndDlg, &Letter))
                    continue;
            }
            if (!IsDialogMessageW(hwndDlg, &Msg))
                DispatchMessageW(&Msg);
        }
        if (Screen->Answer != HOLDUP_NONE)
        {
            Answer = Screen->Answer;
            break;
        }
        /* Not with a timer, its messages are posted ones */
        MsgWaitForMultipleObjects(0, NULL, FALSE, 500, QS_ALLINPUT);
        ShowTimeLeft(hwndDlg, Screen);
    }

    DestroyWindow(hwndDlg);
    LocalFree(Screen);
    return Answer;
}

/* EOF */

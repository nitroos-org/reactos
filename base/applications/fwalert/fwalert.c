/*
 * PROJECT:     NitroOS Firewall block prompt
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "NitroOS Firewall has blocked some features of this app": the dialog mpssvc starts in the
 *              interactive user's session (base/services/mpssvc/prompt.c).
 *
 *   fwalert.exe /prompt PRESELECT "C:\path\to\app.exe" "Description"
 *
 * PRESELECT is the profile bitmask (1 domain, 2 private, 4 public) of the checkboxes that start checked.
 * Description is the program's name as mpssvc read it for the rules (empty: the file name stands in).
 * The result is the process exit code: FWALERT_BLOCK = Cancel (or the dialog was closed), FWALERT_ALLOW | mask of
 * the checked profiles = Allow access, FWALERT_ENDED = the session ended while the question was open. Any other exit
 * code (1 when the question cannot be shown, 0 when its message loop ends without an answer) is no answer, and
 * mpssvc writes no rule for it. The dialog changes nothing itself: it runs as the user and has
 * no right to the rule store. mpssvc, which started it and holds the program path it was started for,
 * validates the answer and writes the rule.
 */
#include <windows.h>
#include <wincrypt.h>
#include <softpub.h>
#include <wintrust.h>
#include <shellapi.h>
#include <psapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"

/* the same values as in mpssvc: the marker is no status, error code or STILL_ACTIVE a process can end with otherwise */
#define FWALERT_MARKER 0x2F7A0000
#define FWALERT_ALLOW  (FWALERT_MARKER | 0x100)
#define FWALERT_BLOCK  (FWALERT_MARKER | 0x200)
#define FWALERT_ENDED  (FWALERT_MARKER | 0x300)

static WCHAR g_Path[MAX_PATH];
static WCHAR g_Name[MAX_PATH];
static WCHAR g_Publisher[256];
static ULONG g_Pre = 0x2;
static BOOL g_Guarded = TRUE; /* until the guard timer has come */
static BOOL g_Switched;       /* made active without a click on it, a moment ago */
static INT g_Result;

/* The dialog appears by itself, over whatever the user is working in: for this long a click on it is not taken,
 * as it may have been meant for the window that was there a moment before. A timer ends the time: its message comes
 * after the input that is waiting, so a click made early is refused also when a busy machine handles it late */
#define CLICK_GUARD_MS 1000
#define GUARD_TIMER    1
/* A click that makes the question active only does that: the button under it is not pressed. After the question became
 * active, by such a click or otherwise (the window in front of it went, or the user switched to it), no click or key
 * of the user is taken for the same time, so that the second click of a double click, or a key already on its way,
 * answers nothing */
#define SWITCH_TIMER   2

/* Several programs can be asked about at once. Each question looks for a place where its buttons lie over no button
 * of another one. The property marks a question that has its place; the class tells a question from other windows */
#define PLACE_PROPERTY L"NitroFirewallQuestionPlace"
#define QUESTION_CLASS L"NitroFirewallQuestion"
#define DIAGONALS      8
#define TAKEN_MAX      64

static VOID DisplayName(VOID)
{
    DWORD size, handle = 0;
    PVOID data;
    PWSTR base, dot;
    int argc = 0;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL given = argv && argc > 4;

    /* mpssvc passes the description it read when it asked, which the answer's rules carry (empty: the program has
     * none, and the file name stands in). The file, which may have been replaced since, is not read again for it */
    if (given)
        lstrcpynW(g_Name, argv[4], ARRAYSIZE(g_Name));
    if (argv)
        LocalFree(argv);
    size = given ? 0 : GetFileVersionInfoSizeW(g_Path, &handle);
    if (size && (data = HeapAlloc(GetProcessHeap(), 0, size)) != NULL)
    {
        if (GetFileVersionInfoW(g_Path, 0, size, data))
        {
            struct { WORD Lang, CodePage; } *tr = NULL;
            UINT len = 0;
            if (VerQueryValueW(data, L"\\VarFileInfo\\Translation", (PVOID *)&tr, &len) && tr && len >= 4)
            {
                WCHAR key[64]; PWSTR desc = NULL;
                wsprintfW(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->Lang, tr->CodePage);
                /* a description of only blanks (some compilers write one) is no name: the file name stands in. The
                   text is read only within the length the call returns: it need not end with a terminator there */
                if (VerQueryValueW(data, key, (PVOID *)&desc, &len) && desc)
                {
                    UINT n = 0;
                    while (len && (*desc == L' ' || *desc == L'\t')) { desc++; len--; }
                    while (n < len && n < ARRAYSIZE(g_Name) - 1 && desc[n]) { g_Name[n] = desc[n]; n++; }
                    g_Name[n] = 0;
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, data);
    }
    if (g_Name[0]) return;
    base = wcsrchr(g_Path, L'\\');
    lstrcpynW(g_Name, base ? base + 1 : g_Path, ARRAYSIZE(g_Name));
    dot = wcsrchr(g_Name, L'.');
    if (dot && dot != g_Name) *dot = 0;
}

/* The publisher is the subject of the certificate that signed the program, when its signature verifies (embedded or
 * catalog, no user interface, no revocation or network lookups); unsigned or untrusted: g_Publisher stays empty.
 * The file is opened here, once, and given to the check: it shares read, write and delete, so a setup or an update
 * that renames, replaces or deletes the program meanwhile does not fail on this read (a file that changes under the
 * check fails it, and the publisher is then not shown). The handle is closed before the dialog shows; the dialog
 * keeps nothing of the file open. */
static VOID SignerName(VOID)
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO fi;
    WINTRUST_DATA wd;
    HANDLE file;
    LONG st;

    file = CreateFileW(g_Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    memset(&fi, 0, sizeof(fi)); fi.cbStruct = sizeof(fi); fi.pcwszFilePath = g_Path; fi.hFile = file;
    memset(&wd, 0, sizeof(wd)); wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE; wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE; wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    st = WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &wd);
    if (st == ERROR_SUCCESS && wd.hWVTStateData)
    {
        CRYPT_PROVIDER_DATA *prov = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR *sgnr = prov ? WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0) : NULL;
        CRYPT_PROVIDER_CERT *cert = sgnr ? WTHelperGetProvCertFromChain(sgnr, 0) : NULL;
        if (cert && cert->pCert)
            CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, g_Publisher, ARRAYSIZE(g_Publisher));
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &wd);
    CloseHandle(file);
}

static VOID SetFormatted(HWND hDlg, UINT ctl, UINT fmtId)
{
    WCHAR fmt[256], out[512]; PWSTR args[1];
    LoadStringW(NULL, fmtId, fmt, ARRAYSIZE(fmt));
    args[0] = g_Name;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, fmt, 0, 0, out, ARRAYSIZE(out), (va_list *)args))
        lstrcpynW(out, fmt, ARRAYSIZE(out));
    SetDlgItemTextW(hDlg, ctl, out);
}

static ULONG Checked(HWND hDlg)
{
    return (IsDlgButtonChecked(hDlg, IDC_DOMAIN) ? 1 : 0) | (IsDlgButtonChecked(hDlg, IDC_PRIVATE) ? 2 : 0) |
           (IsDlgButtonChecked(hDlg, IDC_PUBLIC) ? 4 : 0);
}

/* The buttons of the other questions that have their place */
static RECT g_Taken[TAKEN_MAX];
static ULONG g_NTaken;
static WCHAR g_Image[MAX_PATH]; /* of this program */

/* A question: a window of this dialog's class, in a process that runs this program. Another program cannot take a
 * place by looking like one */
static BOOL IsQuestion(HWND hwnd)
{
    WCHAR name[64], image[MAX_PATH];
    DWORD pid = 0;
    HANDLE process;
    BOOL same = FALSE;

    if (!GetPropW(hwnd, PLACE_PROPERTY) || !GetClassNameW(hwnd, name, ARRAYSIZE(name)) ||
        wcscmp(name, QUESTION_CLASS) || !GetWindowThreadProcessId(hwnd, &pid))
        return FALSE;
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return FALSE;
    if (g_Image[0] && GetProcessImageFileNameW(process, image, ARRAYSIZE(image)))
        same = !_wcsicmp(image, g_Image);
    CloseHandle(process);
    return same;
}

static BOOL CALLBACK FindTaken(HWND hwnd, LPARAM lParam)
{
    static const INT buttons[] = { IDC_ALLOW, IDCANCEL };
    ULONG i;

    if (hwnd == (HWND)lParam || !IsQuestion(hwnd))
        return TRUE;
    for (i = 0; i < ARRAYSIZE(buttons) && g_NTaken < TAKEN_MAX; i++)
    {
        if (GetWindowRect(GetDlgItem(hwnd, buttons[i]), &g_Taken[g_NTaken]))
        {
            /* a line between one row of buttons and the next */
            InflateRect(&g_Taken[g_NTaken], 0, 1);
            g_NTaken++;
        }
    }
    return TRUE;
}

/* Whether the two buttons of a dialog at x,y (mine: where they are within it) lie over none of the other questions' */
static BOOL IsFree(const RECT *mine, INT x, INT y)
{
    RECT moved, common;
    ULONG i, k;

    for (i = 0; i < 2; i++)
    {
        moved = mine[i];
        OffsetRect(&moved, x, y);
        for (k = 0; k < g_NTaken; k++)
        {
            if (IntersectRect(&common, &moved, &g_Taken[k]))
                return FALSE;
        }
    }
    return TRUE;
}

/* The first question is in the middle of the screen (DS_CENTER). The next ones go up and left, down and right, and so
 * on, each by more than the height of the buttons. A screen too low for eight such places has them go to its sides
 * instead, at the first height that is free: places near the middle would leave no room for the rest. A question
 * that finds no free place stays in the middle */
static VOID PlaceQuestion(HWND hDlg)
{
    static const INT steps[DIAGONALS] = { 0, -1, 1, -2, 2, -3, 3, -4 };
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\NitroFirewallQuestionPlace");
    RECT dialog, mine[2], work;
    DWORD wait = WAIT_FAILED;
    INT i, x, y, step, maxX, maxY, rows, diagonals;

    if (mutex)
        wait = WaitForSingleObject(mutex, 2000);
    if (!GetProcessImageFileNameW(GetCurrentProcess(), g_Image, ARRAYSIZE(g_Image)))
        g_Image[0] = 0;
    g_NTaken = 0;
    EnumWindows(FindTaken, (LPARAM)hDlg);

    if (GetWindowRect(hDlg, &dialog) && GetWindowRect(GetDlgItem(hDlg, IDC_ALLOW), &mine[0]) &&
        GetWindowRect(GetDlgItem(hDlg, IDCANCEL), &mine[1]) && SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
    {
        OffsetRect(&mine[0], -dialog.left, -dialog.top);
        OffsetRect(&mine[1], -dialog.left, -dialog.top);
        step = mine[0].bottom - mine[0].top + 4;
        maxX = max(work.left, work.right - (dialog.right - dialog.left));
        maxY = max(work.top, work.bottom - (dialog.bottom - dialog.top));
        rows = maxY - work.top + 1; /* every height */
        diagonals = maxY - work.top >= (DIAGONALS - 1) * step ? DIAGONALS : 1;
        for (i = 0; i < diagonals + 2 * rows; i++)
        {
            if (i < diagonals)
            {
                x = max(work.left, min(dialog.left + steps[i] * step, maxX));
                y = max(work.top, min(dialog.top + steps[i] * step, maxY));
            }
            else
            {
                /* the left side, then the right one */
                x = (i - diagonals) / rows ? maxX : work.left;
                y = work.top + (i - diagonals) % rows;
            }
            if (IsFree(mine, x, y))
            {
                SetWindowPos(hDlg, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                break;
            }
        }
    }
    SetPropW(hDlg, PLACE_PROPERTY, (HANDLE)1);

    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
        ReleaseMutex(mutex);
    if (mutex)
        CloseHandle(mutex);
}

static INT_PTR CALLBACK AlertProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            WCHAR unk[32];
            HFONT hf = (HFONT)SendDlgItemMessageW(hDlg, IDC_HEAD, WM_GETFONT, 0, 0);
            LOGFONTW lf;
            if (hf && GetObjectW(hf, sizeof(lf), &lf))
            {
                lf.lfWeight = FW_BOLD;
                hf = CreateFontIndirectW(&lf);
                if (hf) SendDlgItemMessageW(hDlg, IDC_HEAD, WM_SETFONT, (WPARAM)hf, FALSE);
            }
            SendDlgItemMessageW(hDlg, IDC_ALERTICON, STM_SETICON, (WPARAM)LoadIconW(NULL, (PCWSTR)IDI_WARNING), 0);
            DisplayName();
            SignerName();
            SetFormatted(hDlg, IDC_BODY, IDS_BODY);
            SetFormatted(hDlg, IDC_ALLOW_TEXT, IDS_ALLOW_TEXT);
            LoadStringW(NULL, IDS_UNKNOWN, unk, ARRAYSIZE(unk));
            SetDlgItemTextW(hDlg, IDC_VAL_NAME, g_Name);
            SetDlgItemTextW(hDlg, IDC_VAL_PUB, g_Publisher[0] ? g_Publisher : unk);
            SetDlgItemTextW(hDlg, IDC_VAL_PATH, g_Path);
            CheckDlgButton(hDlg, IDC_DOMAIN, (g_Pre & 1) ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_PRIVATE, (g_Pre & 2) ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_PUBLIC, (g_Pre & 4) ? BST_CHECKED : BST_UNCHECKED);
            EnableWindow(GetDlgItem(hDlg, IDC_ALLOW), Checked(hDlg) != 0);
            /* no focus: setting it would activate the dialog */
            return FALSE;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE)
            {
                /* without the timer the buttons stay dead until a later activation gets one */
                g_Switched = TRUE;
                SetTimer(hDlg, SWITCH_TIMER, CLICK_GUARD_MS, NULL);
            }
            if (LOWORD(wParam) != WA_INACTIVE && !IsChild(hDlg, GetFocus()))
            {
                /* The read-only name field: no button is the default, so Enter answers nothing by itself */
                SetFocus(GetDlgItem(hDlg, IDC_VAL_NAME));
                SendDlgItemMessageW(hDlg, IDC_VAL_NAME, EM_SETSEL, 0, -1);
                return TRUE;
            }
            break;
        case WM_MOUSEACTIVATE:
            if (g_Guarded)
            {
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, MA_NOACTIVATEANDEAT);
                return TRUE;
            }
            /* also sent for a click on a control of the active question: that one is taken */
            if (GetForegroundWindow() != hDlg)
            {
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, MA_ACTIVATEANDEAT);
                return TRUE;
            }
            break;
        case WM_TIMER:
            if (wParam == GUARD_TIMER)
            {
                KillTimer(hDlg, GUARD_TIMER);
                g_Guarded = FALSE;
                return TRUE;
            }
            if (wParam == SWITCH_TIMER)
            {
                KillTimer(hDlg, SWITCH_TIMER);
                g_Switched = FALSE;
                return TRUE;
            }
            break;
        case WM_DESTROY:
            RemovePropW(hDlg, PLACE_PROPERTY);
            PostQuitMessage(0);
            break;
        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_DOMAIN:
                case IDC_PRIVATE:
                case IDC_PUBLIC:
                    EnableWindow(GetDlgItem(hDlg, IDC_ALLOW), Checked(hDlg) != 0);
                    return TRUE;
                case IDC_ALLOW:
                    g_Result = FWALERT_ALLOW | Checked(hDlg);
                    DestroyWindow(hDlg);
                    return TRUE;
                case IDCANCEL:
                    g_Result = FWALERT_BLOCK;
                    DestroyWindow(hDlg);
                    return TRUE;
            }
            break;
        case WM_ENDSESSION:
            /* The session ends with the question open: the answer is FWALERT_ENDED (the block rules stay, as on
               Windows). The process ends here, before the system ends it without an exit code of ours */
            if (wParam)
                ExitProcess(FWALERT_ENDED);
            break;
    }
    return FALSE;
}

/* A key, or a mouse button, on the question or on one of its controls */
static BOOL IsPress(HWND hDlg, const MSG *msg)
{
    if (msg->hwnd != hDlg && !IsChild(hDlg, msg->hwnd))
        return FALSE;
    return (msg->message >= WM_KEYFIRST && msg->message <= WM_KEYLAST) ||
           (msg->message > WM_MOUSEMOVE && msg->message <= WM_MBUTTONDBLCLK) ||
           (msg->message >= WM_NCLBUTTONDOWN && msg->message <= WM_NCMBUTTONDBLCLK);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR cmd, int show)
{
    int argc = 0;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    /* as Windows' own question: the button flashes eight times and stays marked */
    FLASHWINFO flash = { sizeof(flash), NULL, FLASHW_TRAY, 7, 0 };
    WNDCLASSEXW cls = { sizeof(cls) };
    HWND hDlg;
    MSG msg;

    /* A question that could not be shown is not answered: neither "Cancel" nor an allow */
    if (!argv || argc < 4 || _wcsicmp(argv[1], L"/prompt"))
        return 1;
    g_Pre = (ULONG)wcstoul(argv[2], NULL, 10) & 7;
    lstrcpynW(g_Path, argv[3], ARRAYSIZE(g_Path));
    cls.lpfnWndProc = DefDlgProcW;
    cls.cbWndExtra = DLGWINDOWEXTRA;
    cls.hInstance = hInst;
    cls.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    cls.lpszClassName = QUESTION_CLASS;
    if (!RegisterClassExW(&cls))
        return 1;
    hDlg = CreateDialogParamW(hInst, MAKEINTRESOURCEW(IDD_ALERT), NULL, AlertProc, 0);
    if (!hDlg)
        return 1;

    /* The program that caused the question chose when to ask it: the dialog does not take the keyboard from whoever
     * is typing. Its task bar button flashes and stays marked. */
    PlaceQuestion(hDlg);
    ShowWindow(hDlg, SW_SHOWNOACTIVATE);
    /* The guard's time runs from when the question can be seen. Without the timer it would never end: such a
     * question is taken away again (no answer, as above) */
    if (!SetTimer(hDlg, GUARD_TIMER, CLICK_GUARD_MS, NULL))
    {
        DestroyWindow(hDlg);
        return 1;
    }
    flash.hwnd = hDlg;
    FlashWindowEx(&flash);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        /* dropped here, not at WM_COMMAND: only what the user did, not what another program sends */
        if (g_Switched && IsPress(hDlg, &msg))
            continue;
        if (!IsDialogMessageW(hDlg, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return g_Result;
}

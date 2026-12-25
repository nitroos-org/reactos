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
 * code (0 when the dialog cannot be shown) is no answer, and
 * mpssvc writes no rule for it. The dialog changes nothing itself: it runs as the user and has
 * no right to the rule store. mpssvc, which started it and holds the program path it was started for,
 * validates the answer and writes the rule.
 */
#include <windows.h>
#include <wincrypt.h>
#include <softpub.h>
#include <wintrust.h>
#include <shellapi.h>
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
                /* a description of only blanks (some compilers write one) is no name: the file name stands in */
                if (VerQueryValueW(data, key, (PVOID *)&desc, &len) && desc)
                {
                    while (*desc == L' ' || *desc == L'\t') desc++;
                    if (*desc)
                        lstrcpynW(g_Name, desc, ARRAYSIZE(g_Name));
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
            SetForegroundWindow(hDlg);
            return TRUE;
        }
        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_DOMAIN:
                case IDC_PRIVATE:
                case IDC_PUBLIC:
                    EnableWindow(GetDlgItem(hDlg, IDC_ALLOW), Checked(hDlg) != 0);
                    return TRUE;
                case IDC_ALLOW:
                    EndDialog(hDlg, FWALERT_ALLOW | Checked(hDlg));
                    return TRUE;
                case IDCANCEL:
                    EndDialog(hDlg, FWALERT_BLOCK);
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

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR cmd, int show)
{
    int argc = 0;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    INT_PTR r;

    if (!argv || argc < 4 || _wcsicmp(argv[1], L"/prompt"))
        return 0;
    g_Pre = (ULONG)wcstoul(argv[2], NULL, 10) & 7;
    lstrcpynW(g_Path, argv[3], ARRAYSIZE(g_Path));
    r = DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_ALERT), NULL, AlertProc, 0);
    return r > 0 ? (int)r : 0;
}

/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Display Control Panel
 * FILE:            dll/cpl/desk/general.c
 * PURPOSE:         Advanced General settings
 */

#include "desk.h"

static const TCHAR FontsKey[] = _T("SYSTEM\\CurrentControlSet\\Hardware Profiles\\Current\\Software\\Fonts");

/* The DPI that is stored; it is in use from the next start of the system */
static DWORD
GetStoredDpi(VOID)
{
    HKEY hKey;
    DWORD dwValue = 0, dwSize = sizeof(dwValue), dwType = REG_NONE;

    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, FontsKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueEx(hKey, _T("LogPixels"), NULL, &dwType, (LPBYTE)&dwValue, &dwSize) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
        {
            dwValue = 0;
        }
        RegCloseKey(hKey);
    }
    return dwValue ? dwValue : USER_DEFAULT_SCREEN_DPI;
}

/* Returns FALSE when the DPI could not be stored */
static BOOL
ApplyFontSize(HWND hwndDlg)
{
    HWND hFontSize = GetDlgItem(hwndDlg, IDC_FONTSIZE_COMBO);
    TCHAR Title[128], Message[256], Desc[LINE_LEN];
    DWORD dwDisposition, dwValue;
    LRESULT Sel;
    LONG Error;
    HKEY hKey;

    Sel = SendMessage(hFontSize, CB_GETCURSEL, 0, 0);
    if (Sel == CB_ERR)
        return TRUE;

    dwValue = (DWORD)SendMessage(hFontSize, CB_GETITEMDATA, (WPARAM)Sel, 0);
    if (dwValue == GetStoredDpi())
        return TRUE;

    LoadString(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));

    Error = RegCreateKeyEx(HKEY_LOCAL_MACHINE, FontsKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, &dwDisposition);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueEx(hKey, _T("LogPixels"), 0, REG_DWORD, (const BYTE*)&dwValue, sizeof(dwValue));
        RegCloseKey(hKey);
    }
    if (Error != ERROR_SUCCESS)
    {
        LoadString(hApplet, IDS_APPLY_FAILED, Message, _countof(Message));
        MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONSTOP);
        return FALSE;
    }

    if (SendMessage(hFontSize, CB_GETLBTEXTLEN, (WPARAM)Sel, 0) < LINE_LEN &&
        SendMessage(hFontSize, CB_GETLBTEXT, (WPARAM)Sel, (LPARAM)Desc) != CB_ERR)
    {
        SetDlgItemText(hwndDlg, IDC_FONTSIZE_CUSTOM, Desc);
    }

    LoadString(hApplet, IDS_APPLY_NEEDS_RESTART, Message, _countof(Message));
    MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONINFORMATION);
    return TRUE;
}

/* Whether the sheets that lead to this setting fit the screen at a DPI; the one in front of hwndSheet is its owner */
static BOOL
DoSheetsFitScreen(HWND hwndSheet, int Dpi)
{
    int CurrentDpi, cx = 0, cy = 0, cyTaskbar;
    HWND hwnd;
    RECT rc;
    HDC hdc;

    hdc = GetDC(NULL);
    CurrentDpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);

    for (hwnd = hwndSheet; hwnd != NULL; hwnd = GetWindow(hwnd, GW_OWNER))
    {
        if (IsWindowVisible(hwnd) || hwnd == hwndSheet)
        {
            GetWindowRect(hwnd, &rc);
            cx = max(cx, rc.right - rc.left);
            cy = max(cy, rc.bottom - rc.top);
        }
    }

    /* The taskbar grows as well */
    SystemParametersInfo(SPI_GETWORKAREA, 0, &rc, 0);
    cyTaskbar = GetSystemMetrics(SM_CYSCREEN) - (rc.bottom - rc.top);

    return MulDiv(cx, Dpi, CurrentDpi) <= GetSystemMetrics(SM_CXSCREEN) &&
           MulDiv(cy + cyTaskbar, Dpi, CurrentDpi) <= GetSystemMetrics(SM_CYSCREEN);
}

static VOID
InitFontSizeList(HWND hWnd)
{
    HINF hInf;
    HWND hFontSize;
    INFCONTEXT Context;
    int i, ci = 0;
    DWORD dwValue;

    hFontSize = GetDlgItem(hWnd, IDC_FONTSIZE_COMBO);

    hInf = SetupOpenInfFile(_T("font.inf"), NULL,
                            INF_STYLE_WIN4, NULL);

    if (hInf != INVALID_HANDLE_VALUE)
    {
        if (SetupFindFirstLine(hInf, _T("Font Sizes"), NULL, &Context))
        {
            dwValue = GetStoredDpi();

            for (;;)
            {
                TCHAR Buffer[LINE_LEN];
                TCHAR Desc[LINE_LEN];

                /* A larger size than the stored one is offered only if the setting can be reached with it */
                if (SetupGetStringField(&Context, 0, Buffer, sizeof(Buffer) / sizeof(TCHAR), NULL) &&
                    SetupGetIntField(&Context, 1, &ci) &&
                    (ci <= USER_DEFAULT_SCREEN_DPI || (DWORD)ci == dwValue || DoSheetsFitScreen(GetParent(hWnd), ci)))
                {
                    _stprintf(Desc, _T("%s (%d DPI)"), Buffer, ci);
                    i = SendMessage(hFontSize, CB_ADDSTRING, 0, (LPARAM)Desc);
                    if (i != CB_ERR)
                        SendMessage(hFontSize, CB_SETITEMDATA, (WPARAM)i, (LPARAM)ci);

                    if ((int)dwValue == ci)
                    {
                        SendMessage(hFontSize, CB_SETCURSEL, (WPARAM)i, 0);
                        SetWindowText(GetDlgItem(hWnd, IDC_FONTSIZE_CUSTOM), Desc);
                    }
                }

                if (!SetupFindNextLine(&Context, &Context))
                {
                    break;
                }
            }
        }
    }

    SetupCloseInfFile(hInf);
}

static VOID
InitRadioButtons(HWND hWnd)
{
    HKEY hKey;

    if (RegOpenKeyEx(HKEY_CURRENT_USER,
                     _T("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Controls Folder\\Display"),
                     0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        TCHAR szBuf[64];
        DWORD dwSize = 64;

        if (RegQueryValueEx(hKey, _T("DynaSettingsChange"), 0, NULL,
                            (LPBYTE)szBuf, &dwSize) == ERROR_SUCCESS)
        {
            switch (_ttoi(szBuf))
            {
                case 0:
                    SendDlgItemMessage(hWnd, IDC_RESTART_RB, BM_SETCHECK, 1, 1);
                    break;
                case 1:
                    SendDlgItemMessage(hWnd, IDC_WITHOUTREBOOT_RB, BM_SETCHECK, 1, 1);
                    break;
                case 3:
                    SendDlgItemMessage(hWnd, IDC_ASKME_RB, BM_SETCHECK, 1, 1);
                    break;
            }
        }
        else
            SendDlgItemMessage(hWnd, IDC_WITHOUTREBOOT_RB, BM_SETCHECK, 1, 1);

        RegCloseKey(hKey);
    }
    else
        SendDlgItemMessage(hWnd, IDC_WITHOUTREBOOT_RB, BM_SETCHECK, 1, 1);
}

INT_PTR CALLBACK
AdvGeneralPageProc(HWND hwndDlg,
                   UINT uMsg,
                   WPARAM wParam,
                   LPARAM lParam)
{
    PDISPLAY_DEVICE_ENTRY DispDevice = NULL;
    INT_PTR Ret = 0;

    if (uMsg != WM_INITDIALOG)
        DispDevice = (PDISPLAY_DEVICE_ENTRY)GetWindowLongPtr(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            DispDevice = (PDISPLAY_DEVICE_ENTRY)(((LPPROPSHEETPAGE)lParam)->lParam);
            SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)DispDevice);

            InitFontSizeList(hwndDlg);
            InitRadioButtons(hwndDlg);

            Ret = TRUE;
            break;
        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_FONTSIZE_COMBO:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                    {
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    }
                    break;
                case IDC_RESTART_RB:
                case IDC_WITHOUTREBOOT_RB:
                case IDC_ASKME_RB:
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                break;
            }
            break;
        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == (UINT)PSN_APPLY)
            {
                SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT,
                                 ApplyFontSize(hwndDlg) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                Ret = TRUE;
            }
            break;
    }

    return Ret;
}

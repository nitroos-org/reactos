/*
 * PROJECT:     NitroOS temporary profile notice
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells the user that the logon used a temporary profile. Started by the
 *              Run key that the profile code writes into the temporary profile's hive;
 *              a separate process, so the logon never waits for it.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>

#include "resource.h"

static INT_PTR CALLBACK
NoticeDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            SetWindowPos(hDlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            SetForegroundWindow(hDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SIGNOUT:
                    EndDialog(hDlg, IDC_SIGNOUT);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nShowCmd)
{
    if (DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_NOTICE), NULL, NoticeDlgProc, 0) == IDC_SIGNOUT)
        ExitWindowsEx(EWX_LOGOFF, 0);

    return 0;
}

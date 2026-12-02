/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An exception raised inside a dialog procedure reaches the code that sent the message
 */

#include "precomp.h"

#define MSG_FAULT   (WM_USER + 0x70)
#define MSG_RAISE   (WM_USER + 0x71)
#define MSG_ALIVE   (WM_USER + 0x75)

static
INT_PTR
CALLBACK
DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            return TRUE;
        case MSG_FAULT:
            *(volatile int *)0 = 1;
            return TRUE;
        case MSG_RAISE:
            RaiseException(0xE0000001, 0, 0, NULL);
            return TRUE;
        case MSG_ALIVE:
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, 1234);
            return TRUE;
    }
    return FALSE;
}

static
void
TestSend(HWND hDlg, UINT Msg, DWORD ExpectedCode, BOOL Ansi)
{
    DWORD Code = 0;
    BOOL Returned = FALSE;
    LRESULT Result = 0x55555555;

    _SEH2_TRY
    {
        if (Ansi)
            Result = SendMessageA(hDlg, Msg, 0, 0);
        else
            Result = SendMessageW(hDlg, Msg, 0, 0);
        Returned = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Measured on Windows Server 2022 (x64 and x86): the exception is not swallowed, SendMessage does not return */
    ok(!Returned, "msg 0x%x (%s): SendMessage returned %Id\n", Msg, Ansi ? "A" : "W", Result);
    ok(Code == ExpectedCode, "msg 0x%x (%s): exception code %08lx, expected %08lx\n", Msg, Ansi ? "A" : "W", Code, ExpectedCode);

    /* the dialog is still usable afterwards */
    ok(SendMessageW(hDlg, MSG_ALIVE, 0, 0) == 1234, "msg 0x%x: the dialog does not answer\n", Msg);
}

START_TEST(DialogProcException)
{
    static WORD Template[64];
    DLGTEMPLATE *Dlg = (DLGTEMPLATE *)Template;
    HWND hDlg;

    Dlg->style = WS_POPUP | DS_MODALFRAME;
    Dlg->cx = 100;
    Dlg->cy = 50;
    hDlg = CreateDialogIndirectParamW(GetModuleHandleW(NULL), Dlg, NULL, DlgProc, 0);
    ok(hDlg != NULL, "CreateDialogIndirectParamW failed, error %lu\n", GetLastError());
    if (!hDlg)
        return;

    TestSend(hDlg, MSG_FAULT, 0xC0000005, FALSE);
    TestSend(hDlg, MSG_RAISE, 0xE0000001, FALSE);
    TestSend(hDlg, MSG_FAULT, 0xC0000005, TRUE);
    TestSend(hDlg, MSG_RAISE, 0xE0000001, TRUE);

    DestroyWindow(hDlg);
}

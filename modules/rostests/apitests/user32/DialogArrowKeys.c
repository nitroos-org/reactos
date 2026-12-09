/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the arrow keys of the dialog manager between radio buttons and a push button
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Measured on Windows 10 22H2 (19045): a modeless dialog from an in-memory template with
 * radio 101 (auto, group, tabstop), radio 102 (auto) and OK (default push button, id 1), the
 * keys sent with SendInput and the messages pumped through IsDialogMessage:
 * - the first focus is radio 101, nothing is checked;
 * - OK + Right or Down: focus radio 101, 101 checked; OK + Left or Up: focus radio 102, 102 checked;
 * - 101 + Right: focus 102, 102 checked; 102 + Right: focus OK, the check state stays;
 *   OK + Left: 102; 102 + Down: OK; OK + Up: 102. */

#define IDC_RADIO1  101
#define IDC_RADIO2  102

static INT_PTR CALLBACK
ArrowDlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    return (uMsg == WM_INITDIALOG);
}

static WORD *
AddItem(WORD *p, DWORD style, short x, short y, short cx, short cy, WORD id, PCWSTR text)
{
    DLGITEMTEMPLATE *item;

    p = (WORD *)(((ULONG_PTR)p + 3) & ~(ULONG_PTR)3);
    item = (DLGITEMTEMPLATE *)p;
    item->style = style;
    item->dwExtendedStyle = 0;
    item->x = x;
    item->y = y;
    item->cx = cx;
    item->cy = cy;
    item->id = id;
    p = (WORD *)(item + 1);
    *p++ = 0xFFFF;
    *p++ = 0x0080; /* button */
    while (*text)
        *p++ = *text++;
    *p++ = 0;
    *p++ = 0; /* no creation data */
    return p;
}

static HWND
CreateArrowDialog(void)
{
    static DWORD buffer[256];
    DLGTEMPLATE *tmpl = (DLGTEMPLATE *)buffer;
    WORD *p;

    ZeroMemory(buffer, sizeof(buffer));
    tmpl->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_SETFONT;
    tmpl->cdit = 3;
    tmpl->cx = 160;
    tmpl->cy = 80;
    p = (WORD *)(tmpl + 1);
    *p++ = 0; /* menu */
    *p++ = 0; /* class */
    *p++ = 0; /* title */
    *p++ = 8; /* font size */
    memcpy(p, L"MS Shell Dlg", sizeof(L"MS Shell Dlg"));
    p += ARRAYSIZE(L"MS Shell Dlg");
    p = AddItem(p, WS_CHILD | WS_VISIBLE | WS_GROUP | WS_TABSTOP | BS_AUTORADIOBUTTON, 10, 10, 100, 12, IDC_RADIO1, L"First");
    p = AddItem(p, WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 10, 26, 100, 12, IDC_RADIO2, L"Second");
    p = AddItem(p, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 10, 50, 50, 14, IDOK, L"OK");
    return CreateDialogIndirectParamW(GetModuleHandleW(NULL), tmpl, NULL, ArrowDlgProc, 0);
}

static void
PumpDialog(HWND hDlg)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (!IsDialogMessageW(hDlg, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

/* The key goes through IsDialogMessageW as the message loop of a dialog gives it */
static void
PressKey(HWND hDlg, UINT vk)
{
    MSG msg;
    BOOL bRet;

    ZeroMemory(&msg, sizeof(msg));
    msg.hwnd = GetFocus();
    msg.message = WM_KEYDOWN;
    msg.wParam = vk;
    msg.lParam = 1 | (MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16) | (1 << 24);
    msg.time = GetTickCount();
    bRet = IsDialogMessageW(hDlg, &msg);
    ok(bRet, "IsDialogMessageW returned FALSE for key 0x%x\n", vk);
    PumpDialog(hDlg);
}

static int
FocusId(void)
{
    HWND hFocus = GetFocus();
    return hFocus ? GetDlgCtrlID(hFocus) : -1;
}

static UINT
Checked(HWND hDlg)
{
    return (IsDlgButtonChecked(hDlg, IDC_RADIO1) == BST_CHECKED ? 1 : 0) |
           (IsDlgButtonChecked(hDlg, IDC_RADIO2) == BST_CHECKED ? 2 : 0);
}

static void
ClearChecks(HWND hDlg)
{
    CheckDlgButton(hDlg, IDC_RADIO1, BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_RADIO2, BST_UNCHECKED);
}

static void
TestFromOk(HWND hDlg, UINT vk, int expectFocus, UINT expectChecked)
{
    ClearChecks(hDlg);
    SetFocus(GetDlgItem(hDlg, IDOK));
    PumpDialog(hDlg);
    ok(FocusId() == IDOK, "vk 0x%x: focus not on OK before the key: %d\n", vk, FocusId());
    PressKey(hDlg, vk);
    ok(FocusId() == expectFocus, "OK + vk 0x%x: expected focus %d, got %d\n", vk, expectFocus, FocusId());
    ok(Checked(hDlg) == expectChecked, "OK + vk 0x%x: expected checked %u, got %u\n", vk, expectChecked, Checked(hDlg));
}

static void
TestDirect(void)
{
    HWND hDlg = CreateArrowDialog();

    ok(hDlg != NULL, "CreateDialogIndirectParamW failed: %lu\n", GetLastError());
    if (!hDlg)
        return;
    PumpDialog(hDlg);

    ok(FocusId() == IDC_RADIO1, "Expected the first focus on radio 101, got %d\n", FocusId());
    ok(Checked(hDlg) == 0, "Expected nothing checked at first, got %u\n", Checked(hDlg));

    TestFromOk(hDlg, VK_RIGHT, IDC_RADIO1, 1);
    TestFromOk(hDlg, VK_DOWN, IDC_RADIO1, 1);
    TestFromOk(hDlg, VK_LEFT, IDC_RADIO2, 2);
    TestFromOk(hDlg, VK_UP, IDC_RADIO2, 2);

    /* Through the radios and on to OK */
    ClearChecks(hDlg);
    SetFocus(GetDlgItem(hDlg, IDC_RADIO1));
    PumpDialog(hDlg);
    PressKey(hDlg, VK_RIGHT);
    ok(FocusId() == IDC_RADIO2, "101 + Right: expected focus 102, got %d\n", FocusId());
    ok(Checked(hDlg) == 2, "101 + Right: expected 102 checked, got %u\n", Checked(hDlg));
    PressKey(hDlg, VK_RIGHT);
    ok(FocusId() == IDOK, "102 + Right: expected focus on OK, got %d\n", FocusId());
    ok(Checked(hDlg) == 2, "102 + Right: expected the check to stay on 102, got %u\n", Checked(hDlg));
    PressKey(hDlg, VK_LEFT);
    ok(FocusId() == IDC_RADIO2, "OK + Left: expected focus 102, got %d\n", FocusId());
    PressKey(hDlg, VK_DOWN);
    ok(FocusId() == IDOK, "102 + Down: expected focus on OK, got %d\n", FocusId());
    PressKey(hDlg, VK_UP);
    ok(FocusId() == IDC_RADIO2, "OK + Up: expected focus 102, got %d\n", FocusId());
    ok(Checked(hDlg) == 2, "Expected 102 checked at the end, got %u\n", Checked(hDlg));

    DestroyWindow(hDlg);
}

/* The same through the keyboard input of a foreground dialog */
static void
SendKey(HWND hDlg, WORD vk)
{
    INPUT in[2];

    ZeroMemory(in, sizeof(in));
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    in[1] = in[0];
    in[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    Sleep(50);
    PumpDialog(hDlg);
}

static void
TestSendInput(void)
{
    HWND hDlg = CreateArrowDialog();
    DWORD i;

    ok(hDlg != NULL, "CreateDialogIndirectParamW failed: %lu\n", GetLastError());
    if (!hDlg)
        return;
    for (i = 0; i < 20 && GetForegroundWindow() != hDlg; i++)
    {
        SetForegroundWindow(hDlg);
        Sleep(50);
        PumpDialog(hDlg);
    }
    if (GetForegroundWindow() != hDlg)
    {
        skip("The dialog is not the foreground window\n");
        DestroyWindow(hDlg);
        return;
    }

    SetFocus(GetDlgItem(hDlg, IDOK));
    PumpDialog(hDlg);
    SendKey(hDlg, VK_RIGHT);
    ok(FocusId() == IDC_RADIO1, "SendInput OK + Right: expected focus 101, got %d\n", FocusId());
    ok(Checked(hDlg) == 1, "SendInput OK + Right: expected 101 checked, got %u\n", Checked(hDlg));

    SetFocus(GetDlgItem(hDlg, IDOK));
    PumpDialog(hDlg);
    SendKey(hDlg, VK_LEFT);
    ok(FocusId() == IDC_RADIO2, "SendInput OK + Left: expected focus 102, got %d\n", FocusId());
    ok(Checked(hDlg) == 2, "SendInput OK + Left: expected 102 checked, got %u\n", Checked(hDlg));

    SendKey(hDlg, VK_RIGHT);
    ok(FocusId() == IDOK, "SendInput 102 + Right: expected focus on OK, got %d\n", FocusId());
    ok(Checked(hDlg) == 2, "SendInput 102 + Right: expected 102 to stay checked, got %u\n", Checked(hDlg));

    DestroyWindow(hDlg);
}

START_TEST(DialogArrowKeys)
{
    TestDirect();
    TestSendInput();
}

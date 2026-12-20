/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests the file name box of IFileSaveDialog when the dialog opens with a name set by the caller:
 *              the box has the focus and its text is selected, so that typing replaces the suggested name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

#define IDC_FILENAME_EDIT 0x480     /* edt1: the file name box of the common dialogs */

typedef struct
{
    BOOL Found;
    HWND hwndEdit;
    HWND hwndFocus;
    DWORD SelStart, SelEnd;
    INT TextLength;
} RESULT;

static RESULT g_Result;

static BOOL CALLBACK FindDialogProc(HWND hwnd, LPARAM lParam)
{
    WCHAR ClassName[16];

    if (GetWindowThreadProcessId(hwnd, NULL) == GetCurrentThreadId() &&
        GetClassNameW(hwnd, ClassName, _countof(ClassName)) &&
        !wcscmp(ClassName, L"#32770") && IsWindowVisible(hwnd))
    {
        *(HWND *)lParam = hwnd;
        return FALSE;
    }
    return TRUE;
}

static VOID CALLBACK InspectProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
    HWND hwndDialog = NULL;

    EnumWindows(FindDialogProc, (LPARAM)&hwndDialog);
    if (!hwndDialog)
        return;     /* not shown yet: the next tick */
    KillTimer(NULL, idEvent);

    g_Result.hwndEdit = GetDlgItem(hwndDialog, IDC_FILENAME_EDIT);
    g_Result.hwndFocus = GetFocus();
    if (g_Result.hwndEdit)
    {
        g_Result.Found = TRUE;
        g_Result.TextLength = GetWindowTextLengthW(g_Result.hwndEdit);
        SendMessageW(g_Result.hwndEdit, EM_GETSEL, (WPARAM)&g_Result.SelStart, (LPARAM)&g_Result.SelEnd);
    }
    PostMessageW(hwndDialog, WM_COMMAND, IDCANCEL, 0);
}

static VOID CALLBACK WatchdogProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
    HWND hwndDialog = NULL;

    EnumWindows(FindDialogProc, (LPARAM)&hwndDialog);
    if (hwndDialog)
        PostMessageW(hwndDialog, WM_COMMAND, IDCANCEL, 0);
}

START_TEST(ItemDialogNameSelected)
{
    static const COMDLG_FILTERSPEC Types[] = { { L"Text files", L"*.txt" }, { L"All files", L"*.*" } };
    IFileSaveDialog *pfsd = NULL;
    UINT_PTR Inspect, Watchdog;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx failed: 0x%lx\n", hr);
    hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&pfsd);
    ok(SUCCEEDED(hr), "CoCreateInstance failed: 0x%lx\n", hr);
    if (FAILED(hr))
        goto done;

    IFileSaveDialog_SetFileTypes(pfsd, _countof(Types), Types);
    IFileSaveDialog_SetFileName(pfsd, L"Book1");
    Inspect = SetTimer(NULL, 0, 700, InspectProc);
    Watchdog = SetTimer(NULL, 0, 15000, WatchdogProc);
    hr = IFileSaveDialog_Show(pfsd, NULL);
    KillTimer(NULL, Inspect);
    KillTimer(NULL, Watchdog);
    ok(hr == HRESULT_FROM_WIN32(ERROR_CANCELLED), "Show returned 0x%lx\n", hr);

    ok(g_Result.Found, "the file name box was not found in the dialog\n");
    if (g_Result.Found)
    {
        ok(g_Result.TextLength == 5, "text length %d\n", g_Result.TextLength);
        ok(g_Result.hwndFocus == g_Result.hwndEdit, "focus is %p, file name box is %p\n", g_Result.hwndFocus, g_Result.hwndEdit);
        ok(g_Result.SelStart == 0 && g_Result.SelEnd == 5, "selection %lu..%lu, expected 0..5\n", g_Result.SelStart, g_Result.SelEnd);
    }
    IFileSaveDialog_Release(pfsd);
done:
    CoUninitialize();
}

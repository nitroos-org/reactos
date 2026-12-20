/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests which shortcuts the item dialog lists when a file type is selected: a shortcut to a folder,
 *              a shortcut to a file that matches the type and a shortcut to a file that does not match
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <strsafe.h>

typedef struct
{
    BOOL Done;
    INT Count;
    BOOL Plain, Other, Sub, LinkDir, LinkMatch, LinkNoMatch;
} LIST_RESULT;

static LIST_RESULT g_Result;
static HWND g_hwndList;
static INT g_Ticks;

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

static BOOL CALLBACK FindListProc(HWND hwnd, LPARAM lParam)
{
    WCHAR ClassName[32];

    if (GetClassNameW(hwnd, ClassName, _countof(ClassName)) && !wcscmp(ClassName, L"SysListView32"))
        g_hwndList = hwnd;
    return TRUE;
}

static VOID CALLBACK InspectProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
    HWND hwndDialog = NULL;
    INT i, Count;

    EnumWindows(FindDialogProc, (LPARAM)&hwndDialog);
    if (!hwndDialog)
        return;
    g_hwndList = NULL;
    EnumChildWindows(hwndDialog, FindListProc, 0);
    Count = g_hwndList ? (INT)SendMessageW(g_hwndList, LVM_GETITEMCOUNT, 0, 0) : 0;
    /* the list is filled after the dialog is shown: wait for it, but not for ever */
    if (Count < 4 && ++g_Ticks < 20)
        return;
    KillTimer(NULL, idEvent);

    g_Result.Count = Count;
    for (i = 0; i < Count; i++)
    {
        WCHAR Text[MAX_PATH] = L"";
        LVITEMW Item = { 0 };

        Item.pszText = Text;
        Item.cchTextMax = _countof(Text);
        SendMessageW(g_hwndList, LVM_GETITEMTEXTW, i, (LPARAM)&Item);
        if (!_wcsnicmp(Text, L"plain", 5)) g_Result.Plain = TRUE;
        else if (!_wcsnicmp(Text, L"other", 5)) g_Result.Other = TRUE;
        else if (!_wcsnicmp(Text, L"sub", 3)) g_Result.Sub = TRUE;
        else if (!_wcsnicmp(Text, L"lnk-dir", 7)) g_Result.LinkDir = TRUE;
        else if (!_wcsnicmp(Text, L"lnk-match", 9)) g_Result.LinkMatch = TRUE;
        else if (!_wcsnicmp(Text, L"lnk-nomatch", 11)) g_Result.LinkNoMatch = TRUE;
    }
    g_Result.Done = TRUE;
    PostMessageW(hwndDialog, WM_COMMAND, IDCANCEL, 0);
}

static VOID CALLBACK WatchdogProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
    HWND hwndDialog = NULL;

    EnumWindows(FindDialogProc, (LPARAM)&hwndDialog);
    if (hwndDialog)
        PostMessageW(hwndDialog, WM_COMMAND, IDCANCEL, 0);
}

static void MakeFile(PCWSTR Dir, PCWSTR Name)
{
    WCHAR Path[MAX_PATH];
    HANDLE hFile;

    StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Dir, Name);
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile %ls failed: %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
}

static void MakeLink(PCWSTR Dir, PCWSTR Name, PCWSTR Target)
{
    IShellLinkW *psl = NULL;
    IPersistFile *ppf = NULL;
    WCHAR Path[MAX_PATH];
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&psl);
    ok(SUCCEEDED(hr), "CoCreateInstance(ShellLink) failed: 0x%lx\n", hr);
    if (FAILED(hr))
        return;
    StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Dir, Target);
    IShellLinkW_SetPath(psl, Path);
    hr = IShellLinkW_QueryInterface(psl, &IID_IPersistFile, (void **)&ppf);
    if (SUCCEEDED(hr))
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\%s.lnk", Dir, Name);
        hr = IPersistFile_Save(ppf, Path, TRUE);
        ok(SUCCEEDED(hr), "saving %ls failed: 0x%lx\n", Path, hr);
        IPersistFile_Release(ppf);
    }
    IShellLinkW_Release(psl);
}

START_TEST(ItemDialogLinkFilter)
{
    static const COMDLG_FILTERSPEC Types[] = { { L"Excel", L"*.xlsx" }, { L"All", L"*.*" } };
    static const PCWSTR Files[] = { L"plain.xlsx", L"other.txt", L"lnk-dir.lnk", L"lnk-match.lnk", L"lnk-nomatch.lnk" };
    IFileOpenDialog *pfod = NULL;
    IShellItem *psi = NULL;
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    UINT_PTR Inspect, Watchdog;
    HRESULT hr;
    UINT i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx failed: 0x%lx\n", hr);

    GetTempPathW(_countof(Dir), Dir);
    StringCchPrintfW(Dir + wcslen(Dir), _countof(Dir) - wcslen(Dir), L"dlg_lnkfilter_%lu", GetCurrentProcessId());
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory failed: %lu\n", GetLastError());
    StringCchPrintfW(Path, _countof(Path), L"%s\\sub", Dir);
    CreateDirectoryW(Path, NULL);
    MakeFile(Dir, L"plain.xlsx");
    MakeFile(Dir, L"other.txt");
    MakeLink(Dir, L"lnk-dir", L"sub");
    MakeLink(Dir, L"lnk-match", L"plain.xlsx");
    MakeLink(Dir, L"lnk-nomatch", L"other.txt");

    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&pfod);
    ok(SUCCEEDED(hr), "CoCreateInstance failed: 0x%lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IFileOpenDialog_SetFileTypes(pfod, _countof(Types), Types);
        IFileOpenDialog_SetFileTypeIndex(pfod, 1);
        hr = SHCreateItemFromParsingName(Dir, NULL, &IID_IShellItem, (void **)&psi);
        ok(SUCCEEDED(hr), "SHCreateItemFromParsingName failed: 0x%lx\n", hr);
        if (SUCCEEDED(hr))
        {
            IFileOpenDialog_SetFolder(pfod, psi);
            IShellItem_Release(psi);
        }
        Inspect = SetTimer(NULL, 0, 300, InspectProc);
        Watchdog = SetTimer(NULL, 0, 20000, WatchdogProc);
        hr = IFileOpenDialog_Show(pfod, NULL);
        KillTimer(NULL, Inspect);
        KillTimer(NULL, Watchdog);
        ok(hr == HRESULT_FROM_WIN32(ERROR_CANCELLED), "Show returned 0x%lx\n", hr);
        IFileOpenDialog_Release(pfod);

        ok(g_Result.Done, "the list was not read\n");
        if (g_Result.Done)
        {
            ok(g_Result.Plain, "file that matches the type is not listed\n");
            ok(!g_Result.Other, "file that does not match the type is listed\n");
            ok(g_Result.Sub, "folder is not listed\n");
            ok(g_Result.LinkDir, "shortcut to a folder is not listed\n");
            ok(g_Result.LinkMatch, "shortcut to a file that matches the type is not listed\n");
            ok(!g_Result.LinkNoMatch, "shortcut to a file that does not match the type is listed\n");
        }
    }

    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Dir, Files[i]);
        DeleteFileW(Path);
    }
    StringCchPrintfW(Path, _countof(Path), L"%s\\sub", Dir);
    RemoveDirectoryW(Path);
    RemoveDirectoryW(Dir);
    CoUninitialize();
}

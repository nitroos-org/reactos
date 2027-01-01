/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An open file dialog follows the folder
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A file that is made while a file dialog shows the folder appears in the dialog's list, and one that is deleted
 * leaves it, without the user doing anything. The changes are made with CreateFileW and DeleteFileW, which tell the
 * shell nothing.
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>

#define TICK_MS 250
#define WAIT_TICKS 40 /* 10 seconds at most for a change to appear */

static WCHAR g_Dir[MAX_PATH];
static HWND g_Owner;
static UINT g_Ticks, g_Since;
static int g_Step;
static BOOL g_Listed, g_Normal, g_Late, g_Added, g_Removed;

static void MakeFile(const WCHAR *Name)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;

    wsprintfW(Path, L"%s\\%s", g_Dir, Name);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "%S not created\n", Name);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
}

static void RemoveFile(const WCHAR *Name)
{
    WCHAR Path[MAX_PATH];

    wsprintfW(Path, L"%s\\%s", g_Dir, Name);
    DeleteFileW(Path);
}

static BOOL CALLBACK FindList(HWND hWnd, LPARAM lParam)
{
    WCHAR Class[32];

    GetClassNameW(hWnd, Class, ARRAYSIZE(Class));
    if (!lstrcmpW(Class, WC_LISTVIEWW) && IsWindowVisible(hWnd))
    {
        *(HWND *)lParam = hWnd;
        return FALSE;
    }
    return TRUE;
}

static void ReadList(HWND hDialog)
{
    HWND hList = NULL;
    WCHAR Name[MAX_PATH];
    int Count, i;

    g_Normal = g_Late = FALSE;
    EnumChildWindows(hDialog, FindList, (LPARAM)&hList);
    if (!hList)
        return;
    g_Listed = TRUE;
    Count = (int)SendMessageW(hList, LVM_GETITEMCOUNT, 0, 0);
    for (i = 0; i < Count; i++)
    {
        LVITEMW Item = { 0 };

        Name[0] = 0;
        Item.pszText = Name;
        Item.cchTextMax = ARRAYSIZE(Name);
        SendMessageW(hList, LVM_GETITEMTEXTW, i, (LPARAM)&Item);
        if (!_wcsnicmp(Name, L"normal", 6))
            g_Normal = TRUE;
        else if (!_wcsnicmp(Name, L"late", 4))
            g_Late = TRUE;
    }
}

static VOID CALLBACK Tick(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    HWND hDialog = NULL;
    DWORD Process;

    while ((hDialog = FindWindowExW(NULL, hDialog, L"#32770", NULL)))
    {
        GetWindowThreadProcessId(hDialog, &Process);
        if (Process == GetCurrentProcessId() && IsWindowVisible(hDialog) && GetWindow(hDialog, GW_OWNER) == g_Owner)
            break;
    }
    if (!hDialog)
        return;

    /* let the view fill first */
    if (++g_Ticks < 4)
        return;

    ReadList(hDialog);
    if (g_Step == 0)
    {
        if (g_Normal)
        {
            MakeFile(L"late.txt");
            g_Step = 1;
            g_Since = g_Ticks;
            return;
        }
    }
    else if (g_Step == 1)
    {
        if (g_Late)
        {
            g_Added = TRUE;
            RemoveFile(L"late.txt");
            g_Step = 2;
            g_Since = g_Ticks;
            return;
        }
        if (g_Ticks - g_Since < WAIT_TICKS)
            return;
    }
    else
    {
        if (g_Normal && !g_Late)
            g_Removed = TRUE;
        else if (g_Ticks - g_Since < WAIT_TICKS)
            return;
    }
    if (g_Ticks < WAIT_TICKS && !g_Listed)
        return;
    PostMessageW(hDialog, WM_COMMAND, IDCANCEL, 0);
}

static UINT_PTR CALLBACK Hook(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return 0;
}

static void ShowOld(BOOL Save)
{
    WCHAR File[MAX_PATH] = L"";
    OPENFILENAMEW Ofn = { sizeof(Ofn) };

    Ofn.hwndOwner = g_Owner;
    Ofn.lpstrFilter = L"All files\0*.*\0";
    Ofn.lpstrFile = File;
    Ofn.nMaxFile = ARRAYSIZE(File);
    Ofn.lpstrInitialDir = g_Dir;
    Ofn.lpfnHook = Hook;
    Ofn.Flags = OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLESIZING;
    if (Save)
        GetSaveFileNameW(&Ofn);
    else
        GetOpenFileNameW(&Ofn);
}

static void ShowItem(BOOL Save)
{
    IFileDialog *Dialog;
    IShellItem *Folder;
    HRESULT hr;

    hr = CoCreateInstance(Save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IFileDialog, (void **)&Dialog);
    ok(hr == S_OK, "CoCreateInstance returned %lx\n", hr);
    if (hr != S_OK)
        return;
    hr = SHCreateItemFromParsingName(g_Dir, NULL, &IID_IShellItem, (void **)&Folder);
    ok(hr == S_OK, "SHCreateItemFromParsingName returned %lx\n", hr);
    if (hr == S_OK)
    {
        IFileDialog_SetFolder(Dialog, Folder);
        IShellItem_Release(Folder);
    }
    IFileDialog_Show(Dialog, g_Owner);
    IFileDialog_Release(Dialog);
}

#define LIMIT_MS 150000

/* A dialog the timer never finds keeps Show from returning: the process ends then. */
static DWORD WINAPI Watchdog(LPVOID Done)
{
    if (WaitForSingleObject(Done, LIMIT_MS) == WAIT_TIMEOUT)
    {
        ok(0, "the test did not end within %u seconds\n", LIMIT_MS / 1000);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    return 0;
}

START_TEST(FileDialogRefresh)
{
    HANDLE Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE Thread = CreateThread(NULL, 0, Watchdog, Done, 0, NULL);
    static const char *Names[] = { "GetOpenFileName", "GetSaveFileName", "IFileOpenDialog", "IFileSaveDialog" };
    WCHAR Temp[MAX_PATH];
    UINT_PTR Timer;
    int Kind;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    wsprintfW(g_Dir, L"%sFileDialogRefresh%lu", Temp, GetCurrentProcessId());
    ok(CreateDirectoryW(g_Dir, NULL), "no folder\n");
    /* the folder under its long name: %TEMP% may be given in the 8.3 form */
    if (GetLongPathNameW(g_Dir, Temp, ARRAYSIZE(Temp)))
        lstrcpyW(g_Dir, Temp);
    MakeFile(L"normal.txt");
    g_Owner = CreateWindowW(L"static", L"FileDialogRefresh", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_Owner != NULL, "no window\n");

    for (Kind = 0; Kind < ARRAYSIZE(Names); Kind++)
    {
        g_Ticks = g_Since = 0;
        g_Step = 0;
        g_Listed = g_Added = g_Removed = FALSE;
        Timer = SetTimer(g_Owner, 1, TICK_MS, Tick);
        if (Kind < 2)
            ShowOld(Kind == 1);
        else
            ShowItem(Kind == 3);
        KillTimer(g_Owner, Timer);
        RemoveFile(L"late.txt");

        if (Kind >= 2 && !g_Listed)
        {
            skip("%s has no list view to read\n", Names[Kind]);
            continue;
        }
        ok(g_Step >= 1, "%s: the folder was not listed\n", Names[Kind]);
        ok(g_Added, "%s: the new file did not appear\n", Names[Kind]);
        ok(g_Removed, "%s: the deleted file did not leave\n", Names[Kind]);
    }

    DestroyWindow(g_Owner);
    RemoveFile(L"normal.txt");
    RemoveDirectoryW(g_Dir);
    CoUninitialize();

    SetEvent(Done);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    CloseHandle(Done);
}

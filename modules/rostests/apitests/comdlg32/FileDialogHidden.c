/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The file dialogs and hidden files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A folder holds a normal file, a system file, a hidden file and a hidden system file. The file dialogs list the
 * hidden one only when the shell's "show hidden files" setting is on, or with OFN_FORCESHOWHIDDEN /
 * FOS_FORCESHOWHIDDEN; the hidden system file is not listed while the setting does not show such files. The system
 * file that is not hidden is always listed. The setting is changed
 * with SHGetSetSettings and put back.
 *
 * The dialogs run in a child process. The setting is the user's and outlives the test, so the parent puts it back
 * after the child has ended, by itself or because the parent ended it after CHILD_MS.
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>

#define CHILD_MS 50000

static WCHAR g_Dir[MAX_PATH];
static HWND g_Owner;
static UINT g_Ticks;
static BOOL g_Listed, g_Normal, g_Hidden, g_SysHidden, g_System;

static void MakeFile(const WCHAR *Name, DWORD Attributes)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;

    wsprintfW(Path, L"%s\\%s", g_Dir, Name);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "%S not created\n", Name);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    SetFileAttributesW(Path, Attributes);
}

static void RemoveFile(const WCHAR *Name)
{
    WCHAR Path[MAX_PATH];

    wsprintfW(Path, L"%s\\%s", g_Dir, Name);
    SetFileAttributesW(Path, FILE_ATTRIBUTE_NORMAL);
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
        else if (!_wcsnicmp(Name, L"hidden", 6))
            g_Hidden = TRUE;
        else if (!_wcsnicmp(Name, L"syshidden", 9))
            g_SysHidden = TRUE;
        else if (!_wcsnicmp(Name, L"system", 6))
            g_System = TRUE;
    }
}

static VOID CALLBACK Tick(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    HWND hDialog = NULL;
    WCHAR Class[32];
    DWORD Process;

    while ((hDialog = FindWindowExW(NULL, hDialog, L"#32770", NULL)))
    {
        GetWindowThreadProcessId(hDialog, &Process);
        if (Process == GetCurrentProcessId() && IsWindowVisible(hDialog) && GetWindow(hDialog, GW_OWNER) == g_Owner)
            break;
    }
    if (!hDialog)
        return;
    GetClassNameW(hDialog, Class, ARRAYSIZE(Class));
    /* let the view fill, then read it and close */
    if (++g_Ticks == 4)
        ReadList(hDialog);
    if (g_Ticks >= 4)
        PostMessageW(hDialog, WM_COMMAND, IDCANCEL, 0);
}

static UINT_PTR CALLBACK Hook(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return 0;
}

static void ShowOld(BOOL Save, BOOL Force)
{
    WCHAR File[MAX_PATH] = L"";
    OPENFILENAMEW Ofn = { sizeof(Ofn) };

    Ofn.hwndOwner = g_Owner;
    Ofn.lpstrFilter = L"All files\0*.*\0";
    Ofn.lpstrFile = File;
    Ofn.nMaxFile = ARRAYSIZE(File);
    Ofn.lpstrInitialDir = g_Dir;
    Ofn.lpfnHook = Hook;
    Ofn.Flags = OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLESIZING | (Force ? OFN_FORCESHOWHIDDEN : 0);
    if (Save)
        GetSaveFileNameW(&Ofn);
    else
        GetOpenFileNameW(&Ofn);
}

static void ShowItem(BOOL Force)
{
    IFileDialog *Dialog;
    IShellItem *Folder;
    FILEOPENDIALOGOPTIONS Options;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&Dialog);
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
    if (Force)
    {
        IFileDialog_GetOptions(Dialog, &Options);
        IFileDialog_SetOptions(Dialog, Options | FOS_FORCESHOWHIDDEN);
    }
    IFileDialog_Show(Dialog, g_Owner);
    IFileDialog_Release(Dialog);
}

static void ShowHiddenFiles(BOOL Hidden, BOOL SuperHidden)
{
    SHELLSTATE State = { 0 };

    State.fShowAllObjects = Hidden;
    State.fShowSuperHidden = SuperHidden;
    SHGetSetSettings(&State, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, TRUE);
}

enum { KindOpen, KindSave, KindItem };

static void Check(int Kind, BOOL Setting, BOOL Force, BOOL Hidden)
{
    static const char *Names[] = { "GetOpenFileName", "GetSaveFileName", "IFileOpenDialog" };
    UINT_PTR Timer;

    ShowHiddenFiles(Setting, FALSE);
    g_Ticks = 0;
    g_Listed = g_Normal = g_Hidden = g_SysHidden = g_System = FALSE;
    Timer = SetTimer(g_Owner, 1, 300, Tick);
    if (Kind == KindItem)
        ShowItem(Force);
    else
        ShowOld(Kind == KindSave, Force);
    KillTimer(g_Owner, Timer);

    if (Kind == KindItem && !g_Listed)
    {
        skip("The item dialog has no list view to read\n");
        return;
    }
    ok(g_Listed && g_Normal, "%s, setting %d, force %d: the folder was not listed\n", Names[Kind], Setting, Force);
    ok(g_Hidden == Hidden, "%s, setting %d, force %d: hidden file listed %d\n", Names[Kind], Setting, Force, g_Hidden);
    ok(!g_SysHidden, "%s, setting %d, force %d: hidden system file listed\n", Names[Kind], Setting, Force);
    ok(g_System, "%s, setting %d, force %d: system file not listed\n", Names[Kind], Setting, Force);
}

static void ShowDialogs(void)
{
    int Kind;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_Owner = CreateWindowW(L"static", L"FileDialogHidden", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_Owner != NULL, "no window\n");

    for (Kind = KindOpen; Kind <= KindSave; Kind++)
    {
        Check(Kind, FALSE, FALSE, FALSE);
        Check(Kind, TRUE, FALSE, TRUE);
        Check(Kind, FALSE, TRUE, TRUE);
    }
    Check(KindItem, FALSE, FALSE, FALSE);
    Check(KindItem, TRUE, FALSE, TRUE);
    Check(KindItem, FALSE, TRUE, TRUE);

    DestroyWindow(g_Owner);
    CoUninitialize();
}

static void RunChild(DWORD Id)
{
    WCHAR Exe[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Code = 1;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    wsprintfW(Command, L"\"%s\" FileDialogHidden dialogs %lu", Exe, Id);
    if (!CreateProcessW(Exe, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(Process.hProcess, CHILD_MS) != WAIT_OBJECT_0)
    {
        ok(0, "the dialogs did not end\n");
        TerminateProcess(Process.hProcess, 1);
        WaitForSingleObject(Process.hProcess, 5000);
    }
    GetExitCodeProcess(Process.hProcess, &Code);
    ok(Code == 0, "the child ended with %lu\n", Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

START_TEST(FileDialogHidden)
{
    SHELLSTATE Old = { 0 };
    WCHAR Temp[MAX_PATH];
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    DWORD Id = argc >= 4 ? strtoul(argv[3], NULL, 10) : GetCurrentProcessId();

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    wsprintfW(g_Dir, L"%sFileDialogHidden%lu", Temp, Id);
    if (argc >= 4)
    {
        ShowDialogs();
        return;
    }

    ok(CreateDirectoryW(g_Dir, NULL), "no folder\n");
    MakeFile(L"normal.txt", FILE_ATTRIBUTE_NORMAL);
    MakeFile(L"hidden.txt", FILE_ATTRIBUTE_HIDDEN);
    MakeFile(L"syshidden.txt", FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    MakeFile(L"system.txt", FILE_ATTRIBUTE_SYSTEM);
    SHGetSetSettings(&Old, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, FALSE);

    RunChild(Id);

    SHGetSetSettings(&Old, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, TRUE);
    RemoveFile(L"normal.txt");
    RemoveFile(L"hidden.txt");
    RemoveFile(L"syshidden.txt");
    RemoveFile(L"system.txt");
    RemoveDirectoryW(g_Dir);
}

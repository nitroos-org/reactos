/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetComboBoxInfo and CB_GETCOMBOBOXINFO of the version 6 combo box, styles simple, drop-down and
 *              drop-down list, of this process, of another process of the same program and of the program of the other
 *              bitness: the handles of the combo box, its edit control and its list are in their places
 */

#include "wine/test.h"
#include <stdio.h>
#include <windows.h>
#include <commctrl.h>

#define CI_PARENT_CLASS L"ComboInfoV6Parent"

static const DWORD g_Styles[3] = { CBS_SIMPLE, CBS_DROPDOWN, CBS_DROPDOWNLIST };
static const char *g_Names[3] = { "simple", "drop-down", "drop-down list" };
static BOOL g_OtherBitness;

static BOOL ClassIs(HWND Window, PCWSTR Name)
{
    WCHAR Class[64] = { 0 };

    return Window && GetClassNameW(Window, Class, ARRAYSIZE(Class)) && !_wcsicmp(Class, Name);
}

/* The record of one combo box, by GetComboBoxInfo (Message FALSE) or CB_GETCOMBOBOXINFO (Message TRUE) */
static void CheckInfo(HWND Combo, int Style, BOOL Message, const char *Who)
{
    const char *How = Message ? "CB_GETCOMBOBOXINFO" : "GetComboBoxInfo";
    COMBOBOXINFO Info;
    RECT Rect;
    BOOL Ret;

    memset(&Info, 0xcc, sizeof(Info));
    Info.cbSize = sizeof(Info);
    SetLastError(0xdeadbeef);
    if (Message)
        Ret = (BOOL)SendMessageW(Combo, CB_GETCOMBOBOXINFO, 0, (LPARAM)&Info);
    else
        Ret = GetComboBoxInfo(Combo, &Info);
    trace("%s: %s %s: %d (%lu), combo %p item %p list %p\n", Who, g_Names[Style], How, Ret, GetLastError(),
          Info.hwndCombo, Info.hwndItem, Info.hwndList);
    if (Message && sizeof(void *) == 4 && g_OtherBitness)
    {
        /* the message from a 32-bit program to a 64-bit combo box fails (measured on Windows 10) */
        ok(!Ret && GetLastError() == 0xdeadbeef, "%s: %s: %s: %d (%lu), expected 0 and the last error unchanged\n",
           Who, g_Names[Style], How, Ret, GetLastError());
        ok(Info.hwndCombo == (HWND)(ULONG_PTR)0xcccccccc, "%s: %s: %s: the record was written\n", Who, g_Names[Style],
           How);
        return;
    }
    ok(Ret, "%s: %s: %s failed with %lu\n", Who, g_Names[Style], How, GetLastError());
    if (!Ret)
        return;
    ok(Info.cbSize == sizeof(Info), "%s: %s: %s: cbSize %lu\n", Who, g_Names[Style], How, Info.cbSize);
    ok(Info.hwndCombo == Combo, "%s: %s: %s: hwndCombo %p, expected %p\n", Who, g_Names[Style], How, Info.hwndCombo,
       Combo);
    if (g_Styles[Style] == CBS_DROPDOWNLIST)
    {
        /* the version 6 drop-down list gives the combo box itself (measured on Windows 10) */
        todo_ros ok(Info.hwndItem == Combo, "%s: %s: %s: hwndItem %p, expected the combo box %p\n", Who,
                    g_Names[Style], How, Info.hwndItem, Combo);
    }
    else
        ok(ClassIs(Info.hwndItem, L"Edit") && GetParent(Info.hwndItem) == Combo, "%s: %s: %s: hwndItem %p is not "
           "the edit control of the combo box\n", Who, g_Names[Style], How, Info.hwndItem);
    ok(ClassIs(Info.hwndList, L"ComboLBox"), "%s: %s: %s: hwndList %p is not a ComboLBox\n", Who, g_Names[Style], How,
       Info.hwndList);
    ok(Info.hwndList && GetWindowRect(Info.hwndList, &Rect), "%s: %s: %s: no rectangle of the list %p\n", Who,
       g_Names[Style], How, Info.hwndList);
    /* (the simple combo box has no button: its rectangle is empty, on Windows 10 1,1,-1,-1) */
    ok((g_Styles[Style] == CBS_SIMPLE || Info.rcButton.right >= Info.rcButton.left) &&
       Info.rcItem.right > Info.rcItem.left, "%s: %s: %s: rcItem "
       "%ld,%ld,%ld,%ld rcButton %ld,%ld,%ld,%ld\n", Who, g_Names[Style], How, Info.rcItem.left, Info.rcItem.top,
       Info.rcItem.right, Info.rcItem.bottom, Info.rcButton.left, Info.rcButton.top, Info.rcButton.right,
       Info.rcButton.bottom);
}

static HWND CreateCombos(HWND Combos[3], PCWSTR Title)
{
    WNDCLASSW wc = { 0 };
    HWND Parent;
    int i;

    LoadLibraryW(L"comctl32.dll"); /* same as statically linking to comctl32 and doing InitCommonControls */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CI_PARENT_CLASS;
    RegisterClassW(&wc);
    Parent = CreateWindowExW(0, CI_PARENT_CLASS, Title, WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, NULL, NULL,
                             GetModuleHandleW(NULL), NULL);
    for (i = 0; i < 3; i++)
    {
        Combos[i] = CreateWindowExW(0, L"ComboBox", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | g_Styles[i], 10 + 130 * i,
                                    10, 120, 150, Parent, (HMENU)(INT_PTR)(100 + i), GetModuleHandleW(NULL), NULL);
        if (Combos[i])
            SendMessageW(Combos[i], CB_ADDSTRING, 0, (LPARAM)L"item");
    }
    return Parent;
}

static void ChildProcess(const char *Title)
{
    WCHAR wTitle[64];
    HWND Combos[3];
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateCombos(Combos, wTitle))
        return;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void RunWith(const char *Exe, const char *Who)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Parent = NULL;
    DWORD Start;
    int i;

    sprintf(Title, "ComboInfoV6Child_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" comboinfov6 child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed with %lu\n", Who, GetLastError());
        return;
    }
    for (Start = GetTickCount(); GetTickCount() - Start < 15000; Sleep(20))
    {
        Parent = FindWindowW(CI_PARENT_CLASS, wTitle);
        if (Parent && GetDlgItem(Parent, 102))
            break;
    }
    ok(Parent != NULL, "%s: the child's window was not found\n", Who);
    for (i = 0; Parent && i < 3; i++)
    {
        HWND Combo = GetDlgItem(Parent, 100 + i);

        ok(Combo != NULL, "%s: %s: no combo box\n", Who, g_Names[i]);
        if (!Combo)
            continue;
        CheckInfo(Combo, i, FALSE, Who);
        CheckInfo(Combo, i, TRUE, Who);
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(comboinfov6)
{
    CHAR Path[MAX_PATH], *Slash;
    HWND Combos[3], Parent;
    char **argv;
    int argc, i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }

    Parent = CreateCombos(Combos, L"own");
    ok(Parent != NULL, "the parent window was not created\n");
    for (i = 0; Parent && i < 3; i++)
    {
        ok(Combos[i] != NULL, "%s: the combo box was not created\n", g_Names[i]);
        if (!Combos[i])
            continue;
        CheckInfo(Combos[i], i, FALSE, "this process");
        CheckInfo(Combos[i], i, TRUE, "this process");
    }
    if (Parent)
        DestroyWindow(Parent);

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    RunWith(Path, "another process");
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\comctl32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "comctl32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
        {
            g_OtherBitness = TRUE;
            RunWith(Path, "a process of the other bitness");
            g_OtherBitness = FALSE;
        }
        else
            trace("no %s: one bitness only\n", Path);
    }
}

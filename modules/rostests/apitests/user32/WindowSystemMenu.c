/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The system menu of a window: made when it is asked for, reverted, gone with the window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * win32k loads the system menu with a callback to user32. WindowSystemMenuCallback changes that callback: the
 * window is destroyed in it, asks for its system menu in it, or the callback returns some other menu.
 */

#include "precomp.h"
#include <ndk/rtlfuncs.h>
#include <ndk/kefuncs.h>

#define DEFINE_USER32_CALLBACK(id, value, fn) id = value,
enum
{
#include "../../../../win32ss/include/u32cb.h"
    USER32_CALLBACK_COUNT
};
#undef DEFINE_USER32_CALLBACK

#define WSM_CLASS L"WindowSystemMenuClass"
#define WSM_STYLE (WS_OVERLAPPEDWINDOW)

typedef NTSTATUS (NTAPI *PCALLBACK_FN)(PVOID, ULONG);

static PCALLBACK_FN Table[USER32_CALLBACK_COUNT];
static PCALLBACK_FN *OldTable;

static enum { Pass, Destroy, Nested, Other } Mode;
static HWND TestWindow;
static HMENU NestedMenu, OtherMenu;
static ULONG Calls;

static HWND CreateTestWindow(DWORD ExStyle, UINT ClassStyle)
{
    WNDCLASSW wc = { 0 };

    UnregisterClassW(WSM_CLASS, GetModuleHandleW(NULL));
    wc.style = ClassStyle;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = WSM_CLASS;
    RegisterClassW(&wc);
    return CreateWindowExW(ExStyle, WSM_CLASS, L"title", WSM_STYLE, 10, 10, 200, 100, NULL, NULL, wc.hInstance, NULL);
}

static void CheckMenu(HMENU Menu, BOOL Close, const char *Who)
{
    static const UINT Items[] = { SC_RESTORE, SC_MOVE, SC_SIZE, SC_MINIMIZE, SC_MAXIMIZE };
    ULONG i;

    ok(IsMenu(Menu), "%s: no menu\n", Who);
    for (i = 0; i < _countof(Items); i++)
        ok(GetMenuState(Menu, Items[i], MF_BYCOMMAND) != (UINT)-1, "%s: no item %x\n", Who, Items[i]);
    ok((GetMenuState(Menu, SC_CLOSE, MF_BYCOMMAND) != (UINT)-1) == Close, "%s: close item %x\n", Who,
       GetMenuState(Menu, SC_CLOSE, MF_BYCOMMAND));
}

START_TEST(WindowSystemMenu)
{
    MENUBARINFO Info;
    HMENU Menu, Second;
    HWND hWnd;
    ULONG i;

    for (i = 0; i < 2; i++)
    {
        hWnd = CreateTestWindow(0, i ? CS_NOCLOSE : 0);
        Menu = GetSystemMenu(hWnd, FALSE);
        CheckMenu(Menu, !i, "first");
        ok(GetSystemMenu(hWnd, FALSE) == Menu, "another menu the second time\n");

        ZeroMemory(&Info, sizeof(Info));
        Info.cbSize = sizeof(Info);
        ok(GetMenuBarInfo(hWnd, OBJID_SYSMENU, 0, &Info), "GetMenuBarInfo failed, error %lu\n", GetLastError());
        ok(Info.hMenu == Menu, "menu %p, expected %p\n", Info.hMenu, Menu);

        /* a changed menu is replaced */
        ok(DeleteMenu(Menu, SC_MOVE, MF_BYCOMMAND), "DeleteMenu failed\n");
        ok(GetSystemMenu(hWnd, TRUE) == NULL, "a menu is returned for bRevert\n");
        Second = GetSystemMenu(hWnd, FALSE);
        CheckMenu(Second, !i, "reverted");

        /* the state of the close button is changed while the caption is drawn, and after that */
        ShowWindow(hWnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hWnd);
        ok(EnableMenuItem(Second, SC_SIZE, MF_BYCOMMAND | MF_GRAYED) != -1, "EnableMenuItem failed\n");
        ok(EnableMenuItem(Second, SC_SIZE, MF_BYCOMMAND | MF_ENABLED) == MF_GRAYED, "the item was not grayed\n");
        CheckMenu(GetSystemMenu(hWnd, FALSE), !i, "shown");

        DestroyWindow(hWnd);
        ok(!IsMenu(Second), "the menu is left after the window\n");
        SetLastError(0xdeadbeef);
        ok(GetSystemMenu(hWnd, FALSE) == NULL, "a menu for a window that is gone\n");
        ok_err(ERROR_INVALID_WINDOW_HANDLE);
    }
}

static NTSTATUS NTAPI LoadMenuCallback(PVOID Arguments, ULONG Length)
{
    LRESULT Result;

    Calls++;
    switch (Mode)
    {
        case Destroy:
            DestroyWindow(TestWindow);
            break;
        case Nested:
            Mode = Pass;
            NestedMenu = GetSystemMenu(TestWindow, FALSE);
            break;
        case Other:
            Result = (LRESULT)OtherMenu;
            return NtCallbackReturn(&Result, sizeof(Result), STATUS_SUCCESS);
        default:
            break;
    }
    return OldTable[USER32_CALLBACK_LOADMENU](Arguments, Length);
}

/* The menu of another process with one item, until the event is set */
static void OtherProcess(void)
{
    HANDLE Mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, L"WindowSystemMenuShared");
    HANDLE Ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"WindowSystemMenuReady");
    HANDLE Done = OpenEventW(SYNCHRONIZE, FALSE, L"WindowSystemMenuDone");
    ULONG *Shared = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
    HMENU Menu = CreatePopupMenu();

    AppendMenuW(Menu, MF_STRING, SC_CLOSE, L"close");
    Shared[0] = HandleToULong(Menu);
    SetEvent(Ready);
    WaitForSingleObject(Done, 20000);
    Shared[1] = IsMenu(Menu) ? GetMenuItemCount(Menu) : 0x1000;
}

static ULONG LiveMenus(void)
{
    return GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}

START_TEST(WindowSystemMenuCallback)
{
    WCHAR Path[MAX_PATH + 64];
    HANDLE Mapping, Ready, Done;
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    ULONG *Shared, Before, i;
    char **argv;
    HMENU Menu, Bar;

    if (winetest_get_mainargs(&argv) >= 3)
    {
        OtherProcess();
        return;
    }

    /* the first window of the process makes other objects as well */
    TestWindow = CreateTestWindow(0, 0);
    CheckMenu(GetSystemMenu(TestWindow, FALSE), TRUE, "plain");
    ShowWindow(TestWindow, SW_SHOWNOACTIVATE);
    UpdateWindow(TestWindow);
    DestroyWindow(TestWindow);

    OldTable = NtCurrentPeb()->KernelCallbackTable;
    CopyMemory(Table, OldTable, sizeof(Table));
    Table[USER32_CALLBACK_LOADMENU] = LoadMenuCallback;
    NtCurrentPeb()->KernelCallbackTable = Table;

    /* nothing changed */
    Mode = Pass;
    Calls = 0;
    TestWindow = CreateTestWindow(0, 0);
    CheckMenu(GetSystemMenu(TestWindow, FALSE), TRUE, "pass");
    ok(Calls == 1, "%lu calls\n", Calls);

    /* the window asks for its system menu while that is loaded: there is one menu */
    GetSystemMenu(TestWindow, TRUE);
    Mode = Nested;
    NestedMenu = NULL;
    Menu = GetSystemMenu(TestWindow, FALSE);
    CheckMenu(Menu, TRUE, "nested");
    ok(NestedMenu == Menu, "menu %p, in the callback %p\n", Menu, NestedMenu);
    DestroyWindow(TestWindow);
    ok(!IsMenu(Menu), "the menu is left after the window\n");

    /* the window is destroyed: no menu, and nothing is left */
    for (i = 0; i < 4; i++)
    {
        Before = LiveMenus();
        Mode = Pass;
        TestWindow = CreateTestWindow(i == 1 ? WS_EX_MDICHILD : 0, 0);
        Mode = Destroy;
        if (i >= 2)
        {
            /* the caption is drawn */
            ShowWindow(TestWindow, SW_SHOWNOACTIVATE);
            UpdateWindow(TestWindow);
        }
        ok(GetSystemMenu(TestWindow, FALSE) == NULL, "%lu: a menu for a window that is gone\n", i);
        ok(!IsWindow(TestWindow), "%lu: the window is left\n", i);
        ok(LiveMenus() == Before, "%lu: %lu objects, before %lu\n", i, LiveMenus(), Before);
    }

    /* a menu that is in use */
    Mode = Pass;
    TestWindow = CreateTestWindow(0, 0);
    Bar = CreateMenu();
    AppendMenuW(Bar, MF_STRING, SC_CLOSE, L"close");
    ok(SetMenu(TestWindow, Bar), "SetMenu failed\n");
    GetSystemMenu(TestWindow, TRUE);
    Mode = Other;
    OtherMenu = Bar;
    ok(GetSystemMenu(TestWindow, FALSE) == NULL, "the menu bar was taken\n");
    ok(GetMenu(TestWindow) == Bar && GetMenuItemCount(Bar) == 1, "the menu bar was changed\n");
    ok(!(GetMenuState(Bar, SC_CLOSE, MF_BYCOMMAND) & MF_BITMAP), "the item of the menu bar was changed\n");

    /* no menu */
    OtherMenu = (HMENU)TestWindow;
    ok(GetSystemMenu(TestWindow, FALSE) == NULL, "a window was taken\n");
    OtherMenu = NULL;
    ok(GetSystemMenu(TestWindow, FALSE) == NULL, "no menu was taken\n");

    /* the menu of another process */
    Mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x1000, L"WindowSystemMenuShared");
    Shared = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
    Ready = CreateEventW(NULL, TRUE, FALSE, L"WindowSystemMenuReady");
    Done = CreateEventW(NULL, TRUE, FALSE, L"WindowSystemMenuDone");
    GetModuleFileNameW(NULL, Path, MAX_PATH);
    wcscat(Path, L" WindowSystemMenuCallback other");
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (CreateProcessW(NULL, Path, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(WaitForSingleObject(Ready, 20000) == WAIT_OBJECT_0, "the other process has no menu\n");
        OtherMenu = ULongToHandle(Shared[0]);
        ok(IsMenu(OtherMenu), "no menu\n");
        ok(GetSystemMenu(TestWindow, FALSE) == NULL, "the menu of another process was taken\n");
        SetEvent(Done);
        ok(WaitForSingleObject(Process.hProcess, 20000) == WAIT_OBJECT_0, "the other process did not end\n");
        ok(Shared[1] == 1, "the menu of the other process has %lx items\n", Shared[1]);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    else
    {
        skip("CreateProcess failed %lu\n", GetLastError());
    }

    /* and the window still gets its own */
    Mode = Pass;
    CheckMenu(GetSystemMenu(TestWindow, FALSE), TRUE, "after");
    DestroyWindow(TestWindow);

    NtCurrentPeb()->KernelCallbackTable = OldTable;
}

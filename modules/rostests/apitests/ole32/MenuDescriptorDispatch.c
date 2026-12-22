/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that the commands of the object's menu groups reach the object's window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A frame window with a shared menu (OleCreateMenuDescriptor, groups: File, Edit, Container, Object, Window, Help; the
 * Edit, Object and Help groups are the object's) and an object window. The Object popup is opened and its first item
 * chosen through the menu loop of the system (Alt, Right, Right, Down, Return sent as keyboard input), so that
 * WM_INITMENU, WM_INITMENUPOPUP, WM_MENUSELECT and the final WM_COMMAND are produced by the system. The object's window
 * must get the command once and the frame none, and the object's window must get the WM_INITMENUPOPUP of the popup:
 * 1. object window on the frame's thread;
 * 2. object window on another thread of the process;
 * 3. object window on another thread, descriptor freed right after OleSetMenuDescriptor: run on ReactOS only, which
 *    keeps its own copy of the descriptor, so the caller may free it right after the call (as the stub of
 *    IOleInPlaceFrame::SetMenu does for an object in a local server).
 * Cells 1 and 2 follow what the routing of the menu commands does on Windows 10; the routing in this test is made by the
 * input of the keyboard, not by sending the menu messages from the test, which the implementation of Windows does not follow.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <ole2.h>
#include <versionhelpers.h>

#define COMMAND_BASE 0x200

static LONG FrameCommands, ObjectCommands, ObjectInitPopups;
static HWND FrameWindow, ObjectWindow;
static HANDLE ObjectReady, ObjectQuit;

static LRESULT CALLBACK FrameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND && LOWORD(wParam) >= COMMAND_BASE)
        InterlockedIncrement(&FrameCommands);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK ObjectProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND && LOWORD(wParam) >= COMMAND_BASE)
        InterlockedIncrement(&ObjectCommands);
    else if (msg == WM_INITMENUPOPUP && LOWORD(lParam) == 2)
        InterlockedIncrement(&ObjectInitPopups);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI ObjectThread(LPVOID Param)
{
    MSG msg;

    ObjectWindow = CreateWindowExW(0, L"MenuDescObject", L"object", WS_OVERLAPPED, 0, 0, 50, 50, NULL, NULL,
                                   GetModuleHandleW(NULL), NULL);
    SetEvent(ObjectReady);
    while (MsgWaitForMultipleObjects(1, &ObjectQuit, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    DestroyWindow(ObjectWindow);
    return 0;
}

static void Key(WORD Vk, BOOL Extended, BOOL Up)
{
    INPUT Input = { 0 };

    Input.type = INPUT_KEYBOARD;
    Input.ki.wVk = Vk;
    Input.ki.wScan = (WORD)MapVirtualKeyW(Vk, MAPVK_VK_TO_VSC);
    Input.ki.dwFlags = (Extended ? KEYEVENTF_EXTENDEDKEY : 0) | (Up ? KEYEVENTF_KEYUP : 0);
    SendInput(1, &Input, sizeof(Input));
}

static void Tap(WORD Vk, BOOL Extended)
{
    Key(Vk, Extended, FALSE);
    Sleep(60);
    Key(Vk, Extended, TRUE);
    Sleep(350);
}

static DWORD WINAPI Injector(LPVOID Param)
{
    Sleep(1500);
    Tap(VK_MENU, FALSE);    /* the menu bar gets the keyboard */
    Tap(VK_RIGHT, TRUE);    /* Edit */
    Tap(VK_RIGHT, TRUE);    /* Object */
    Tap(VK_DOWN, TRUE);     /* opens the popup, the first item is selected */
    Tap(VK_RETURN, FALSE);  /* the command */
    Sleep(1500);
    PostMessageW(FrameWindow, WM_APP, 0, 0);
    return 0;
}

static void RunCell(const char *Name, BOOL OtherThread, BOOL FreeDescriptor)
{
    OLEMENUGROUPWIDTHS Widths = { { 1, 1, 0, 1, 1, 1 } };
    static const WCHAR *Names[] = { L"File", L"Edit", L"Object", L"Window", L"Help" };
    HMENU hCombined;
    HOLEMENU hOleMenu;
    HANDLE hThread = NULL, hInjector;
    HINSTANCE hInstance = GetModuleHandleW(NULL);
    HRESULT hr;
    MSG msg;
    int i;

    FrameCommands = ObjectCommands = ObjectInitPopups = 0;
    hCombined = CreateMenu();
    for (i = 0; i < 5; i++)
    {
        HMENU hPopup = CreatePopupMenu();

        AppendMenuW(hPopup, MF_STRING, COMMAND_BASE + i * 2, L"first item");
        AppendMenuW(hPopup, MF_STRING, COMMAND_BASE + i * 2 + 1, L"second item");
        AppendMenuW(hCombined, MF_POPUP | MF_STRING, (UINT_PTR)hPopup, Names[i]);
    }
    FrameWindow = CreateWindowExW(0, L"MenuDescFrame", L"frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 300,
                                  NULL, hCombined, hInstance, NULL);
    ok(FrameWindow != NULL, "%s: frame window not created: %lu\n", Name, GetLastError());
    if (!FrameWindow)
        return;
    if (OtherThread)
    {
        ObjectReady = CreateEventW(NULL, FALSE, FALSE, NULL);
        ObjectQuit = CreateEventW(NULL, TRUE, FALSE, NULL);
        hThread = CreateThread(NULL, 0, ObjectThread, NULL, 0, NULL);
        ok(WaitForSingleObject(ObjectReady, 5000) == WAIT_OBJECT_0, "%s: object window not created\n", Name);
    }
    else
    {
        ObjectWindow = CreateWindowExW(0, L"MenuDescObject", L"object", WS_OVERLAPPED, 0, 0, 50, 50, NULL, NULL,
                                       hInstance, NULL);
    }
    ok(ObjectWindow != NULL, "%s: object window not created\n", Name);

    hOleMenu = OleCreateMenuDescriptor(hCombined, &Widths);
    ok(hOleMenu != NULL, "%s: OleCreateMenuDescriptor failed\n", Name);
    if (hOleMenu && ObjectWindow)
    {
        hr = OleSetMenuDescriptor(hOleMenu, FrameWindow, ObjectWindow, NULL, NULL);
        ok(hr == S_OK, "%s: OleSetMenuDescriptor returned 0x%lx\n", Name, hr);
        if (FreeDescriptor)
            OleDestroyMenuDescriptor(hOleMenu);

        SetWindowPos(FrameWindow, HWND_TOPMOST, 100, 100, 500, 300, SWP_SHOWWINDOW);
        SetForegroundWindow(FrameWindow);
        Sleep(200);
        if (GetForegroundWindow() != FrameWindow)
        {
            skip("%s: the frame window is not the foreground window\n", Name);
        }
        else
        {
            hInjector = CreateThread(NULL, 0, Injector, NULL, 0, NULL);
            while (GetMessageW(&msg, NULL, 0, 0))
            {
                if (msg.message == WM_APP && msg.hwnd == FrameWindow)
                    break;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            WaitForSingleObject(hInjector, 5000);
            CloseHandle(hInjector);
            Sleep(200);

            ok(ObjectInitPopups >= 1, "%s: the object window got WM_INITMENUPOPUP of its popup %ld times\n", Name, ObjectInitPopups);
            ok(ObjectCommands == 1, "%s: the object window got the command %ld times\n", Name, ObjectCommands);
            ok(FrameCommands == 0, "%s: the frame got the command %ld times\n", Name, FrameCommands);
        }
        hr = OleSetMenuDescriptor(NULL, FrameWindow, NULL, NULL, NULL);
        ok(hr == S_OK, "%s: removing the descriptor returned 0x%lx\n", Name, hr);
        if (!FreeDescriptor)
            OleDestroyMenuDescriptor(hOleMenu);
    }

    if (hThread)
    {
        SetEvent(ObjectQuit);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
        CloseHandle(ObjectReady);
        CloseHandle(ObjectQuit);
    }
    else if (ObjectWindow)
    {
        DestroyWindow(ObjectWindow);
    }
    ObjectWindow = NULL;
    DestroyWindow(FrameWindow);
    FrameWindow = NULL;
}

START_TEST(MenuDescriptorDispatch)
{
    WNDCLASSW wc = { 0 };

    OleInitialize(NULL);
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpfnWndProc = FrameProc;
    wc.lpszClassName = L"MenuDescFrame";
    RegisterClassW(&wc);
    wc.lpfnWndProc = ObjectProc;
    wc.lpszClassName = L"MenuDescObject";
    RegisterClassW(&wc);

    RunCell("same thread", FALSE, FALSE);
    RunCell("other thread", TRUE, FALSE);
    if (IsReactOS())
        RunCell("other thread, descriptor freed", TRUE, TRUE);
    else
        skip("the descriptor is not kept by this system after the call\n");

    UnregisterClassW(L"MenuDescFrame", GetModuleHandleW(NULL));
    UnregisterClassW(L"MenuDescObject", GetModuleHandleW(NULL));
    OleUninitialize();
}

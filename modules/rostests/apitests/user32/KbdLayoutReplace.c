/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keyboard layouts that are loaded, activated and replaced
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * KbdLayoutReplaceCallback replaces or loads the layout again while win32k waits for this process: in
 * WM_INPUTLANGCHANGE and in the callback that asks for the character set of a new layout.
 */

#include "precomp.h"
#include <ndk/rtlfuncs.h>

#define DEFINE_USER32_CALLBACK(id, value, fn) id = value,
enum
{
#include "../../../../win32ss/include/u32cb.h"
    USER32_CALLBACK_COUNT
};
#undef DEFINE_USER32_CALLBACK

typedef NTSTATUS (NTAPI *PCALLBACK_FN)(PVOID, ULONG);
typedef HKL (WINAPI *PLOADEX)(HKL, PCWSTR, UINT);

static PCALLBACK_FN Table[USER32_CALLBACK_COUNT];
static PCALLBACK_FN *OldTable;
static PLOADEX pLoadKeyboardLayoutEx;

static HKL Replace, ReplacedBy, NestedLayout;
static PCWSTR NestedName;
static ULONG Changes;

static ULONG CountLayout(HKL hKL)
{
    HKL List[64];
    ULONG Index, Found = 0;
    int Count = GetKeyboardLayoutList(_countof(List), List);

    for (Index = 0; (int)Index < Count; Index++)
        Found += (List[Index] == hKL);
    return Found;
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_INPUTLANGCHANGE)
    {
        Changes++;
        if (Replace == (HKL)lParam)
        {
            Replace = NULL;
            ReplacedBy = pLoadKeyboardLayoutEx((HKL)lParam, L"00000410", KLF_NOTELLSHELL);
        }
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static HWND CreateFocusWindow(void)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"KbdLayoutReplaceClass";
    RegisterClassW(&wc);
    hWnd = CreateWindowExW(0, wc.lpszClassName, L"title", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, 10, 200, 100,
                           NULL, NULL, wc.hInstance, NULL);
    SetFocus(hWnd);
    return hWnd;
}

/* What works before still works: the old layout is active, others can be loaded and activated */
static void CheckLayouts(HKL Old, const char *Who)
{
    HKL German;

    German = LoadKeyboardLayoutW(L"00000407", KLF_ACTIVATE | KLF_NOTELLSHELL);
    ok(German != NULL, "%s: no layout, error %lu\n", Who, GetLastError());
    ok(GetKeyboardLayout(0) == German, "%s: layout %p, expected %p\n", Who, GetKeyboardLayout(0), German);
    ok(CountLayout(German) == 1, "%s: %lu times in the list\n", Who, CountLayout(German));
    /* z is where y is on the US keyboard */
    ok(MapVirtualKeyW('Z', MAPVK_VK_TO_VSC) == 0x15, "%s: the scan code of Z is %x\n", Who,
       MapVirtualKeyW('Z', MAPVK_VK_TO_VSC));
    ok(ActivateKeyboardLayout(Old, 0) == German, "%s: another layout was active\n", Who);
    ok(GetKeyboardLayout(0) == Old, "%s: layout %p, expected %p\n", Who, GetKeyboardLayout(0), Old);
    ok(UnloadKeyboardLayout(German), "%s: UnloadKeyboardLayout failed, error %lu\n", Who, GetLastError());
    ok(CountLayout(German) == 0, "%s: still in the list\n", Who);
}

START_TEST(KbdLayoutReplace)
{
    HKL Old = GetKeyboardLayout(0), Czech, French;
    HWND hWnd;

    pLoadKeyboardLayoutEx = (PLOADEX)GetProcAddress(GetModuleHandleW(L"user32.dll"), "LoadKeyboardLayoutEx");
    hWnd = CreateFocusWindow();

    CheckLayouts(Old, "first");

    if (pLoadKeyboardLayoutEx)
    {
        /* a layout which nobody uses is replaced */
        Czech = LoadKeyboardLayoutW(L"00000405", KLF_NOTELLSHELL);
        ok(CountLayout(Czech) == 1, "%lu times in the list\n", CountLayout(Czech));
        French = pLoadKeyboardLayoutEx(Czech, L"0000040c", KLF_ACTIVATE | KLF_NOTELLSHELL);
        ok(French != NULL, "error %lu\n", GetLastError());
        ok(CountLayout(Czech) == 0, "the replaced layout is still in the list\n");
        ok(CountLayout(French) == 1, "%lu times in the list\n", CountLayout(French));
        ok(GetKeyboardLayout(0) == French, "layout %p, expected %p\n", GetKeyboardLayout(0), French);
        ActivateKeyboardLayout(Old, 0);
        ok(UnloadKeyboardLayout(French), "error %lu\n", GetLastError());
    }
    CheckLayouts(Old, "again");
    DestroyWindow(hWnd);
}

static NTSTATUS NTAPI CharsetCallback(PVOID Arguments, ULONG Length)
{
    PCWSTR Name = NestedName;

    if (Name)
    {
        NestedName = NULL;
        NestedLayout = LoadKeyboardLayoutW(Name, KLF_NOTELLSHELL);
    }
    return OldTable[USER32_CALLBACK_GETCHARSETINFO](Arguments, Length);
}

START_TEST(KbdLayoutReplaceCallback)
{
    HKL Old = GetKeyboardLayout(0), Layout;
    HWND hWnd;
    ULONG Flags, Before;

    pLoadKeyboardLayoutEx = (PLOADEX)GetProcAddress(GetModuleHandleW(L"user32.dll"), "LoadKeyboardLayoutEx");
    if (!pLoadKeyboardLayoutEx)
    {
        skip("No LoadKeyboardLayoutEx\n");
        return;
    }
    hWnd = CreateFocusWindow();

    /* the layout is replaced while the window is told that it is activated */
    for (Flags = 0; Flags < 2; Flags++)
    {
        Layout = LoadKeyboardLayoutW(L"00000405", KLF_NOTELLSHELL);
        ok(Layout != NULL, "error %lu\n", GetLastError());
        Before = Changes;
        Replace = Layout;
        ReplacedBy = NULL;
        ok(ActivateKeyboardLayout(Layout, Flags ? KLF_SETFORPROCESS : 0) == Old, "another layout was active\n");
        ok(Changes > Before, "WM_INPUTLANGCHANGE was not sent\n");
        ok(ReplacedBy != NULL, "the layout was not replaced\n");
        ok(CountLayout(Layout) == 0, "the replaced layout is still in the list\n");
        ok(CountLayout(ReplacedBy) == 1, "%lu times in the list\n", CountLayout(ReplacedBy));
        /* the thread keeps the layout until it activates another one */
        ok(GetKeyboardLayout(0) == Layout, "layout %p, expected %p\n", GetKeyboardLayout(0), Layout);
        ok(VkKeyScanW(L'z') != -1, "no key for z\n");
        ok(ActivateKeyboardLayout(Old, Flags ? KLF_SETFORPROCESS : 0) == Layout, "another layout was active\n");
        ok(UnloadKeyboardLayout(ReplacedBy), "error %lu\n", GetLastError());
        CheckLayouts(Old, "replaced");
    }

    /* the same while the layout is loaded and activated in one call */
    Layout = LoadKeyboardLayoutW(L"0000040c", KLF_NOTELLSHELL);
    UnloadKeyboardLayout(Layout);
    Replace = Layout;
    ReplacedBy = NULL;
    ok(LoadKeyboardLayoutW(L"0000040c", KLF_ACTIVATE | KLF_NOTELLSHELL) == Layout, "error %lu\n", GetLastError());
    ok(ReplacedBy != NULL, "the layout was not replaced\n");
    ok(GetKeyboardLayout(0) == Layout, "layout %p, expected %p\n", GetKeyboardLayout(0), Layout);
    ActivateKeyboardLayout(Old, 0);
    UnloadKeyboardLayout(ReplacedBy);
    CheckLayouts(Old, "loaded");

    /* the layout is loaded by another call while it is loaded */
    OldTable = NtCurrentPeb()->KernelCallbackTable;
    CopyMemory(Table, OldTable, sizeof(Table));
    Table[USER32_CALLBACK_GETCHARSETINFO] = CharsetCallback;
    NtCurrentPeb()->KernelCallbackTable = Table;
    NestedName = L"00000419";
    NestedLayout = NULL;
    Layout = LoadKeyboardLayoutW(L"00000419", KLF_NOTELLSHELL);
    NtCurrentPeb()->KernelCallbackTable = OldTable;
    ok(Layout != NULL, "error %lu\n", GetLastError());
    ok(NestedLayout == Layout, "layout %p, in the callback %p\n", Layout, NestedLayout);
    ok(CountLayout(Layout) == 1, "%lu times in the list\n", CountLayout(Layout));
    ok(UnloadKeyboardLayout(Layout), "error %lu\n", GetLastError());
    ok(CountLayout(Layout) == 0, "%lu times in the list\n", CountLayout(Layout));
    CheckLayouts(Old, "nested");

    DestroyWindow(hWnd);
}

/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The form of a window procedure handle when USER handle slots have been used often
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A window procedure handle reads as 0xFFFF in its upper half, with nothing above 32 bits, however often the slot it
 * names has been used. A menu is created and destroyed until its slot has a generation of 0x8000 or more, and the
 * handle that is asked for next has to be in that very slot: the low words are compared. Each call is made on a class
 * of its own, so that the handle is made by it.
 */

#define IS_PROC_HANDLE(x) (((ULONG_PTR)(x) >> 16) == 0xFFFF)
/* Another process may be given the freed slot first; then it is tried again */
#define TRIES 4

/*
 * A freed slot is the next one handed out, so one menu made and destroyed over and over raises the generation of the
 * slot that the next object gets. The generation wraps below 0xFFFF, so every slot passes through the high half.
 * Returns the low word of the last menu, or 0.
 */
static WORD RaiseSlot(void)
{
    HMENU Menu;
    ULONG Round, Generation;

    for (Round = 0; Round < 0x40000; Round++)
    {
        Menu = CreateMenu();
        if (!Menu)
            break;
        Generation = HIWORD((ULONG_PTR)Menu);
        DestroyMenu(Menu);
        if (Generation >= 0x8000 && Generation < 0xFFF0)
            return LOWORD((ULONG_PTR)Menu);
    }
    return 0;
}

static LRESULT CALLBACK ProcW(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, Message, wParam, lParam);
}

static LRESULT CALLBACK ProcA(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcA(hwnd, Message, wParam, lParam);
}

static void CheckText(HWND hwnd, LONG_PTR Proc)
{
    WCHAR Text[16] = L"";

    CallWindowProcW((WNDPROC)Proc, hwnd, WM_GETTEXT, ARRAYSIZE(Text), (LPARAM)Text);
    ok(!wcscmp(Text, L"text"), "the handle %p called gives '%ls'\n", (PVOID)Proc, Text);
}

typedef enum { GET_WINDOW, SET_WINDOW, GET_CLASS, SET_CLASS } CALL;
static const char *const CallName[] = { "GetWindowLongPtrA", "SetWindowLongPtrA", "GetClassLongPtrA",
                                        "SetClassLongPtrA" };

static void Test(CALL Call)
{
    WNDCLASSW wc = { 0 };
    WCHAR Name[40];
    LONG_PTR Proc = 0;
    WORD Slot = 0;
    HWND hwnd = NULL;
    ULONG Try;

    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = ProcW;
    wc.lpszClassName = Name;
    for (Try = 0; Try < TRIES; Try++)
    {
        wsprintfW(Name, L"CallProcHandle%u_%lu", Call, Try);
        ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
        hwnd = CreateWindowExW(0, Name, L"text", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
        ok(hwnd != NULL, "no window, error %lu\n", GetLastError());

        Slot = RaiseSlot();
        switch (Call)
        {
            case GET_WINDOW: Proc = GetWindowLongPtrA(hwnd, GWLP_WNDPROC); break;
            case SET_WINDOW: Proc = SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)ProcA); break;
            case GET_CLASS: Proc = GetClassLongPtrA(hwnd, GCLP_WNDPROC); break;
            case SET_CLASS: Proc = SetClassLongPtrA(hwnd, GCLP_WNDPROC, (LONG_PTR)ProcA); break;
        }
        if (Slot && LOWORD(Proc) == Slot)
            break;
        DestroyWindow(hwnd);
        UnregisterClassW(Name, wc.hInstance);
        hwnd = NULL;
    }

    ok(hwnd != NULL, "%s: the handle never came from the raised slot %04x (%p)\n", CallName[Call], Slot, (PVOID)Proc);
    if (!hwnd)
        return;
    ok(IS_PROC_HANDLE(Proc), "%s returned %p\n", CallName[Call], (PVOID)Proc);

    /* The handle calls, and given back it selects, the procedure it stands for */
    CheckText(hwnd, Proc);
    if (Call == SET_WINDOW)
    {
        SetWindowLongPtrA(hwnd, GWLP_WNDPROC, Proc);
        CheckText(hwnd, GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    }

    DestroyWindow(hwnd);
    UnregisterClassW(Name, wc.hInstance);
}

START_TEST(CallProcHandle)
{
    Test(GET_WINDOW);
    Test(SET_WINDOW);
    Test(GET_CLASS);
    Test(SET_CLASS);
}

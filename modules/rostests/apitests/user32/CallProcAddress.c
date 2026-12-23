/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Window procedures and call procedure handles: a procedure whose address has bits 16 to 31 all set
 *              is called, and a handle still is one
 */

#include "precomp.h"

#define ANSI_ANSWER 0x1234
#define HIGH_ANSWER 0x5678

static LRESULT CALLBACK AnsiProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_USER)
        return ANSI_ANSWER;
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK OtherProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND CreateTestWindow(LPCWSTR Class)
{
    return CreateWindowExW(0, Class, L"", 0, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

/* The handle a program gets for a procedure of the other character set */
static void TestHandles(void)
{
    WNDCLASSA Class = { 0 };
    ULONG_PTR Handle, ClassHandle, Forms[2];
    HWND hwnd, Second;
    LRESULT Result;
    UINT i;

    Class.lpfnWndProc = AnsiProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = "CallProcHandleTest";
    ok(RegisterClassA(&Class) != 0, "RegisterClassA failed (%lu)\n", GetLastError());
    hwnd = CreateTestWindow(L"CallProcHandleTest");
    ok(hwnd != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());

    Handle = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    ok(((Handle >> 16) & 0xFFFF) == 0xFFFF, "GetWindowLongPtrW returned %p\n", (void *)Handle);
    Result = CallWindowProcW((WNDPROC)Handle, hwnd, WM_USER, 0, 0);
    ok(Result == ANSI_ANSWER, "CallWindowProcW returned %Ix\n", Result);
    Result = CallWindowProcA((WNDPROC)Handle, hwnd, WM_USER, 0, 0);
    ok(Result == ANSI_ANSWER, "CallWindowProcA returned %Ix\n", Result);
    ClassHandle = GetClassLongPtrW(hwnd, GCLP_WNDPROC);
    ok(((ClassHandle >> 16) & 0xFFFF) == 0xFFFF, "GetClassLongPtrW returned %p\n", (void *)ClassHandle);

    /* a program may keep a handle in 32 bits: it works zero-extended and sign-extended */
    Forms[0] = (ULONG_PTR)(ULONG)Handle;
    Forms[1] = (ULONG_PTR)(LONG_PTR)(LONG)Handle;
    for (i = 0; i < ARRAYSIZE(Forms); i++)
    {
        Result = CallWindowProcW((WNDPROC)Forms[i], hwnd, WM_USER, 0, 0);
        ok(Result == ANSI_ANSWER, "CallWindowProcW of %p returned %Ix\n", (void *)Forms[i], Result);

        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)OtherProc);
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)Forms[i]);
        Result = SendMessageW(hwnd, WM_USER, 0, 0);
        ok(Result == ANSI_ANSWER, "after SetWindowLongPtrW of %p: %Ix\n", (void *)Forms[i], Result);
    }

    Forms[0] = (ULONG_PTR)(ULONG)ClassHandle;
    Forms[1] = (ULONG_PTR)(LONG_PTR)(LONG)ClassHandle;
    for (i = 0; i < ARRAYSIZE(Forms); i++)
    {
        SetClassLongPtrW(hwnd, GCLP_WNDPROC, (LONG_PTR)OtherProc);
        SetClassLongPtrW(hwnd, GCLP_WNDPROC, (LONG_PTR)Forms[i]);
        Second = CreateTestWindow(L"CallProcHandleTest");
        ok(Second != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
        Result = SendMessageW(Second, WM_USER, 0, 0);
        ok(Result == ANSI_ANSWER, "a window after SetClassLongPtrW of %p: %Ix\n", (void *)Forms[i], Result);
        DestroyWindow(Second);
    }

    DestroyWindow(hwnd);
    UnregisterClassA("CallProcHandleTest", GetModuleHandleW(NULL));
}

#ifdef _M_AMD64

static LRESULT CALLBACK HighProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_USER)
        return HIGH_ANSWER;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static INT_PTR CALLBACK HighDialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_USER)
    {
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, HIGH_ANSWER);
        return TRUE;
    }
    return FALSE;
}

/* A jump to Target at an address whose bits 16 to 31 are all set */
static void *CreateHighStub(ULONG_PTR Target)
{
    ULONG_PTR Upper;
    BYTE *Code = NULL;

    for (Upper = 1; Upper < 256 && !Code; Upper++)
        Code = VirtualAlloc((void *)((Upper << 32) | 0xFFFF0000), 0x1000, MEM_RESERVE | MEM_COMMIT,
                            PAGE_EXECUTE_READWRITE);
    if (!Code)
        return NULL;

    /* mov rax, Target; jmp rax */
    Code[0] = 0x48;
    Code[1] = 0xB8;
    memcpy(Code + 2, &Target, sizeof(Target));
    Code[10] = 0xFF;
    Code[11] = 0xE0;
    FlushInstructionCache(GetCurrentProcess(), Code, 12);
    return Code;
}

static void TestHighDialog(void)
{
    static const struct
    {
        DLGTEMPLATE Template;
        WORD Menu, Class, Title;
    } Dialog = { { WS_POPUP, 0, 0, 0, 0, 10, 10 }, 0, 0, 0 };
    DLGPROC High = (DLGPROC)CreateHighStub((ULONG_PTR)HighDialogProc);
    LRESULT Result;
    HWND hwnd;

    if (!High)
    {
        skip("no address with bits 16 to 31 set is free\n");
        return;
    }

    hwnd = CreateDialogIndirectParamW(GetModuleHandleW(NULL), &Dialog.Template, NULL, High, 0);
    ok(hwnd != NULL, "CreateDialogIndirectParamW failed (%lu)\n", GetLastError());
    Result = SendMessageW(hwnd, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "a dialog with the procedure %p answered %Ix\n", High, Result);
    DestroyWindow(hwnd);
    VirtualFree((void *)High, 0, MEM_RELEASE);
}

static void TestHighAddress(void)
{
    WNDPROC High = (WNDPROC)CreateHighStub((ULONG_PTR)HighProc);
    WNDCLASSW Class = { 0 };
    LRESULT Result;
    HWND hwnd, Second;

    if (!High)
    {
        skip("no address with bits 16 to 31 set is free\n");
        return;
    }

    Class.lpfnWndProc = OtherProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"HighProcTest";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed (%lu)\n", GetLastError());
    hwnd = CreateTestWindow(L"HighProcTest");
    ok(hwnd != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());

    Result = CallWindowProcW(High, hwnd, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "CallWindowProcW of %p returned %Ix\n", High, Result);
    Result = CallWindowProcA(High, hwnd, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "CallWindowProcA of %p returned %Ix\n", High, Result);

    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)High);
    ok(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == (LONG_PTR)High, "GetWindowLongPtrW returned %p\n",
       (void *)GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    Result = SendMessageW(hwnd, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "a subclassed window answered %Ix\n", Result);
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)OtherProc);

    /* a window takes the procedure its class has when it is created */
    SetClassLongPtrW(hwnd, GCLP_WNDPROC, (LONG_PTR)High);
    Second = CreateTestWindow(L"HighProcTest");
    ok(Second != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
    Result = SendMessageW(Second, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "a window after SetClassLongPtrW answered %Ix\n", Result);
    DestroyWindow(Second);
    DestroyWindow(hwnd);
    ok(UnregisterClassW(L"HighProcTest", Class.hInstance), "UnregisterClassW failed (%lu)\n", GetLastError());

    Class.lpfnWndProc = High;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed (%lu)\n", GetLastError());
    hwnd = CreateTestWindow(L"HighProcTest");
    ok(hwnd != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
    Result = SendMessageW(hwnd, WM_USER, 0, 0);
    ok(Result == HIGH_ANSWER, "a window of a class registered with it answered %Ix\n", Result);
    DestroyWindow(hwnd);
    UnregisterClassW(L"HighProcTest", Class.hInstance);

    VirtualFree((void *)High, 0, MEM_RELEASE);
}

#endif

START_TEST(CallProcAddress)
{
    TestHandles();
#ifdef _M_AMD64
    TestHighAddress();
    TestHighDialog();
#else
    skip("the high address rows are for amd64\n");
#endif
}

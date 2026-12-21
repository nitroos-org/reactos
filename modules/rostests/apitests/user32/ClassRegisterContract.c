/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RegisterClassEx with valid arguments: no instance, the class atom as the class name, the kinds of menu
 *              name, a class with extra bytes; and the arguments that RegisterClassEx itself refuses.
 */

#include "precomp.h"

#define ATOM_NAME(a) ((LPCWSTR)(ULONG_PTR)(WORD)(a))

static LRESULT CALLBACK ClassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL Found(HINSTANCE hInst, LPCWSTR Name)
{
    WNDCLASSEXW info = { sizeof(info) };

    return GetClassInfoExW(hInst, Name, &info) != 0;
}

static void test_no_instance(void)
{
    static const WCHAR nameW[] = L"ClassRegContractNoInst";
    static const char nameA[] = "ClassRegContractNoInstA";
    WNDCLASSEXW wc = { sizeof(wc) };
    WNDCLASSEXA wca = { sizeof(wca) };
    WNDCLASSEXW info = { sizeof(info) };
    HINSTANCE self = GetModuleHandleW(NULL);
    ATOM atom;

    wc.lpfnWndProc = ClassProc;
    wc.lpszClassName = nameW;
    atom = RegisterClassExW(&wc);
    ok(atom != 0, "RegisterClassExW without an instance failed, error %lu\n", GetLastError());
    ok(Found(self, nameW), "class registered without an instance is not found for the module of the program\n");
    if (GetClassInfoExW(self, nameW, &info))
        ok(info.lpfnWndProc == ClassProc, "window procedure %p\n", info.lpfnWndProc);
    ok(UnregisterClassW(nameW, self), "UnregisterClassW failed, error %lu\n", GetLastError());

    wca.lpfnWndProc = ClassProc;
    wca.lpszClassName = nameA;
    atom = RegisterClassExA(&wca);
    ok(atom != 0, "RegisterClassExA without an instance failed, error %lu\n", GetLastError());
    ok(GetClassInfoExA(self, nameA, &wca) != 0, "ANSI class registered without an instance is not found\n");
    ok(UnregisterClassA(nameA, self), "UnregisterClassA failed, error %lu\n", GetLastError());
}

/* A class registered by name is referred to by the atom that RegisterClassEx returned */
static void test_class_atom(void)
{
    static const WCHAR name[] = L"ClassRegContractByClassAtom";
    WNDCLASSEXW wc = { sizeof(wc) }, info = { sizeof(info) };
    HINSTANCE self = GetModuleHandleW(NULL);
    WCHAR buffer[64];
    HWND hwnd;
    ATOM atom;

    wc.hInstance = self;
    wc.lpfnWndProc = ClassProc;
    wc.lpszClassName = name;
    atom = RegisterClassExW(&wc);
    ok(atom != 0, "RegisterClassExW failed, error %lu\n", GetLastError());
    if (!atom)
        return;

    ok(GetClassInfoExW(self, ATOM_NAME(atom), &info) != 0, "class is not found by its atom, error %lu\n", GetLastError());
    ok(info.lpfnWndProc == ClassProc, "window procedure %p\n", info.lpfnWndProc);

    hwnd = CreateWindowExW(0, ATOM_NAME(atom), L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, self, NULL);
    ok(hwnd != NULL, "no window of the class given by its atom, error %lu\n", GetLastError());
    if (hwnd)
    {
        ok(GetClassNameW(hwnd, buffer, ARRAYSIZE(buffer)) == (int)wcslen(name), "class name length\n");
        ok(!wcscmp(buffer, name), "class name %ls\n", buffer);
        DestroyWindow(hwnd);
    }

    ok(UnregisterClassW(ATOM_NAME(atom), self), "UnregisterClassW by the atom failed, error %lu\n", GetLastError());
    ok(!Found(self, name), "class still exists after it was unregistered by its atom\n");
}

static void test_menu_names(void)
{
    static const WCHAR classes[][32] = { L"ClassRegContractMenuNone", L"ClassRegContractMenuId",
                                         L"ClassRegContractMenuEmpty", L"ClassRegContractMenuText" };
    LPCWSTR menus[] = { NULL, MAKEINTRESOURCEW(7), L"", L"ClassRegContractMenu" };
    HINSTANCE self = GetModuleHandleW(NULL);
    int i;

    for (i = 0; i < 4; i++)
    {
        WNDCLASSEXW wc = { sizeof(wc) };

        wc.hInstance = self;
        wc.lpfnWndProc = ClassProc;
        wc.lpszClassName = classes[i];
        wc.lpszMenuName = menus[i];
        ok(RegisterClassExW(&wc) != 0, "menu name %d: RegisterClassExW failed, error %lu\n", i, GetLastError());
        ok(Found(self, classes[i]), "menu name %d: class not found\n", i);
        ok(UnregisterClassW(classes[i], self), "menu name %d: UnregisterClassW failed\n", i);
    }
}

static void test_extra_and_duplicate(void)
{
    static const WCHAR nameW[] = L"ClassRegContractExtra";
    WNDCLASSEXW wc = { sizeof(wc) };
    HINSTANCE self = GetModuleHandleW(NULL);
    HWND hwnd;
    ATOM atom;

    wc.hInstance = self;
    wc.lpfnWndProc = ClassProc;
    wc.lpszClassName = nameW;
    wc.cbClsExtra = 16;
    wc.cbWndExtra = 8;
    atom = RegisterClassExW(&wc);
    ok(atom != 0, "RegisterClassExW with extra bytes failed, error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(&wc) == 0, "second registration of the same class succeeded\n");
    ok(GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "error %lu\n", GetLastError());

    hwnd = CreateWindowExW(0, nameW, L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, self, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (hwnd)
    {
        ok(SetClassLongPtrW(hwnd, 8, 0x1234) == 0, "extra class bytes of a new class are not zero\n");
        ok(GetClassLongPtrW(hwnd, 8) == 0x1234, "extra class bytes\n");
        ok(SetWindowLongPtrW(hwnd, 0, 0x5678) == 0, "extra window bytes of a new window are not zero\n");
        DestroyWindow(hwnd);
    }
    ok(UnregisterClassW(nameW, self), "UnregisterClassW failed, error %lu\n", GetLastError());
}

static void test_refused_by_user32(void)
{
    static const WCHAR nameW[] = L"ClassRegContractRefused";
    HINSTANCE self = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;

    /* the size of the structure */
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc) - 1;
    wc.hInstance = self;
    wc.lpfnWndProc = ClassProc;
    wc.lpszClassName = nameW;
    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(&wc) == 0, "a wrong cbSize was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    ok(!Found(self, nameW), "class of a refused registration exists\n");

    /* no class name */
    wc.cbSize = sizeof(wc);
    wc.lpszClassName = NULL;
    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(&wc) == 0, "a NULL class name was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());

    /* negative extra byte counts */
    wc.lpszClassName = nameW;
    wc.cbClsExtra = -1;
    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(&wc) == 0, "a negative cbClsExtra was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    wc.cbClsExtra = 0;
    wc.cbWndExtra = -1;
    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(&wc) == 0, "a negative cbWndExtra was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    ok(!Found(self, nameW), "class of a refused registration exists\n");

    /* a NULL structure */
    SetLastError(0xdeadbeef);
    ok(RegisterClassExW(NULL) == 0, "a NULL structure was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
}

START_TEST(ClassRegisterContract)
{
    test_no_instance();
    test_class_atom();
    test_menu_names();
    test_extra_and_duplicate();
    test_refused_by_user32();
}

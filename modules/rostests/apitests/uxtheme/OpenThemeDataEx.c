/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for OpenThemeDataEx (exported by name)
 */

#include <apitest.h>
#include <stdio.h>
#include <windows.h>
#include <uxtheme.h>

typedef HTHEME (WINAPI *POPENTHEMEDATAEX)(HWND, LPCWSTR, DWORD);

START_TEST(OpenThemeDataEx)
{
    HMODULE hUxTheme = GetModuleHandleW(L"uxtheme.dll");
    POPENTHEMEDATAEX pOpenThemeDataEx;
    HWND hWnd;
    HTHEME hTheme, hThemeEx;

    pOpenThemeDataEx = (POPENTHEMEDATAEX)GetProcAddress(hUxTheme, "OpenThemeDataEx");
    ok(pOpenThemeDataEx != NULL, "OpenThemeDataEx is not exported by name\n");
    if (!pOpenThemeDataEx)
        return;
    ok(pOpenThemeDataEx == (POPENTHEMEDATAEX)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(61)),
       "Ordinal 61 is not OpenThemeDataEx\n");

    hWnd = CreateWindowExW(0, L"BUTTON", L"x", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed\n");

    /* Invalid arguments, independent of the visual style state */
    SetLastError(0xdeadbeef);
    hThemeEx = pOpenThemeDataEx(hWnd, NULL, 0);
    ok(hThemeEx == NULL, "Expected NULL, got %p\n", hThemeEx);
    ok(GetLastError() == E_POINTER, "Expected E_POINTER, got 0x%lx\n", GetLastError());

    SetLastError(0xdeadbeef);
    hThemeEx = pOpenThemeDataEx((HWND)(ULONG_PTR)0x1234, L"Button", 0);
    ok(hThemeEx == NULL, "Expected NULL, got %p\n", hThemeEx);
    ok(GetLastError() == ERROR_INVALID_HANDLE, "Expected ERROR_INVALID_HANDLE, got 0x%lx\n", GetLastError());

    /* Unknown class */
    SetLastError(0xdeadbeef);
    hThemeEx = pOpenThemeDataEx(hWnd, L"K29NoSuchClass", 0);
    ok(hThemeEx == NULL, "Expected NULL, got %p\n", hThemeEx);
    ok(GetLastError() == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "Expected 0x80070490, got 0x%lx\n", GetLastError());

    /* With an active visual style the same class gives a handle with every flags value */
    hTheme = OpenThemeData(hWnd, L"Button");
    if (hTheme)
    {
        CloseThemeData(hTheme);
        SetLastError(0xdeadbeef);
        hThemeEx = pOpenThemeDataEx(hWnd, L"Button", 0);
        ok(hThemeEx != NULL, "Expected a theme handle\n");
        ok(GetLastError() == ERROR_SUCCESS, "Expected success, got 0x%lx\n", GetLastError());
        if (hThemeEx) CloseThemeData(hThemeEx);
        hThemeEx = pOpenThemeDataEx(NULL, L"Button", 0);
        ok(hThemeEx != NULL, "Expected a theme handle for a NULL window\n");
        if (hThemeEx) CloseThemeData(hThemeEx);
        hThemeEx = pOpenThemeDataEx(hWnd, L"Button", 1);
        ok(hThemeEx != NULL, "Expected a theme handle for flags 1\n");
        if (hThemeEx) CloseThemeData(hThemeEx);
        hThemeEx = pOpenThemeDataEx(hWnd, L"Window", 2);
        ok(hThemeEx != NULL, "Expected a theme handle for OTD_NONCLIENT\n");
        if (hThemeEx) CloseThemeData(hThemeEx);
        hThemeEx = pOpenThemeDataEx(hWnd, L"Button", 0x80);
        ok(hThemeEx != NULL, "Expected a theme handle for unknown flags\n");
        if (hThemeEx) CloseThemeData(hThemeEx);
        hThemeEx = pOpenThemeDataEx(hWnd, L"Button;Edit", 0);
        ok(hThemeEx != NULL, "Expected a theme handle for a class list\n");
        if (hThemeEx) CloseThemeData(hThemeEx);

        SetLastError(0xdeadbeef);
        hThemeEx = pOpenThemeDataEx(hWnd, L"", 0);
        ok(hThemeEx == NULL, "Expected NULL, got %p\n", hThemeEx);
        ok(GetLastError() == E_INVALIDARG, "Expected E_INVALIDARG, got 0x%lx\n", GetLastError());
    }
    else
    {
        skip("No visual style active\n");
    }

    DestroyWindow(hWnd);
}

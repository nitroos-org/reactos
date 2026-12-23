/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A string argument is a string wherever in memory it is
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A number (an atom, a resource ID, a character) is passed in a string argument as a pointer value of at most
 * 0xFFFF. A string whose address merely has zeroes in bits 16 to 31, as 0x00000001`00001000 has, is a string.
 * 64-bit only: a 32-bit process has no such address.
 */

#include "precomp.h"

#ifdef _WIN64
static void TestProps(HWND hwnd, PWSTR NameW, PSTR NameA)
{
    wcscpy(NameW, L"HighAddressPropW");
    ok(SetPropW(hwnd, NameW, (HANDLE)1), "SetPropW failed (%lu)\n", GetLastError());
    ok(GetPropW(hwnd, L"HighAddressPropW") == (HANDLE)1, "the property set by a high name is not there\n");
    ok(GetPropW(hwnd, NameW) == (HANDLE)1, "GetPropW by the high name failed\n");
    ok(RemovePropW(hwnd, NameW) == (HANDLE)1, "RemovePropW by the high name failed\n");
    ok(GetPropW(hwnd, L"HighAddressPropW") == NULL, "the property is still there\n");

    strcpy(NameA, "HighAddressPropA");
    ok(SetPropA(hwnd, NameA, (HANDLE)2), "SetPropA failed (%lu)\n", GetLastError());
    ok(GetPropA(hwnd, "HighAddressPropA") == (HANDLE)2, "the property set by a high name is not there\n");
    ok(GetPropA(hwnd, NameA) == (HANDLE)2, "GetPropA by the high name failed\n");
    ok(RemovePropA(hwnd, NameA) == (HANDLE)2, "RemovePropA by the high name failed\n");
    ok(GetPropA(hwnd, "HighAddressPropA") == NULL, "the property is still there\n");
}

static void TestCase(PWSTR StringW, PSTR StringA)
{
    wcscpy(StringW, L"MiXed");
    ok(CharUpperW(StringW) == StringW, "CharUpperW did not return the string\n");
    ok(!wcscmp(StringW, L"MIXED"), "CharUpperW: %S\n", StringW);
    ok(CharLowerW(StringW) == StringW, "CharLowerW did not return the string\n");
    ok(!wcscmp(StringW, L"mixed"), "CharLowerW: %S\n", StringW);

    strcpy(StringA, "MiXed");
    ok(CharUpperA(StringA) == StringA, "CharUpperA did not return the string\n");
    ok(!strcmp(StringA, "MIXED"), "CharUpperA: %s\n", StringA);
    ok(CharLowerA(StringA) == StringA, "CharLowerA did not return the string\n");
    ok(!strcmp(StringA, "mixed"), "CharLowerA: %s\n", StringA);
}

static void TestTitle(HWND hwnd, PWSTR TitleW, PSTR TitleA)
{
    CREATESTRUCTW CreateW = { 0 };
    CREATESTRUCTA CreateA = { 0 };
    WCHAR BufferW[32] = L"";
    char BufferA[32] = "";

    wcscpy(TitleW, L"high title W");
    CreateW.lpszName = TitleW;
    DefWindowProcW(hwnd, WM_NCCREATE, 0, (LPARAM)&CreateW);
    GetWindowTextW(hwnd, BufferW, _countof(BufferW));
    ok(!wcscmp(BufferW, L"high title W"), "title %S\n", BufferW);

    strcpy(TitleA, "high title A");
    CreateA.lpszName = TitleA;
    DefWindowProcA(hwnd, WM_NCCREATE, 0, (LPARAM)&CreateA);
    GetWindowTextA(hwnd, BufferA, _countof(BufferA));
    ok(!strcmp(BufferA, "high title A"), "title %s\n", BufferA);
}
#endif

START_TEST(HighStringAddress)
{
#ifdef _WIN64
    PBYTE Base = NULL;
    ULONG_PTR Address;
    HWND hwnd;

    /* a multiple of 4 GB that is free */
    for (Address = 0x100000000; !Base && Address < 0x10000000000; Address += 0x100000000)
        Base = VirtualAlloc((PVOID)Address, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Base)
    {
        skip("no free address at a multiple of 4 GB\n");
        return;
    }

    hwnd = CreateWindowExW(0, L"STATIC", L"low title", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
    if (hwnd)
    {
        TestProps(hwnd, (PWSTR)(Base + 0x1000), (PSTR)(Base + 0x2000));
        TestTitle(hwnd, (PWSTR)(Base + 0x3000), (PSTR)(Base + 0x4000));
        DestroyWindow(hwnd);
    }
    TestCase((PWSTR)(Base + 0x5000), (PSTR)(Base + 0x6000));

    VirtualFree(Base, 0, MEM_RELEASE);
#else
    skip("64-bit only\n");
#endif
}

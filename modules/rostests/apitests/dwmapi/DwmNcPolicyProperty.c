/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DWMWA_NCRENDERING_POLICY of a window is not one of its window properties
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A window property is an atom and a handle value. An application reads its own properties by atoms of the
 * global atom table, and takes a value that is there for its own: often a pointer. Whatever the system keeps for
 * a window must not answer to any atom, by GetProp or EnumProps, and SetProp and RemoveProp must not change it.
 */

#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define DWMWA_NCRENDERING_ENABLED_ 1
#define DWMWA_NCRENDERING_POLICY_ 2
#define NAMES 512

static HRESULT (WINAPI *pDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
static HRESULT (WINAPI *pDwmGetWindowAttribute)(HWND, DWORD, PVOID, DWORD);

static DWORD nc_enabled(HWND hwnd)
{
    DWORD value = 0xdeadbeef;
    HRESULT hr = pDwmGetWindowAttribute(hwnd, DWMWA_NCRENDERING_ENABLED_, &value, sizeof(value));

    return hr == S_OK ? value : 0xdeadbeef;
}

static HRESULT set_policy(HWND hwnd, DWORD policy)
{
    return pDwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY_, &policy, sizeof(policy));
}

static BOOL CALLBACK count_prop(HWND hwnd, LPWSTR name, HANDLE data, ULONG_PTR param)
{
    (*(UINT *)param)++;
    return TRUE;
}

static UINT count_props(HWND hwnd)
{
    UINT count = 0;

    EnumPropsExW(hwnd, count_prop, (LPARAM)&count);
    return count;
}

/* RemoveProp, SetProp and RemoveProp by one atom leave the rendering of the window off */
static BOOL atom_leaves_policy(HWND hwnd, ATOM atom)
{
    LPCWSTR prop = (LPCWSTR)MAKEINTATOM(atom);
    BOOL kept;

    RemovePropW(hwnd, prop);
    kept = nc_enabled(hwnd) == FALSE;
    SetPropW(hwnd, prop, (HANDLE)(ULONG_PTR)2);
    kept = kept && nc_enabled(hwnd) == FALSE;
    RemovePropW(hwnd, prop);
    return kept && nc_enabled(hwnd) == FALSE;
}

static void test_property_functions(HWND hwnd)
{
    static ATOM atoms[NAMES];
    WCHAR name[32];
    UINT i, before, added = 0, read = 0, changed = 0;
    UINT first_read = 0, first_changed = 0;

    before = count_props(hwnd);
    ok(set_policy(hwnd, 1 /* DWMNCRP_DISABLED */) == S_OK, "DwmSetWindowAttribute failed\n");
    ok(nc_enabled(hwnd) == FALSE, "NCRENDERING_ENABLED %lu\n", nc_enabled(hwnd));
    ok(count_props(hwnd) == before, "EnumPropsEx: %u properties, %u before the policy was set\n",
       count_props(hwnd), before);

    /* The window has no property of this program: every name reads as nothing */
    for (i = 0; i < NAMES; i++)
    {
        wsprintfW(name, L"DwmNcPolicyProperty%u", i);
        atoms[i] = GlobalAddAtomW(name);
        if (!atoms[i])
            break;
        added++;
        if (GetPropW(hwnd, name) != NULL && !read++)
            first_read = atoms[i];
        if (!atom_leaves_policy(hwnd, atoms[i]) && !changed++)
            first_changed = atoms[i];
    }
    ok(added == NAMES, "only %u global atoms were added\n", added);
    ok(!read, "GetPropW reads a value by %u names, first by atom %04x\n", read, first_read);
    ok(!changed, "the policy changed by %u global atoms, first %04x\n", changed, first_changed);
    for (i = 0; i < added; i++)
        GlobalDeleteAtom(atoms[i]);

    /* Any integer atom a program may have or guess, also one of another atom table */
    read = changed = 0;
    for (i = MAXINTATOM; i <= 0xFFFF; i++)
    {
        if (GetPropW(hwnd, (LPCWSTR)MAKEINTATOM(i)) != NULL)
        {
            if (!read++)
                first_read = i;
        }
        if (!atom_leaves_policy(hwnd, (ATOM)i) && !changed++)
            first_changed = i;
    }
    ok(!read, "GetPropW reads a value by %u atoms, first %04x\n", read, first_read);
    ok(!changed, "the policy changed by %u atoms, first %04x\n", changed, first_changed);
    ok(count_props(hwnd) == before, "EnumPropsEx: %u properties, %u before\n", count_props(hwnd), before);

    ok(set_policy(hwnd, 0 /* DWMNCRP_USEWINDOWSTYLE */) == S_OK, "DwmSetWindowAttribute failed\n");
    ok(nc_enabled(hwnd) == TRUE, "NCRENDERING_ENABLED %lu\n", nc_enabled(hwnd));
}

/* The policy of a window of another process can be set, as a property of it can */
static void test_other_process(HWND hwnd, char **argv)
{
    char cmd[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    BOOL ret;

    sprintf(cmd, "\"%s\" %s child %lx", argv[0], argv[1], (unsigned long)(ULONG_PTR)hwnd);
    ret = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "CreateProcess failed, error %lu\n", GetLastError());
    if (!ret)
        return;
    winetest_wait_child_process(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ok(nc_enabled(hwnd) == FALSE, "NCRENDERING_ENABLED %lu after the other process\n", nc_enabled(hwnd));
}

START_TEST(DwmNcPolicyProperty)
{
    HMODULE dwmapi = LoadLibraryW(L"dwmapi.dll");
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HWND hwnd;

    if (dwmapi)
    {
        pDwmSetWindowAttribute = (void *)GetProcAddress(dwmapi, "DwmSetWindowAttribute");
        pDwmGetWindowAttribute = (void *)GetProcAddress(dwmapi, "DwmGetWindowAttribute");
    }
    if (!pDwmSetWindowAttribute || !pDwmGetWindowAttribute)
    {
        skip("no dwmapi\n");
        return;
    }

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        hwnd = (HWND)(ULONG_PTR)strtoul(argv[3], NULL, 16);
        ok(set_policy(hwnd, 1) == S_OK, "DwmSetWindowAttribute on another process's window failed\n");
        return;
    }

    hwnd = CreateWindowExW(0, L"static", L"DwmNcPolicyProperty", WS_OVERLAPPEDWINDOW,
                           10, 10, 300, 200, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    test_property_functions(hwnd);
    test_other_process(hwnd, argv);

    DestroyWindow(hwnd);
}

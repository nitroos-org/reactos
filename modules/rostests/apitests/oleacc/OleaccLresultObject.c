/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LresultFromObject / ObjectFromLresult: an object handed over in the same process (twice) and by the
 *              window of another process answering WM_GETOBJECT
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <oleacc.h>
#include <oleauto.h>

static const WCHAR g_className[] = L"OleaccLresultObjectHost";
static BOOL g_isChild;

static LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_GETOBJECT && (LONG)lp == OBJID_CLIENT)
    {
        IAccessible *Acc = NULL;
        LRESULT Ret = 0;

        if (CreateStdAccessibleObject(hwnd, OBJID_CLIENT, &IID_IAccessible, (void **)&Acc) == S_OK)
        {
            Ret = LresultFromObject(&IID_IAccessible, wp, (IUnknown *)Acc);
            IAccessible_Release(Acc);
        }
        return Ret;
    }
    if (msg == WM_DESTROY && g_isChild)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND MakeHost(void)
{
    WNDCLASSW Cls = { 0 };

    Cls.lpfnWndProc = HostProc;
    Cls.hInstance = GetModuleHandleW(NULL);
    Cls.lpszClassName = g_className;
    RegisterClassW(&Cls);
    return CreateWindowExW(0, g_className, L"host", WS_OVERLAPPEDWINDOW, 0, 0, 200, 150, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static void CheckClientObject(LRESULT Lres, const char *Name)
{
    IAccessible *Acc = NULL;
    VARIANT Self, Role;
    HRESULT hr;

    ok(Lres > 0, "%s: LRESULT %Id\n", Name, Lres);
    if (Lres <= 0)
        return;
    hr = ObjectFromLresult(Lres, &IID_IAccessible, 0, (void **)&Acc);
    ok(hr == S_OK, "%s: ObjectFromLresult %08lx\n", Name, hr);
    if (!Acc)
        return;
    V_VT(&Self) = VT_I4;
    V_I4(&Self) = CHILDID_SELF;
    VariantInit(&Role);
    hr = IAccessible_get_accRole(Acc, Self, &Role);
    ok(hr == S_OK && V_VT(&Role) == VT_I4 && V_I4(&Role) == ROLE_SYSTEM_CLIENT,
       "%s: get_accRole %08lx, vt %u, role %ld\n", Name, hr, V_VT(&Role), V_VT(&Role) == VT_I4 ? V_I4(&Role) : -1);
    IAccessible_Release(Acc);
}

static void TestSameProcess(HWND Host)
{
    IAccessible *Acc = NULL;
    HRESULT hr;
    int i;

    hr = CreateStdAccessibleObject(Host, OBJID_CLIENT, &IID_IAccessible, (void **)&Acc);
    ok(hr == S_OK, "CreateStdAccessibleObject: %08lx\n", hr);
    if (!Acc)
        return;
    for (i = 0; i < 2; i++)
        CheckClientObject(LresultFromObject(&IID_IAccessible, 0, (IUnknown *)Acc), "same process");
    IAccessible_Release(Acc);

    /* through the window procedure, as a client asks for it */
    CheckClientObject(SendMessageW(Host, WM_GETOBJECT, 0, OBJID_CLIENT), "same process, WM_GETOBJECT");
}

/* child: OleaccLresultObject child FILE: a window that answers WM_GETOBJECT; its handle goes to FILE */
static int RunChild(const char *Path)
{
    FILE *Out;
    HWND Host;
    MSG Msg;

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)))
        return 2;
    Host = MakeHost();
    if (!Host)
        return 3;
    Out = fopen(Path, "w");
    if (!Out)
        return 4;
    fprintf(Out, "%Iu\n", (ULONG_PTR)Host);
    fclose(Out);
    SetTimer(Host, 1, 60000, NULL);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_TIMER)
            DestroyWindow(Host);
        DispatchMessageW(&Msg);
    }
    CoUninitialize();
    return 0;
}

static void TestOtherProcess(void)
{
    char Exe[MAX_PATH], Path[MAX_PATH], Cmd[MAX_PATH * 3];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    ULONG_PTR Value = 0;
    DWORD_PTR Lres = 0;
    DWORD ExitCode = 99;
    HWND Host = NULL;
    FILE *In;
    int i;

    GetTempPathA(MAX_PATH, Path);
    sprintf(Path + strlen(Path), "lresobj-%lu.txt", GetCurrentProcessId());
    DeleteFileA(Path);
    GetModuleFileNameA(NULL, Exe, MAX_PATH);
    sprintf(Cmd, "\"%s\" OleaccLresultObject child \"%s\"", Exe, Path);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        skip("cannot start the second process: %lu\n", GetLastError());
        return;
    }
    for (i = 0; i < 300 && !Host; i++)
    {
        if ((In = fopen(Path, "r")))
        {
            if (fscanf(In, "%Iu", &Value) == 1)
                Host = (HWND)Value;
            fclose(In);
        }
        if (!Host)
            Sleep(100);
    }
    ok(Host != NULL && IsWindow(Host), "no window from the second process\n");
    if (Host)
    {
        ok(SendMessageTimeoutW(Host, WM_GETOBJECT, 0, OBJID_CLIENT, SMTO_ABORTIFHUNG, 20000, &Lres) != 0,
           "WM_GETOBJECT to the second process failed: %lu\n", GetLastError());
        CheckClientObject((LRESULT)Lres, "other process");
        PostMessageW(Host, WM_CLOSE, 0, 0);
    }
    ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "the second process did not end\n");
    GetExitCodeProcess(Pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "the second process exit code is %lu\n", ExitCode);
    if (WaitForSingleObject(Pi.hProcess, 0) != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    DeleteFileA(Path);
}

START_TEST(OleaccLresultObject)
{
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);
    HWND Host;

    if (Argc >= 4 && !strcmp(Argv[2], "child"))
    {
        g_isChild = TRUE;
        ExitProcess(RunChild(Argv[3]));
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Host = MakeHost();
    ok(Host != NULL, "CreateWindow: %lu\n", GetLastError());
    if (Host)
    {
        TestSameProcess(Host);
        DestroyWindow(Host);
    }
    TestOtherProcess();
    CoUninitialize();
}

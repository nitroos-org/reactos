/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Child of the WaitForInputIdleStart test: a GUI image that does not import user32, so that it decides
 *              when it becomes a GUI process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Modes (the command line): "late" waits 1 s, loads user32, creates a window and pumps messages until WM_CLOSE or
 * 15 s; "nopump" loads user32 and waits 3 s without asking for a message; "noconnect" waits 3 s and never loads
 * user32; "exit" waits 300 ms and exits without loading user32; "ddeserve RESULTFILE" is the DDE server of shell32's
 * ShellExecuteDdeFirstTry: like a large program it takes 500 ms before it registers its service ("Os2WfiiDde", topic
 * "system") and asks for its first message, writes the first XTYP_EXECUTE it gets to RESULTFILE and ends (after 20 s
 * anyway). On an amd64 image the shell test starts the PE32 build, SysWOW64\user32_wfii_child32.exe.
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <ddeml.h>

typedef ATOM (WINAPI *PFN_RegisterClassW)(const WNDCLASSW *);
typedef HWND (WINAPI *PFN_CreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
typedef BOOL (WINAPI *PFN_GetMessageW)(LPMSG, HWND, UINT, UINT);
typedef LRESULT (WINAPI *PFN_DispatchMessageW)(const MSG *);
typedef UINT_PTR (WINAPI *PFN_SetTimer)(HWND, UINT_PTR, UINT, TIMERPROC);
typedef LRESULT (WINAPI *PFN_DefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
typedef VOID (WINAPI *PFN_PostQuitMessage)(int);

static PFN_DefWindowProcW pDefWindowProcW;
static PFN_PostQuitMessage pPostQuitMessage;

static LRESULT CALLBACK ChildWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_CLOSE || msg == WM_TIMER)
    {
        pPostQuitMessage(0);
        return 0;
    }
    return pDefWindowProcW(hwnd, msg, wParam, lParam);
}

typedef UINT (WINAPI *PFN_DdeInitializeW)(LPDWORD, PFNCALLBACK, DWORD, DWORD);
typedef HSZ (WINAPI *PFN_DdeCreateStringHandleW)(DWORD, LPCWSTR, INT);
typedef HDDEDATA (WINAPI *PFN_DdeNameService)(DWORD, HSZ, HSZ, UINT);
typedef INT (WINAPI *PFN_DdeCmpStringHandles)(HSZ, HSZ);
typedef DWORD (WINAPI *PFN_DdeGetData)(HDDEDATA, LPBYTE, DWORD, DWORD);
typedef BOOL (WINAPI *PFN_DdeUninitialize)(DWORD);

static HSZ DdeTopic;
static WCHAR ResultFile[MAX_PATH];
static PFN_DdeCmpStringHandles pDdeCmpStringHandles;
static PFN_DdeGetData pDdeGetData;

static HDDEDATA CALLBACK DdeServerCallback(UINT Type, UINT Fmt, HCONV Conv, HSZ Hsz1, HSZ Hsz2, HDDEDATA Data,
                                           ULONG_PTR Data1, ULONG_PTR Data2)
{
    if (Type == XTYP_CONNECT)
        return (HDDEDATA)(ULONG_PTR)(pDdeCmpStringHandles(Hsz1, DdeTopic) == 0);
    if (Type == XTYP_EXECUTE)
    {
        BYTE Buffer[512];
        DWORD Size = pDdeGetData(Data, Buffer, sizeof(Buffer) - sizeof(WCHAR), 0);
        HANDLE hFile = CreateFileW(ResultFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD Written;

        if (hFile != INVALID_HANDLE_VALUE)
        {
            WriteFile(hFile, Buffer, Size, &Written, NULL);
            CloseHandle(hFile);
        }
        pPostQuitMessage(0);
        return (HDDEDATA)DDE_FACK;
    }
    return 0;
}

static int DdeServe(HMODULE hUser, LPCWSTR Args)
{
    DWORD Inst = 0;
    HSZ Service;
    MSG msg;
    LPCWSTR p = Args;

    while (*p == L' ' || *p == L'"') p++;
    lstrcpynW(ResultFile, p, MAX_PATH);
    if (lstrlenW(ResultFile) && ResultFile[lstrlenW(ResultFile) - 1] == L'"')
        ResultFile[lstrlenW(ResultFile) - 1] = 0;

    pDdeCmpStringHandles = (PFN_DdeCmpStringHandles)GetProcAddress(hUser, "DdeCmpStringHandles");
    pDdeGetData = (PFN_DdeGetData)GetProcAddress(hUser, "DdeGetData");
    pPostQuitMessage = (PFN_PostQuitMessage)GetProcAddress(hUser, "PostQuitMessage");
    if (((PFN_DdeInitializeW)GetProcAddress(hUser, "DdeInitializeW"))(&Inst, DdeServerCallback,
            APPCLASS_STANDARD | CBF_SKIP_REGISTRATIONS | CBF_SKIP_UNREGISTRATIONS, 0) != DMLERR_NO_ERROR)
        return 1;
    Service = ((PFN_DdeCreateStringHandleW)GetProcAddress(hUser, "DdeCreateStringHandleW"))(Inst, L"Os2WfiiDde", CP_WINUNICODE);
    DdeTopic = ((PFN_DdeCreateStringHandleW)GetProcAddress(hUser, "DdeCreateStringHandleW"))(Inst, L"system", CP_WINUNICODE);
    ((PFN_DdeNameService)GetProcAddress(hUser, "DdeNameService"))(Inst, Service, 0, DNS_REGISTER);
    ((PFN_SetTimer)GetProcAddress(hUser, "SetTimer"))(NULL, 0, 20000, NULL);
    while (((PFN_GetMessageW)GetProcAddress(hUser, "GetMessageW"))(&msg, NULL, 0, 0) > 0)
    {
        if (msg.message == WM_TIMER)
            break;
        ((PFN_DispatchMessageW)GetProcAddress(hUser, "DispatchMessageW"))(&msg);
    }
    ((PFN_DdeNameService)GetProcAddress(hUser, "DdeNameService"))(Inst, Service, 0, DNS_UNREGISTER);
    ((PFN_DdeUninitialize)GetProcAddress(hUser, "DdeUninitialize"))(Inst);
    return 0;
}

static BOOL HasMode(LPCWSTR CmdLine, LPCWSTR Mode)
{
    return wcsstr(CmdLine, Mode) != NULL;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPWSTR CmdLine, int nShow)
{
    HMODULE hUser;
    WNDCLASSW wc = { 0 };
    MSG msg;
    HWND hwnd;

    if (HasMode(CmdLine, L"exit"))
    {
        Sleep(300);
        return 0;
    }
    if (HasMode(CmdLine, L"noconnect"))
    {
        Sleep(3000);
        return 0;
    }
    if (HasMode(CmdLine, L"late") || HasMode(CmdLine, L"ddeserve"))
        Sleep(1000 / (HasMode(CmdLine, L"ddeserve") ? 2 : 1));

    hUser = LoadLibraryW(L"user32.dll");
    if (!hUser)
        return 1;
    if (HasMode(CmdLine, L"ddeserve"))
        return DdeServe(hUser, wcsstr(CmdLine, L"ddeserve") + 8);
    if (HasMode(CmdLine, L"nopump"))
    {
        /* a GUI process from here on (user32 connects it), that never asks for a message */
        Sleep(3000);
        return 0;
    }

    pDefWindowProcW = (PFN_DefWindowProcW)GetProcAddress(hUser, "DefWindowProcW");
    pPostQuitMessage = (PFN_PostQuitMessage)GetProcAddress(hUser, "PostQuitMessage");
    wc.lpfnWndProc = ChildWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"Wfii_Child";
    ((PFN_RegisterClassW)GetProcAddress(hUser, "RegisterClassW"))(&wc);
    hwnd = ((PFN_CreateWindowExW)GetProcAddress(hUser, "CreateWindowExW"))(0, L"Wfii_Child", L"Wfii_Child",
                                                                            WS_OVERLAPPEDWINDOW, 0, 0, 100, 100,
                                                                            NULL, NULL, hInstance, NULL);
    ((PFN_SetTimer)GetProcAddress(hUser, "SetTimer"))(hwnd, 1, 15000, NULL);
    while (((PFN_GetMessageW)GetProcAddress(hUser, "GetMessageW"))(&msg, NULL, 0, 0) > 0)
        ((PFN_DispatchMessageW)GetProcAddress(hUser, "DispatchMessageW"))(&msg);
    return 0;
}

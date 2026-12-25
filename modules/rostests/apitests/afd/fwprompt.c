/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firewall's question about a program that started to listen appears without taking the keyboard:
 *              keys typed into another window, and a click made while it appears, do not allow the program. A
 *              click on a question that is not active only brings it forward, also after another window covered
 *              it; a second click made later answers. With two questions open, a second click where the first was
 *              answered answers nothing, and neither does a click on a question that just became active. On a
 *              640x480 work area no button of one of eight questions lies over a button of another.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The test starts copies of itself that listen on all interfaces, so the machine asks about each. Every rule the
 * answers leave is removed again. Run it on a machine with no network, or one where a listener does not matter.
 *
 * A question about another program is never touched: the test skips while one is open.
 */

#define COBJMACROS
#include <apitest.h>
#include <winsock2.h>
#include <objbase.h>
#include <oleauto.h>
#include <netfw.h>
#include <winioctl.h>
#include <reactos/nitrofw.h>

#define ALLOW_BUTTON 1013 /* the control id of "Allow access" in fwalert.exe */
#define PATH_TEXT    1008 /* the control id of the program's path */
#define FIRST_PORT 47813

typedef struct
{
    PCWSTR Program; /* the program the wanted question is about */
    HWND Window;
    DWORD ProcessId;
    BOOL Foreign;   /* a question about another program is open */
} ALERT;

typedef enum { PressNothing, PressKey, ClickAtOnce, ClickLater, CloseOwnWindow, EnterOnQuestion,
               CoveredClick } ACTION;

static BOOL (WINAPI *pQueryFullProcessImageNameW)(HANDLE, DWORD, LPWSTR, PDWORD);

static BOOL
IsAlertProcess(DWORD ProcessId)
{
    WCHAR Path[MAX_PATH], *Name;
    DWORD Length = ARRAYSIZE(Path);
    HANDLE Process;
    BOOL Result = FALSE;

    /* the question's process grants its user no more than waiting and the limited query */
    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return FALSE;
    if (pQueryFullProcessImageNameW(Process, 0, Path, &Length))
    {
        Name = wcsrchr(Path, L'\\');
        Result = Name && !_wcsicmp(Name + 1, L"fwalert.exe");
    }
    CloseHandle(Process);
    return Result;
}

static BOOL CALLBACK
FindAlertProc(HWND hwnd, LPARAM lParam)
{
    ALERT *Alert = (ALERT *)lParam;
    DWORD ProcessId = 0;
    WCHAR Program[MAX_PATH];

    GetWindowThreadProcessId(hwnd, &ProcessId);
    if (!IsWindowVisible(hwnd) || !GetDlgItem(hwnd, ALLOW_BUTTON) || !IsAlertProcess(ProcessId))
        return TRUE;
    Program[0] = UNICODE_NULL;
    GetDlgItemTextW(hwnd, PATH_TEXT, Program, ARRAYSIZE(Program));
    if (_wcsicmp(Program, Alert->Program))
    {
        /* not ours to answer */
        Alert->Foreign = TRUE;
        return TRUE;
    }
    Alert->Window = hwnd;
    Alert->ProcessId = ProcessId;
    return FALSE;
}

static void
Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - Start < Milliseconds);
}

static void
SendKey(WORD Key)
{
    INPUT Input[2];

    ZeroMemory(Input, sizeof(Input));
    Input[0].type = Input[1].type = INPUT_KEYBOARD;
    Input[0].ki.wVk = Input[1].ki.wVk = Key;
    Input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ok_int(SendInput(2, Input, sizeof(INPUT)), 2);
}

static void
ClickOn(HWND hwnd)
{
    INPUT Input[2];
    RECT Rect;

    GetWindowRect(hwnd, &Rect);
    SetCursorPos((Rect.left + Rect.right) / 2, (Rect.top + Rect.bottom) / 2);
    ZeroMemory(Input, sizeof(Input));
    Input[0].type = Input[1].type = INPUT_MOUSE;
    Input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    Input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    ok_int(SendInput(2, Input, sizeof(INPUT)), 2);
}

/* A key goes to a window of this process, or to the question this case is about, and to nothing else */
static void
TypeKey(WORD Key, HWND Question)
{
    HWND Foreground = GetForegroundWindow();
    DWORD ProcessId = 0;

    GetWindowThreadProcessId(Foreground, &ProcessId);
    if (Foreground && (Foreground == Question || ProcessId == GetCurrentProcessId()))
        SendKey(Key);
}

/* Counts the rules whose program begins with Program (a whole path, or the start of several), and removes them if
 * asked to. *pAllowing: how many of them allow. */
static int
ScanRules(INetFwPolicy2 *Policy, PCWSTR Program, BOOL Remove, int *pAllowing)
{
    INetFwRules *Rules = NULL;
    IUnknown *Unknown = NULL;
    IEnumVARIANT *Enum = NULL;
    INetFwRule *Mine[8];
    VARIANT Value;
    int Count = 0, i;

    *pAllowing = 0;
    if (FAILED(INetFwPolicy2_get_Rules(Policy, &Rules)) ||
        FAILED(INetFwRules_get__NewEnum(Rules, &Unknown)) ||
        FAILED(IUnknown_QueryInterface(Unknown, &IID_IEnumVARIANT, (void **)&Enum)))
    {
        ok(0, "Cannot read the firewall rules\n");
        goto done;
    }
    VariantInit(&Value);
    while (Count < ARRAYSIZE(Mine) && IEnumVARIANT_Next(Enum, 1, &Value, NULL) == S_OK)
    {
        INetFwRule *Rule = NULL;
        BSTR Application = NULL;

        if (V_VT(&Value) == VT_DISPATCH &&
            SUCCEEDED(IDispatch_QueryInterface(V_DISPATCH(&Value), &IID_INetFwRule, (void **)&Rule)))
        {
            INetFwRule_get_ApplicationName(Rule, &Application);
            if (Application && !_wcsnicmp(Application, Program, wcslen(Program)))
                Mine[Count++] = Rule;
            else
                INetFwRule_Release(Rule);
            SysFreeString(Application);
        }
        VariantClear(&Value);
    }
    for (i = 0; i < Count; i++)
    {
        NET_FW_ACTION Action = NET_FW_ACTION_BLOCK;
        WCHAR Unique[64];
        BSTR Name;

        INetFwRule_get_Action(Mine[i], &Action);
        if (Action == NET_FW_ACTION_ALLOW)
            (*pAllowing)++;
        if (Remove)
        {
            /* Remove() goes by name: give the rule one of its own first */
            wsprintfW(Unique, L"fwprompt-remove-%lu-%lu-%d", GetCurrentProcessId(), GetTickCount(), i);
            Name = SysAllocString(Unique);
            ok(SUCCEEDED(INetFwRule_put_Name(Mine[i], Name)) && SUCCEEDED(INetFwRules_Remove(Rules, Name)),
               "Could not remove a rule of %s\n", wine_dbgstr_w(Program));
            SysFreeString(Name);
        }
        INetFwRule_Release(Mine[i]);
    }
done:
    if (Enum) IEnumVARIANT_Release(Enum);
    if (Unknown) IUnknown_Release(Unknown);
    if (Rules) INetFwRules_Release(Rules);
    return Count;
}

/* Removes them. *pAllowed: set if one of them allows. */
static int
TakeRules(INetFwPolicy2 *Policy, PCWSTR Program, BOOL *pAllowed)
{
    int Allowing, Count = ScanRules(Policy, Program, TRUE, &Allowing);

    if (Allowing)
        *pAllowed = TRUE;
    return Count;
}

/* The two rules (TCP, UDP) are there since the program was asked about; the service rewrites them as answered after
 * the dialog has ended. Waits until both say what is expected, for five seconds at most. */
static void
WaitRules(INetFwPolicy2 *Policy, PCWSTR Program, BOOL Allow)
{
    DWORD Start = GetTickCount();
    int Allowing;

    while ((ScanRules(Policy, Program, FALSE, &Allowing) != 2 || Allowing != (Allow ? 2 : 0)) &&
           GetTickCount() - Start < 5000)
    {
        Pump(100);
    }
}

/* The service asks only while the driver enforces a policy */
static BOOL
IsEnforcing(void)
{
    NITROFW_STATUS Status;
    DWORD Returned;
    HANDLE Device;
    BOOL Result;

    Device = CreateFileW(NITROFW_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Device == INVALID_HANDLE_VALUE)
        return FALSE;
    ZeroMemory(&Status, sizeof(Status));
    Result = DeviceIoControl(Device, IOCTL_NITROFW_GET_STATUS, NULL, 0, &Status, sizeof(Status), &Returned, NULL) &&
             (Status.KernelState & NITROFW_KSTATE_ENFORCING);
    CloseHandle(Device);
    return Result;
}

static void
RunCase(INetFwPolicy2 *Policy, PCWSTR Folder, int Number, const char *What, ACTION Action, WORD Key, DWORD Delay)
{
    WCHAR Self[MAX_PATH], Copy[MAX_PATH], Command[MAX_PATH + 40];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    ALERT Alert = { 0 };
    HANDLE AlertProcess = NULL;
    HWND Under, Window, Edit, Foreground, Cover;
    RECT Rect;
    POINT Point;
    DWORD Start, Unseen, ExitCode = 0;
    BOOL Allowed, ExpectAllow = (Action == ClickLater);
    int Rules;

    Alert.Program = L"";
    EnumWindows(FindAlertProc, (LPARAM)&Alert);
    if (Alert.Foreign)
    {
        skip("%s: another program's question is open\n", What);
        return;
    }

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    wsprintfW(Copy, L"%s\\fwprompt-%lu-%d.exe", Folder, GetCurrentProcessId(), Number);
    if (!CopyFileW(Self, Copy, FALSE))
    {
        ok(0, "%s: cannot copy the listener: %lu\n", What, GetLastError());
        return;
    }

    /* the window that takes over when the typing window goes */
    Under = CreateWindowExW(0, L"static", L"fwprompt window below", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            10, 120, 300, 100, NULL, NULL, NULL, NULL);
    Window = CreateWindowExW(0, L"static", L"fwprompt typing window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             10, 10, 300, 100, NULL, NULL, NULL, NULL);
    Edit = CreateWindowExW(0, L"edit", L"", WS_CHILD | WS_VISIBLE, 5, 5, 250, 24, Window, NULL, NULL, NULL);
    SetForegroundWindow(Window);
    SetFocus(Edit);
    Pump(200);

    wsprintfW(Command, L"\"%s\" fwprompt listen %d", Copy, FIRST_PORT + Number);
    if (!CreateProcessW(Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, &pi))
    {
        ok(0, "%s: cannot start the listener: %lu\n", What, GetLastError());
        goto done;
    }

    Alert.Program = Copy;
    Unseen = GetTickCount();
    for (Start = Unseen; GetTickCount() - Start < 20000;)
    {
        DWORD Now;

        Pump(20);
        Now = GetTickCount();
        EnumWindows(FindAlertProc, (LPARAM)&Alert);
        if (Alert.Window)
            break;
        Unseen = Now; /* the question was not there yet at this time */
    }
    if (!Alert.Window && Alert.Foreign)
    {
        skip("%s: another program's question is open\n", What);
        goto done;
    }
    ok(Alert.Window != NULL, "%s: the firewall did not ask\n", What);
    if (!Alert.Window)
        goto done;
    AlertProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Alert.ProcessId);
    ok(AlertProcess != NULL, "%s: cannot wait for the question: %lu\n", What, GetLastError());

    if (Action == ClickAtOnce)
    {
        ClickOn(GetDlgItem(Alert.Window, ALLOW_BUTTON));
        /* The question takes no click for one second. A click that may be half as old as that, on a loaded
         * machine, shows nothing either way. */
        if (GetTickCount() - Unseen > 500)
        {
            skip("%s: the question was found too late\n", What);
            goto done;
        }
        Pump(300);
    }
    else
    {
        /* Long enough for a dialog that takes the foreground to have done so */
        Pump(Delay);
    }

    Foreground = GetForegroundWindow();
    ok(Foreground == Window, "%s: the foreground window is %p%s, not the typing window %p\n",
       What, Foreground, Foreground == Alert.Window ? " (the question)" : "", Window);

    if (Action == PressKey)
        TypeKey(Key, Alert.Window);
    else if (Action == ClickLater)
    {
        /* the first click only brings the question forward */
        ClickOn(GetDlgItem(Alert.Window, ALLOW_BUTTON));
        Pump(500);
        ok(IsWindow(Alert.Window), "%s: the first click answered the question\n", What);
        if (IsWindow(Alert.Window))
        {
            ok(GetForegroundWindow() == Alert.Window, "%s: the click did not bring the question forward\n", What);
            /* well past the time the question takes no click after it became active */
            Pump(2000);
            ClickOn(GetDlgItem(Alert.Window, ALLOW_BUTTON));
        }
    }
    else if (Action == CoveredClick)
    {
        GetWindowRect(Alert.Window, &Rect);
        Cover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"static", L"fwprompt cover", WS_POPUP | SS_NOTIFY,
                                Rect.left, Rect.top, Rect.right - Rect.left, Rect.bottom - Rect.top,
                                NULL, NULL, NULL, NULL);
        ShowWindow(Cover, SW_SHOWNOACTIVATE);
        Pump(500);
        GetWindowRect(GetDlgItem(Alert.Window, ALLOW_BUTTON), &Rect);
        Point.x = (Rect.left + Rect.right) / 2;
        Point.y = (Rect.top + Rect.bottom) / 2;
        ok(WindowFromPoint(Point) == Cover, "%s: the question is not covered\n", What);
        DestroyWindow(Cover);
        Pump(500);
        ok(GetForegroundWindow() == Window, "%s: the typing window lost the foreground\n", What);
        ClickOn(GetDlgItem(Alert.Window, ALLOW_BUTTON));
        Pump(500);
        ok(IsWindow(Alert.Window), "%s: one click answered the question\n", What);
    }
    else if (Action == CloseOwnWindow)
    {
        DestroyWindow(Window);
        Window = NULL;
        Pump(500);
        ok(GetForegroundWindow() != Alert.Window, "%s: the question took the foreground\n", What);
        TypeKey(VK_RETURN, Alert.Window);
    }
    else if (Action == EnterOnQuestion)
    {
        /* The user goes to the question; no button is the default one */
        SetForegroundWindow(Alert.Window);
        /* longer than the question takes to accept a key after it became active */
        Pump(2500);
        if (GetForegroundWindow() != Alert.Window)
        {
            skip("%s: the question cannot be brought to the foreground\n", What);
            goto done;
        }
        TypeKey(VK_RETURN, Alert.Window);
    }
    Pump(500);

    if (!ExpectAllow)
    {
        ok(IsWindow(Alert.Window), "%s: the question was answered\n", What);
        if (Window && Action != EnterOnQuestion && Action != CoveredClick)
            ok(GetForegroundWindow() == Window, "%s: the typing window lost the foreground\n", What);
    }
    /* Closing it is the same as "Cancel" */
    if (IsWindow(Alert.Window))
        PostMessageW(Alert.Window, WM_CLOSE, 0, 0);
    if (AlertProcess)
    {
        ok(WaitForSingleObject(AlertProcess, 5000) == WAIT_OBJECT_0, "%s: the question stayed\n", What);
        GetExitCodeProcess(AlertProcess, &ExitCode);
    }
    ok(!!(ExitCode & 0x100) == ExpectAllow, "%s: the question was answered with 0x%lx\n", What, ExitCode);

    WaitRules(Policy, Copy, ExpectAllow);
    Allowed = FALSE;
    Rules = TakeRules(Policy, Copy, &Allowed);
    ok(Rules > 0, "%s: no rule was written\n", What);
    ok(Allowed == ExpectAllow, "%s: the program is %s\n", What, Allowed ? "allowed" : "not allowed");

done:
    if (pi.hProcess)
    {
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    /* A case that was skipped, or that failed early, can leave its own question open, or one still to appear */
    Alert.Window = NULL;
    for (Start = GetTickCount(); !Alert.Window && pi.hProcess && !AlertProcess && GetTickCount() - Start < 2000;)
    {
        Pump(100);
        EnumWindows(FindAlertProc, (LPARAM)&Alert);
    }
    if (!Alert.Window)
        EnumWindows(FindAlertProc, (LPARAM)&Alert);
    if (Alert.Window)
    {
        PostMessageW(Alert.Window, WM_CLOSE, 0, 0);
        Rules = 0;
        for (Start = GetTickCount(); Rules < 2 && GetTickCount() - Start < 5000;)
        {
            Pump(100);
            Rules += TakeRules(Policy, Copy, &Allowed);
        }
    }
    else if (AlertProcess && WaitForSingleObject(AlertProcess, 0) == WAIT_OBJECT_0)
    {
        /* the second rule of an answered question */
        Pump(500);
        TakeRules(Policy, Copy, &Allowed);
    }
    Pump(200);
    ok(!TakeRules(Policy, Copy, &Allowed), "%s: rules were left\n", What);
    if (AlertProcess)
        CloseHandle(AlertProcess);
    if (Window)
        DestroyWindow(Window);
    DestroyWindow(Under);
    DeleteFileW(Copy);
}

/* Starts a copy of this program that listens, and waits for the question about it */
static BOOL
StartAsked(PCWSTR Folder, int Number, PWSTR Copy, PROCESS_INFORMATION *pPi, ALERT *Alert, HANDLE *pAlertProcess)
{
    WCHAR Self[MAX_PATH], Command[MAX_PATH + 40];
    STARTUPINFOW si = { sizeof(si) };
    DWORD Start;

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    wsprintfW(Copy, L"%s\\fwprompt-%lu-%d.exe", Folder, GetCurrentProcessId(), Number);
    wsprintfW(Command, L"\"%s\" fwprompt listen %d", Copy, FIRST_PORT + Number);
    if (!CopyFileW(Self, Copy, FALSE) ||
        !CreateProcessW(Copy, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, Folder, &si, pPi))
    {
        ok(0, "cannot start listener %d: %lu\n", Number, GetLastError());
        return FALSE;
    }
    ZeroMemory(Alert, sizeof(*Alert));
    Alert->Program = Copy;
    for (Start = GetTickCount(); !Alert->Window && GetTickCount() - Start < 20000;)
    {
        Pump(100);
        EnumWindows(FindAlertProc, (LPARAM)Alert);
    }
    ok(Alert->Window != NULL, "the firewall did not ask about listener %d\n", Number);
    if (!Alert->Window)
        return FALSE;
    *pAlertProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Alert->ProcessId);
    ok(*pAlertProcess != NULL, "cannot wait for question %d: %lu\n", Number, GetLastError());
    return *pAlertProcess != NULL;
}

/* A click where the cursor is */
static void
ClickHere(void)
{
    INPUT Input[2];

    ZeroMemory(Input, sizeof(Input));
    Input[0].type = Input[1].type = INPUT_MOUSE;
    Input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    Input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    ok_int(SendInput(2, Input, sizeof(INPUT)), 2);
}

/* Closes what StartAsked started, and removes the rules */
static void
EndAsked(INetFwPolicy2 *Policy, int Number, PCWSTR Copy, PROCESS_INFORMATION *pPi, ALERT *Alert, HANDLE AlertProcess)
{
    DWORD ExitCode = 0;
    BOOL Allowed = FALSE;

    if (!Copy[0])
        return;
    if (Alert->Window && IsWindow(Alert->Window))
        PostMessageW(Alert->Window, WM_CLOSE, 0, 0);
    if (AlertProcess)
    {
        WaitForSingleObject(AlertProcess, 5000);
        GetExitCodeProcess(AlertProcess, &ExitCode);
        CloseHandle(AlertProcess);
    }
    if (pPi->hProcess)
    {
        TerminateProcess(pPi->hProcess, 0);
        WaitForSingleObject(pPi->hProcess, 5000);
        CloseHandle(pPi->hProcess);
        CloseHandle(pPi->hThread);
    }
    WaitRules(Policy, Copy, !!(ExitCode & 0x100));
    ok(TakeRules(Policy, Copy, &Allowed) > 0, "no rule was written for listener %d\n", Number);
    ok(!TakeRules(Policy, Copy, &Allowed), "rules of listener %d were left\n", Number);
    DeleteFileW(Copy);
}

#define MANY 8 /* as many questions as the service keeps open */

/* On a 640x480 work area there is no room to set eight questions apart diagonally */
static void
RunSmallScreen(INetFwPolicy2 *Policy, PCWSTR Folder)
{
    static WCHAR Copy[MANY][MAX_PATH];
    static const int Buttons[] = { ALLOW_BUTTON, IDCANCEL };
    PROCESS_INFORMATION pi[MANY] = { { 0 } };
    ALERT Alert[MANY] = { { 0 } };
    HANDLE Process[MANY] = { NULL };
    RECT Work, Small = { 0, 0, 640, 480 }, Now, First, Second, Common;
    int i, j, k, Count;

    Alert[0].Program = L"";
    EnumWindows(FindAlertProc, (LPARAM)&Alert[0]);
    if (Alert[0].Foreign)
    {
        skip("small screen: another program's question is open\n");
        return;
    }
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0) ||
        !SystemParametersInfoW(SPI_SETWORKAREA, 0, &Small, 0) ||
        !SystemParametersInfoW(SPI_GETWORKAREA, 0, &Now, 0) || !EqualRect(&Now, &Small))
    {
        skip("small screen: the work area cannot be set\n");
        return;
    }
    for (Count = 0; Count < MANY; Count++)
    {
        if (!StartAsked(Folder, 11 + Count, Copy[Count], &pi[Count], &Alert[Count], &Process[Count]))
            break;
    }
    Pump(500);
    for (i = 0; i < Count; i++)
    {
        for (k = 0; k < ARRAYSIZE(Buttons); k++)
        {
            GetWindowRect(GetDlgItem(Alert[i].Window, Buttons[k]), &First);
            ok(IntersectRect(&Common, &First, &Small) && EqualRect(&Common, &First),
               "a button of question %d is outside the work area: %s\n", i, wine_dbgstr_rect(&First));
            for (j = i + 1; j < Count; j++)
            {
                int n;

                for (n = 0; n < ARRAYSIZE(Buttons); n++)
                {
                    GetWindowRect(GetDlgItem(Alert[j].Window, Buttons[n]), &Second);
                    ok(!IntersectRect(&Common, &First, &Second), "buttons of questions %d and %d overlap: %s %s\n",
                       i, j, wine_dbgstr_rect(&First), wine_dbgstr_rect(&Second));
                }
            }
        }
    }
    for (i = 0; i < MANY; i++)
        EndAsked(Policy, 11 + i, Copy[i], &pi[i], &Alert[i], Process[i]);
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &Work, 0);
}

static void
RunTwoQuestions(INetFwPolicy2 *Policy, PCWSTR Folder)
{
    WCHAR Copy[2][MAX_PATH];
    PROCESS_INFORMATION pi[2] = { { 0 } };
    ALERT Alert[2] = { { 0 } };
    HANDLE Process[2] = { NULL, NULL };
    HWND Window;
    RECT First, Second, Overlap;
    DWORD Start, ExitCode;
    int i;

    Alert[0].Program = L"";
    EnumWindows(FindAlertProc, (LPARAM)&Alert[0]);
    if (Alert[0].Foreign)
    {
        skip("two questions: another program's question is open\n");
        return;
    }
    Copy[0][0] = Copy[1][0] = UNICODE_NULL;
    Window = CreateWindowExW(0, L"static", L"fwprompt other window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             10, 10, 300, 100, NULL, NULL, NULL, NULL);
    SetForegroundWindow(Window);
    for (i = 0; i < 2; i++)
    {
        if (!StartAsked(Folder, 9 + i, Copy[i], &pi[i], &Alert[i], &Process[i]))
            goto done;
    }
    Pump(2500);

    /* no button of the second question lies over a button of the first */
    for (i = 0; i < 4; i++)
    {
        GetWindowRect(GetDlgItem(Alert[0].Window, (i & 1) ? IDCANCEL : ALLOW_BUTTON), &First);
        GetWindowRect(GetDlgItem(Alert[1].Window, (i & 2) ? IDCANCEL : ALLOW_BUTTON), &Second);
        ok(!IntersectRect(&Overlap, &First, &Second), "buttons of the two questions overlap (%d)\n", i);
    }

    SetForegroundWindow(Alert[0].Window);
    Pump(2500);
    ClickOn(GetDlgItem(Alert[0].Window, ALLOW_BUTTON));
    for (Start = GetTickCount(); IsWindow(Alert[0].Window) && GetTickCount() - Start < 3000;)
        Pump(10);
    ok(!IsWindow(Alert[0].Window), "the first question was not answered\n");
    ClickHere();
    Pump(500);
    ok(IsWindow(Alert[1].Window), "a second click at the same place answered the other question\n");

    /* the second question becomes active without a click, and is clicked at once */
    SetForegroundWindow(Window);
    Pump(300);
    Start = GetTickCount();
    SetForegroundWindow(Alert[1].Window);
    Pump(100);
    if (IsWindow(Alert[1].Window) && GetForegroundWindow() == Alert[1].Window)
    {
        ClickOn(GetDlgItem(Alert[1].Window, ALLOW_BUTTON));
        if (GetTickCount() - Start < 700)
        {
            Pump(500);
            ok(IsWindow(Alert[1].Window), "a question that just became active took a click\n");
        }
        else
            skip("two questions: the click came too late\n");
    }
    else
        skip("two questions: the second question cannot be brought to the foreground\n");

    Pump(2500);
    if (IsWindow(Alert[1].Window))
    {
        ClickOn(GetDlgItem(Alert[1].Window, ALLOW_BUTTON));
        ok(WaitForSingleObject(Process[1], 3000) == WAIT_OBJECT_0, "the second question stayed\n");
        ExitCode = 0;
        GetExitCodeProcess(Process[1], &ExitCode);
        ok(!!(ExitCode & 0x100), "the second question was answered with 0x%lx\n", ExitCode);
    }

done:
    for (i = 0; i < 2; i++)
        EndAsked(Policy, 9 + i, Copy[i], &pi[i], &Alert[i], Process[i]);
    DestroyWindow(Window);
}

static int
Listen(int Port)
{
    struct sockaddr_in Address;
    WSADATA Data;
    SOCKET Socket;

    WSAStartup(MAKEWORD(2, 2), &Data);
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_port = htons((u_short)Port);
    if (Socket == INVALID_SOCKET || bind(Socket, (struct sockaddr *)&Address, sizeof(Address)) || listen(Socket, 1))
        return 1;
    Sleep(30000);
    return 0;
}

START_TEST(fwprompt)
{
    static const NET_FW_PROFILE_TYPE2 Profiles[] = { NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC };
    INetFwPolicy2 *Policy = NULL;
    WCHAR System[MAX_PATH], Temp[MAX_PATH], Folder[MAX_PATH];
    LONG Current = 0;
    char **argv;
    int argc, i;
    BOOL Allowed = FALSE;
    POINT Cursor;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "listen"))
        exit(Listen(atoi(argv[3])));

    pQueryFullProcessImageNameW = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    GetSystemDirectoryW(System, ARRAYSIZE(System));
    wcscat(System, L"\\fwalert.exe");
    if (!pQueryFullProcessImageNameW || GetFileAttributesW(System) == INVALID_FILE_ATTRIBUTES)
    {
        skip("Not a system with this firewall prompt\n");
        return;
    }
    CoInitialize(NULL);
    if (FAILED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&Policy)))
    {
        skip("No firewall policy\n");
        goto done;
    }
    INetFwPolicy2_get_CurrentProfileTypes(Policy, &Current);
    for (i = 0; i < ARRAYSIZE(Profiles); i++)
    {
        VARIANT_BOOL Enabled = VARIANT_FALSE, Quiet = VARIANT_TRUE;

        if (!(Current & Profiles[i]))
            continue;
        INetFwPolicy2_get_FirewallEnabled(Policy, Profiles[i], &Enabled);
        INetFwPolicy2_get_NotificationsDisabled(Policy, Profiles[i], &Quiet);
        if (Enabled && !Quiet)
            break;
    }
    if (i == ARRAYSIZE(Profiles) || !IsEnforcing())
    {
        skip("The firewall would not ask (off, notifications off, or the driver is not enforcing)\n");
        goto done;
    }

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    GetLongPathNameW(Temp, Temp, ARRAYSIZE(Temp));
    /* rules an earlier run of this test left, if it was ended before it could remove them */
    wsprintfW(Folder, L"%sfwprompt-", Temp);
    for (i = 0; i < 8 && TakeRules(Policy, Folder, &Allowed); i++)
        ;
    wsprintfW(Folder,L"%sfwprompt-%lu", Temp, GetCurrentProcessId());
    CreateDirectoryW(Folder, NULL);
    GetCursorPos(&Cursor);
    SetCursorPos(0, 0);

    RunCase(Policy, Folder, 1, "Enter at once", PressKey, VK_RETURN, 0);
    RunCase(Policy, Folder, 2, "Enter after 300 ms", PressKey, VK_RETURN, 300);
    RunCase(Policy, Folder, 3, "Enter after 1000 ms", PressKey, VK_RETURN, 1000);
    RunCase(Policy, Folder, 4, "Space after 300 ms", PressKey, VK_SPACE, 300);
    RunCase(Policy, Folder, 5, "a click as it appears", ClickAtOnce, 0, 0);
    RunCase(Policy, Folder, 6, "the window in front closes", CloseOwnWindow, 0, 500);
    RunCase(Policy, Folder, 7, "two clicks, later", ClickLater, 0, 2500);
    RunCase(Policy, Folder, 8, "Enter on the question itself", EnterOnQuestion, 0, 1500);
    RunTwoQuestions(Policy, Folder);
    RunCase(Policy, Folder, 19, "a click after the question was covered", CoveredClick, 0, 2500);
    RunSmallScreen(Policy, Folder);

    SetCursorPos(Cursor.x, Cursor.y);
    RemoveDirectoryW(Folder);
done:
    if (Policy)
        INetFwPolicy2_Release(Policy);
    CoUninitialize();
}

/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SendInput with a batch of inputs and a low-level mouse hook that moves the input to another
 *              desktop while the batch is in progress. The call comes back, the thread's desktop gets the
 *              input again afterwards, and the numbers of USER and GDI objects of the process stay the same
 *              over 200 rounds; the child process of the row ends within 60 s.
 */

#include "precomp.h"

#define CSI_ROUNDS 200

static int gBad;
static HDESK ghDeskA, ghDeskB;
static int gHookCalls, gSwitches;
static BOOL gSwitch;

static void Check(BOOL Ok, const char *Text, int Round)
{
    if (!Ok)
        gBad++;
    ok(Ok, "round %d: %s\n", Round, Text);
}

/* The number of USER objects once it stays the same over three looks */
static DWORD StableUserObjects(void)
{
    DWORD Last = 0xFFFFFFFF, n = 0;
    int i, Same = 0;

    for (i = 0; i < 40; i++)
    {
        Sleep(25);
        n = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        if (n == Last)
        {
            if (++Same >= 3)
                break;
        }
        else
            Same = 0;
        Last = n;
    }
    return n;
}

static LRESULT CALLBACK LlHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION)
    {
        gHookCalls++;
        if (gSwitch)
        {
            /* once per batch, in the first input: the input goes to the other desktop */
            gSwitch = FALSE;
            if (SwitchDesktop(ghDeskB))
                gSwitches++;
        }
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static void Row(int Round)
{
    INPUT in[4] = { { 0 } };
    HHOOK hHook;
    int i;

    for (i = 0; i < 4; i++)
    {
        in[i].type = INPUT_MOUSE;
        in[i].mi.dx = (i & 1) ? -1 : 1;
        in[i].mi.dwFlags = MOUSEEVENTF_MOVE;
    }
    hHook = SetWindowsHookExW(WH_MOUSE_LL, LlHook, GetModuleHandleW(NULL), 0);
    Check(hHook != NULL, "the hook was not set", Round);
    gSwitch = TRUE;
    SendInput(4, in, sizeof(INPUT));
    gSwitch = FALSE;
    SwitchDesktop(ghDeskA);
    if (hHook)
        UnhookWindowsHookEx(hHook);
}

static void Child(void)
{
    DWORD User0, Gdi0, User1, Gdi1;
    int i;

    ghDeskA = GetThreadDesktop(GetCurrentThreadId());
    ghDeskB = CreateDesktopW(L"CbStateInput", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!ghDeskB)
    {
        skip("CreateDesktop failed (%lu)\n", GetLastError());
        return;
    }

    for (i = 0; i < 3; i++)
        Row(i);
    User0 = StableUserObjects();
    Gdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    gSwitches = 0;
    for (i = 0; i < CSI_ROUNDS; i++)
        Row(i);
    User1 = StableUserObjects();
    Gdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Check(User1 == User0, "the number of USER objects changed", i);
    Check(Gdi1 == Gdi0, "the number of GDI objects changed", i);
    Check(gSwitches == CSI_ROUNDS, "the input was not moved to the other desktop in every round", i);
    trace("USER objects %lu -> %lu, GDI objects %lu -> %lu, %d hook calls, %d switches\n", User0, User1, Gdi0,
          Gdi1, gHookCalls, gSwitches);
    SwitchDesktop(ghDeskA);
    CloseDesktop(ghDeskB);
}

START_TEST(CallbackStateSendInput)
{
    char **argv;
    char CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD ExitCode = 1;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 3 && !lstrcmpA(argv[2], "child"))
    {
        Child();
        ExitProcess(gBad ? 1 : 0);
    }

    sprintf(CmdLine, "\"%s\" CallbackStateSendInput child", argv[0]);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "the child did not end\n");
        TerminateProcess(pi.hProcess, 99);
    }
    GetExitCodeProcess(pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "the child ended with %lu\n", ExitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

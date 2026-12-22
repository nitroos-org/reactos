/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A hook procedure that unhooks the hook that follows it in the chain (a hook of its own thread, or the
 *              global hook of a module) and then calls CallNextHookEx. The unhooked hook is not called, the chain
 *              goes on with the next hook that is still set or ends, and the process lives. The row runs in a child
 *              process of its own, 200 rounds, and checks that the calls come back, that the unhooked procedure of
 *              the test was not called and that the numbers of USER and GDI objects stay the same.
 */

#include "precomp.h"

#define CCN_ROUNDS 200

static int gBad;
static HHOOK ghA, ghB, ghG;
static volatile LONG gACalls, gBCalls;
static int gMode;

static void Check(BOOL Ok, const char *Text, int Round)
{
    if (!Ok)
        gBad++;
    ok(Ok, "round %d: %s\n", Round, Text);
}

static LRESULT CALLBACK ProcB(int Code, WPARAM wParam, LPARAM lParam)
{
    gBCalls++;
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

/* The first hook of the chain: removes what follows, then asks for the next hook */
static LRESULT CALLBACK ProcA(int Code, WPARAM wParam, LPARAM lParam)
{
    gACalls++;
    if (gMode == 0)
    {
        UnhookWindowsHookEx(ghB);
        ghB = NULL;
    }
    else if (gMode == 1)
    {
        /* itself and the global hook */
        UnhookWindowsHookEx(ghA);
        ghA = NULL;
        UnhookWindowsHookEx(ghG);
        ghG = NULL;
    }
    else
    {
        UnhookWindowsHookEx(ghG);
        ghG = NULL;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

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

static void Row(int Round)
{
    MSG msg;
    HMODULE hMod = LoadLibraryW(L"user32_ghook.dll");
    HOOKPROC pGlobal = hMod ? (HOOKPROC)GetProcAddress(hMod, "GhGetMsgProc") : NULL;
    DWORD Tid = GetCurrentThreadId();

    gMode = Round % 3;
    gACalls = gBCalls = 0;
    ghB = ghG = NULL;
    if (gMode == 0)
        ghB = SetWindowsHookExW(WH_GETMESSAGE, ProcB, NULL, Tid);
    else if (pGlobal)
        ghG = SetWindowsHookExW(WH_GETMESSAGE, pGlobal, hMod, 0);
    ghA = SetWindowsHookExW(WH_GETMESSAGE, ProcA, NULL, Tid);
    Check(ghA != NULL, "the hook was not set", Round);
    PostThreadMessageW(Tid, WM_USER, 0, 0);
    GetMessageW(&msg, NULL, 0, 0);
    Check(gACalls == 1, "the first hook was not called once", Round);
    Check(gBCalls == 0, "the unhooked hook was called", Round);
    /* the global hook of the DLL was unhooked before the chain went on in every round that sets it: its
       procedure was never called in this process */
    if (hMod)
    {
        DWORD (WINAPI *pSeen)(VOID) = (DWORD (WINAPI *)(VOID))GetProcAddress(hMod, "GhSeenMask");
        if (pSeen)
            Check(!(pSeen() & (1u << WH_GETMESSAGE)), "the unhooked global hook was called", Round);
    }
    if (ghA) UnhookWindowsHookEx(ghA);
    if (ghB) UnhookWindowsHookEx(ghB);
    if (ghG) UnhookWindowsHookEx(ghG);
    ghA = ghB = ghG = NULL;
    if (hMod)
        FreeLibrary(hMod);
}

static void Child(void)
{
    DWORD User0, Gdi0, User1, Gdi1;
    int i;

    for (i = 0; i < 3; i++)
        Row(i);
    User0 = StableUserObjects();
    Gdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (i = 0; i < CCN_ROUNDS; i++)
        Row(i);
    User1 = StableUserObjects();
    Gdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Check(User1 == User0, "the number of USER objects changed", i);
    Check(Gdi1 == Gdi0, "the number of GDI objects changed", i);
    trace("USER objects %lu -> %lu, GDI objects %lu -> %lu\n", User0, User1, Gdi0, Gdi1);
}

START_TEST(CallbackStateCallNextUnhooked)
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

    sprintf(CmdLine, "\"%s\" CallbackStateCallNextUnhooked child", argv[0]);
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

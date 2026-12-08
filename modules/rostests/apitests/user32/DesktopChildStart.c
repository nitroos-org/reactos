/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A child started on a desktop that its parent closes at once still has that desktop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * CreateProcess takes the desktop of the child from STARTUPINFO.lpDesktop. On Windows the child has that desktop
 * before CreateProcess returns, so the parent may close its own handle (and so delete the desktop) right after
 * CreateProcess without affecting the child. Each round creates a desktop, starts this program on it as a child,
 * closes the desktop handle at once, and the child reports the name of the desktop of its thread.
 */

#include "precomp.h"

#define ROUNDS 40

static int ChildProcess(const char *Name)
{
    HDESK Desktop;
    WCHAR Current[128] = L"";
    WCHAR Expected[128];
    DWORD Needed;

    /* The first call into user32 connects the process and its thread to the desktop */
    if (!IsGUIThread(TRUE))
        return 2;
    Desktop = GetThreadDesktop(GetCurrentThreadId());
    if (!Desktop)
        return 3;
    if (!GetUserObjectInformationW(Desktop, UOI_NAME, Current, sizeof(Current), &Needed))
        return 4;
    /* Desktop names of this test are ASCII */
    for (Needed = 0; Needed < _countof(Expected) - 1 && Name[Needed]; Needed++)
        Expected[Needed] = (UCHAR)Name[Needed];
    Expected[Needed] = UNICODE_NULL;
    return _wcsicmp(Current, Expected) ? 1 : 0;
}

/* A desktop that nobody holds is deleted: what CreateProcess keeps open for a child must be given back when the
   child is done (also when it never connects to USER), or the desktop would stay for good */
static void test_DesktopGoneAfterChild(_In_ PCWSTR Station)
{
    ULONG Round;

    for (Round = 0; Round < 5; Round++)
    {
        STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
        PROCESS_INFORMATION ProcessInfo;
        WCHAR Name[64], Path[MAX_PATH], CmdLine[MAX_PATH + 32], Shell[MAX_PATH];
        HDESK Desktop, Again = NULL;
        ULONG Try;

        wsprintfW(Name, L"ChildEnd_%lu_%lu", GetCurrentProcessId(), Round);
        Desktop = CreateDesktopW(Name, NULL, NULL, 0, GENERIC_ALL, NULL);
        if (!Desktop)
        {
            ok(0, "end %lu: CreateDesktopW failed, error %lu\n", Round, GetLastError());
            continue;
        }

        if (!GetEnvironmentVariableW(L"ComSpec", Shell, _countof(Shell)))
            lstrcpyW(Shell, L"cmd.exe");
        wsprintfW(CmdLine, L"\"%s\" /c exit", Shell);
        wsprintfW(Path, L"%s\\%s", Station, Name);
        StartupInfo.lpDesktop = Path;
        if (!CreateProcessW(NULL, CmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
        {
            ok(0, "end %lu: CreateProcessW failed, error %lu\n", Round, GetLastError());
            CloseDesktop(Desktop);
            continue;
        }
        CloseDesktop(Desktop);

        ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "end %lu: the child did not end\n", Round);
        for (Try = 0; Try < 50; Try++)
        {
            Again = OpenDesktopW(Name, 0, FALSE, DESKTOP_READOBJECTS);
            if (!Again)
                break;
            CloseDesktop(Again);
            Sleep(100);
        }
        ok(!Again, "end %lu: the desktop is still there 5 s after its last user ended\n", Round);

        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
}

START_TEST(DesktopChildStart)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    WCHAR Station[64], Path[MAX_PATH], CmdLine[MAX_PATH + 128], Module[MAX_PATH];
    DWORD Needed;
    ULONG Round, Failed = 0, ControlFailed = 0, Lost = 0, LastCode = 0;

    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(ChildProcess(argv[3]));

    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, Station, sizeof(Station), &Needed))
    {
        skip("no window station name, error %lu\n", GetLastError());
        return;
    }
    GetModuleFileNameW(NULL, Module, _countof(Module));

    for (Round = 0; Round < ROUNDS; Round++)
    {
        STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
        PROCESS_INFORMATION ProcessInfo;
        WCHAR Name[64];
        HDESK Desktop;
        DWORD Code = 0xFFFF;

        wsprintfW(Name, L"ChildStart_%lu_%lu", GetCurrentProcessId(), Round);
        Desktop = CreateDesktopW(Name, NULL, NULL, 0, GENERIC_ALL, NULL);
        if (!Desktop)
        {
            ok(0, "round %lu: CreateDesktopW failed, error %lu\n", Round, GetLastError());
            continue;
        }

        wsprintfW(Path, L"%s\\%s", Station, Name);
        /* The child compares the name of its thread desktop with the one on its command line */
        wsprintfW(CmdLine, L"\"%s\" DesktopChildStart child %s", Module, Name);
        StartupInfo.lpDesktop = Path;
        if (!CreateProcessW(NULL, CmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
        {
            ok(0, "round %lu: CreateProcessW failed, error %lu\n", Round, GetLastError());
            CloseDesktop(Desktop);
            continue;
        }

        /* Even rounds: the parent gives its handle up as soon as CreateProcess returns. Odd rounds keep it until the
           child is done: these must work wherever the others do not (the control) */
        if (!(Round & 1))
        {
            CloseDesktop(Desktop);
            Desktop = NULL;
        }

        if (WaitForSingleObject(ProcessInfo.hProcess, 30000) != WAIT_OBJECT_0)
        {
            ok(0, "round %lu: the child did not end\n", Round);
            TerminateProcess(ProcessInfo.hProcess, 99);
            Lost++;
        }
        else
        {
            GetExitCodeProcess(ProcessInfo.hProcess, &Code);
            if (Code != 0)
            {
                if (Round & 1)
                    ControlFailed++;
                else
                    Failed++;
                if (Code != LastCode)
                    trace("round %lu: the child returned %lu\n", Round, Code);
                LastCode = Code;
            }
        }
        if (Desktop)
            CloseDesktop(Desktop);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }

    ok(ControlFailed == 0, "%lu of %d children could not connect to a desktop their parent still holds\n",
       ControlFailed, ROUNDS / 2);
    ok(Failed == 0, "%lu of %d children could not connect to a desktop their parent closed at once\n",
       Failed, ROUNDS / 2);
    ok(Lost == 0, "%lu of %d children did not end\n", Lost, ROUNDS);

    test_DesktopGoneAfterChild(Station);
}

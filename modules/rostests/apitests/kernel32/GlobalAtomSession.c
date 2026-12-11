/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The global atom table belongs to a session: a program of the same session finds and changes the
 *              global atoms of this one (what DDE and the programs that pass atoms between processes rely on)
 *              while the table of another session is a different one (the session of a service, 0, and the
 *              session of the user: measured on Windows Server 2022, rows on the lane's evidence).
 *              The part for two sessions needs a service and a user session and is not run here: this test
 *              runs a child process of the same session.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define ATOM_NAME L"nitro-session-atom"
#define PARENT_VARIABLE L"NITRO_ATOM_PARENT"

/* The child: finds the atom of its parent, adds one of its own, deletes the parent's and exits with 0 when all of it worked */
START_TEST(GlobalAtomSessionChild)
{
    WCHAR Value[16];
    ATOM Parent, Found, Own;

    if (!GetEnvironmentVariableW(PARENT_VARIABLE, Value, ARRAYSIZE(Value)))
    {
        skip("only run by GlobalAtomSession\n");
        return;
    }

    Parent = (ATOM)wcstoul(Value, NULL, 10);
    Found = GlobalFindAtomW(ATOM_NAME);
    if (Found != Parent)
        ExitProcess(1);

    Own = GlobalAddAtomW(L"nitro-session-atom-child");
    if (Own == 0)
        ExitProcess(2);

    /* a second add of the name finds the same atom (the count goes up) */
    if (GlobalAddAtomW(ATOM_NAME) != Parent)
        ExitProcess(3);
    GlobalDeleteAtom(Parent);

    ExitProcess(0);
}

START_TEST(GlobalAtomSession)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64], Value[16];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    DWORD ExitCode = 0xdeadbeef;
    ATOM Atom, Child;

    Atom = GlobalAddAtomW(ATOM_NAME);
    ok(Atom != 0, "GlobalAddAtom: %lu\n", GetLastError());
    if (!Atom)
        return;

    _snwprintf(Value, ARRAYSIZE(Value), L"%u", Atom);
    SetEnvironmentVariableW(PARENT_VARIABLE, Value);
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    _snwprintf(Command, ARRAYSIZE(Command), L"\"%s\" GlobalAtomSessionChild", Path);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
    {
        skip("cannot start the child: %lu\n", GetLastError());
    }
    else
    {
        ok(WaitForSingleObject(Info.hProcess, 60000) == WAIT_OBJECT_0, "the child did not end\n");
        GetExitCodeProcess(Info.hProcess, &ExitCode);
        ok(ExitCode == 0, "the child of the same session: exit code %lu\n", ExitCode);
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
    }
    SetEnvironmentVariableW(PARENT_VARIABLE, NULL);

    /* what the child added is there, the atom it deleted once is still there (it had two references) */
    Child = GlobalFindAtomW(L"nitro-session-atom-child");
    ok(Child != 0 || ExitCode != 0, "the atom of the child is not found\n");
    ok(GlobalFindAtomW(ATOM_NAME) == Atom || ExitCode != 0, "the atom of this program was removed\n");

    GlobalDeleteAtom(Atom);
    GlobalDeleteAtom(Atom);
    if (Child)
        GlobalDeleteAtom(Child);
}

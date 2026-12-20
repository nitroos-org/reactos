/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connecting to the local registry works, and the winreg pipe does not hand out registry keys
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * RegConnectRegistry to this machine behaves as it always did. A registry call sent through the winreg pipe
 * fails with an error and returns no handle, and the shutdown path of the same pipe is still served (aborting
 * a shutdown that is not pending reports an error but is answered).
 */

#include "precomp.h"

#include "WinregStubsRpc.h"

static void
TestLocalConnect(void)
{
    WCHAR Name[MAX_COMPUTERNAME_LENGTH + 3] = L"\\\\";
    DWORD Size = MAX_COMPUTERNAME_LENGTH + 1;
    HKEY Key;
    LONG Error;

    Error = RegConnectRegistryW(NULL, HKEY_LOCAL_MACHINE, &Key);
    ok(Error == ERROR_SUCCESS, "RegConnectRegistryW(NULL) returned %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);

    if (GetComputerNameW(Name + 2, &Size))
    {
        Key = NULL;
        Error = RegConnectRegistryW(Name, HKEY_LOCAL_MACHINE, &Key);
        ok(Error == ERROR_SUCCESS, "RegConnectRegistryW(%ls) returned %ld\n", Name, Error);
        if (Error == ERROR_SUCCESS)
        {
            HKEY Sub;

            Error = RegOpenKeyExW(Key, L"SOFTWARE", 0, KEY_READ, &Sub);
            ok(Error == ERROR_SUCCESS, "opening SOFTWARE through the connected key returned %ld\n", Error);
            if (Error == ERROR_SUCCESS)
                RegCloseKey(Sub);
            RegCloseKey(Key);
        }
    }
}

static void
TestPipe(void)
{
    PVOID Handle;
    LONG Error;

    Error = WrOpenLocalMachine(&Handle);
    ok(Error != ERROR_SUCCESS, "OpenLocalMachine through the pipe succeeded\n");
    ok(Handle == NULL, "OpenLocalMachine returned a handle %p\n", Handle);

    Error = WrOpenSubKey(&Handle);
    ok(Error != ERROR_SUCCESS, "BaseRegOpenKey through the pipe succeeded\n");
    ok(Handle == NULL, "BaseRegOpenKey returned a handle %p\n", Handle);

    /* The pipe still answers: no shutdown is pending, so the abort is refused, and the call returns */
    SetLastError(0xdeadbeef);
    Error = AbortSystemShutdownW(NULL);
    trace("AbortSystemShutdownW returned %ld, error %lu\n", Error, GetLastError());
    ok(Error || GetLastError() != RPC_S_SERVER_UNAVAILABLE, "the winreg pipe does not answer (%lu)\n", GetLastError());

    /* And the registry still works for this process */
    Error = RegConnectRegistryW(NULL, HKEY_LOCAL_MACHINE, (PHKEY)&Handle);
    ok(Error == ERROR_SUCCESS, "RegConnectRegistryW(NULL) after the pipe calls returned %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey((HKEY)Handle);
}

START_TEST(WinregStubs)
{
    TestLocalConnect();
    TestPipe();
}

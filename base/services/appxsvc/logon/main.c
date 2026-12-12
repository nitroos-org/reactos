/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     appxlogon.exe: the per-logon child (the user's own registration of the packages provisioned or removed for them)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Started by userinit as the user who logs on, without waiting. It asks the service for the machine part (for this user's own SID) and
 * does the user part in this process, with this process's token (decision E: the service never impersonates). It has no window.
 */

#include <windows.h>

typedef DWORD (WINAPI *logon_fn)(void);

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command_line, int show)
{
    HMODULE client = LoadLibraryW(L"appxdeploymentclient.dll");
    logon_fn logon = client ? (logon_fn)GetProcAddress(client, "AppxLogonSync") : NULL;
    DWORD error = logon ? logon() : ERROR_PROC_NOT_FOUND;

    return (int)error;
}

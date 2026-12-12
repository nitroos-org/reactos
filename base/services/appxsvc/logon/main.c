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

/* The longest the child lives. The machine part waits for an operation that runs (one at a time), and a server that takes the call
 * and never answers must not keep a hidden process for the whole session: after this the process ends, and whatever is still pending
 * stays pending for the next logon or the next operation. */
#define APPX_LOGON_LIMIT_MS     (10 * 60 * 1000)

static DWORD WINAPI logon_thread(void *context)
{
    return ((logon_fn)context)();
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command_line, int show)
{
    HMODULE client = LoadLibraryW(L"appxdeploymentclient.dll");
    logon_fn logon = client ? (logon_fn)GetProcAddress(client, "AppxLogonSync") : NULL;
    HANDLE thread;
    DWORD error = ERROR_PROC_NOT_FOUND;

    if (!logon) return (int)error;
    thread = CreateThread(NULL, 0, logon_thread, (void *)logon, 0, NULL);
    if (!thread) return (int)GetLastError();
    if (WaitForSingleObject(thread, APPX_LOGON_LIMIT_MS) == WAIT_OBJECT_0) GetExitCodeThread(thread, &error);
    else error = WAIT_TIMEOUT;
    CloseHandle(thread);
    return (int)error;      /* the process ends here, with a thread that did not finish as well */
}

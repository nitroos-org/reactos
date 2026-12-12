/*
 * PROJECT:     NitroOS app package deployment service tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A real service image for the package service row: reports RUNNING and waits for stop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

static SERVICE_STATUS_HANDLE g_handle;
static HANDLE g_stop;

static void set_status(DWORD state, DWORD accept)
{
    SERVICE_STATUS st;

    ZeroMemory(&st, sizeof(st));
    st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    st.dwCurrentState = state;
    st.dwControlsAccepted = accept;
    SetServiceStatus(g_handle, &st);
}

static DWORD WINAPI handler(DWORD control, DWORD type, LPVOID data, LPVOID context)
{
    if (control == SERVICE_CONTROL_STOP)
    {
        set_status(SERVICE_STOP_PENDING, 0);
        SetEvent(g_stop);
    }
    return NO_ERROR;
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv)
{
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_handle = RegisterServiceCtrlHandlerExW(L"", handler, NULL);
    if (!g_handle) return;
    {
        /* a test mode in a file the test writes: 'h' = hangs in its start (START_PENDING for 8 s), 'x' = runs and exits at once (wmain: 'n' = never connects to the service controller) */
        char mode = 0;
        DWORD got;
        HANDLE file = CreateFileW(L"C:\\Windows\\Temp\\orm5svc.mode", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

        if (file != INVALID_HANDLE_VALUE)
        {
            if (!ReadFile(file, &mode, 1, &got, NULL) || !got) mode = 0;
            CloseHandle(file);
        }
        if (mode == 'h')
        {
            SERVICE_STATUS st;

            ZeroMemory(&st, sizeof(st));
            st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
            st.dwCurrentState = SERVICE_START_PENDING;
            st.dwWaitHint = 20000;
            SetServiceStatus(g_handle, &st);
            Sleep(8000);
        }
        else if (mode == 'x')
        {
            set_status(SERVICE_RUNNING, SERVICE_ACCEPT_STOP);
            set_status(SERVICE_STOPPED, 0);
            return;
        }
    }
    set_status(SERVICE_RUNNING, SERVICE_ACCEPT_STOP);
    WaitForSingleObject(g_stop, 120000);
    set_status(SERVICE_STOPPED, 0);
}

int wmain(void)
{
    static WCHAR name[] = L"";
    SERVICE_TABLE_ENTRYW table[] = { { name, service_main }, { NULL, NULL } };

    /* a test mode 'n': the image never connects to the service controller (it stays alive for 35 s, the start times out after 30 s) */
    {
        char mode = 0;
        DWORD got;
        HANDLE file = CreateFileW(L"C:\\Windows\\Temp\\orm5svc.mode", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

        if (file != INVALID_HANDLE_VALUE)
        {
            if (!ReadFile(file, &mode, 1, &got, NULL) || !got) mode = 0;
            CloseHandle(file);
        }
        if (mode == 'n')
        {
            Sleep(35000);
            return 0;
        }
    }
    /* run by hand (not by the service manager): nothing to do */
    StartServiceCtrlDispatcherW(table);
    return 0;
}

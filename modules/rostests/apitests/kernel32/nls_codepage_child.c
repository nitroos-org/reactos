/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Child of the NlsDirectory test: loads the code pages named on its command line
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Imports kernel32 only, so that it starts with any token. The command line is a list of code page numbers; the exit
 * code is 0x40000000 plus the number of them that GetCPInfo cannot load. With "svc" first, it runs as the service
 * "NlsCodePageChild" (advapi32 loaded on demand) and reports the number as its service-specific exit code.
 */

#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winsvc.h>

#define MAX_CODE_PAGES 256

static UINT CodePages[MAX_CODE_PAGES];
static ULONG CodePageCount;

static SERVICE_STATUS_HANDLE (WINAPI *pRegisterServiceCtrlHandlerW)(LPCWSTR, LPHANDLER_FUNCTION);
static BOOL (WINAPI *pSetServiceStatus)(SERVICE_STATUS_HANDLE, LPSERVICE_STATUS);
static BOOL (WINAPI *pStartServiceCtrlDispatcherW)(const SERVICE_TABLE_ENTRYW *);

static ULONG CountFailures(VOID)
{
    CPINFO Info;
    ULONG i, Failures = 0;

    for (i = 0; i < CodePageCount; i++)
    {
        if (!GetCPInfo(CodePages[i], &Info))
            Failures++;
    }
    return Failures;
}

static VOID WINAPI ServiceHandler(DWORD Control)
{
}

static VOID WINAPI ServiceMain(DWORD Argc, LPWSTR *Argv)
{
    SERVICE_STATUS_HANDLE Handle;
    SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, 0, NO_ERROR, 0, 0, 0 };

    Handle = pRegisterServiceCtrlHandlerW(L"NlsCodePageChild", ServiceHandler);
    if (!Handle)
        return;
    pSetServiceStatus(Handle, &Status);

    Status.dwCurrentState = SERVICE_STOPPED;
    Status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
    Status.dwServiceSpecificExitCode = 0x40000000 | CountFailures();
    pSetServiceStatus(Handle, &Status);
}

static VOID RunService(VOID)
{
    static SERVICE_TABLE_ENTRYW Table[] = { { L"NlsCodePageChild", ServiceMain }, { NULL, NULL } };
    HMODULE Advapi32 = LoadLibraryW(L"advapi32.dll");

    if (!Advapi32)
        ExitProcess(0xE0000001);
    pRegisterServiceCtrlHandlerW = (PVOID)GetProcAddress(Advapi32, "RegisterServiceCtrlHandlerW");
    pSetServiceStatus = (PVOID)GetProcAddress(Advapi32, "SetServiceStatus");
    pStartServiceCtrlDispatcherW = (PVOID)GetProcAddress(Advapi32, "StartServiceCtrlDispatcherW");
    if (!pRegisterServiceCtrlHandlerW || !pSetServiceStatus || !pStartServiceCtrlDispatcherW)
        ExitProcess(0xE0000002);
    pStartServiceCtrlDispatcherW(Table);
    ExitProcess(0);
}

VOID WINAPI ChildEntry(VOID)
{
    PCWSTR Line = GetCommandLineW();
    BOOL Service = FALSE;
    UINT Value;

    /* Skip the program name */
    if (*Line == L'"')
    {
        for (Line++; *Line && *Line != L'"'; Line++);
        if (*Line) Line++;
    }
    else
    {
        while (*Line && *Line != L' ' && *Line != L'\t') Line++;
    }

    for (;;)
    {
        while (*Line == L' ' || *Line == L'\t') Line++;
        if (!*Line)
            break;
        if (Line[0] == L's' && Line[1] == L'v' && Line[2] == L'c')
        {
            Service = TRUE;
            Line += 3;
            continue;
        }
        for (Value = 0; *Line >= L'0' && *Line <= L'9'; Line++)
            Value = Value * 10 + (*Line - L'0');
        if (*Line && *Line != L' ' && *Line != L'\t')
            ExitProcess(0xE0000000);
        if (CodePageCount < MAX_CODE_PAGES)
            CodePages[CodePageCount++] = Value;
    }

    if (Service)
        RunService();
    ExitProcess(0x40000000 | CountFailures());
}

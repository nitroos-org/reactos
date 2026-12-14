/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for NotifyServiceStatusChangeW: the service control manager gives a registration back when the service
 *              handle is closed, and a pending registration costs it little memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 (19045, measured): the memory of the service control manager does not grow with pending registrations
 * (flat at about 6 MB from 0 to 100000 pending and through 815000 in four processes), and the places come back at the
 * close of the handle at once (110 ms for 100000; 100000 more were accepted right away). The service control manager here
 * keeps a bound of its own (65536 per client process, 131072 in total, not changed by these rows), so two rounds of the size of
 * the per-client bound only pass when the first is given back when its handle is closed.
 * The service is RpcSs, which is running: a registration for STOPPED stays pending.
 *
 * The counts are small on purpose: advapi32 keeps the pending registrations of a process in a list that its worker thread walks, in
 * the square of their number, so 65536 in one process took minutes (462 s on a guest with 2 CPUs, the 180 s limit of a test run was
 * hit), and a count that keeps every row under 30 s there still shows what is measured: about 300 bytes a registration while pending,
 * all of them back after the close of the handle.
 */

#include "precomp.h"
#include <tlhelp32.h>

#define ROUND_REGISTRATIONS 8000    /* pending at once, two rounds one after the other (the first is given back at the close) */
#define CYCLES              3000    /* open, register, close, one after the other */
/* what a pending registration may cost the service control manager (it was about 800 bytes): measured at the top of a round */
#define MAX_BYTES_PER_REGISTRATION 400
#define MAX_GROWTH_AFTER           (1024 * 1024)  /* about a third of what one round of ROUND_REGISTRATIONS holds */

static VOID CALLBACK NotifyCallback(PVOID Param)
{
    (void)Param;
}

static LONGLONG ServicesPrivateBytes(VOID)
{
    typedef struct { DWORD cb, PageFaultCount; SIZE_T PeakWorkingSet, WorkingSet, PagedPeak, Paged, NonPagedPeak, NonPaged, Pagefile, PeakPagefile; SIZE_T PrivateUsage; } MEM;
    BOOL (WINAPI *pGet)(HANDLE, MEM *, DWORD);
    PROCESSENTRY32W pe;
    HANDLE hSnap, hProc;
    DWORD Pid = 0;
    MEM Mem;
    LONGLONG Result = -1;

    pGet = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
    if (pGet == NULL)
    {
        HMODULE hPsapi = LoadLibraryW(L"psapi.dll");

        if (hPsapi != NULL)
            pGet = (PVOID)GetProcAddress(hPsapi, "GetProcessMemoryInfo");
    }
    if (pGet == NULL)
    {
        trace("no GetProcessMemoryInfo\n");
        return -1;
    }
    pe.dwSize = sizeof(pe);
    hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE)
    {
        trace("no process snapshot: %lu\n", GetLastError());
        return -1;
    }
    if (Process32FirstW(hSnap, &pe))
    {
        do
        {
            if (!_wcsicmp(pe.szExeFile, L"services.exe"))
            {
                Pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
    if (Pid == 0)
    {
        trace("services.exe not found\n");
        return -1;
    }
    hProc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, Pid);
    if (hProc == NULL)
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
    if (hProc == NULL)
    {
        trace("OpenProcess(%lu) failed: %lu\n", Pid, GetLastError());
        return -1;
    }
    RtlZeroMemory(&Mem, sizeof(Mem));
    Mem.cb = sizeof(Mem);
    if (pGet(hProc, &Mem, sizeof(Mem)))
        Result = (LONGLONG)Mem.PrivateUsage;
    else
        trace("GetProcessMemoryInfo failed: %lu\n", GetLastError());
    CloseHandle(hProc);
    return Result;
}

static DWORD Register(DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *), SC_HANDLE hService, SERVICE_NOTIFYW *Notify, DWORD Many, DWORD *pAt)
{
    DWORD i, Err = ERROR_SUCCESS;

    for (i = 0; i < Many; i++)
    {
        Notify[i].dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
        Notify[i].pfnNotifyCallback = NotifyCallback;
        Err = pW(hService, SERVICE_NOTIFY_STOPPED, &Notify[i]);
        if (Err != ERROR_SUCCESS)
            break;
    }
    *pAt = i;
    return Err;
}

START_TEST(NotifyServiceGiveBack)
{
    HMODULE hAdvapi = LoadLibraryW(L"advapi32.dll");
    DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *) = (PVOID)GetProcAddress(hAdvapi, "NotifyServiceStatusChangeW");
    SC_HANDLE hScm, hService;
    SERVICE_NOTIFYW *Notify, One;
    SERVICE_STATUS_PROCESS Status;
    LONGLONG Before, AtPeak = -1, After = -1;
    DWORD Err, At, Needed, Round, i, Failed = 0, FirstError = 0;
    DWORD Start;

    if (pW == NULL)
    {
        skip("NotifyServiceStatusChangeW is not exported\n");
        return;
    }
    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(hScm != NULL, "OpenSCManager failed: %lu\n", GetLastError());
    if (hScm == NULL)
        return;
    hService = OpenServiceW(hScm, L"RpcSs", SERVICE_QUERY_STATUS);
    if (hService == NULL ||
        !QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed) ||
        Status.dwCurrentState != SERVICE_RUNNING)
    {
        skip("RpcSs cannot be used: %lu\n", GetLastError());
        if (hService != NULL)
            CloseServiceHandle(hService);
        CloseServiceHandle(hScm);
        return;
    }

    Notify = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ROUND_REGISTRATIONS * sizeof(*Notify));
    ok(Notify != NULL, "no memory\n");
    if (Notify == NULL)
    {
        CloseServiceHandle(hService);
        CloseServiceHandle(hScm);
        return;
    }

    /* warm up: the heap of the service control manager has its first growth behind it */
    Err = Register(pW, hService, Notify, 1000, &At);
    ok(Err == ERROR_SUCCESS, "warm up: registration %lu failed with %lu\n", At + 1, Err);
    CloseServiceHandle(hService);
    Sleep(3000);
    Before = ServicesPrivateBytes();
    trace("services.exe private bytes before: %I64d\n", Before);

    /* Two rounds one after the other. Each is closed and the next starts at once. */
    for (Round = 0; Round < 2; Round++)
    {
        hService = OpenServiceW(hScm, L"RpcSs", SERVICE_QUERY_STATUS);
        ok(hService != NULL, "OpenService failed: %lu\n", GetLastError());
        if (hService == NULL)
            break;
        Err = Register(pW, hService, Notify, ROUND_REGISTRATIONS, &At);
        ok(Err == ERROR_SUCCESS, "round %lu: registration %lu failed with %lu: the places of the closed rounds were not given back\n",
           Round, At + 1, Err);
        if (Round == 0 && At == ROUND_REGISTRATIONS)
            AtPeak = ServicesPrivateBytes();
        CloseServiceHandle(hService);
    }

    if (Before > 0 && AtPeak > 0)
    {
        trace("services.exe private bytes with %d pending: %I64d (%I64d bytes each)\n", ROUND_REGISTRATIONS, AtPeak,
              (AtPeak - Before) / ROUND_REGISTRATIONS);
        ok(AtPeak - Before <= (LONGLONG)ROUND_REGISTRATIONS * MAX_BYTES_PER_REGISTRATION,
           "%d pending registrations cost the service control manager %I64d bytes (%I64d each, at most %d are accepted)\n",
           ROUND_REGISTRATIONS, AtPeak - Before, (AtPeak - Before) / ROUND_REGISTRATIONS, MAX_BYTES_PER_REGISTRATION);
    }
    else
        skip("the memory of services.exe cannot be read\n");

    /* open, register, close: CYCLES times; the service control manager does not grow */
    Start = GetTickCount();
    for (i = 0; i < CYCLES; i++)
    {
        hService = OpenServiceW(hScm, L"RpcSs", SERVICE_QUERY_STATUS);
        if (hService == NULL)
        {
            Failed++;
            FirstError = FirstError ? FirstError : GetLastError();
            break;
        }
        One.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
        One.pfnNotifyCallback = NotifyCallback;
        One.dwNotificationStatus = 0;
        Err = pW(hService, SERVICE_NOTIFY_STOPPED, &One);
        if (Err != ERROR_SUCCESS)
        {
            Failed++;
            FirstError = FirstError ? FirstError : Err;
        }
        CloseServiceHandle(hService);
        if (Failed != 0)
            break;
        /* One is reused: the handle was closed, so nothing refers to it */
    }
    ok(Failed == 0, "cycle %lu failed with %lu\n", i, FirstError);
    trace("%lu cycles in %lu ms\n", i, GetTickCount() - Start);

    /* what the client still has to close (it does that in the background) is allowed time */
    for (i = 0; i < 60; i++)
    {
        Sleep(2000);
        After = ServicesPrivateBytes();
        if (After > 0 && Before > 0 && After - Before <= MAX_GROWTH_AFTER)
            break;
    }
    if (Before > 0 && After > 0)
    {
        trace("services.exe private bytes after the cycles: %I64d (%I64d more than before)\n", After, After - Before);
        ok(After - Before <= MAX_GROWTH_AFTER, "services.exe grew by %I64d bytes over %d register/close cycles\n", After - Before, CYCLES);
    }

    CloseServiceHandle(hScm);
    HeapFree(GetProcessHeap(), 0, Notify);
}

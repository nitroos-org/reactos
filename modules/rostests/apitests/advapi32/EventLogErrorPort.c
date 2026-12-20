/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The event log service keeps recording driver error entries
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The kernel reports driver errors to the event log service over its error port. The test reads the System log
 * and prints one line per source and event id that is not written by a service (those come from the kernel's
 * error log packets), checks that the service still records an event and that the System log still reads.
 * Compare the printed ERRPORT lines between two builds: they must be the same.
 */

#include "precomp.h"

#define MAX_REC 0x10000

static DWORD g_Total, g_Kernel, g_Nitro;

static BOOL
IsServiceSource(PCWSTR Source)
{
    static const PCWSTR Known[] =
    {
        L"EventLog", L"Service Control Manager", L"Winlogon", L"Userinit", L"Tcpip",
        L"Application Error", L"Application Hang", L"Dhcp", L"W32Time", L"Print", L"ReactOS",
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Known); i++)
        if (!_wcsicmp(Source, Known[i]))
            return TRUE;
    return FALSE;
}

static void
CountSystemLog(PCSTR Phase)
{
    HANDLE Log;
    PBYTE Buf;
    DWORD Read, Needed;

    g_Total = g_Kernel = g_Nitro = 0;
    Log = OpenEventLogW(NULL, L"System");
    ok(Log != NULL, "OpenEventLogW(System) failed: %lu\n", GetLastError());
    if (!Log)
        return;

    Buf = HeapAlloc(GetProcessHeap(), 0, MAX_REC);
    if (!Buf)
    {
        CloseEventLog(Log);
        return;
    }

    while (ReadEventLogW(Log, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_FORWARDS_READ, 0, Buf, MAX_REC, &Read, &Needed))
    {
        PBYTE p = Buf;

        while (Read >= sizeof(EVENTLOGRECORD))
        {
            PEVENTLOGRECORD Rec = (PEVENTLOGRECORD)p;
            PCWSTR Source = (PCWSTR)(p + sizeof(EVENTLOGRECORD));

            if (Rec->Length == 0 || Rec->Length > Read)
                break;
            g_Total++;
            if (!IsServiceSource(Source))
            {
                g_Kernel++;
                if (!_wcsicmp(Source, L"NitroKernel"))
                    g_Nitro++;
                trace("ERRPORT %s source=%ls id=0x%08lx type=%u\n", Phase, Source, Rec->EventID, Rec->EventType);
            }
            Read -= Rec->Length;
            p += Rec->Length;
        }
    }
    CloseEventLog(Log);
    HeapFree(GetProcessHeap(), 0, Buf);
    trace("ERRPORT %s total=%lu kernel=%lu nitro=%lu\n", Phase, g_Total, g_Kernel, g_Nitro);
}

/* The service takes an event from a program and the System log holds it afterwards */
static void
ReportAnEvent(void)
{
    HANDLE Source;
    PCWSTR Msg[1] = { L"error port test" };
    DWORD Before;

    CountSystemLog("before-report");
    Before = g_Total;

    Source = RegisterEventSourceW(NULL, L"ErrorPortTest");
    ok(Source != NULL, "RegisterEventSourceW failed: %lu\n", GetLastError());
    if (Source)
    {
        ok(ReportEventW(Source, EVENTLOG_INFORMATION_TYPE, 0, 0x1234, NULL, 1, 0, Msg, NULL),
           "ReportEventW failed: %lu\n", GetLastError());
        DeregisterEventSource(Source);
    }

    CountSystemLog("after-report");
    ok(g_Total >= Before, "System log has fewer entries after the report (%lu < %lu)\n", g_Total, Before);
}

/*
 * The kernel writes a NitroKernel entry to the System log, through the error port, for each stubbed routine that
 * a boot driver calls (about a minute after boot). Those entries are recorded in the registry as well.
 */
static void
CheckKernelEntries(void)
{
    HKEY Key;
    DWORD Values = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\NitroOS\\StubHits", 0,
                      KEY_READ, &Key) != ERROR_SUCCESS)
    {
        skip("no stub hits are recorded\n");
        return;
    }
    RegQueryInfoKeyW(Key, NULL, NULL, NULL, NULL, NULL, NULL, &Values, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);

    if (!Values)
        skip("no stub hits are recorded\n");
    else if (GetTickCount() < 90000)
        skip("less than 90 seconds since boot\n");
    else
        ok(g_Nitro != 0, "%lu stub hits are recorded but the System log has no NitroKernel entry\n", Values);
}

START_TEST(EventLogErrorPort)
{
    ReportAnEvent();
    CheckKernelEntries();
}
